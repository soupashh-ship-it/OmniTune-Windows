#include "video/VideoPlayer.h"

#include "core/Log.h"
#include "gfx/Device.h"

#include <d3d10.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace ot::video {

using Microsoft::WRL::ComPtr;

namespace {

int64_t satMsToUs(int64_t ms) {
    constexpr int64_t kMaxMs = (std::numeric_limits<int64_t>::max)() / 1000LL;
    constexpr int64_t kMinMs = (std::numeric_limits<int64_t>::min)() / 1000LL;
    return std::clamp<int64_t>(ms, kMinMs, kMaxMs) * 1000LL;
}

std::string hexHr(HRESULT hr) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

} // namespace

VideoPlayer::VideoPlayer(VideoSource source, ot::gfx::Renderer& renderer, int64_t startAudioMs, bool software)
    : generation_(renderer.generation()) {
    ID3D11Device* d3d = nullptr;
    ID2D1Multithread* lock = nullptr;
    if (!software) {
        d3d = renderer.d3dDevice();
        ComPtr<ID3D10Multithread> mt;
        ComPtr<ID3D11VideoDevice> vdev;
        if (d3d && SUCCEEDED(d3d->QueryInterface(IID_PPV_ARGS(&mt))) &&
            SUCCEEDED(d3d->QueryInterface(IID_PPV_ARGS(&vdev)))) {
            mt->SetMultithreadProtected(TRUE);
            lock = renderer.d2dMultithread();
        } else {
            ot::core::Log::warn("Video", "D3D11 video device unavailable; decoding software RGB32");
            d3d = nullptr;
        }
    }
    const int64_t startUs = satMsToUs(sync_.targetVideoTimeMs(startAudioMs));
    decoder_ = std::make_unique<VideoDecoder>(std::move(source), d3d, lock, startUs);
    sched_.restart(startUs);
}

VideoPlayer::~VideoPlayer() { releaseAll(); }

void VideoPlayer::setSyncParams(const TimeMap& timeMap, std::span<const SponsorCut> cuts,
                                int64_t videoMinusAudioOffsetMs, double playbackRate) {
    sync_.setTimeMap(timeMap);
    sync_.setSponsorCuts(cuts);
    sync_.setVideoMinusAudioOffsetMs(videoMinusAudioOffsetMs);
    sync_.setPlaybackRate(playbackRate);
}

void VideoPlayer::releaseAll() {
    decoder_.reset();
    bitmap_.Reset();
    outView_.Reset();
    display_.Reset();
    for (int i = 0; i < VideoDecoder::kSlots; ++i) {
        inViews_[i].Reset();
        inViewTex_[i] = nullptr;
    }
    vp_.Reset();
    venum_.Reset();
    vctx_.Reset();
    vdev_.Reset();
}

DecoderState VideoPlayer::state() const { return decoder_ ? decoder_->state() : DecoderState::Failed; }

double VideoPlayer::nextFrameInMs(int64_t audioClockMs, double rate) const {
    if (!decoder_ || lost_) return 1e9;
    if (sched_.waitingForFirst() || queue_.empty()) {
        return (state() == DecoderState::Ended && !sched_.waitingForFirst()) ? 1e9 : 30.0;
    }
    if (!std::isfinite(rate) || rate <= 0.0) return 1e9;
    const int64_t clockUs = satMsToUs(sync_.targetVideoTimeMs(audioClockMs));
    const double ms = static_cast<double>(queue_.front().ptsUs - clockUs) / 1000.0 / rate;
    return std::clamp(ms, 1.0, 250.0);
}

VideoPicture VideoPlayer::frame(ot::gfx::Renderer& renderer, int64_t audioClockMs, double rate, double nowMs) {
    VideoPicture pic{};
    if (lost_ || !decoder_) return pic;
    if (renderer.generation() != generation_) {
        releaseAll();
        lost_ = true;
        return pic;
    }

    const int64_t clockUs = satMsToUs(sync_.targetVideoTimeMs(audioClockMs));
    const DecoderState st = decoder_->state();
    if (st == DecoderState::Opening || st == DecoderState::Failed) {
        pic.bitmap = bitmap_.Get();
        pic.sourceRect = {0.0f, 0.0f, static_cast<float>(format_.width), static_cast<float>(format_.height)};
        return pic;
    }

    decoder_->peek(queue_);
    times_.resize(queue_.size());
    for (std::size_t i = 0; i < queue_.size(); ++i) times_[i] = {queue_[i].ptsUs, queue_[i].durUs};
    sched_.setSeekLatency(decoder_->lastSeekLatencyMs());
    const auto pick = sched_.pick(times_, clockUs, rate, nowMs, st == DecoderState::Ended);
    if (pick.resync) {
        decoder_->seek(pick.resyncUs);
        queue_.clear();
        pic.bitmap = bitmap_.Get();
        pic.sourceRect = {0.0f, 0.0f, static_cast<float>(format_.width), static_cast<float>(format_.height)};
        return pic;
    }
    if (pick.show >= 0) {
        format_ = decoder_->format();
        if (const uint64_t sg = decoder_->slotGeneration(); sg != slotGen_) {
            slotGen_ = sg;
            for (int i = 0; i < VideoDecoder::kSlots; ++i) {
                inViews_[i].Reset();
                inViewTex_[i] = nullptr;
            }
        }
        const bool ok = convert(renderer, queue_[static_cast<std::size_t>(pick.show)]);
        if (lost_) return {};
        if (!ok && !convertFailed_) {
            convertFailed_ = true;
            ot::core::Log::warn("Video", "video frame GPU/software conversion failed");
        }
    }
    if (pick.consume > 0) {
        decoder_->take(pick.consume);
        queue_.erase(queue_.begin(),
                     queue_.begin() + (std::min)(queue_.size(), static_cast<std::size_t>(pick.consume)));
    }
    if (pick.catchUpUs >= 0) {
        decoder_->skipUntil(pick.catchUpUs);
        std::erase_if(queue_, [&](const VideoDecoder::Frame& f) { return f.ptsUs + f.durUs <= pick.catchUpUs; });
    }
    pic.bitmap = bitmap_.Get();
    pic.sourceRect = {0.0f, 0.0f, static_cast<float>(format_.width), static_cast<float>(format_.height)};
    return pic;
}

bool VideoPlayer::ensureProcessor(ot::gfx::Renderer& renderer) {
    if (vp_ && outView_ && bitmap_) return true;
    if (processorFailed_) return false;
    ID3D11Device* d3d = renderer.d3dDevice();
    ID2D1DeviceContext* dc = renderer.d2dContext();
    if (!d3d || !dc) return false;

    HRESULT hr = d3d->QueryInterface(IID_PPV_ARGS(&vdev_));
    ComPtr<ID3D11DeviceContext> ctx;
    d3d->GetImmediateContext(&ctx);
    if (SUCCEEDED(hr) && ctx) hr = ctx.As(&vctx_);
    const DXGI_RATIONAL rate{static_cast<UINT>((std::max)(1.0, format_.fps) * 1000.0), 1000};
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
    cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    cd.InputFrameRate = rate;
    cd.InputWidth = static_cast<UINT>(format_.texWidth);
    cd.InputHeight = static_cast<UINT>(format_.texHeight);
    cd.OutputFrameRate = rate;
    cd.OutputWidth = static_cast<UINT>(format_.width);
    cd.OutputHeight = static_cast<UINT>(format_.height);
    cd.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (SUCCEEDED(hr)) hr = vdev_->CreateVideoProcessorEnumerator(&cd, &venum_);
    UINT inSupport = 0, outSupport = 0;
    if (SUCCEEDED(hr)) hr = venum_->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &inSupport);
    if (SUCCEEDED(hr)) hr = venum_->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &outSupport);
    if (SUCCEEDED(hr) && (!(inSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) ||
                          !(outSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT))) {
        hr = E_NOTIMPL;
    }
    if (SUCCEEDED(hr)) hr = vdev_->CreateVideoProcessor(venum_.Get(), 0, &vp_);
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = cd.OutputWidth;
        td.Height = cd.OutputHeight;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = d3d->CreateTexture2D(&td, nullptr, &display_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC od{};
        od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        hr = vdev_->CreateVideoProcessorOutputView(display_.Get(), venum_.Get(), &od, &outView_);
    }
    if (SUCCEEDED(hr)) {
        ComPtr<IDXGISurface> surface;
        hr = display_.As(&surface);
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (SUCCEEDED(hr)) hr = dc->CreateBitmapFromDxgiSurface(surface.Get(), &props, &bitmap_);
    }
    if (FAILED(hr)) {
        const bool deviceLost = ot::gfx::Device::get().lost(hr);
        ot::core::Log::warn("Video", deviceLost ? ("GPU device lost creating VideoProcessor (" + hexHr(hr) + ")")
                                                : ("GPU VideoProcessor unavailable (" + hexHr(hr) + "): closing GPU renderer"));
        releaseAll();
        processorFailed_ = true;
        lost_ = true;
        return false;
    }

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE inSpace{};
    inSpace.YCbCr_Matrix = format_.bt709 ? 1 : 0;
    inSpace.Nominal_Range =
        format_.fullRange ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    vctx_->VideoProcessorSetStreamColorSpace(vp_.Get(), 0, &inSpace);
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE outSpace{};
    vctx_->VideoProcessorSetOutputColorSpace(vp_.Get(), &outSpace);
    vctx_->VideoProcessorSetStreamFrameFormat(vp_.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    vctx_->VideoProcessorSetStreamAutoProcessingMode(vp_.Get(), 0, FALSE);
    const RECT area{0, 0, format_.width, format_.height};
    vctx_->VideoProcessorSetStreamSourceRect(vp_.Get(), 0, TRUE, &area);
    vctx_->VideoProcessorSetStreamDestRect(vp_.Get(), 0, TRUE, &area);
    vctx_->VideoProcessorSetOutputTargetRect(vp_.Get(), TRUE, &area);
    ot::core::Log::info("Video", "zero-copy GPU VideoProcessor active: " + std::to_string(format_.width) + "x" +
                                     std::to_string(format_.height));
    return true;
}

bool VideoPlayer::convert(ot::gfx::Renderer& renderer, const VideoDecoder::Frame& f) {
    const auto& slot = decoder_->slot(f.slot);
    if (!format_.hardware) {
        if (slot.pixels.empty()) return true;
        ID2D1DeviceContext* dc = renderer.d2dContext();
        if (!dc) return false;
        const int tw = f.texWidth > 0 ? f.texWidth : format_.texWidth;
        const int th = f.texHeight > 0 ? f.texHeight : format_.texHeight;
        if (tw <= 0 || th <= 0 || tw > 4096 || th > 4096) return false;
        const uint64_t rowBytes64 = static_cast<uint64_t>(tw) * 4ULL;
        const uint64_t needed64 = rowBytes64 * static_cast<uint64_t>(th);
        if (slot.pixels.size() < needed64) return false;
        if (bitmap_) {
            const D2D1_SIZE_U sz = bitmap_->GetPixelSize();
            if (sz.width != static_cast<UINT32>(tw) || sz.height != static_cast<UINT32>(th)) {
                bitmap_.Reset();
            }
        }
        if (!bitmap_) {
            const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            const HRESULT hr =
                dc->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(tw), static_cast<UINT32>(th)),
                                 nullptr, 0, &props, &bitmap_);
            if (FAILED(hr)) {
                if (ot::gfx::Device::get().lost(hr)) {
                    releaseAll();
                    lost_ = true;
                }
                return false;
            }
        }
        const HRESULT copyHr = bitmap_->CopyFromMemory(nullptr, slot.pixels.data(), static_cast<UINT32>(rowBytes64));
        if (FAILED(copyHr)) {
            if (ot::gfx::Device::get().lost(copyHr)) {
                releaseAll();
                lost_ = true;
            }
            return false;
        }
        return true;
    }

    if (!slot.texture || !ensureProcessor(renderer)) return false;
    const int idx = f.slot;
    if (!inViews_[idx] || inViewTex_[idx] != slot.texture.Get()) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC iv{};
        iv.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inViews_[idx].Reset();
        const HRESULT hr = vdev_->CreateVideoProcessorInputView(slot.texture.Get(), venum_.Get(), &iv, &inViews_[idx]);
        if (FAILED(hr)) {
            const bool deviceLost = ot::gfx::Device::get().lost(hr);
            ot::core::Log::warn("Video", deviceLost ? ("GPU device lost in VideoProcessorInputView " + hexHr(hr))
                                                    : ("VideoProcessorInputView failed " + hexHr(hr) + ": closing GPU renderer"));
            releaseAll();
            processorFailed_ = true;
            lost_ = true;
            return false;
        }
        inViewTex_[idx] = slot.texture.Get();
    }
    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = inViews_[idx].Get();
    const HRESULT hr = vctx_->VideoProcessorBlt(vp_.Get(), outView_.Get(), 0, 1, &stream);
    if (FAILED(hr)) {
        ot::core::Log::warn("Video", "VideoProcessorBlt failed " + hexHr(hr));
        if (ot::gfx::Device::get().lost(hr)) {
            releaseAll();
            processorFailed_ = true;
            lost_ = true;
        }
        return false;
    }
    return true;
}

} // namespace ot::video
