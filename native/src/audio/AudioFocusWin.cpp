// AudioFocus COM watcher (Windows). Ported from ShadeTube 0.14.5 src/app/AudioFocus_win.cpp: an MTA thread owns an
// IMMDeviceEnumerator, sees endpoint defaults / state changes and communications duck notifications, and reports them
// through the sink. The queue keeps the COM callbacks fast (they must not call back into the enumerator).
#include "audio/AudioFocus.h"

#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace ot::audio::focus {

using Microsoft::WRL::ComPtr;

namespace {

// PKEY_AudioEndpoint_FormFactor and PKEY_Device_EnumeratorName, defined locally so no initguid.h is needed.
constexpr PROPERTYKEY kPkeyEndpointFormFactor = {
    {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};
constexpr PROPERTYKEY kPkeyDeviceEnumeratorName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 24};

// What the COM callbacks hand to the watcher thread (they must return quickly and must not call back into the
// enumerator; the thread resolves the device kind and reports).
struct Raw {
    enum class Kind { DefaultChanged, StateChanged, CallStarted, CallEnded } kind;
    std::wstring id;
    bool active = false;
};

class Queue {
public:
    Queue() : wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~Queue() {
        if (wake_) CloseHandle(wake_);
    }
    void push(Raw raw) {
        {
            std::lock_guard lock(mutex_);
            items_.push_back(std::move(raw));
        }
        SetEvent(wake_);
    }
    std::deque<Raw> take() {
        std::lock_guard lock(mutex_);
        std::deque<Raw> out;
        out.swap(items_);
        return out;
    }
    void wake() { SetEvent(wake_); }
    HANDLE handle() const { return wake_; }

private:
    HANDLE wake_;
    std::mutex mutex_;
    std::deque<Raw> items_;
};

class DeviceClient final : public IMMNotificationClient {
public:
    explicit DeviceClient(Queue& queue) : queue_(queue) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = --refs_;
        if (remaining == 0) delete this;
        return remaining;
    }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override {
        if (flow == eRender && role == eConsole) queue_.push({Raw::Kind::DefaultChanged, id ? id : L"", false});
        return S_OK;
    }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR id, DWORD state) override {
        if (id) queue_.push({Raw::Kind::StateChanged, id, state == DEVICE_STATE_ACTIVE});
        return S_OK;
    }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR id) override {
        if (id) queue_.push({Raw::Kind::StateChanged, id, false});
        return S_OK;
    }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }   // a new device is reported active by its state
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    ~DeviceClient() = default;
    Queue& queue_;
    std::atomic<ULONG> refs_{1};
};

class DuckClient final : public IAudioVolumeDuckNotification {
public:
    explicit DuckClient(Queue& queue) : queue_(queue) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioVolumeDuckNotification)) {
            *ppv = static_cast<IAudioVolumeDuckNotification*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = --refs_;
        if (remaining == 0) delete this;
        return remaining;
    }
    STDMETHODIMP OnVolumeDuckNotification(LPCWSTR, UINT32) override {
        queue_.push({Raw::Kind::CallStarted, {}, false});
        return S_OK;
    }
    STDMETHODIMP OnVolumeUnduckNotification(LPCWSTR) override {
        queue_.push({Raw::Kind::CallEnded, {}, false});
        return S_OK;
    }

private:
    ~DuckClient() = default;
    Queue& queue_;
    std::atomic<ULONG> refs_{1};
};

} // namespace

struct Watcher::Impl {
    std::function<void(const Event&)> sink;
    Queue queue;
    std::thread thread;
    std::atomic<bool> quit{false};
    std::atomic<bool> running{false};

    std::mutex mutex;              // guards the two settings below (any thread -> the watcher thread)
    std::wstring preferred;
    bool optOut = false;
    bool settingsChanged = false;

    // Watcher thread only.
    ComPtr<IMMDeviceEnumerator> enumerator;
    DeviceClient* deviceClient = nullptr;
    DuckClient* duckClient = nullptr;
    ComPtr<IAudioSessionManager2> sessions;   // of the device the duck notification is registered on
    ComPtr<IAudioSessionControl2> session;
    std::wstring duckDevice;
    std::wstring defaultId;
    std::unordered_map<std::wstring, bool> kinds;

    bool personal(const std::wstring& id) {
        if (id.empty()) return false;
        if (const auto it = kinds.find(id); it != kinds.end()) return it->second;
        bool result = false;
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(enumerator->GetDevice(id.c_str(), &device)) &&
            SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(props->GetValue(kPkeyEndpointFormFactor, &value)) && value.vt == VT_UI4) {
                // EndpointFormFactor: Headphones = 3, Headset = 5, Handset = 6.
                result = value.ulVal == Headphones || value.ulVal == Headset || value.ulVal == Handset;
            }
            PropVariantClear(&value);
            if (!result && SUCCEEDED(props->GetValue(kPkeyDeviceEnumeratorName, &value)) &&
                value.vt == VT_LPWSTR && value.pwszVal) {
                std::wstring name = value.pwszVal;
                std::transform(name.begin(), name.end(), name.begin(), ::towupper);
                result = name.rfind(L"BTH", 0) == 0;   // BTHENUM, BTHHFENUM, BTHLEDEVICE...
            }
            PropVariantClear(&value);
        }
        kinds[id] = result;
        return result;
    }

    bool isActive(const std::wstring& id) {
        if (id.empty()) return false;
        ComPtr<IMMDevice> device;
        DWORD state = 0;
        return SUCCEEDED(enumerator->GetDevice(id.c_str(), &device)) &&
               SUCCEEDED(device->GetState(&state)) && state == DEVICE_STATE_ACTIVE;
    }

    std::wstring currentDefault() {
        ComPtr<IMMDevice> device;
        LPWSTR id = nullptr;
        std::wstring out;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
            SUCCEEDED(device->GetId(&id)) && id) {
            out = id;
            CoTaskMemFree(id);
        }
        return out;
    }

    void unregisterDuck() {
        if (sessions && duckClient) sessions->UnregisterDuckNotification(duckClient);
        if (session) session->SetDuckingPreference(FALSE);
        session.Reset();
        sessions.Reset();
        duckDevice.clear();
    }

    // The call notification lives on the session manager of the device that plays: (re)registered when that changes.
    void registerDuck(const std::wstring& deviceId, bool wantOptOut) {
        if (deviceId == duckDevice && sessions) {
            if (session) session->SetDuckingPreference(wantOptOut ? TRUE : FALSE);
            return;
        }
        unregisterDuck();
        if (deviceId.empty()) return;
        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDevice(deviceId.c_str(), &device))) return;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(sessions.GetAddressOf()))))
            return;
        // This process' default session (the one the engine's stream joins): its id keeps our own stream out of the
        // notifications, and its ducking preference is what Windows' attenuation reads.
        ComPtr<IAudioSessionControl> control;
        LPWSTR sessionId = nullptr;
        if (SUCCEEDED(sessions->GetAudioSessionControl(nullptr, 0, &control)) && SUCCEEDED(control.As(&session))) {
            session->SetDuckingPreference(wantOptOut ? TRUE : FALSE);
            session->GetSessionInstanceIdentifier(&sessionId);
        }
        const HRESULT hr = sessions->RegisterDuckNotification(sessionId, duckClient);
        if (sessionId) CoTaskMemFree(sessionId);
        if (FAILED(hr)) {
            sessions.Reset();
            session.Reset();
            return;
        }
        duckDevice = deviceId;
    }

    void run() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
            if (SUCCEEDED(co)) CoUninitialize();
            return;
        }
        deviceClient = new DeviceClient(queue);
        duckClient = new DuckClient(queue);
        enumerator->RegisterEndpointNotificationCallback(deviceClient);
        running = true;

        auto readSettings = [this] {
            std::lock_guard lock(mutex);
            settingsChanged = false;
            return std::pair{preferred, optOut};
        };
        auto [pref, opt] = readSettings();
        defaultId = currentDefault();
        auto inUse = [&] { return !pref.empty() && isActive(pref) ? pref : defaultId; };
        sink({Event::Kind::Init, {defaultId, personal(defaultId)}, isActive(pref)});
        registerDuck(inUse(), opt);

        while (!quit) {
            WaitForSingleObject(queue.handle(), 250);
            if (quit) break;
            bool resync = false;
            {
                std::lock_guard lock(mutex);
                if (settingsChanged) {
                    settingsChanged = false;
                    const bool prefChanged = pref != preferred;
                    pref = preferred;
                    opt = optOut;
                    resync = true;
                    if (prefChanged) sink({Event::Kind::Init, {defaultId, personal(defaultId)}, isActive(pref)});
                }
            }
            for (Raw& raw : queue.take()) {
                switch (raw.kind) {
                    case Raw::Kind::DefaultChanged:
                        if (raw.id == defaultId) break;
                        defaultId = raw.id;
                        sink({Event::Kind::DefaultChanged, {raw.id, personal(raw.id)}, true});
                        resync = true;
                        break;
                    case Raw::Kind::StateChanged:
                        sink({Event::Kind::StateChanged, {raw.id, personal(raw.id)}, raw.active});
                        if (raw.id == pref || raw.id == duckDevice) resync = true;
                        break;
                    case Raw::Kind::CallStarted: sink({Event::Kind::CallStarted, {}, false}); break;
                    case Raw::Kind::CallEnded: sink({Event::Kind::CallEnded, {}, false}); break;
                }
            }
            if (resync) registerDuck(inUse(), opt);
        }

        running = false;
        unregisterDuck();
        enumerator->UnregisterEndpointNotificationCallback(deviceClient);
        deviceClient->Release();
        duckClient->Release();
        enumerator.Reset();
        if (SUCCEEDED(co)) CoUninitialize();
    }
};

Watcher::Watcher(std::function<void(const Event&)> sink, std::wstring preferred, bool optOut)
    : impl_(std::make_unique<Impl>()) {
    impl_->sink = std::move(sink);
    impl_->preferred = std::move(preferred);
    impl_->optOut = optOut;
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}

Watcher::~Watcher() {
    impl_->quit = true;
    impl_->queue.wake();
    if (impl_->thread.joinable()) impl_->thread.join();
}

void Watcher::setPreferred(std::wstring id) {
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->preferred == id) return;
        impl_->preferred = std::move(id);
        impl_->settingsChanged = true;
    }
    impl_->queue.wake();
}

void Watcher::setOptOut(bool optOut) {
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->optOut == optOut) return;
        impl_->optOut = optOut;
        impl_->settingsChanged = true;
    }
    impl_->queue.wake();
}

bool Watcher::running() const { return impl_->running; }

} // namespace ot::audio::focus
