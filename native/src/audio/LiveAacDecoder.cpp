#include "audio/LiveAacDecoder.h"

#include "audio/LiveRadioStream.h"

#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace ot::audio::radio {

namespace {

using Microsoft::WRL::ComPtr;
constexpr DWORD kMinimumOutputBytes = 96 * 1024;
constexpr size_t kMaxDemuxBytes = 256 * 1024;

HRESULT makeAacInputType(const AdtsFrame& frame, bool withConfig, IMFMediaType** result) {
    if (!result) return E_POINTER;
    *result = nullptr;
    ComPtr<IMFMediaType> type;
    HRESULT hr = ::MFCreateMediaType(&type);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, frame.sampleRate);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, frame.channels);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1); // ADTS
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0xFE);
    if (FAILED(hr)) return hr;

    // Media Foundation's AAC type blob stores HEAACWAVEINFO fields followed by optional AudioSpecificConfig.
    std::array<uint8_t, 14> userData{};
    userData[0] = 1;      // wPayloadType = ADTS
    userData[2] = 0xFE;   // wAudioProfileLevelIndication = unknown
    UINT32 userDataBytes = 12;
    if (withConfig) {
        userData[12] = static_cast<uint8_t>((frame.audioObjectType << 3) | (frame.frequencyIndex >> 1));
        userData[13] = static_cast<uint8_t>(((frame.frequencyIndex & 1) << 7) |
                                            (frame.channelConfiguration << 3));
        userDataBytes = 14;
    }
    hr = type->SetBlob(MF_MT_USER_DATA, userData.data(), userDataBytes);
    if (SUCCEEDED(hr)) *result = type.Detach();
    return hr;
}

class AacMft {
public:
    ~AacMft() { close(); }

    bool open(const AdtsFrame& firstFrame, std::string& error) {
        if (firstFrame.sampleRate == 0 || firstFrame.channels == 0) {
            error = "ADTS AAC frame has no usable sample rate or channel configuration";
            return false;
        }
        _inputRate = firstFrame.sampleRate;
        _inputTime = 0;
        _ownerThreadId = ::GetCurrentThreadId();
        const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        _coInitialized = SUCCEEDED(co);
        if (FAILED(co) && co != RPC_E_CHANGED_MODE) {
            error = "CoInitializeEx failed for the live AAC decoder";
            return false;
        }
        const HRESULT mf = ::MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(mf)) {
            if (_coInitialized) {
                ::CoUninitialize();
                _coInitialized = false;
            }
            error = "MFStartup failed for the live AAC decoder";
            return false;
        }
        _mfStarted = true;

        MFT_REGISTER_TYPE_INFO input{MFMediaType_Audio, MFAudioFormat_AAC};
        IMFActivate** activations = nullptr;
        UINT32 count = 0;
        HRESULT hr = ::MFTEnumEx(MFT_CATEGORY_AUDIO_DECODER,
                                 MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                                 &input, nullptr, &activations, &count);
        if (FAILED(hr)) {
            error = "Media Foundation could not enumerate AAC decoders";
            return false;
        }
        std::vector<ComPtr<IMFActivate>> candidates;
        candidates.reserve(count);
        for (UINT32 i = 0; i < count; ++i) {
            candidates.emplace_back(activations[i]);
            activations[i]->Release();
        }
        ::CoTaskMemFree(activations);
        if (candidates.empty()) {
            error = "no local Media Foundation AAC decoder is available";
            return false;
        }

        hr = MF_E_INVALIDMEDIATYPE;
        for (const auto& activate : candidates) {
            ComPtr<IMFTransform> transform;
            if (FAILED(activate->ActivateObject(IID_PPV_ARGS(&transform)))) continue;
            for (const bool withConfig : {true, false}) {
                ComPtr<IMFMediaType> type;
                hr = makeAacInputType(firstFrame, withConfig, &type);
                if (SUCCEEDED(hr)) hr = transform->SetInputType(0, type.Get(), 0);
                if (SUCCEEDED(hr)) break;
            }
            if (SUCCEEDED(hr)) {
                _transform = transform;
                _activate = activate;
                break;
            }
            activate->ShutdownObject();
        }
        if (!_transform) {
            error = "Media Foundation AAC decoder rejected the ADTS stream format";
            return false;
        }
        hr = chooseOutputType();
        if (FAILED(hr)) {
            error = "Media Foundation AAC decoder did not offer mono or stereo PCM output";
            return false;
        }
        _transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        _transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        return true;
    }

    void close() {
        if (_transform) _transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        _outputSample.Reset();
        _transform.Reset();
        if (_activate) _activate->ShutdownObject();
        _activate.Reset();
        if (_mfStarted) ::MFShutdown();
        _mfStarted = false;
        if (_coInitialized && ::GetCurrentThreadId() == _ownerThreadId) ::CoUninitialize();
        _coInitialized = false;
    }

    bool decode(std::span<const uint8_t> frame, uint32_t sampleFrames, std::vector<float>& output,
                std::string& error) {
        output.clear();
        if (!_transform || frame.empty() || frame.size() > MAXDWORD) {
            error = "live AAC decoder is not ready for an ADTS frame";
            return false;
        }
        ComPtr<IMFMediaBuffer> buffer;
        HRESULT hr = ::MFCreateMemoryBuffer(static_cast<DWORD>(frame.size()), &buffer);
        if (FAILED(hr)) {
            error = "could not allocate a live AAC input buffer";
            return false;
        }
        BYTE* destination = nullptr;
        hr = buffer->Lock(&destination, nullptr, nullptr);
        if (FAILED(hr) || !destination) {
            error = "could not lock a live AAC input buffer";
            return false;
        }
        std::memcpy(destination, frame.data(), frame.size());
        buffer->Unlock();
        hr = buffer->SetCurrentLength(static_cast<DWORD>(frame.size()));
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(hr)) hr = ::MFCreateSample(&sample);
        if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
        if (FAILED(hr)) {
            error = "could not construct a live AAC input sample";
            return false;
        }
        sample->SetSampleTime(_inputTime);
        const int64_t duration = static_cast<int64_t>(sampleFrames) * 10'000'000 / _inputRate;
        sample->SetSampleDuration(duration);
        _inputTime += duration;

        hr = _transform->ProcessInput(0, sample.Get(), 0);
        if (hr == MF_E_NOTACCEPTING) {
            if (!drain(output, error)) return false;
            hr = _transform->ProcessInput(0, sample.Get(), 0);
        }
        if (FAILED(hr)) {
            error = "Media Foundation rejected an ADTS AAC frame (HRESULT " +
                    std::to_string(static_cast<long>(hr)) + ")";
            return false;
        }
        return drain(output, error);
    }

    uint32_t sampleRate() const { return _outputRate; }
    uint32_t channels() const { return _outputChannels; }

private:
    HRESULT chooseOutputType() {
        if (!_transform) return MF_E_NOT_INITIALIZED;
        ComPtr<IMFMediaType> best;
        int bestScore = 0;
        for (DWORD index = 0; index < 64; ++index) {
            ComPtr<IMFMediaType> type;
            const HRESULT hr = _transform->GetOutputAvailableType(0, index, &type);
            if (FAILED(hr)) break;
            GUID subtype{};
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype))) continue;
            const UINT32 channels = MFGetAttributeUINT32(type.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
            if (channels != 1 && channels != 2) continue;
            const UINT32 bits = MFGetAttributeUINT32(type.Get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
            int score = 0;
            if (subtype == MFAudioFormat_Float && bits == 32) score = 4;
            else if (subtype == MFAudioFormat_PCM && (bits == 32 || bits == 24)) score = 3;
            else if (subtype == MFAudioFormat_PCM && bits == 16) score = 2;
            if (score > bestScore) {
                best = type;
                bestScore = score;
            }
        }
        if (!best) return MF_E_INVALIDMEDIATYPE;
        HRESULT hr = _transform->SetOutputType(0, best.Get(), 0);
        if (FAILED(hr)) return hr;
        GUID subtype{};
        best->GetGUID(MF_MT_SUBTYPE, &subtype);
        _floatOutput = subtype == MFAudioFormat_Float;
        _outputBits = MFGetAttributeUINT32(best.Get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
        _outputRate = MFGetAttributeUINT32(best.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
        _outputChannels = MFGetAttributeUINT32(best.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
        if (!_outputRate || !_outputChannels) return MF_E_INVALIDMEDIATYPE;

        MFT_OUTPUT_STREAM_INFO info{};
        hr = _transform->GetOutputStreamInfo(0, &info);
        if (FAILED(hr)) return hr;
        _mftAllocatesSamples = (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
        _outputSample.Reset();
        if (!_mftAllocatesSamples) {
            ComPtr<IMFMediaBuffer> buffer;
            hr = ::MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, kMinimumOutputBytes), &buffer);
            if (SUCCEEDED(hr)) hr = ::MFCreateSample(&_outputSample);
            if (SUCCEEDED(hr)) hr = _outputSample->AddBuffer(buffer.Get());
        }
        return hr;
    }

    bool drain(std::vector<float>& output, std::string& error) {
        for (int guard = 0; guard < 64; ++guard) {
            MFT_OUTPUT_DATA_BUFFER outputBuffer{};
            if (!_mftAllocatesSamples) {
                ComPtr<IMFMediaBuffer> buffer;
                if (SUCCEEDED(_outputSample->GetBufferByIndex(0, &buffer))) buffer->SetCurrentLength(0);
                outputBuffer.pSample = _outputSample.Get();
            }
            DWORD status = 0;
            HRESULT hr = _transform->ProcessOutput(0, 1, &outputBuffer, &status);
            if (outputBuffer.pEvents) outputBuffer.pEvents->Release();
            ComPtr<IMFSample> produced;
            if (_mftAllocatesSamples) produced.Attach(outputBuffer.pSample);
            else produced = _outputSample;
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return true;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                hr = chooseOutputType();
                if (FAILED(hr)) {
                    error = "Media Foundation AAC decoder output format changed to an unsupported channel layout";
                    return false;
                }
                continue;
            }
            if (FAILED(hr)) {
                error = "Media Foundation failed while decoding an ADTS AAC frame (HRESULT " +
                        std::to_string(static_cast<long>(hr)) + ")";
                return false;
            }
            if (!produced) continue;

            ComPtr<IMFMediaBuffer> buffer;
            hr = produced->ConvertToContiguousBuffer(&buffer);
            if (FAILED(hr)) {
                error = "Media Foundation AAC output sample could not be read";
                return false;
            }
            BYTE* data = nullptr;
            DWORD length = 0;
            hr = buffer->Lock(&data, nullptr, &length);
            if (FAILED(hr) || !data) {
                error = "Media Foundation AAC output buffer could not be locked";
                return false;
            }
            const size_t oldSize = output.size();
            if (_floatOutput) {
                const size_t values = length / sizeof(float);
                output.resize(oldSize + values);
                std::memcpy(output.data() + oldSize, data, values * sizeof(float));
            } else if (_outputBits == 16) {
                const size_t values = length / sizeof(int16_t);
                output.resize(oldSize + values);
                const auto* samples = reinterpret_cast<const int16_t*>(data);
                for (size_t i = 0; i < values; ++i) output[oldSize + i] = static_cast<float>(samples[i]) / 32768.0f;
            } else if (_outputBits == 24) {
                const size_t values = length / 3;
                output.resize(oldSize + values);
                for (size_t i = 0; i < values; ++i) {
                    const int32_t value = static_cast<int32_t>((static_cast<uint32_t>(data[i * 3]) << 8) |
                                                               (static_cast<uint32_t>(data[i * 3 + 1]) << 16) |
                                                               (static_cast<uint32_t>(data[i * 3 + 2]) << 24)) >> 8;
                    output[oldSize + i] = static_cast<float>(value) / 8388608.0f;
                }
            } else if (_outputBits == 32) {
                const size_t values = length / sizeof(int32_t);
                output.resize(oldSize + values);
                const auto* samples = reinterpret_cast<const int32_t*>(data);
                for (size_t i = 0; i < values; ++i)
                    output[oldSize + i] = static_cast<float>(static_cast<double>(samples[i]) / 2147483648.0);
            }
            buffer->Unlock();
        }
        return true;
    }

    ComPtr<IMFActivate> _activate;
    ComPtr<IMFTransform> _transform;
    ComPtr<IMFSample> _outputSample;
    bool _coInitialized = false;
    bool _mfStarted = false;
    DWORD _ownerThreadId = 0;
    bool _floatOutput = false;
    bool _mftAllocatesSamples = false;
    uint32_t _inputRate = 0;
    uint32_t _outputRate = 0;
    uint32_t _outputChannels = 0;
    uint32_t _outputBits = 0;
    int64_t _inputTime = 0;
};

} // namespace

struct LiveAacStream::Impl {
    std::shared_ptr<RadioByteStream> stream;
    std::vector<uint8_t> compressed;
    std::vector<float> pending;
    size_t pendingOffset = 0;
    AacMft decoder;
    uint32_t rate = 0;
    uint32_t channelCount = 0;
    bool end = false;
    std::string error;

    bool nextFrame(std::vector<uint8_t>& bytes, AdtsFrame& header) {
        for (;;) {
            const auto parsed = parseAdtsFrames(compressed);
            if (!parsed.empty()) {
                header = parsed.front();
                if (header.offset > 0)
                    compressed.erase(compressed.begin(), compressed.begin() + static_cast<std::ptrdiff_t>(header.offset));
                bytes.assign(compressed.begin(), compressed.begin() + static_cast<std::ptrdiff_t>(header.frameBytes));
                compressed.erase(compressed.begin(), compressed.begin() + static_cast<std::ptrdiff_t>(header.frameBytes));
                return true;
            }
            if (compressed.size() > kMaxDemuxBytes) {
                error = "live radio stream did not contain a complete ADTS AAC frame";
                end = true;
                return false;
            }
            std::array<uint8_t, 16 * 1024> chunk{};
            const int count = stream->read(chunk.data(), static_cast<int>(chunk.size()));
            if (count <= 0) {
                end = true;
                if (!compressed.empty()) error = "live radio stream ended in an incomplete ADTS AAC frame";
                return false;
            }
            compressed.insert(compressed.end(), chunk.begin(), chunk.begin() + count);
        }
    }
};

LiveAacStream::LiveAacStream() : _impl(std::make_unique<Impl>()) {}
LiveAacStream::~LiveAacStream() = default;

bool LiveAacStream::open(std::shared_ptr<RadioByteStream> stream, std::string* error) {
    if (!stream) {
        if (error) *error = "live radio byte stream is missing";
        return false;
    }
    _impl->stream = std::move(stream);
    std::vector<uint8_t> frame;
    AdtsFrame header;
    if (!_impl->nextFrame(frame, header)) {
        _impl->error = _impl->error.empty() ? "live radio stream ended before its first ADTS AAC frame" : _impl->error;
        if (error) *error = _impl->error;
        return false;
    }
    if (!_impl->decoder.open(header, _impl->error) ||
        !_impl->decoder.decode(frame, header.sampleFrames, _impl->pending, _impl->error)) {
        if (error) *error = _impl->error;
        return false;
    }
    _impl->rate = _impl->decoder.sampleRate();
    _impl->channelCount = _impl->decoder.channels();
    if (_impl->rate == 0 || (_impl->channelCount != 1 && _impl->channelCount != 2)) {
        _impl->error = "live AAC decoder selected an unsupported PCM format";
        if (error) *error = _impl->error;
        return false;
    }
    return true;
}

size_t LiveAacStream::read(float* out, size_t frames) {
    if (!out || frames == 0 || _impl->end || _impl->channelCount == 0) return 0;
    size_t produced = 0;
    while (produced < frames) {
        if (_impl->pendingOffset >= _impl->pending.size()) {
            _impl->pending.clear();
            _impl->pendingOffset = 0;
            std::vector<uint8_t> frame;
            AdtsFrame header;
            if (!_impl->nextFrame(frame, header)) break;
            if (!_impl->decoder.decode(frame, header.sampleFrames, _impl->pending, _impl->error)) {
                _impl->end = true;
                break;
            }
            if (_impl->decoder.sampleRate() != _impl->rate || _impl->decoder.channels() != _impl->channelCount) {
                _impl->error = "live AAC decoder changed its PCM format during playback";
                _impl->end = true;
                break;
            }
            if (_impl->pending.empty()) continue;
        }
        const size_t available = (_impl->pending.size() - _impl->pendingOffset) / _impl->channelCount;
        const size_t count = std::min(available, frames - produced);
        std::memcpy(out + produced * _impl->channelCount,
                    _impl->pending.data() + _impl->pendingOffset,
                    count * _impl->channelCount * sizeof(float));
        _impl->pendingOffset += count * _impl->channelCount;
        produced += count;
    }
    return produced;
}

bool LiveAacStream::atEnd() const { return _impl->end; }
uint32_t LiveAacStream::sampleRate() const { return _impl->rate; }
uint32_t LiveAacStream::channels() const { return _impl->channelCount; }
const std::string& LiveAacStream::lastError() const { return _impl->error; }

} // namespace ot::audio::radio
