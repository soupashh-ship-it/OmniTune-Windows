#include "audio/StreamDecoder.h"

#include "audio/Fmp4Index.h"
#include "audio/HttpMediaBuffer.h"
#include "audio/MfByteStream.h"
#include "audio/XiphDecoder.h"
#include "core/Log.h"

#include <mfapi.h>
#include <mferror.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

using Microsoft::WRL::ComPtr;

namespace ot::audio {

namespace {
constexpr DWORD kAudioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
bool isWebmMime(const std::string& mime) { return mime.find("webm") != std::string::npos; }
} // namespace

uint32_t StreamRatePolicy::pick(uint32_t native) const {
    if (fixed) return fixed;
    if (native == 0 || accepted.empty() || std::find(accepted.begin(), accepted.end(), native) != accepted.end())
        return native;
    uint32_t multiple = 0, above = 0, best = 0;
    for (const uint32_t r : accepted) {
        if (r > native && r % native == 0 && (!multiple || r < multiple)) multiple = r;
        if (r > native && (!above || r < above)) above = r;
        if (r > best) best = r;
    }
    return multiple ? multiple : above ? above : best;
}

StreamDecoder::StreamDecoder() = default;
StreamDecoder::~StreamDecoder() { close(); }

bool StreamDecoder::isOpen() const { return _reader != nullptr || _xiph != nullptr; }

float StreamDecoder::tagGainDb() const {
    if (_xiph) {
        if (const auto g = _xiph->replayGainDb()) return *g;
    }
    return std::numeric_limits<float>::quiet_NaN();
}

HRESULT StreamDecoder::open(const std::shared_ptr<HttpMediaBuffer>& buffer, const std::string& mimeType,
                            bool& unsupported, const StreamRatePolicy& rates) {
    close();
    unsupported = false;

    HRESULT hr = S_OK;
    if (const XiphDecoder::Kind kind = XiphDecoder::probe(*buffer, hr); kind != XiphDecoder::Kind::None) {
        auto xiph = std::make_unique<XiphDecoder>();
        hr = xiph->open(buffer, kind, rates);
        if (hr == S_OK) {
            _sampleRate = xiph->sampleRate();
            _channels = xiph->channels();
            _durationHns = xiph->durationHns();
            _xiph = std::move(xiph);
            return S_OK;
        }
        if (hr == E_ABORT || hr == MF_E_NET_READ) return hr;
        if (FAILED(hr)) ot::core::Log::warn("StreamDecoder", "built-in decoder fallback to MF");
    } else if (FAILED(hr)) {
        return hr;
    }

    std::string mime = mimeType.substr(0, mimeType.find(';'));
    while (!mime.empty() && mime.back() == ' ') mime.pop_back();

    _editHns = 0;
    std::shared_ptr<ByteStreamView> view;
    if (mime.empty() || mime.find("mp4") != std::string::npos || mime.find("m4a") != std::string::npos) {
        const int64_t length = buffer->length();
        std::vector<uint8_t> head(static_cast<size_t>(std::clamp<int64_t>(length, 0, 64 * 1024)));
        const auto status =
            head.empty() ? HttpMediaBuffer::ReadStatus::Ok : buffer->read(0, head.data(), head.size());
        if (status == HttpMediaBuffer::ReadStatus::Interrupted || status == HttpMediaBuffer::ReadStatus::Cancelled)
            return E_ABORT;
        if (status != HttpMediaBuffer::ReadStatus::Ok) return MF_E_NET_READ;
        if (!head.empty()) {
            if (auto fix = freeFragmentedEditList(head)) {
                view = std::make_shared<ByteStreamView>();
                view->head = std::move(fix->init);
                view->bodyOffset = fix->bodyOffset;
                _editHns = fix->editUs * 10;
            }
        }
    }

    hr = createMfByteStream(buffer, mime, &_stream, view);
    if (FAILED(hr)) return hr;

    ComPtr<IMFSourceResolver> resolver;
    hr = ::MFCreateSourceResolver(&resolver);
    if (FAILED(hr)) return hr;

    MF_OBJECT_TYPE type = MF_OBJECT_INVALID;
    ComPtr<IUnknown> object;
    hr = resolver->CreateObjectFromByteStream(
        _stream.Get(), isWebmMime(mime) ? L"stream.webm" : L"stream.m4a",
        MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_READ |
            MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
        nullptr, &type, &object);
    if (FAILED(hr)) {
        unsupported = hr != E_ABORT && hr != MF_E_NET_READ;
        close();
        return hr;
    }

    hr = object.As(&_source);
    if (SUCCEEDED(hr)) hr = ::MFCreateSourceReaderFromMediaSource(_source.Get(), nullptr, &_reader);
    if (SUCCEEDED(hr)) hr = _reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (SUCCEEDED(hr)) hr = _reader->SetStreamSelection(kAudioStream, TRUE);
    if (FAILED(hr)) {
        unsupported = hr == MF_E_INVALIDSTREAMNUMBER;
        close();
        return hr;
    }
    hr = configureOutput(rates);
    if (FAILED(hr)) {
        unsupported = hr != E_ABORT && hr != MF_E_NET_READ;
        close();
        return hr;
    }

    PROPVARIANT var{};
    ::PropVariantInit(&var);
    if (SUCCEEDED(_reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                    MF_PD_DURATION, &var)) &&
        var.vt == VT_UI8)
        _durationHns = static_cast<int64_t>(var.uhVal.QuadPart);
    ::PropVariantClear(&var);
    return S_OK;
}

HRESULT StreamDecoder::configureOutput(const StreamRatePolicy& rates) {
    ComPtr<IMFMediaType> native;
    HRESULT hr = _reader->GetNativeMediaType(kAudioStream, 0, &native);
    if (FAILED(hr)) return hr;
    const UINT32 nativeChannels = ::MFGetAttributeUINT32(native.Get(), MF_MT_AUDIO_NUM_CHANNELS, 2);
    const UINT32 nativeRate = ::MFGetAttributeUINT32(native.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);

    auto trySet = [&](UINT32 channels, UINT32 rate) {
        ComPtr<IMFMediaType> type;
        HRESULT h = ::MFCreateMediaType(&type);
        if (SUCCEEDED(h)) h = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        if (SUCCEEDED(h)) h = type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        if (SUCCEEDED(h) && channels) h = type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
        if (SUCCEEDED(h) && rate) h = type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
        if (SUCCEEDED(h)) h = _reader->SetCurrentMediaType(kAudioStream, nullptr, type.Get());
        return h;
    };

    const UINT32 target = rates.pick(nativeRate);
    const UINT32 rate = target && target != nativeRate ? target : 0;
    hr = E_FAIL;
    if (rate) hr = trySet(2, rate);
    if (FAILED(hr) && nativeChannels != 2) hr = trySet(2, 0);
    if (FAILED(hr)) hr = trySet(0, 0);
    if (FAILED(hr)) return hr;

    ComPtr<IMFMediaType> current;
    hr = _reader->GetCurrentMediaType(kAudioStream, &current);
    if (FAILED(hr)) return hr;
    _sampleRate = ::MFGetAttributeUINT32(current.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    _channels = ::MFGetAttributeUINT32(current.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
    if (_sampleRate == 0 || _channels == 0) return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

void StreamDecoder::close() {
    _xiph.reset();
    _editHns = 0;
    _reader.Reset();
    if (_source) _source->Shutdown();
    _source.Reset();
    if (_stream) _stream->Close();
    _stream.Reset();
}

HRESULT StreamDecoder::seek(int64_t hns) {
    if (_xiph) return _xiph->seek(hns);
    if (!_reader) return MF_E_NOT_INITIALIZED;
    PROPVARIANT pos{};
    ::PropVariantInit(&pos);
    pos.vt = VT_I8;
    pos.hVal.QuadPart = hns + _editHns;
    return _reader->SetCurrentPosition(GUID_NULL, pos);
}

StreamDecoder::Status StreamDecoder::read(std::vector<float>& out, int64_t& timestampHns, bool& formatChanged,
                                        HRESULT& hr) {
    timestampHns = -1;
    formatChanged = false;
    if (_xiph) return _xiph->read(out, timestampHns, hr);
    if (!_reader) {
        hr = MF_E_NOT_INITIALIZED;
        return Status::Error;
    }
    DWORD flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    hr = _reader->ReadSample(kAudioStream, 0, nullptr, &flags, &ts, &sample);
    if (FAILED(hr)) return Status::Error;
    if (flags & MF_SOURCE_READERF_ERROR) {
        hr = E_FAIL;
        return Status::Error;
    }
    if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
        ComPtr<IMFMediaType> current;
        if (SUCCEEDED(_reader->GetCurrentMediaType(kAudioStream, &current))) {
            _sampleRate = ::MFGetAttributeUINT32(current.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, _sampleRate);
            _channels = ::MFGetAttributeUINT32(current.Get(), MF_MT_AUDIO_NUM_CHANNELS, _channels);
        }
        formatChanged = true;
    }
    if (sample) {
        ComPtr<IMFMediaBuffer> buffer;
        hr = sample->ConvertToContiguousBuffer(&buffer);
        if (FAILED(hr)) return Status::Error;
        BYTE* data = nullptr;
        DWORD length = 0;
        hr = buffer->Lock(&data, nullptr, &length);
        if (FAILED(hr)) return Status::Error;
        const size_t count = length / sizeof(float);
        const size_t old = out.size();
        out.resize(old + count);
        std::memcpy(out.data() + old, data, count * sizeof(float));
        buffer->Unlock();
        timestampHns = ts;
        if (_editHns > 0) {
            int64_t p = ts - _editHns;
            if (p < 0 && _sampleRate && _channels) {
                const size_t frames = count / _channels;
                const long double dropFrames =
                    (static_cast<long double>(p == (std::numeric_limits<int64_t>::min)() ? (std::numeric_limits<int64_t>::max)() : -p) *
                         static_cast<long double>(_sampleRate) +
                     5'000'000.0L) /
                    10'000'000.0L;
                const size_t drop = dropFrames >= static_cast<long double>(frames)
                                        ? frames
                                        : static_cast<size_t>(std::max<long double>(0.0L, dropFrames));
                out.erase(out.begin() + static_cast<ptrdiff_t>(old),
                          out.begin() + static_cast<ptrdiff_t>(old + drop * _channels));
                p = drop < frames ? 0 : -1;
            }
            timestampHns = p;
        }
    }
    hr = S_OK;
    return (flags & MF_SOURCE_READERF_ENDOFSTREAM) ? Status::EndOfStream : Status::Ok;
}

} // namespace ot::audio
