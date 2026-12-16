#pragma once

#include "gfx/EmbeddedFonts.h"

#include <d2d1_3.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ot::gfx {

class Device {
public:
    enum class LossPoint { Create, Resize, Present };
    using ReleaseHookFn = std::function<void()>;

    static Device& get();

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    bool init();
    bool ensure();
    bool recreate();
    bool recoverIfLost();

    bool lost(HRESULT hr);
    bool isLost() const { return _lost; }
    HRESULT removedReason() const { return _removedReason; }
    static bool isLossCode(HRESULT hr);

    // Deterministic GPU-loss testing: consumes one simulated failure triggered via OT_GPU_LOSS /
    // SHADETUBE_GPU_LOSS env var or setSimulatedLossForTests().
    HRESULT simulatedLossAt(LossPoint point);
    static void setSimulatedLossForTests(std::optional<std::pair<LossPoint, HRESULT>> sim);

    // Memory governance: ClearResources + DXGI pool trim, driver pool trim only, or full device release.
    void trim();
    void trimPool();
    void release();

    uint64_t addReleaseHook(ReleaseHookFn fn);
    void removeReleaseHook(uint64_t id);

    bool ready() const { return _ready && _device && _d2dDevice && _resourceDc; }
    uint64_t generation() const { return _generation; }

    ID3D11Device* d3dDevice() const { return _device.Get(); }
    ID3D11DeviceContext* d3dContext() const { return _context.Get(); }
    ID2D1Device* d2dDevice() const { return _d2dDevice.Get(); }
    ID2D1Factory1* d2dFactory() const { return _d2dFactory.Get(); }
    ID2D1Multithread* d2dMultithread() const { return _d2dMultithread.Get(); }
    ID2D1DeviceContext* resourceContext() const { return _resourceDc.Get(); }
    ID2D1DeviceContext5* resourceContext5() const { return _resourceDc5.Get(); }
    IDWriteFactory* dwriteFactory() const { return _dwrite.Get(); }
    IWICImagingFactory* wicFactory() const { return _wic.Get(); }
    EmbeddedFonts& fonts() { return _embeddedFonts; }
    const EmbeddedFonts& fonts() const { return _embeddedFonts; }
    const wchar_t* lastError() const { return _error.c_str(); }

private:
    Device() = default;
    ~Device();

    bool ensureFactories();
    bool createDeviceResources();
    void dropDevice();
    void parseSimulatedLossEnv();

    Microsoft::WRL::ComPtr<ID2D1Factory1> _d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Multithread> _d2dMultithread;
    Microsoft::WRL::ComPtr<IDWriteFactory> _dwrite;
    Microsoft::WRL::ComPtr<IWICImagingFactory> _wic;
    EmbeddedFonts _embeddedFonts;

    Microsoft::WRL::ComPtr<ID3D11Device> _device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> _context;
    Microsoft::WRL::ComPtr<ID2D1Device> _d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> _resourceDc;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext5> _resourceDc5;

    std::mutex _hookMutex;
    std::vector<std::pair<uint64_t, ReleaseHookFn>> _hooks;
    uint64_t _nextHookId = 1;
    uint64_t _generation = 1;
    bool _factoriesReady = false;
    bool _ready = false;
    bool _lost = false;
    HRESULT _removedReason = S_OK;
    std::wstring _error;

    bool _envParsed = false;
    bool _simArmed = false;
    LossPoint _simPoint = LossPoint::Present;
    HRESULT _simHr = S_OK;
    int _simCountdown = 1;
};

class DeviceHook {
public:
    DeviceHook() = default;
    explicit DeviceHook(Device::ReleaseHookFn fn) { attach(std::move(fn)); }
    ~DeviceHook() { detach(); }
    DeviceHook(const DeviceHook&) = delete;
    DeviceHook& operator=(const DeviceHook&) = delete;

    void attach(Device::ReleaseHookFn fn) {
        detach();
        _id = Device::get().addReleaseHook(std::move(fn));
    }

    void detach() {
        if (_id != 0) {
            Device::get().removeReleaseHook(_id);
            _id = 0;
        }
    }

private:
    uint64_t _id = 0;
};

class WindowTarget {
public:
    WindowTarget() = default;
    explicit WindowTarget(HWND hwnd) : _hwnd(hwnd) {}
    ~WindowTarget() { release(); }
    WindowTarget(const WindowTarget&) = delete;
    WindowTarget& operator=(const WindowTarget&) = delete;

    void setHwnd(HWND hwnd);
    void useComposition(bool on = true);
    bool usingComposition() const { return _composition; }
    bool hasSwapChain() const { return _swapChain != nullptr; }

    HANDLE frameLatencyWaitable() const { return _waitable; }
    uint32_t width() const { return _width; }
    uint32_t height() const { return _height; }
    float dpi() const { return _dpi; }

    bool resize(uint32_t width, uint32_t height, float dpi);
    ID2D1DeviceContext* begin();
    bool end(uint32_t syncInterval = 1, const RECT* dirtyRect = nullptr,
             const std::function<void(IDXGISwapChain1*)>& beforePresent = {});
    void abandon();
    void release();

    IDXGISwapChain1* swapChain() const { return _swapChain.Get(); }
    ID2D1DeviceContext* dc() const { return _dc.Get(); }
    ID2D1DeviceContext5* dc5() const { return _dc5.Get(); }
    ID2D1Bitmap1* targetBitmap() const { return _targetBitmap.Get(); }

private:
    bool createSwapChain();
    bool createCompositionSwapChain(IDXGIFactory2* factory);
    bool createHwndSwapChain(IDXGIFactory2* factory);
    bool createTargetBitmap();
    void releaseDeviceResources();

    HWND _hwnd = nullptr;
    uint32_t _width = 1;
    uint32_t _height = 1;
    float _dpi = 96.0f;
    bool _composition = false;
    uint64_t _deviceGen = 0;

    Microsoft::WRL::ComPtr<ID2D1DeviceContext> _dc;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext5> _dc5;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> _targetBitmap;
    Microsoft::WRL::ComPtr<IDCompositionDevice> _dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> _dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> _dcompVisual;
    HANDLE _waitable = nullptr;
};

} // namespace ot::gfx
