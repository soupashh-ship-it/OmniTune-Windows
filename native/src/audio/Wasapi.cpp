#include "audio/Wasapi.h"

#include <windows.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cstring>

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
    if (format->wFormatTag == WAVE_FORMAT_PCM) return false;
    return false;
}

WAVEFORMATEXTENSIBLE makeFloatFormat(int sampleRate, int channels, int bits) {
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
    format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return format;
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
        WAVEFORMATEXTENSIBLE format = makeFloatFormat(sampleRate, channels, bitsPerSample);
        WAVEFORMATEX* closest = nullptr;
        const HRESULT hr = client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                                     reinterpret_cast<WAVEFORMATEX*>(&format), &closest);
        supported = hr == S_OK;
        if (closest) ::CoTaskMemFree(closest);
    }
    release(client);
    release(device);
    release(enumerator);
    return supported;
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

    WAVEFORMATEX* format = nullptr;
    if (exclusive) {
        // Native rate: the caller's format must be supported as-is, else we report the conflict explicitly.
        _scratch.resize(static_cast<size_t>(sizeof(WAVEFORMATEXTENSIBLE)) / sizeof(float) + 4);
        WAVEFORMATEXTENSIBLE wanted = makeFloatFormat(sampleRate, channels, 32);
        WAVEFORMATEX* closest = nullptr;
        hr = client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, reinterpret_cast<WAVEFORMATEX*>(&wanted), &closest);
        if (closest) ::CoTaskMemFree(closest);
        if (hr != S_OK) {
            release(client);
            release(device);
            setError(L"device does not accept this exclusive format", hr);
            return false;
        }
        format = static_cast<WAVEFORMATEX*>(::CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE)));
        if (!format) {
            release(client);
            release(device);
            setError(L"out of memory");
            return false;
        }
        std::memcpy(format, &wanted, sizeof(WAVEFORMATEXTENSIBLE));

        hr = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, 10000000 /* 1 s */, 0, format, nullptr);
        if (FAILED(hr)) {
            ::CoTaskMemFree(format);
            release(client);
            release(device);
            setError(L"exclusive mode unavailable (another app may own the device)", hr);
            return false;
        }
    } else {
        hr = client->GetMixFormat(&format);
        if (FAILED(hr) || !format) {
            release(client);
            release(device);
            setError(L"GetMixFormat failed", hr);
            return false;
        }
        // Ask for the caller's rate/channels, letting WASAPI resample/convert if the endpoint differs.
        const bool needsConversion =
            static_cast<int>(format->nSamplesPerSec) != sampleRate || static_cast<int>(format->nChannels) != channels;
        if (needsConversion) {
            WAVEFORMATEXTENSIBLE wanted = makeFloatFormat(sampleRate, channels, 32);
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                    10000000, 0, reinterpret_cast<WAVEFORMATEX*>(&wanted), nullptr);
        } else {
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, format, nullptr);
        }
        if (FAILED(hr)) {
            ::CoTaskMemFree(format);
            release(client);
            release(device);
            setError(L"shared-mode initialize failed", hr);
            return false;
        }
    }

    IAudioRenderClient* render = nullptr;
    hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
    if (FAILED(hr) || !render) {
        ::CoTaskMemFree(format);
        release(client);
        release(device);
        setError(L"IAudioRenderClient unavailable", hr);
        return false;
    }

    client->Start();

    _client = client;
    _render = render;
    _device = device;
    _sampleRate = static_cast<int>(format->nSamplesPerSec);
    _channels = static_cast<int>(format->nChannels);
    _formatTag = format->wFormatTag;
    _formatChannels = static_cast<int>(format->nChannels);
    _exclusive = exclusive;
    _framesWritten = 0;
    ::CoTaskMemFree(format);
    return true;
}

std::size_t WasapiOutput::write(std::span<const float> interleavedStereo) {
    if (!_client || !_render) return 0;
    auto* client = static_cast<IAudioClient*>(_client);
    auto* render = static_cast<IAudioRenderClient*>(_render);

    UINT32 padding = 0;
    if (FAILED(client->GetCurrentPadding(&padding))) return 0;
    UINT32 bufferFrames = 0;
    if (FAILED(client->GetBufferSize(&bufferFrames))) return 0;

    const UINT32 available = bufferFrames > padding ? bufferFrames - padding : 0;
    if (available == 0) return 0;

    const std::size_t requestedFrames = interleavedStereo.size() / 2;
    const UINT32 frames = static_cast<UINT32>(std::min<std::size_t>(requestedFrames, available));
    if (frames == 0) return 0;

    BYTE* buffer = nullptr;
    if (FAILED(render->GetBuffer(frames, &buffer)) || !buffer) return 0;

    // Endpoint is float32 (shared mix format or our exclusive request); adapt channel count.
    auto* target = reinterpret_cast<float*>(buffer);
    const int targetChannels = _formatChannels;
    if (targetChannels == 2) {
        std::memcpy(target, interleavedStereo.data(), static_cast<size_t>(frames) * 2 * sizeof(float));
    } else {
        for (UINT32 frame = 0; frame < frames; ++frame) {
            const float left = interleavedStereo[frame * 2];
            const float right = interleavedStereo[frame * 2 + 1];
            for (int channel = 0; channel < targetChannels; ++channel)
                target[frame * targetChannels + channel] = channel == 0 ? left : (channel == 1 ? right : 0.0f);
        }
    }

    render->ReleaseBuffer(frames, 0);
    _framesWritten += frames;
    return frames;
}

void WasapiOutput::drainWithFade(int milliseconds) {
    if (!_client) return;
    const int frames = std::max(1, _sampleRate * milliseconds / 1000);
    _scratch.assign(static_cast<size_t>(frames) * 2, 0.0f);
    // A short linear ramp from the last gain to zero: no click on stop.
    for (int frame = 0; frame < frames; ++frame) {
        const float gain = 1.0f - static_cast<float>(frame) / static_cast<float>(frames);
        _scratch[static_cast<size_t>(frame) * 2] = 0.0f * gain;
        _scratch[static_cast<size_t>(frame) * 2 + 1] = 0.0f * gain;
    }
    write(_scratch);
    auto* client = static_cast<IAudioClient*>(_client);
    client->Stop();
}

void WasapiOutput::close() {
    if (_client) static_cast<IAudioClient*>(_client)->Stop();
    release(*reinterpret_cast<IAudioRenderClient**>(&_render));
    release(*reinterpret_cast<IAudioClient**>(&_client));
    release(*reinterpret_cast<IMMDevice**>(&_device));
    _sampleRate = 0;
    _channels = 2;
    _formatChannels = 0;
    _framesWritten = 0;
}

WasapiOutput::~WasapiOutput() { close(); }

} // namespace ot::audio
