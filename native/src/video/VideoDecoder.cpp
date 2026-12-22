#include "video/VideoDecoder.h"

#include "core/Log.h"

#include <d2d1_1.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace ot::video {

using Microsoft::WRL::ComPtr;

namespace {

constexpr DWORD kVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

std::string hexHr(HRESULT hr) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

} // namespace

struct VideoDecoder::Mf {
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<IMFSourceReader> reader;
    ComPtr<ID3D11DeviceContext> context;
    LONG stride = 0;
    bool hardware = false;
};

VideoDecoder::VideoDecoder(VideoSource source, ID3D11Device* device, ID2D1Multithread* d2dLock, int64_t startUs)
    : source_(std::move(source)), device_(device), d2dLock_(d2dLock) {
    start(startUs);
}

VideoDecoder::~VideoDecoder() { stop(); }

void VideoDecoder::start(int64_t startUs) {
    for (int i = kSlots - 1; i >= 0; --i) free_.push_back(i);
    seekTo_ = (std::max<int64_t>)(0, startUs);
    seekRequestedAt_ = ::GetTickCount64();
    seekGen_ = 1;
    thread_ = std::thread([this] { run(); });
}

void VideoDecoder::stop() {
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
        if (buffer_) buffer_->cancel();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    std::lock_guard lock(mutex_);
    ready_.clear();
    releaseSlots();
}

void VideoDecoder::releaseSlots() {
    for (auto& s : slots_) {
        s.texture.Reset();
        s.pixels.clear();
        s.pixels.shrink_to_fit();
        s.bytes = 0;
    }
    slotBytes_.store(0, std::memory_order_release);
    device_.Reset();
    d2dLock_.Reset();
}

void VideoDecoder::seek(int64_t us) {
    {
        std::lock_guard lock(mutex_);
        seekTo_ = (std::max<int64_t>)(0, us);
        seekRequestedAt_ = ::GetTickCount64();
        ++seekGen_;
        flushQueueLocked();
    }
    cv_.notify_all();
}

void VideoDecoder::skipUntil(int64_t us) {
    {
        std::lock_guard lock(mutex_);
        if (us <= discardUntilUs_) return;
        discardUntilUs_ = us;
        std::size_t keep = 0;
        while (keep < ready_.size() && ready_[keep].ptsUs + ready_[keep].durUs <= us) ++keep;
        for (std::size_t i = 0; i < keep; ++i) free_.push_back(ready_[i].slot);
        ready_.erase(ready_.begin(), ready_.begin() + static_cast<std::ptrdiff_t>(keep));
    }
    cv_.notify_all();
}

void VideoDecoder::flushQueueLocked() {
    for (const auto& f : ready_) free_.push_back(f.slot);
    ready_.clear();
}

void VideoDecoder::fail(std::string message) {
    {
        std::lock_guard lock(mutex_);
        error_ = std::move(message);
    }
    state_.store(DecoderState::Failed, std::memory_order_release);
    ot::core::Log::warn("Video", error_);
}

std::string VideoDecoder::error() const {
    std::lock_guard lock(mutex_);
    return error_;
}

VideoFormat VideoDecoder::format() const {
    std::lock_guard lock(mutex_);
    return format_;
}

void VideoDecoder::peek(std::vector<Frame>& out) const {
    std::lock_guard lock(mutex_);
    out = ready_;
}

void VideoDecoder::take(int count) {
    {
        std::lock_guard lock(mutex_);
        count = (std::min)(count, static_cast<int>(ready_.size()));
        for (int i = 0; i < count; ++i) free_.push_back(ready_[static_cast<std::size_t>(i)].slot);
        ready_.erase(ready_.begin(), ready_.begin() + static_cast<std::ptrdiff_t>(count));
    }
    cv_.notify_all();
}

void VideoDecoder::run() {
    const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT mf = ::MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (SUCCEEDED(mf) && open()) {
        state_.store(DecoderState::Running, std::memory_order_release);
        while (decodeOne()) {
        }
    } else if (FAILED(mf)) {
        fail("MFStartup failed " + hexHr(mf));
    }
    if (mf_) {
        mf_->reader.Reset();
        mf_->manager.Reset();
        mf_->context.Reset();
        mf_.reset();
    }
    if (buffer_) {
        buffer_->cancel();
        buffer_->release();
    }
    if (SUCCEEDED(mf)) ::MFShutdown();
    if (SUCCEEDED(co)) ::CoUninitialize();
}

bool VideoDecoder::open() {
    {
        std::lock_guard lock(mutex_);
        if (quit_) return false;
        buffer_ = std::make_shared<VideoRangeBuffer>(source_);
        buffer_->start();
    }
    const int64_t length = buffer_->waitForLength();
    if (length < 0) {
        fail(buffer_->errorMessage().empty() ? std::string("video stream open failed") : buffer_->errorMessage());
        return false;
    }
    if (source_.mimeType.find("mp4") != std::string::npos) {
        std::vector<uint8_t> head(static_cast<std::size_t>((std::min<int64_t>)(length, 64 * 1024)));
        if (buffer_->read(0, head.data(), head.size()) == VideoRangeBuffer::ReadStatus::Ok) {
            index_ = ot::audio::parseFmp4Index(head, length);
        }
    }
    int64_t startUs = 0;
    {
        std::lock_guard lock(mutex_);
        startUs = (std::max<int64_t>)(0, seekTo_);
    }
    mf_ = std::make_unique<Mf>();
    return openReader(device_ != nullptr, startUs);
}

bool VideoDecoder::openReader(bool hardware, int64_t atUs) {
    std::shared_ptr<ByteStreamView> view;
    viewStartUs_ = 0;
    if (index_.valid()) {
        const auto& seg = index_.segments[index_.segmentAt(atUs)];
        view = std::make_shared<ByteStreamView>();
        view->head = index_.init;
        view->bodyOffset = seg.offset;
        viewStartUs_ = seg.startUs;
    }
    lastPtsUs_ = viewStartUs_;
    checkOffset_ = view != nullptr;

    for (int attempt = hardware ? 0 : 1; attempt < 2; ++attempt) {
        const bool hw = device_ && attempt == 0;
        mf_->reader.Reset();
        ComPtr<IMFByteStream> stream;
        HRESULT hr = createVideoByteStream(buffer_, source_.mimeType, &stream, view);
        if (FAILED(hr)) {
            fail("createVideoByteStream " + hexHr(hr));
            return false;
        }
        ComPtr<IMFAttributes> attr;
        ::MFCreateAttributes(&attr, 4);
        if (hw) {
            if (!mf_->manager) {
                UINT token = 0;
                hr = ::MFCreateDXGIDeviceManager(&token, &mf_->manager);
                if (SUCCEEDED(hr)) hr = mf_->manager->ResetDevice(device_.Get(), token);
                if (FAILED(hr)) mf_->manager.Reset();
            }
            if (SUCCEEDED(hr) && mf_->manager) hr = attr->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, mf_->manager.Get());
            if (FAILED(hr) || !mf_->manager) {
                ot::core::Log::warn("Video", "DXGI device manager unavailable (" + hexHr(hr) + "): software decoding");
                continue;
            }
            if (!mf_->context) device_->GetImmediateContext(&mf_->context);
        } else {
            attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        }

        hr = ::MFCreateSourceReaderFromByteStream(stream.Get(), attr.Get(), &mf_->reader);
        if (FAILED(hr)) {
            fail("MFCreateSourceReaderFromByteStream " + hexHr(hr));
            return false;
        }
        mf_->reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        mf_->reader->SetStreamSelection(kVideoStream, TRUE);

        ComPtr<IMFMediaType> reqType;
        ::MFCreateMediaType(&reqType);
        reqType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        reqType->SetGUID(MF_MT_SUBTYPE, hw ? MFVideoFormat_NV12 : MFVideoFormat_RGB32);
        hr = mf_->reader->SetCurrentMediaType(kVideoStream, nullptr, reqType.Get());
        if (FAILED(hr)) {
            if (hw) {
                ot::core::Log::warn("Video", "DXVA NV12 output unavailable (" + hexHr(hr) + "): software fallback");
                continue;
            }
            fail("no MF video decoder for format " + hexHr(hr));
            return false;
        }

        ComPtr<IMFMediaType> current;
        if (FAILED(mf_->reader->GetCurrentMediaType(kVideoStream, &current))) {
            fail("GetCurrentMediaType failed");
            return false;
        }

        VideoFormat f;
        UINT32 w = 0, h = 0;
        ::MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &w, &h);
        f.texWidth = static_cast<int>(w);
        f.texHeight = static_cast<int>(h);
        f.width = f.texWidth;
        f.height = f.texHeight;
        MFVideoArea area{};
        if (SUCCEEDED(current->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area,
                                     nullptr)) ||
            SUCCEEDED(current->GetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area,
                                     nullptr))) {
            if (area.Area.cx > 0 && area.Area.cy > 0) {
                f.width = (std::min<int>)(area.Area.cx, f.texWidth);
                f.height = (std::min<int>)(area.Area.cy, f.texHeight);
            }
        }
        UINT32 num = 0, den = 0;
        if (SUCCEEDED(::MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &num, &den)) && den > 0) {
            f.fps = static_cast<double>(num) / den;
        }
        const UINT32 matrix = ::MFGetAttributeUINT32(current.Get(), MF_MT_YUV_MATRIX, MFVideoTransferMatrix_Unknown);
        f.bt709 = (matrix == MFVideoTransferMatrix_Unknown) ? (f.height >= 720) : (matrix != MFVideoTransferMatrix_BT601);
        f.fullRange =
            ::MFGetAttributeUINT32(current.Get(), MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235) == MFNominalRange_0_255;
        f.hardware = hw;
        mf_->hardware = hw;
        if (!hw) {
            UINT32 stride = 0;
            mf_->stride = SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? static_cast<LONG>(stride)
                                                                                     : static_cast<LONG>(w * 4);
        }
        if (f.texWidth <= 0 || f.texHeight <= 0 || f.texWidth > 4096 || f.texHeight > 4096) {
            fail("decoded video has unsupported dimensions");
            return false;
        }
        if (!hw) {
            const int64_t minStride = static_cast<int64_t>(f.texWidth) * 4;
            if (std::llabs(static_cast<int64_t>(mf_->stride)) < minStride) {
                mf_->stride = static_cast<LONG>(minStride);
            }
        }
        {
            std::lock_guard lock(mutex_);
            format_ = f;
        }
        ot::core::Log::info("Video",
                            "reader open " + std::to_string(f.width) + "x" + std::to_string(f.height) +
                                (hw ? " DXVA NV12" : " software RGB32"));
        return true;
    }
    fail("no usable video decoder");
    return false;
}

bool VideoDecoder::decodeOne() {
    int64_t seekTarget = -1;
    uint32_t gen = 0;
    {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] {
            return quit_ || seekTo_ >= 0 || (!free_.empty() && state_.load(std::memory_order_acquire) != DecoderState::Ended);
        });
        if (quit_) return false;
        if (seekTo_ >= 0) {
            seekTarget = seekTo_;
            seekTo_ = -1;
            flushQueueLocked();
            discardUntilUs_ = seekTarget;
            seekTarget_ = seekTarget;
            seekStartedAt_ = seekRequestedAt_ ? seekRequestedAt_ : ::GetTickCount64();
        }
        gen = seekGen_;
    }

    if (seekTarget >= 0) {
        if (index_.valid()) {
            const bool ahead = seekTarget >= lastPtsUs_ &&
                               (seekTarget - lastPtsUs_ < 2'000'000 ||
                                index_.segmentAt(seekTarget) == index_.segmentAt(lastPtsUs_));
            if (!ahead && !openReader(mf_->hardware, seekTarget)) return false;
        } else {
            PROPVARIANT pos{};
            const int64_t clampedUs = std::clamp<int64_t>(seekTarget, 0, (std::numeric_limits<int64_t>::max)() / 10);
            ::InitPropVariantFromInt64(clampedUs * 10, &pos);
            mf_->reader->SetCurrentPosition(GUID_NULL, pos);
            ::PropVariantClear(&pos);
        }
        state_.store(DecoderState::Running, std::memory_order_release);
    }

    DWORD flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    const HRESULT hr = mf_->reader->ReadSample(kVideoStream, 0, nullptr, &flags, &ts, &sample);
    {
        std::lock_guard lock(mutex_);
        if (quit_) return false;
    }
    if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
        fail(buffer_->failed() ? buffer_->errorMessage() : ("ReadSample failed " + hexHr(FAILED(hr) ? hr : E_FAIL)));
        return false;
    }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
        state_.store(DecoderState::Ended, std::memory_order_release);
        return true;
    }
    if (!sample) return true;

    const int64_t rawUs = ts / 10 - index_.editUs;
    if (checkOffset_) {
        checkOffset_ = false;
        ptsOffsetUs_ = std::llabs(rawUs - viewStartUs_) < 1'000'000 ? 0 : (viewStartUs_ - rawUs);
    }
    const int64_t ptsUs = rawUs + ptsOffsetUs_;
    lastPtsUs_ = ptsUs;
    LONGLONG dur100 = 0;
    sample->GetSampleDuration(&dur100);
    const double fps = format().fps;
    const int64_t durUs = dur100 > 0 ? (dur100 / 10) : (fps > 0.0 ? static_cast<int64_t>(1e6 / fps) : 33'333);

    int slotIdx = -1;
    {
        std::lock_guard lock(mutex_);
        if (gen != seekGen_ || seekTo_ >= 0 || ptsUs + durUs <= discardUntilUs_ || free_.empty()) return true;
        slotIdx = free_.back();
        free_.pop_back();
    }

    Slot& s = slots_[slotIdx];
    bool ok = false;
    int frameW = 0, frameH = 0, frameTexW = 0, frameTexH = 0;
    ComPtr<IMFMediaBuffer> mb;
    if (SUCCEEDED(sample->GetBufferByIndex(0, &mb))) {
        if (mf_->hardware) {
            ComPtr<IMFDXGIBuffer> dxgi;
            ComPtr<ID3D11Texture2D> tex;
            UINT sub = 0;
            if (SUCCEEDED(mb.As(&dxgi)) && SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&tex))) &&
                SUCCEEDED(dxgi->GetSubresourceIndex(&sub))) {
                D3D11_TEXTURE2D_DESC src{};
                tex->GetDesc(&src);
                if (src.Width == 0 || src.Height == 0 || src.Width > 4096 || src.Height > 4096) {
                    fail("hardware video texture dimensions out of range");
                    return false;
                }
                const VideoFormat f = format();
                frameTexW = static_cast<int>(src.Width);
                frameTexH = static_cast<int>(src.Height);
                frameW = (f.width > 0 && f.width <= frameTexW) ? f.width : frameTexW;
                frameH = (f.height > 0 && f.height <= frameTexH) ? f.height : frameTexH;
                D3D11_TEXTURE2D_DESC have{};
                if (s.texture) s.texture->GetDesc(&have);
                if (!s.texture || have.Width != src.Width || have.Height != src.Height || have.Format != src.Format) {
                    D3D11_TEXTURE2D_DESC desc{};
                    desc.Width = src.Width;
                    desc.Height = src.Height;
                    desc.MipLevels = 1;
                    desc.ArraySize = 1;
                    desc.Format = src.Format;
                    desc.SampleDesc.Count = 1;
                    desc.Usage = D3D11_USAGE_DEFAULT;
                    s.texture.Reset();
                    HRESULT ch = E_FAIL;
                    for (UINT bind : {UINT(D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE),
                                      UINT(D3D11_BIND_RENDER_TARGET), UINT(D3D11_BIND_DECODER),
                                      UINT(D3D11_BIND_SHADER_RESOURCE), 0u}) {
                        desc.BindFlags = bind;
                        ch = device_->CreateTexture2D(&desc, nullptr, &s.texture);
                        if (SUCCEEDED(ch)) break;
                    }
                    if (SUCCEEDED(ch)) {
                        if (have.Width) slotGen_.fetch_add(1, std::memory_order_acq_rel);
                        const std::size_t newBytes =
                            static_cast<std::size_t>(src.Width) * static_cast<std::size_t>(src.Height) * 3 / 2;
                        if (newBytes >= s.bytes) slotBytes_.fetch_add(newBytes - s.bytes, std::memory_order_acq_rel);
                        else slotBytes_.fetch_sub(s.bytes - newBytes, std::memory_order_acq_rel);
                        s.bytes = newBytes;
                    } else {
                        fail("slot texture allocation failed " + hexHr(ch));
                        return false;
                    }
                }
                if (s.texture) {
                    if (d2dLock_) d2dLock_->Enter();
                    mf_->context->CopySubresourceRegion(s.texture.Get(), 0, 0, 0, 0, tex.Get(), sub, nullptr);
                    if (d2dLock_) d2dLock_->Leave();
                    ok = true;
                }
            } else {
                {
                    std::lock_guard lock(mutex_);
                    free_.push_back(slotIdx);
                }
                if (!openReader(false, ptsUs)) return false;
                seek(ptsUs);
                return true;
            }
        } else {
            const VideoFormat f = format();
            if (f.texWidth <= 0 || f.texHeight <= 0 || f.texWidth > 4096 || f.texHeight > 4096) {
                fail("software video frame dimensions out of range");
                return false;
            }
            frameW = f.width;
            frameH = f.height;
            frameTexW = f.texWidth;
            frameTexH = f.texHeight;
            const uint64_t rowBytes64 = static_cast<uint64_t>(f.texWidth) * 4ULL;
            const uint64_t needed64 = rowBytes64 * static_cast<uint64_t>(f.texHeight);
            const std::size_t rowBytes = static_cast<std::size_t>(rowBytes64);
            const std::size_t needed = static_cast<std::size_t>(needed64);
            if (s.pixels.size() != needed) {
                if (!s.pixels.empty()) slotGen_.fetch_add(1, std::memory_order_acq_rel);
                if (needed >= s.bytes) slotBytes_.fetch_add(needed - s.bytes, std::memory_order_acq_rel);
                else slotBytes_.fetch_sub(s.bytes - needed, std::memory_order_acq_rel);
                s.bytes = needed;
                s.pixels.assign(needed, 0);
            }
            ComPtr<IMF2DBuffer> b2;
            BYTE* scan0 = nullptr;
            LONG pitch = 0;
            if (SUCCEEDED(mb.As(&b2)) && SUCCEEDED(b2->Lock2D(&scan0, &pitch))) {
                const uint64_t absPitch = static_cast<uint64_t>(std::llabs(static_cast<int64_t>(pitch)));
                if (absPitch >= rowBytes64) {
                    for (int y = 0; y < f.texHeight; ++y) {
                        std::memcpy(s.pixels.data() + rowBytes * y, scan0 + static_cast<std::ptrdiff_t>(pitch) * y,
                                    rowBytes);
                    }
                    ok = true;
                }
                b2->Unlock2D();
            } else {
                BYTE* data = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(mb->Lock(&data, nullptr, &len))) {
                    const int64_t stride = static_cast<int64_t>(mf_->stride);
                    const uint64_t absStride = static_cast<uint64_t>(std::llabs(stride));
                    if (absStride >= rowBytes64 &&
                        static_cast<uint64_t>(len) >= absStride * static_cast<uint64_t>(f.texHeight)) {
                        const BYTE* first =
                            stride < 0 ? data + static_cast<std::size_t>(absStride) * static_cast<std::size_t>(f.texHeight - 1)
                                       : data;
                        for (int y = 0; y < f.texHeight; ++y) {
                            std::memcpy(s.pixels.data() + rowBytes * y, first + static_cast<std::ptrdiff_t>(stride) * y,
                                        rowBytes);
                        }
                        ok = true;
                    }
                    mb->Unlock();
                }
            }
        }
    }

    std::lock_guard lock(mutex_);
    if (!ok || gen != seekGen_ || seekTo_ >= 0) {
        free_.push_back(slotIdx);
        return true;
    }
    ready_.push_back({ptsUs, durUs, slotIdx, frameW, frameH, frameTexW, frameTexH});
    if (seekStartedAt_ > 0) {
        seekLatencyMs_.store(static_cast<double>(::GetTickCount64() - seekStartedAt_), std::memory_order_relaxed);
        seekStartedAt_ = 0;
    }
    return true;
}

} // namespace ot::video
