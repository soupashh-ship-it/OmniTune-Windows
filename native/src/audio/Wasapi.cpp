#include "audio/Wasapi.h"

#include <windows.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace ot::audio {

namespace {

// PKEY_Device_FriendlyName, defined locally so we do not need initguid/propkeydef in every TU.
constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

template <class T>
void release(T*& pointer) {
    if (pointer) {
        pointer->Release();
        pointer = nullptr;
    }
}

IMMDeviceEnumerator* createEnumerator() {
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))))
        return nullptr;
    return enumerator;
}

std::wstring friendlyName(IMMDevice* device) {
    IPropertyStore* store = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &store)) || !store) return L"(unknown device)";
    PROPVARIANT value{};
    ::PropVariantInit(&value);
    std::wstring name = L"(unknown device)";
    if (SUCCEEDED(store->GetValue(kPkeyDeviceFriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
        name = value.pwszVal;
    ::PropVariantClear(&value);
    store->Release();
    return name;
}

bool isFloatFormat(const WAVEFORMATEX* format) {
    if (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
        return ::IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
    }
    return false;
}

WAVEFORMATEXTENSIBLE makeFormat(int sampleRate, int channels, int bits, bool floatFormat) {
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = static_cast<WORD>(channels);
    format.Format.nSamplesPerSec = static_cast<DWORD>(sampleRate);
    format.Format.wBitsPerSample = static_cast<WORD>(bits);
    format.Format.nBlockAlign = static_cast<WORD>(channels * bits / 8);
    format.Format.nAvgBytesPerSec = format.Format.nSamplesPerSec * format.Format.nBlockAlign;
    format.Format.cbSize = static_cast<WORD>(sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
    format.Samples.wValidBitsPerSample = static_cast<WORD>(bits);
    format.dwChannelMask = channels == 2 ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT) : 0;
    format.SubFormat = floatFormat ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
    return format;
}

WAVEFORMATEXTENSIBLE makeFloatFormat(int sampleRate, int channels, int bits) {
    return makeFormat(sampleRate, channels, bits, true);
}

IMMDevice* openDevice(IMMDeviceEnumerator* enumerator, std::wstring_view deviceId) {
    IMMDevice* device = nullptr;
    if (deviceId.empty()) {
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return nullptr;
        return device;
    }
    if (FAILED(enumerator->GetDevice(std::wstring(deviceId).c_str(), &device))) return nullptr;
    return device;
}

struct CandidateFormat {
    int bits;
    bool isFloat;
};
constexpr CandidateFormat kCandidates[] = {{32, true}, {24, false}, {16, false}};

bool formatSupported(IAudioClient* client, int sampleRate, int channels, CandidateFormat candidate) {
    WAVEFORMATEXTENSIBLE format = makeFormat(sampleRate, channels, candidate.bits, candidate.isFloat);
    WAVEFORMATEX* closest = nullptr;
    const HRESULT hr = client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                                 reinterpret_cast<WAVEFORMATEX*>(&format), &closest);
    if (closest) ::CoTaskMemFree(closest);
    return hr == S_OK;
}

} // namespace

std::vector<OutputDevice> listOutputDevices() {
    std::vector<OutputDevice> devices;
    IMMDeviceEnumerator* enumerator = createEnumerator();
    if (!enumerator) return devices;

    IMMDevice* defaultDevice = nullptr;
    LPWSTR defaultId = nullptr;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defaultDevice)) && defaultDevice)
        defaultDevice->GetId(&defaultId);

    IMMDeviceCollection* collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) && collection) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(collection->Item(i, &device)) || !device) continue;
            LPWSTR id = nullptr;
            OutputDevice info;
            if (SUCCEEDED(device->GetId(&id)) && id) {
                info.id = id;
                info.isDefault = defaultId && _wcsicmp(defaultId, id) == 0;
                ::CoTaskMemFree(id);
            }
            info.name = friendlyName(device);
            devices.push_back(std::move(info));
            device->Release();
        }
        collection->Release();
    }

    if (defaultId) ::CoTaskMemFree(defaultId);
    release(defaultDevice);
    release(enumerator);
    return devices;
}

std::optional<WasapiFormat> mixFormatFor(std::wstring_view deviceId) {
    IMMDeviceEnumerator* enumerator = createEnumerator();
    if (!enumerator) return std::nullopt;
    IMMDevice* device = openDevice(enumerator, deviceId);
    if (!device) {
        release(enumerator);
        return std::nullopt;
    }

    std::optional<WasapiFormat> result;
    IAudioClient* client = nullptr;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) &&
        client) {
        WAVEFORMATEX* mix = nullptr;
        if (SUCCEEDED(client->GetMixFormat(&mix)) && mix) {
            result = WasapiFormat{mix->nSamplesPerSec > 1000000 ? 0 : static_cast<int>(mix->nSamplesPerSec),
                                  static_cast<int>(mix->nChannels), static_cast<int>(mix->wBitsPerSample)};
            ::CoTaskMemFree(mix);
        }
    }
    release(client);
    release(device);
    release(enumerator);
    return result;
}

bool canOpenExclusive(std::wstring_view deviceId, int sampleRate, int channels, int bitsPerSample) {
    IMMDeviceEnumerator* enumerator = createEnumerator();
    if (!enumerator) return false;
    IMMDevice* device = openDevice(enumerator, deviceId);
    if (!device) {
        release(enumerator);
        return false;
    }

    bool supported = false;
    IAudioClient* client = nullptr;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) &&
        client) {
        supported = formatSupported(client, sampleRate, channels,
                                    {bitsPerSample, bitsPerSample == 32});
    }
    release(client);
    release(device);
    release(enumerator);
    return supported;
}

std::optional<WasapiFormat> probeExclusiveFormat(std::wstring_view deviceId, int preferredRate, int channels) {
    IMMDeviceEnumerator* enumerator = createEnumerator();
    if (!enumerator) return std::nullopt;
    IMMDevice* device = openDevice(enumerator, deviceId);
    if (!device) {
        release(enumerator);
        return std::nullopt;
    }

    std::optional<WasapiFormat> result;
    IAudioClient* client = nullptr;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) &&
        client) {
        const int rates[] = {preferredRate, 48000, 44100, 96000, 88200, 192000, 176400};
        for (const int rate : rates) {
            if (rate <= 0) continue;
            for (const CandidateFormat candidate : kCandidates) {
                if (!formatSupported(client, rate, channels, candidate)) continue;
                // Prefer the format closest to the preferred rate, then the highest bit depth.
                if (!result || std::abs(result->sampleRate - preferredRate) > std::abs(rate - preferredRate) ||
                    (result->sampleRate == rate && candidate.bits > result->bitsPerSample)) {
                    result = WasapiFormat{rate, channels, candidate.bits};
                }
            }
        }
    }
    release(client);
    release(device);
    release(enumerator);
    return result;
}

void WasapiOutput::setError(const wchar_t* message, long hr) {
    _error = message;
    if (hr != 0) {
        wchar_t buf[32];
        std::swprintf(buf, 32, L" (0x%08lX)", static_cast<unsigned long>(hr));
        _error += buf;
    }
}

bool WasapiOutput::open(std::wstring_view deviceId, int sampleRate, int channels, bool exclusive) {
    close();
    _error.clear();
    _failure = ExclusiveFailure::None;

    IMMDeviceEnumerator* enumerator = createEnumerator();
    if (!enumerator) {
        setError(L"COM audio subsystem unavailable (CoInitializeEx missing?)");
        return false;
    }
    IMMDevice* device = openDevice(enumerator, deviceId);
    release(enumerator);
    if (!device) {
        setError(L"output device not found");
        return false;
    }

    IAudioClient* client = nullptr;
    HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    if (FAILED(hr) || !client) {
        release(device);
        setError(L"IAudioClient activation failed", hr);
        return false;
    }

    int formatBits = 32;
    bool formatFloat = true;
    int formatChannels = channels;

    if (exclusive) {
        // Native rate / bit depth: the first format the endpoint accepts wins, else the conflict is explicit.
        WAVEFORMATEXTENSIBLE chosen{};
        bool accepted = false;
        HRESULT last = AUDCLNT_E_UNSUPPORTED_FORMAT;
        for (const CandidateFormat candidate : kCandidates) {
            chosen = makeFormat(sampleRate, channels, candidate.bits, candidate.isFloat);
            WAVEFORMATEX* closest = nullptr;
            last = client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                             reinterpret_cast<WAVEFORMATEX*>(&chosen), &closest);
            if (closest) ::CoTaskMemFree(closest);
            if (last == S_OK) {
                formatBits = candidate.bits;
                formatFloat = candidate.isFloat;
                accepted = true;
                break;
            }
        }
        if (!accepted) {
            release(client);
            release(device);
            _failure = classifyExclusiveFailure(last);
            setError(L"device does not accept this exclusive format", last);
            return false;
        }

        hr = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 10000000 /* 1 s */, 0,
                                reinterpret_cast<WAVEFORMATEX*>(&chosen), nullptr);
        if (FAILED(hr)) {
            release(client);
            release(device);
            _failure = classifyExclusiveFailure(hr);
            setError(L"exclusive mode unavailable (another app may own the device)", hr);
            return false;
        }
        formatBits = chosen.Format.wBitsPerSample;
        formatFloat = isFloatFormat(reinterpret_cast<WAVEFORMATEX*>(&chosen));
        formatChannels = chosen.Format.nChannels;
    } else {
        WAVEFORMATEX* mix = nullptr;
        hr = client->GetMixFormat(&mix);
        if (FAILED(hr) || !mix) {
            release(client);
            release(device);
            setError(L"GetMixFormat failed", hr);
            return false;
        }
        // Ask for the caller's rate/channels, letting WASAPI resample/convert if the endpoint differs.
        const bool needsConversion =
            static_cast<int>(mix->nSamplesPerSec) != sampleRate || static_cast<int>(mix->nChannels) != channels;
        if (needsConversion) {
            WAVEFORMATEXTENSIBLE wanted = makeFloatFormat(sampleRate, channels, 32);
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                    10000000, 0, reinterpret_cast<WAVEFORMATEX*>(&wanted), nullptr);
            formatBits = 32;
            formatFloat = true;
            formatChannels = channels;
        } else {
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 10000000, 0, mix,
                                    nullptr);
            formatBits = static_cast<int>(mix->wBitsPerSample);
            formatFloat = isFloatFormat(mix);
            formatChannels = static_cast<int>(mix->nChannels);
        }
        if (mix) ::CoTaskMemFree(mix);
        if (FAILED(hr)) {
            release(client);
            release(device);
            setError(L"shared-mode initialize failed", hr);
            return false;
        }
    }

    IAudioRenderClient* render = nullptr;
    hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
    if (FAILED(hr) || !render) {
        release(client);
        release(device);
        setError(L"IAudioRenderClient unavailable", hr);
        return false;
    }

    HANDLE event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event || FAILED(client->SetEventHandle(event))) {
        if (event) ::CloseHandle(event);
        release(render);
        release(client);
        release(device);
        setError(L"event-driven render unavailable", hr);
        return false;
    }

    client->Start();

    _client = client;
    _render = render;
    _device = device;
    _event = event;
    _sampleRate = sampleRate;
    _channels = channels;
    _formatChannels = formatChannels;
    _formatBits = formatBits;
    _formatFloat = formatFloat;
    _exclusive = exclusive;
    _framesWritten = 0;
    _slew.configure(static_cast<uint32_t>(sampleRate), 6.0);
    _slew.reset(_volumeStage.load(std::memory_order_relaxed)
                    ? _volumeTarget.load(std::memory_order_relaxed)
                    : 1.0f);
    // Pre-reserve staging buffers to avoid heap allocations on the real-time WASAPI render thread.
    UINT32 bufferFrames = 0;
    const size_t minCapFrames = static_cast<size_t>(std::max(1, sampleRate / 10));
    size_t capFrames = minCapFrames;
    if (SUCCEEDED(client->GetBufferSize(&bufferFrames)) && bufferFrames > 0) {
        capFrames = std::max(capFrames, static_cast<size_t>(bufferFrames));
    }
    const size_t cap = capFrames * 2;
    _scratch.reserve(cap);
    _tail.reserve(cap);
    _renderScratch.reserve(cap);
    _failure = ExclusiveFailure::None;
    return true;
}

void WasapiOutput::setVolume(float slider01) {
    _volumeTarget.store(cubicVolume(std::clamp(slider01, 0.0f, 1.0f)), std::memory_order_relaxed);
    _volumeStage.store(true, std::memory_order_relaxed);
}

void WasapiOutput::clearVolume() {
    _volumeStage.store(false, std::memory_order_relaxed);
    _volumeTarget.store(1.0f, std::memory_order_relaxed);
}

std::size_t WasapiOutput::writeInternal(const float* interleavedStereo, std::size_t frames, bool nonBlocking) {
    if (!interleavedStereo || frames == 0) return 0;
    std::unique_lock lock(_writeMutex, std::defer_lock);
    if (nonBlocking) {
        if (!lock.try_lock()) return 0;
    } else {
        lock.lock();
    }
    if (!_client || !_render) return 0;
    if (_formatChannels <= 0 || _formatChannels > 32) return 0;
    if (_formatBits != 16 && _formatBits != 24 && _formatBits != 32) return 0;

    auto* client = static_cast<IAudioClient*>(_client);
    auto* render = static_cast<IAudioRenderClient*>(_render);

    UINT32 padding = 0;
    if (FAILED(client->GetCurrentPadding(&padding))) return 0;
    UINT32 bufferFrames = 0;
    if (FAILED(client->GetBufferSize(&bufferFrames)) || bufferFrames == 0) return 0;

    const UINT32 available = bufferFrames > padding ? bufferFrames - padding : 0;
    UINT32 count = static_cast<UINT32>(std::min<std::size_t>(frames, available));
    if (nonBlocking && _scratch.capacity() >= 2) {
        count = static_cast<UINT32>(std::min<std::size_t>(count, _scratch.capacity() / 2));
    }
    if (count == 0 || count > bufferFrames) return 0;
    const size_t bytesPerFrame = static_cast<size_t>(_formatChannels) * static_cast<size_t>(_formatBits / 8);
    if (bytesPerFrame == 0 || static_cast<size_t>(count) > (std::numeric_limits<size_t>::max)() / bytesPerFrame) {
        return 0;
    }
    if (static_cast<size_t>(count) > (std::numeric_limits<size_t>::max)() / 2 / sizeof(float)) return 0;

    // Volume stage (only when the app does not already scale the engine output).
    const float gain = _volumeStage.load(std::memory_order_relaxed)
                           ? _slew.next(count, _volumeTarget.load(std::memory_order_relaxed))
                           : 1.0f;
    const size_t stereoSamples = static_cast<size_t>(count) * 2;
    if (!nonBlocking && stereoSamples > _scratch.capacity()) _scratch.reserve(stereoSamples);
    _scratch.resize(stereoSamples);
    for (size_t i = 0; i < stereoSamples; ++i) _scratch[i] = interleavedStereo[i] * gain;

    // Remember the block for the de-click ramp without reallocating on RT when reserved.
    if (stereoSamples <= _tail.capacity()) _tail.assign(_scratch.begin(), _scratch.end());
    else if (!nonBlocking) _tail.assign(_scratch.begin(), _scratch.end());

    BYTE* buffer = nullptr;
    if (FAILED(render->GetBuffer(count, &buffer)) || !buffer) return 0;

    const int targetChannels = _formatChannels;
    if (_formatFloat && _formatBits == 32) {
        auto* target = reinterpret_cast<float*>(buffer);
        if (targetChannels == 2) {
            std::memcpy(target, _scratch.data(), static_cast<size_t>(count) * 2 * sizeof(float));
        } else {
            for (UINT32 frame = 0; frame < count; ++frame) {
                const float left = _scratch[frame * 2];
                const float right = _scratch[frame * 2 + 1];
                for (int channel = 0; channel < targetChannels; ++channel)
                    target[frame * targetChannels + channel] =
                        channel == 0 ? left : (channel == 1 ? right : 0.0f);
            }
        }
    } else {
        // Integer PCM endpoint: quantise with TPDF dither for the endpoint's bit depth.
        const int bits = _formatBits;
        const double scale = bits == 16 ? 32767.0 : (bits == 24 ? 8388607.0 : 2147483647.0);
        const float lsb = static_cast<float>(1.0 / (scale + 1.0));
        for (UINT32 frame = 0; frame < count; ++frame) {
            for (int channel = 0; channel < targetChannels; ++channel) {
                float sample = channel == 0 ? _scratch[frame * 2]
                                            : (channel == 1 ? _scratch[frame * 2 + 1] : 0.0f);
                sample = std::clamp(sample, -1.0f, 1.0f);
                const double quantised = static_cast<double>(sample) * scale + tpdfDither(_ditherState, lsb);
                const long long value = static_cast<long long>(std::llround(quantised));
                unsigned char* out = buffer + (static_cast<size_t>(frame) * targetChannels + channel) * (bits / 8);
                if (bits == 16) {
                    const short v = static_cast<short>(std::clamp<long long>(value, -32768, 32767));
                    std::memcpy(out, &v, 2);
                } else if (bits == 24) {
                    const long long v = std::clamp<long long>(value, -8388608, 8388607);
                    out[0] = static_cast<unsigned char>(v & 0xFF);
                    out[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
                    out[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
                } else {
                    const long long v = std::clamp<long long>(value, -2147483648LL, 2147483647LL);
                    const int32_t v32 = static_cast<int32_t>(v);
                    std::memcpy(out, &v32, 4);
                }
            }
        }
    }

    render->ReleaseBuffer(count, 0);
    _framesWritten += count;
    return count;
}

std::size_t WasapiOutput::write(std::span<const float> interleavedStereo) {
    return writeInternal(interleavedStereo.data(), interleavedStereo.size() / 2);
}

void WasapiOutput::fillSilence(std::size_t frames) {
    if (frames == 0) return;
    std::lock_guard lock(_writeMutex);
    auto* client = static_cast<IAudioClient*>(_client);
    auto* render = static_cast<IAudioRenderClient*>(_render);
    if (!client || !render) return;
    if (_formatChannels <= 0 || _formatChannels > 32 ||
        (_formatBits != 16 && _formatBits != 24 && _formatBits != 32)) {
        return;
    }
    UINT32 padding = 0, bufferFrames = 0;
    if (FAILED(client->GetCurrentPadding(&padding)) || FAILED(client->GetBufferSize(&bufferFrames))) return;
    const UINT32 available = bufferFrames > padding ? bufferFrames - padding : 0;
    const UINT32 count = static_cast<UINT32>(std::min<std::size_t>(frames, available));
    if (count == 0) return;
    const size_t bytesPerFrame = static_cast<size_t>(_formatChannels) * static_cast<size_t>(_formatBits / 8);
    if (static_cast<size_t>(count) > (std::numeric_limits<size_t>::max)() / bytesPerFrame) return;
    BYTE* buffer = nullptr;
    if (FAILED(render->GetBuffer(count, &buffer)) || !buffer) return;
    std::memset(buffer, 0, static_cast<size_t>(count) * bytesPerFrame);
    render->ReleaseBuffer(count, 0);
}

void WasapiOutput::drainWithFade(int milliseconds) {
    if (!_client || _sampleRate <= 0) return;
    std::vector<float> faded;
    {
        std::lock_guard lock(_writeMutex);
        faded = _tail;
    }
    if (!faded.empty()) {
        deClickTail(faded.data(), faded.size() / 2, 2, static_cast<uint32_t>(_sampleRate),
                    static_cast<double>(std::max(1, milliseconds)));
    } else {
        const int frames = std::max(1, static_cast<int>(static_cast<int64_t>(_sampleRate) * std::max(1, milliseconds) / 1000));
        faded.assign(static_cast<size_t>(frames) * 2, 0.0f);
    }
    writeInternal(faded.data(), faded.size() / 2, false);
    std::lock_guard lock(_writeMutex);
    if (_client) static_cast<IAudioClient*>(_client)->Stop();
}

bool WasapiOutput::startRender(RenderProvider provider) {
    if (!_client || !_render) return false;
    if (_rendering.load()) return true;
    _provider = std::move(provider);
    _renderStop.store(false);
    _rendering.store(true);
    _renderThread = std::thread([this] { renderLoop(); });
    return true;
}

void WasapiOutput::stopRender() {
    if (!_renderThread.joinable()) {
        _rendering.store(false);
        return;
    }
    _renderStop.store(true);
    if (_event) ::SetEvent(static_cast<HANDLE>(_event));
    _renderThread.join();
    _rendering.store(false);
    _provider = nullptr;
}

void WasapiOutput::renderLoop() {
    const int rate = _sampleRate > 0 ? _sampleRate : 48000;
    _renderScratch.assign(static_cast<size_t>(std::max(1, rate / 10)) * 2, 0.0f);
    while (!_renderStop.load()) {
        const DWORD wait = ::WaitForSingleObject(static_cast<HANDLE>(_event), 100);
        if (_renderStop.load()) break;
        if (wait != WAIT_OBJECT_0) continue;

        auto* client = static_cast<IAudioClient*>(_client);
        if (!client) break;
        UINT32 padding = 0, bufferFrames = 0;
        if (FAILED(client->GetCurrentPadding(&padding)) || FAILED(client->GetBufferSize(&bufferFrames))) continue;
        const UINT32 rawAvailable = bufferFrames > padding ? bufferFrames - padding : 0;
        if (rawAvailable == 0) continue;
        const size_t maxRenderFrames = _renderScratch.size() / 2;
        if (maxRenderFrames == 0) continue;
        const UINT32 available = static_cast<UINT32>(std::min<size_t>(rawAvailable, maxRenderFrames));
        size_t got = _provider ? _provider(_renderScratch.data(), available) : 0;
        got = std::min<size_t>(got, available);
        if (got < available) {
            std::fill_n(_renderScratch.data() + got * 2, (static_cast<size_t>(available) - got) * 2, 0.0f);
        }
        writeInternal(_renderScratch.data(), available, true);
    }
}

void WasapiOutput::close() {
    stopRender();
    if (_client) static_cast<IAudioClient*>(_client)->Stop();
    release(*reinterpret_cast<IAudioRenderClient**>(&_render));
    release(*reinterpret_cast<IAudioClient**>(&_client));
    release(*reinterpret_cast<IMMDevice**>(&_device));
    if (_event) {
        ::CloseHandle(static_cast<HANDLE>(_event));
        _event = nullptr;
    }
    _tail.clear();
    _scratch.clear();
    _sampleRate = 0;
    _channels = 2;
    _formatChannels = 0;
    _formatBits = 32;
    _formatFloat = true;
    _framesWritten = 0;
}

WasapiOutput::~WasapiOutput() { close(); }

} // namespace ot::audio
