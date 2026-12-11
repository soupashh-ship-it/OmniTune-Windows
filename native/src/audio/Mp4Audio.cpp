#include "audio/Mp4Audio.h"

#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ot::audio {

using Microsoft::WRL::ComPtr;

struct Mp4AudioSource::Impl {
    ComPtr<IMFSourceReader> reader;
    bool mfStarted = false;
    bool coInitialized = false;
    bool eof = false;
    uint32_t rate = 48000;
    uint32_t channels = 2;
    int64_t durationMs = -1;
    std::vector<float> pending;
    size_t pendingOffset = 0;
    std::string error;

    bool ensureReader(const std::filesystem::path& file, uint32_t outputSampleRate, uint32_t outputChannels) {
        if (reader) return true;
        rate = outputSampleRate;
        channels = outputChannels;
        // MF works inside an apartment; tolerate one already being set up with another model.
        const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        coInitialized = SUCCEEDED(co);   // S_FALSE also requires a matching CoUninitialize.
        if (FAILED(co) && co != RPC_E_CHANGED_MODE) {
            error = "CoInitializeEx failed";
            return false;
        }
        const HRESULT mf = ::MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(mf)) {
            error = "MFStartup failed";
            return false;
        }
        mfStarted = true;
        (void)co;

        HRESULT hr = ::MFCreateSourceReaderFromURL(file.c_str(), nullptr, &reader);
        if (FAILED(hr) || !reader) {
            error = "MFCreateSourceReaderFromURL failed";
            return false;
        }
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);

        ComPtr<IMFMediaType> output;
        if (FAILED(::MFCreateMediaType(&output))) {
            error = "MFCreateMediaType failed";
            return false;
        }
        output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        output->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        const uint32_t blockAlignment = outputChannels * static_cast<uint32_t>(sizeof(float));
        output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, outputChannels);
        output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, outputSampleRate);
        output->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlignment);
        output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, outputSampleRate * blockAlignment);
        hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr,
                                        output.Get());
        if (FAILED(hr)) {
            error = "the audio decoder could not produce 48 kHz float PCM";
            return false;
        }

        PROPVARIANT duration;
        PropVariantInit(&duration);
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                       MF_PD_DURATION, &duration)) &&
            duration.vt == VT_UI8) {
            durationMs = static_cast<int64_t>(duration.uhVal.QuadPart / 10000);
        }
        PropVariantClear(&duration);
        return true;
    }

    bool fillPending() {
        for (int attempt = 0; attempt < 32; ++attempt) {
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            ComPtr<IMFSample> sample;
            const HRESULT hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr,
                                                  &flags, &timestamp, &sample);
            if (FAILED(hr)) {
                error = "ReadSample failed";
                eof = true;
                return false;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                eof = true;
                return false;
            }
            if (!sample) continue;

            ComPtr<IMFMediaBuffer> buffer;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer) continue;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (FAILED(buffer->Lock(&data, nullptr, &length)) || !data) continue;
            const size_t floats = length / sizeof(float);
            pending.assign(reinterpret_cast<float*>(data), reinterpret_cast<float*>(data) + floats);
            pendingOffset = 0;
            buffer->Unlock();
            if (floats > 0) return true;
        }
        return false;
    }
};

Mp4AudioSource::Mp4AudioSource() : _impl(std::make_unique<Impl>()) {}

Mp4AudioSource::~Mp4AudioSource() {
    if (_impl) {
        _impl->reader.Reset();
        if (_impl->mfStarted) ::MFShutdown();
        if (_impl->coInitialized) ::CoUninitialize();
    }
}

bool Mp4AudioSource::open(const std::filesystem::path& file, std::string* error,
                          uint32_t outputSampleRate, uint32_t outputChannels) {
    _impl->eof = false;
    _impl->pending.clear();
    _impl->pendingOffset = 0;
    if (outputSampleRate < 8000 || outputSampleRate > 192000 || (outputChannels != 1 && outputChannels != 2)) {
        _impl->error = "unsupported PCM output format";
        if (error) *error = _impl->error;
        return false;
    }
    if (!_impl->ensureReader(file, outputSampleRate, outputChannels)) {
        if (error) *error = _impl->error;
        return false;
    }
    return true;
}

size_t Mp4AudioSource::read(float* out, size_t frames) {
    if (!out || frames == 0 || !_impl->reader) return 0;
    const size_t channels = _impl->channels;
    size_t produced = 0;
    while (produced < frames) {
        if (_impl->pendingOffset >= _impl->pending.size()) {
            if (!_impl->fillPending()) break;
        }
        const size_t available = (_impl->pending.size() - _impl->pendingOffset) / channels;
        const size_t take = std::min(available, frames - produced);
        if (take == 0) break;
        std::memcpy(out + produced * channels, _impl->pending.data() + _impl->pendingOffset,
                    take * channels * sizeof(float));
        _impl->pendingOffset += take * channels;
        produced += take;
    }
    return produced;
}

bool Mp4AudioSource::seekMs(int64_t ms) {
    if (!_impl->reader) return false;
    PROPVARIANT position;
    PropVariantInit(&position);
    position.vt = VT_I8;
    position.hVal.QuadPart = static_cast<LONGLONG>(ms) * 10000;
    const HRESULT hr = _impl->reader->SetCurrentPosition(GUID_NULL, position);
    PropVariantClear(&position);
    if (FAILED(hr)) return false;
    _impl->pending.clear();
    _impl->pendingOffset = 0;
    _impl->eof = false;
    return true;
}

bool Mp4AudioSource::atEnd() const { return _impl->eof; }
int64_t Mp4AudioSource::durationMs() const { return _impl->durationMs; }
uint32_t Mp4AudioSource::sampleRate() const { return _impl->rate; }
uint32_t Mp4AudioSource::channels() const { return _impl->channels; }
const std::string& Mp4AudioSource::lastError() const { return _impl->error; }

Mp4DecodeResult decodeMp4File(const std::filesystem::path& file, size_t maxFrames, std::vector<float>* pcmOut) {
    Mp4DecodeResult result;
    Mp4AudioSource source;
    std::string error;
    if (!source.open(file, &error)) {
        result.error = error;
        return result;
    }
    result.sampleRate = source.sampleRate();
    result.channels = source.channels();
    result.durationMs = source.durationMs();

    double sumSquares = 0.0;
    size_t counted = 0;
    std::vector<float> block(static_cast<size_t>(5760) * result.channels);
    while (maxFrames == 0 || result.frames < maxFrames) {
        const size_t want = maxFrames == 0 ? 5760 : std::min<size_t>(5760, maxFrames - result.frames);
        const size_t got = source.read(block.data(), want);
        if (got == 0) break;
        const size_t samples = got * result.channels;
        for (size_t i = 0; i < samples; ++i) {
            sumSquares += static_cast<double>(block[i]) * block[i];
            result.peak = std::max(result.peak, std::fabs(block[i]));
        }
        counted += samples;
        if (pcmOut) pcmOut->insert(pcmOut->end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(samples));
        result.frames += got;
    }
    result.ok = result.frames > 0;
    result.rms = counted ? std::sqrt(sumSquares / static_cast<double>(counted)) : 0.0;
    if (!result.ok && result.error.empty()) result.error = "no AAC frames decoded";
    return result;
}

} // namespace ot::audio
