#include "gfx/Device.h"

#include "core/Log.h"

#include <d2d1_1helper.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {
namespace {

constexpr UINT64 kMaxD2dTextureBytes = 24ull * 1024 * 1024;

std::optional<Device::LossPoint> parseLossPointName(std::string_view name) {
    if (name == "create") return Device::LossPoint::Create;
    if (name == "resize") return Device::LossPoint::Resize;
    if (name == "present") return Device::LossPoint::Present;
    return std::nullopt;
}

HRESULT parseLossCode(std::string_view code) {
    if (code.empty() || code == "removed") return DXGI_ERROR_DEVICE_REMOVED;
    if (code == "reset") return DXGI_ERROR_DEVICE_RESET;
    if (code == "hung") return DXGI_ERROR_DEVICE_HUNG;
    if (code == "driver") return DXGI_ERROR_DRIVER_INTERNAL_ERROR;
    if (code == "recreate") return D2DERR_RECREATE_TARGET;
    unsigned long val = 0;
    const std::string s(code);
    if (std::sscanf(s.c_str(), "%lx", &val) == 1) return static_cast<HRESULT>(val);
    return DXGI_ERROR_DEVICE_REMOVED;
}

std::string hexHr(HRESULT hr) {
    char buf[16]{};
    std::snprintf(buf, sizeof buf, "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

} // namespace

Device& Device::get() {
    static Device instance;
    return instance;
}

Device::~Device() {
    dropDevice();
    _embeddedFonts.reset();
    _wic.Reset();
    _dwrite.Reset();
    _d2dMultithread.Reset();
    _d2dFactory.Reset();
}

bool Device::isLossCode(HRESULT hr) {
    return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
           hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
           hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

void Device::parseSimulatedLossEnv() {
    if (_envParsed) return;
    _envParsed = true;
    char buf[128]{};
    DWORD n = ::GetEnvironmentVariableA("OMNITUNE_GPU_LOSS", buf, static_cast<DWORD>(sizeof buf));
    if (n == 0 || n >= sizeof buf)
        n = ::GetEnvironmentVariableA("OT_GPU_LOSS", buf, static_cast<DWORD>(sizeof buf));
    if (n == 0 || n >= sizeof buf) return;

    std::string spec(buf, n);
    int countdown = 1;
    if (const size_t at = spec.find('@'); at != std::string::npos) {
        countdown = (std::max)(1, std::atoi(spec.substr(at + 1).c_str()));
        spec.resize(at);
    }
    std::string_view pointStr = spec;
    std::string_view codeStr;
    if (const size_t colon = spec.find(':'); colon != std::string::npos) {
        pointStr = std::string_view(spec).substr(0, colon);
        codeStr = std::string_view(spec).substr(colon + 1);
    }
    const auto pt = parseLossPointName(pointStr);
    if (!pt) return;
    _simPoint = *pt;
    _simHr = parseLossCode(codeStr);
    _simCountdown = countdown;
    _simArmed = true;
}

void Device::setSimulatedLossForTests(std::optional<std::pair<LossPoint, HRESULT>> sim) {
    auto& d = get();
    d._envParsed = true;
    if (!sim) {
        d._simArmed = false;
        d._simHr = S_OK;
        d._simCountdown = 1;
        return;
    }
    d._simPoint = sim->first;
    d._simHr = isLossCode(sim->second) ? sim->second : DXGI_ERROR_DEVICE_REMOVED;
    d._simCountdown = 1;
    d._simArmed = true;
}

HRESULT Device::simulatedLossAt(LossPoint point) {
    parseSimulatedLossEnv();
    if (!_simArmed || _simPoint != point) return S_OK;
    if (--_simCountdown > 0) return S_OK;
    _simArmed = false;
    return _simHr;
}

bool Device::ensureFactories() {
    if (_factoriesReady) return true;
    const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (comHr == RPC_E_CHANGED_MODE) {
        // Caller intentionally initialized STA COM on this thread; CoCreateInstance works as-is.
    } else if (FAILED(comHr)) {
        _error = L"CoInitializeEx failed";
        return false;
    }

    ComPtr<ID2D1Factory6> f6;
    if (SUCCEEDED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory6),
                                      nullptr, reinterpret_cast<void**>(f6.GetAddressOf())))) {
        _d2dFactory = f6;
    } else if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, IID_PPV_ARGS(&_d2dFactory)))) {
        _error = L"D2D1CreateFactory failed";
        return false;
    }
    _d2dFactory.As(&_d2dMultithread);

    ComPtr<IDWriteFactory7> dw7;
    if (SUCCEEDED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory7),
                                        reinterpret_cast<IUnknown**>(dw7.GetAddressOf())))) {
        _dwrite = dw7;
    } else if (FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                            reinterpret_cast<IUnknown**>(_dwrite.GetAddressOf())))) {
        _error = L"DWriteCreateFactory failed";
        return false;
    }
    _embeddedFonts.initialize(_dwrite.Get());

    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&_wic))) &&
        FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&_wic)))) {
        _error = L"WICImagingFactory unavailable";
        return false;
    }

    _factoriesReady = true;
    return true;
}

bool Device::createDeviceResources() {
    constexpr std::array<D3D_FEATURE_LEVEL, 4> levels{
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                       D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;

    HRESULT hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels.data(),
                                     static_cast<UINT>(levels.size()), D3D11_SDK_VERSION, &_device, nullptr, &_context);
    if (FAILED(hr)) {
        hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels.data(),
                                 static_cast<UINT>(levels.size()), D3D11_SDK_VERSION, &_device, nullptr, &_context);
    }
    if (FAILED(hr)) {
        _error = L"D3D11CreateDevice failed";
        return false;
    }

    ComPtr<ID3D10Multithread> d3dMt;
    if (SUCCEEDED(_device.As(&d3dMt)) && d3dMt) d3dMt->SetMultithreadProtected(TRUE);

    ComPtr<IDXGIDevice1> dxgi;
    if (FAILED(_device.As(&dxgi)) || FAILED(_d2dFactory->CreateDevice(dxgi.Get(), &_d2dDevice))) {
        _error = L"D2D CreateDevice failed";
        dropDevice();
        return false;
    }
    dxgi->SetMaximumFrameLatency(1);
    _d2dDevice->SetMaximumTextureMemory(kMaxD2dTextureBytes);

    if (FAILED(_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &_resourceDc))) {
        _error = L"CreateDeviceContext (resource) failed";
        dropDevice();
        return false;
    }
    _resourceDc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    _resourceDc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    _resourceDc.As(&_resourceDc5);

    _ready = true;
    _lost = false;
    _removedReason = S_OK;
    return true;
}

void Device::dropDevice() {
    std::vector<ReleaseHookFn> hooksCopy;
    {
        std::lock_guard lock(_hookMutex);
        hooksCopy.reserve(_hooks.size());
        for (const auto& [id, fn] : _hooks) {
            if (fn) hooksCopy.push_back(fn);
        }
    }
    ++_generation;
    for (const auto& fn : hooksCopy) fn();

    _resourceDc5.Reset();
    _resourceDc.Reset();
    _d2dDevice.Reset();
    if (_context) _context->ClearState();
    _context.Reset();
    _device.Reset();
    _ready = false;
}

bool Device::init() {
    if (!ensureFactories()) return false;
    if (_ready) return true;
    return createDeviceResources();
}

bool Device::ensure() {
    if (!ensureFactories()) return false;
    if (_lost) return recoverIfLost();
    if (_ready) return true;
    return createDeviceResources();
}

bool Device::recreate() {
    if (!ensureFactories()) return false;
    dropDevice();
    return createDeviceResources();
}

bool Device::lost(HRESULT hr) {
    if (!isLossCode(hr)) return false;
    if (!_lost) {
        _lost = true;
        _removedReason = _device ? _device->GetDeviceRemovedReason() : hr;
        core::Log::error("gfx", "graphics device lost (" + hexHr(hr) + ", removed=" + hexHr(_removedReason) + ")");
    }
    return true;
}

bool Device::recoverIfLost() {
    if (!_lost) return _ready;
    return recreate();
}

void Device::trim() {
    if (_d2dDevice) _d2dDevice->ClearResources(0);
    trimPool();
}

void Device::trimPool() {
    if (!_ready || !_device) return;
    if (_context) _context->Flush();
    ComPtr<IDXGIDevice3> dxgi3;
    if (SUCCEEDED(_device.As(&dxgi3)) && dxgi3) dxgi3->Trim();
}

void Device::release() {
    if (!_ready && !_device) return;
    dropDevice();
    _lost = false;
    core::Log::info("gfx", "graphics device released for idle/pressure");
}

uint64_t Device::addReleaseHook(ReleaseHookFn fn) {
    std::lock_guard lock(_hookMutex);
    const uint64_t id = _nextHookId++;
    _hooks.emplace_back(id, std::move(fn));
    return id;
}

void Device::removeReleaseHook(uint64_t id) {
    std::lock_guard lock(_hookMutex);
    std::erase_if(_hooks, [id](const auto& item) { return item.first == id; });
}

void WindowTarget::setHwnd(HWND hwnd) {
    if (_hwnd == hwnd) return;
    release();
    _hwnd = hwnd;
}

void WindowTarget::useComposition(bool on) {
    if (_composition == on) return;
    release();
    _composition = on;
}

void WindowTarget::releaseDeviceResources() {
    if (_dc) _dc->SetTarget(nullptr);
    _targetBitmap.Reset();
    _dc5.Reset();
    _dc.Reset();
    if (_dcompVisual) _dcompVisual->SetContent(nullptr);
    if (_dcompTarget) _dcompTarget->SetRoot(nullptr);
    _dcompVisual.Reset();
    _dcompTarget.Reset();
    _dcompDevice.Reset();
    _swapChain.Reset();
    if (_waitable) {
        ::CloseHandle(_waitable);
        _waitable = nullptr;
    }
    _deviceGen = 0;
}

void WindowTarget::release() { releaseDeviceResources(); }
void WindowTarget::abandon() { releaseDeviceResources(); }

bool WindowTarget::createCompositionSwapChain(IDXGIFactory2* factory) {
    auto& dev = Device::get();
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = _width;
    desc.Height = _height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc = {1, 0};
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    HRESULT hr = factory->CreateSwapChainForComposition(dev.d3dDevice(), &desc, nullptr, &_swapChain);
    if (FAILED(hr)) {
        dev.lost(hr);
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDev;
    hr = dev.d3dDevice()->QueryInterface(IID_PPV_ARGS(&dxgiDev));
    if (SUCCEEDED(hr)) hr = ::DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&_dcompDevice));
    if (SUCCEEDED(hr)) hr = _dcompDevice->CreateTargetForHwnd(_hwnd, TRUE, &_dcompTarget);
    if (SUCCEEDED(hr)) hr = _dcompDevice->CreateVisual(&_dcompVisual);
    if (SUCCEEDED(hr)) hr = _dcompVisual->SetContent(_swapChain.Get());
    if (SUCCEEDED(hr)) hr = _dcompTarget->SetRoot(_dcompVisual.Get());
    if (SUCCEEDED(hr)) hr = _dcompDevice->Commit();
    if (FAILED(hr)) {
        dev.lost(hr);
        return false;
    }
    return true;
}

bool WindowTarget::createHwndSwapChain(IDXGIFactory2* factory) {
    auto& dev = Device::get();
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = _width;
    desc.Height = _height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc = {1, 0};
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_NONE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    const HRESULT hr = factory->CreateSwapChainForHwnd(dev.d3dDevice(), _hwnd, &desc, nullptr, nullptr, &_swapChain);
    if (FAILED(hr)) {
        dev.lost(hr);
        return false;
    }
    factory->MakeWindowAssociation(_hwnd, DXGI_MWA_NO_ALT_ENTER);
    return true;
}

bool WindowTarget::createTargetBitmap() {
    if (!_dc || !_swapChain) return false;
    ComPtr<IDXGISurface> surface;
    HRESULT hr = _swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) {
        Device::get().lost(hr);
        return false;
    }
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          _composition ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
        _dpi, _dpi);
    hr = _dc->CreateBitmapFromDxgiSurface(surface.Get(), &props, &_targetBitmap);
    if (FAILED(hr)) {
        Device::get().lost(hr);
        return false;
    }
    return true;
}

bool WindowTarget::createSwapChain() {
    if (!_hwnd) return false;
    auto& dev = Device::get();
    if (!dev.ensure()) return false;

    if (const HRESULT sim = dev.simulatedLossAt(Device::LossPoint::Create); FAILED(sim)) {
        dev.lost(sim);
        return false;
    }

    HRESULT hr = dev.d2dDevice()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &_dc);
    if (FAILED(hr)) {
        dev.lost(hr);
        return false;
    }
    _dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    _dc->SetTextAntialiasMode(_composition ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE
                                          : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    _dc.As(&_dc5);

    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    hr = dev.d3dDevice()->QueryInterface(IID_PPV_ARGS(&dxgi));
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        dev.lost(hr);
        releaseDeviceResources();
        return false;
    }

    const bool created = _composition ? createCompositionSwapChain(factory.Get()) : createHwndSwapChain(factory.Get());
    if (!created) {
        releaseDeviceResources();
        return false;
    }

    ComPtr<IDXGISwapChain2> sc2;
    if (SUCCEEDED(_swapChain.As(&sc2)) && sc2) {
        sc2->SetMaximumFrameLatency(1);
        _waitable = sc2->GetFrameLatencyWaitableObject();
    }

    if (!createTargetBitmap()) {
        releaseDeviceResources();
        return false;
    }
    _deviceGen = dev.generation();
    return true;
}

bool WindowTarget::resize(uint32_t width, uint32_t height, float dpi) {
    _width = (std::max)(1u, width);
    _height = (std::max)(1u, height);
    _dpi = dpi > 9.6f ? dpi : 96.0f;

    if (!_swapChain || !_dc) return true;   // swapchain will be created lazily at _width/_height on next begin()

    auto& dev = Device::get();
    if (_deviceGen != dev.generation() || dev.isLost()) {
        releaseDeviceResources();
        return false;
    }

    if (const HRESULT sim = dev.simulatedLossAt(Device::LossPoint::Resize); FAILED(sim)) {
        releaseDeviceResources();
        dev.lost(sim);
        return false;
    }

    _dc->SetTarget(nullptr);
    _targetBitmap.Reset();
    const HRESULT hr = _swapChain->ResizeBuffers(0, _width, _height, DXGI_FORMAT_UNKNOWN,
                                                 DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
    if (FAILED(hr)) {
        releaseDeviceResources();
        dev.lost(hr);
        return false;
    }
    if (!createTargetBitmap()) {
        releaseDeviceResources();
        return false;
    }
    return true;
}

ID2D1DeviceContext* WindowTarget::begin() {
    auto& dev = Device::get();
    if (!dev.ensure()) return nullptr;

    if (_deviceGen != dev.generation()) releaseDeviceResources();

    if (!_swapChain || !_targetBitmap) {
        if (!createSwapChain()) {
            if (dev.recoverIfLost()) {
                if (!createSwapChain()) return nullptr;
            } else {
                return nullptr;
            }
        }
    }

    _dc->SetTarget(_targetBitmap.Get());
    _dc->SetDpi(_dpi, _dpi);
    _dc->SetTextAntialiasMode(_composition ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE
                                          : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    _dc->BeginDraw();
    return _dc.Get();
}

bool WindowTarget::end(uint32_t syncInterval, const RECT* dirtyRect,
                       const std::function<void(IDXGISwapChain1*)>& beforePresent) {
    if (!_dc || !_swapChain) return false;
    auto& dev = Device::get();

    HRESULT hr = _dc->EndDraw();
    _dc->SetTarget(nullptr);

    if (SUCCEEDED(hr) && beforePresent) beforePresent(_swapChain.Get());

    if (SUCCEEDED(hr)) {
        if (const HRESULT sim = dev.simulatedLossAt(Device::LossPoint::Present); FAILED(sim)) {
            hr = sim;
        } else {
            DXGI_PRESENT_PARAMETERS params{};
            RECT rectCopy{};
            if (dirtyRect && dirtyRect->right > dirtyRect->left && dirtyRect->bottom > dirtyRect->top) {
                rectCopy = *dirtyRect;
                params.DirtyRectsCount = 1;
                params.pDirtyRects = &rectCopy;
            }
            hr = _swapChain->Present1(std::clamp(syncInterval, 1u, 4u), 0, &params);
        }
    }

    if (FAILED(hr)) {
        const bool isLoss = dev.lost(hr);
        releaseDeviceResources();
        if (isLoss) dev.recoverIfLost();
        return false;
    }
    return true;
}

} // namespace ot::gfx
