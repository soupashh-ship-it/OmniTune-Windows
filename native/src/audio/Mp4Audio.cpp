#include "audio/Mp4Audio.h"

#include "audio/LiveRadioStream.h"

#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <objidl.h>

namespace ot::audio {

using Microsoft::WRL::ComPtr;

namespace {

class RadioStreamIStream final : public IStream {
public:
    explicit RadioStreamIStream(std::shared_ptr<radio::RadioByteStream> source) : _source(std::move(source)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ISequentialStream) || iid == __uuidof(IStream)) {
            *object = static_cast<IStream*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return _references.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = _references.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE Read(void* destination, ULONG requested, ULONG* readBytes) override {
        if (readBytes) *readBytes = 0;
        if (!destination && requested != 0) return STG_E_INVALIDPOINTER;
        if (!_source) return STG_E_REVERTED;
        std::lock_guard lock(_mutex);
        auto* output = static_cast<unsigned char*>(destination);
        ULONG total = 0;
        while (total < requested) {
            const ULONGLONG end = _cacheStart + _cache.size();
            if (_position < _cacheStart) {
                if (readBytes) *readBytes = total;
                return STG_E_INVALIDFUNCTION;
            }
            if (_position < end) {
                const size_t offset = static_cast<size_t>(_position - _cacheStart);
                const size_t available = _cache.size() - offset;
                const size_t count = std::min<size_t>(available, requested - total);
                std::memcpy(output + total, _cache.data() + offset, count);
                _position += count;
                total += static_cast<ULONG>(count);
                continue;
            }

            std::array<unsigned char, 16 * 1024> input{};
            const int got = _source->read(input.data(), static_cast<int>(input.size()));
            if (got <= 0) break;
            _cache.insert(_cache.end(), input.begin(), input.begin() + got);
            if (_cache.size() > kReplayBytes) {
                const size_t discard = _cache.size() - kReplayBytes;
                _cache.erase(_cache.begin(), _cache.begin() + static_cast<std::ptrdiff_t>(discard));
                _cacheStart += discard;
            }
        }
        if (readBytes) *readBytes = total;
        return total == requested ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG* written) override {
        if (written) *written = 0;
        return STG_E_ACCESSDENIED;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* position) override {
        std::lock_guard lock(_mutex);
        const ULONGLONG end = _cacheStart + _cache.size();
        ULONGLONG base = 0;
        if (origin == STREAM_SEEK_SET) base = 0;
        else if (origin == STREAM_SEEK_CUR) base = _position;
        else if (origin == STREAM_SEEK_END) base = end;
        else return STG_E_INVALIDFUNCTION;
        ULONGLONG target = 0;
        if (move.QuadPart < 0) {
            const auto distance = static_cast<ULONGLONG>(-(move.QuadPart + 1)) + 1;
            if (distance > base) return STG_E_INVALIDFUNCTION;
            target = base - distance;
        } else {
            const auto distance = static_cast<ULONGLONG>(move.QuadPart);
            if (base > std::numeric_limits<ULONGLONG>::max() - distance) return STG_E_INVALIDFUNCTION;
            target = base + distance;
        }
        if (target < _cacheStart || target > end) return STG_E_INVALIDFUNCTION;
        _position = target;
        if (position) position->QuadPart = _position;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream* target, ULARGE_INTEGER requested, ULARGE_INTEGER* readBytes,
                                     ULARGE_INTEGER* writtenBytes) override {
        if (readBytes) readBytes->QuadPart = 0;
        if (writtenBytes) writtenBytes->QuadPart = 0;
        if (!target) return STG_E_INVALIDPOINTER;
        std::array<unsigned char, 16 * 1024> buffer{};
        ULONGLONG remaining = requested.QuadPart;
        ULONGLONG totalRead = 0;
        ULONGLONG totalWritten = 0;
        while (remaining > 0) {
            const ULONG count = static_cast<ULONG>(std::min<ULONGLONG>(remaining, buffer.size()));
            ULONG got = 0;
            const HRESULT readResult = Read(buffer.data(), count, &got);
            if (got == 0) break;
            ULONG written = 0;
            const HRESULT writeResult = target->Write(buffer.data(), got, &written);
            totalRead += got;
            totalWritten += written;
            remaining -= got;
            if (FAILED(writeResult)) {
                if (readBytes) readBytes->QuadPart = totalRead;
                if (writtenBytes) writtenBytes->QuadPart = totalWritten;
                return writeResult;
            }
            if (written != got || readResult == S_FALSE) break;
        }
        if (readBytes) readBytes->QuadPart = totalRead;
        if (writtenBytes) writtenBytes->QuadPart = totalWritten;
        return totalRead == requested.QuadPart ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return STG_E_REVERTED; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* stat, DWORD flags) override {
        if (!stat) return STG_E_INVALIDPOINTER;
        std::lock_guard lock(_mutex);
        std::memset(stat, 0, sizeof(*stat));
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = _cacheStart + _cache.size();
        stat->grfMode = STGM_READ;
        if ((flags & STATFLAG_NONAME) == 0) {
            stat->pwcsName = static_cast<LPOLESTR>(::CoTaskMemAlloc(sizeof(wchar_t)));
            if (!stat->pwcsName) return E_OUTOFMEMORY;
            stat->pwcsName[0] = L'\0';
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream** clone) override {
        if (clone) *clone = nullptr;
        return clone ? E_NOTIMPL : STG_E_INVALIDPOINTER;
    }

private:
    static constexpr size_t kReplayBytes = 2 * 1024 * 1024;
    std::atomic<ULONG> _references{1};
    std::shared_ptr<radio::RadioByteStream> _source;
    std::mutex _mutex;
    std::vector<uint8_t> _cache;
    ULONGLONG _cacheStart = 0;
    ULONGLONG _position = 0;
};

} // namespace

struct Mp4AudioSource::Impl {
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFByteStream> byteStream;
    bool mfStarted = false;
    bool coInitialized = false;
    DWORD ownerThreadId = 0;
    bool eof = false;
    uint32_t rate = 48000;
    uint32_t channels = 2;
    int64_t durationMs = -1;
    std::vector<float> pending;
    size_t pendingOffset = 0;
    std::string error;

    bool startFoundation(uint32_t outputSampleRate, uint32_t outputChannels) {
        rate = outputSampleRate;
        channels = outputChannels;
        // MF works inside an apartment; tolerate one already being set up with another model.
        ownerThreadId = ::GetCurrentThreadId();
        const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        coInitialized = SUCCEEDED(co);   // S_FALSE also requires a matching CoUninitialize.
        if (FAILED(co) && co != RPC_E_CHANGED_MODE) {
            error = "CoInitializeEx failed";
            return false;
        }
        const HRESULT mf = ::MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(mf)) {
            if (coInitialized) {
                ::CoUninitialize();
                coInitialized = false;
            }
            error = "MFStartup failed";
            return false;
        }
        mfStarted = true;
        (void)co;

        return true;
    }

    bool configureReader(uint32_t outputSampleRate, uint32_t outputChannels) {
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
        const HRESULT hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr,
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

    bool ensureReader(const std::filesystem::path& file, uint32_t outputSampleRate, uint32_t outputChannels) {
        if (reader) return true;
        if (!startFoundation(outputSampleRate, outputChannels)) return false;
        const HRESULT hr = ::MFCreateSourceReaderFromURL(file.c_str(), nullptr, &reader);
        if (FAILED(hr) || !reader) {
            error = "MFCreateSourceReaderFromURL failed";
            return false;
        }
        return configureReader(outputSampleRate, outputChannels);
    }

    bool ensureRadioReader(std::shared_ptr<radio::RadioByteStream> stream,
                           uint32_t outputSampleRate, uint32_t outputChannels) {
        if (reader) return false;
        if (!stream) {
            error = "live radio byte stream is missing";
            return false;
        }
        if (!startFoundation(outputSampleRate, outputChannels)) return false;

        ComPtr<IStream> source;
        source.Attach(new (std::nothrow) RadioStreamIStream(std::move(stream)));
        if (!source) {
            error = "could not create the Media Foundation radio stream adapter";
            return false;
        }
        HRESULT hr = ::MFCreateMFByteStreamOnStreamEx(source.Get(), &byteStream);
        if (FAILED(hr) || !byteStream) {
            error = "Media Foundation could not wrap the live radio byte stream";
            return false;
        }
        hr = ::MFCreateSourceReaderFromByteStream(byteStream.Get(), nullptr, &reader);
        if (FAILED(hr) || !reader) {
            error = "Media Foundation could not open the live radio audio stream (HRESULT " +
                    std::to_string(static_cast<long>(hr)) + ")";
            return false;
        }
        return configureReader(outputSampleRate, outputChannels);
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
        _impl->byteStream.Reset();
        if (_impl->mfStarted) ::MFShutdown();
        if (_impl->coInitialized && ::GetCurrentThreadId() == _impl->ownerThreadId) ::CoUninitialize();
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

bool Mp4AudioSource::openRadioStream(std::shared_ptr<radio::RadioByteStream> stream, std::string* error,
                                     uint32_t outputSampleRate, uint32_t outputChannels) {
    _impl->eof = false;
    _impl->pending.clear();
    _impl->pendingOffset = 0;
    if (outputSampleRate < 8000 || outputSampleRate > 192000 || (outputChannels != 1 && outputChannels != 2)) {
        _impl->error = "unsupported PCM output format";
        if (error) *error = _impl->error;
        return false;
    }
    if (!_impl->ensureRadioReader(std::move(stream), outputSampleRate, outputChannels)) {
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
    const int64_t clampedMs = std::clamp<int64_t>(ms, 0, (std::numeric_limits<int64_t>::max)() / 10000);
    position.hVal.QuadPart = static_cast<LONGLONG>(clampedMs) * 10000;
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
