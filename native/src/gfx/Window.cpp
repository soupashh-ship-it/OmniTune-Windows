#include "gfx/Window.h"

#include "core/Log.h"
#include "gfx/Corners.h"
#include "gfx/FrameClock.h"

#include <dwmapi.h>
#include <imm.h>
#include <windowsx.h>
#include <wtsapi32.h>

#pragma comment(lib, "imm32.lib")

#include <algorithm>
#include <cmath>
#include <vector>

namespace ot::gfx {
namespace {

constexpr wchar_t kWindowClass[] = L"OmniTune.MainWindow";
constexpr UINT_PTR kFrameGuardTimerId = 0x46726D47;
constexpr UINT kFrameGuardMs = 2000;
constexpr double kCoverCheckMs = 1000.0;
constexpr double kUncoverCheckMs = 250.0;
constexpr int kDwmSystemBackdropType = 38;
constexpr int kBackdropNone = 1;
constexpr int kBackdropMica = 2;
constexpr DWORD kFirstBackdropBuild = 22621;

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_COLOR_DEFAULT
#define DWMWA_COLOR_DEFAULT 0xFFFFFFFF
#endif

double g_processStartMs = 0.0;
bool g_sessionLocked = false;
bool g_displayOff = false;
HWINEVENTHOOK g_cloakHook = nullptr;
DWORD g_cloakHookThreadId = 0;

UINT safeDpiForWindow(HWND hwnd) {
    const UINT dpi = hwnd ? ::GetDpiForWindow(hwnd) : 0;
    return dpi > 0 ? dpi : 96u;
}

UINT safeDpiForSystem() {
    const UINT dpi = ::GetDpiForSystem();
    return dpi > 0 ? dpi : 96u;
}

std::vector<Window*>& allWindows() {
    static std::vector<Window*> windows;
    return windows;
}

double realNowMs() {
    static const double freq = [] {
        LARGE_INTEGER f{};
        ::QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? static_cast<double>(f.QuadPart) / 1000.0 : 10'000.0;
    }();
    LARGE_INTEGER c{};
    ::QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / freq;
}

DWORD windowsBuild() {
    static const DWORD build = [] {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
        if (HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll")) {
            if (auto fn = reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(ntdll, "RtlGetVersion"))) {
                OSVERSIONINFOEXW info{};
                info.dwOSVersionInfoSize = sizeof info;
                if (fn(&info) == 0) return info.dwBuildNumber;
            }
        }
        return 0ul;
    }();
    return build;
}

bool transparencyEffectsOn() {
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                        KEY_READ, &key) != ERROR_SUCCESS) {
        return true;
    }
    DWORD val = 1, sz = sizeof val;
    const bool on = ::RegQueryValueExW(key, L"EnableTransparency", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val),
                                       &sz) != ERROR_SUCCESS ||
                    val != 0;
    ::RegCloseKey(key);
    return on;
}

bool highContrastOn() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof hc;
    return ::SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

bool cloakedNow(HWND hwnd) {
    DWORD cloaked = 0;
    return SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0;
}

bool visibleBounds(HWND hwnd, RECT& r) {
    if (SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) return true;
    return ::GetWindowRect(hwnd, &r) != FALSE;
}

bool hidesBelow(HWND h) {
    if (!::IsWindowVisible(h) || ::IsIconic(h)) return false;
    const LONG_PTR ex = ::GetWindowLongPtrW(h, GWL_EXSTYLE);
    if ((ex & (WS_EX_TRANSPARENT | WS_EX_LAYERED)) != 0) return false;
    if (cloakedNow(h)) return false;
    return true;
}

BOOL CALLBACK addMonitorRgn(HMONITOR, HDC, LPRECT r, LPARAM lp) {
    HRGN target = reinterpret_cast<HRGN>(lp);
    if (!r) return TRUE;
    HRGN mon = ::CreateRectRgnIndirect(r);
    if (mon) {
        ::CombineRgn(target, target, mon, RGN_OR);
        ::DeleteObject(mon);
    }
    return TRUE;
}

RECT fitToWorkArea(const RECT& r) {
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    if (!::GetMonitorInfoW(::MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) return r;
    const RECT& wa = mi.rcWork;
    const LONG w = (std::min)(r.right - r.left, wa.right - wa.left);
    const LONG h = (std::min)(r.bottom - r.top, wa.bottom - wa.top);
    const LONG x = std::clamp(r.left, wa.left, wa.right - w);
    const LONG y = std::clamp(r.top, wa.top, wa.bottom - h);
    return {x, y, x + w, y + h};
}

bool frameFunctionHooked() {
    HMODULE dwm = ::GetModuleHandleW(L"dwmapi.dll");
    const auto* addr = dwm ? reinterpret_cast<const uint8_t*>(::GetProcAddress(dwm, "DwmExtendFrameIntoClientArea"))
                           : nullptr;
    if (!addr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (::VirtualQuery(addr, &mbi, sizeof mbi) != sizeof mbi || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 || mbi.RegionSize < 2) {
        return false;
    }
    // Detect JMP rel32 (E9), FF 25 [rip+disp32], or MOV RAX imm64 (48 B8) inline hooks on the real export.
    if (addr[0] == 0xE9 || (addr[0] == 0xFF && addr[1] == 0x25)) return true;
    if (addr[0] == 0x48 && addr[1] == 0xB8) return true;
    return false;
}

} // namespace

double Window::processStartMs() {
    if (g_processStartMs == 0.0) g_processStartMs = realNowMs();
    return g_processStartMs;
}

void CALLBACK Window::cloakEventHook(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || !hwnd) return;
    const auto snapshot = allWindows();
    for (Window* w : snapshot) {
        if (w && w->_hwnd == hwnd) w->setCloaked(event == EVENT_OBJECT_CLOAKED);
    }
}

Window::~Window() {
    std::erase(allWindows(), this);
    if (allWindows().empty() && g_cloakHook && g_cloakHookThreadId == ::GetCurrentThreadId()) {
        ::UnhookWinEvent(g_cloakHook);
        g_cloakHook = nullptr;
        g_cloakHookThreadId = 0;
    }
    if (_displayNotify) {
        ::UnregisterPowerSettingNotification(_displayNotify);
        _displayNotify = nullptr;
    }
    if (_sessionNotify && _hwnd) {
        ::WTSUnRegisterSessionNotification(_hwnd);
        _sessionNotify = false;
    }
    if (_hwnd) ::KillTimer(_hwnd, kFrameGuardTimerId);
    // DestroyWindow can synchronously dispatch focus/input/paint/hit-test messages. Callbacks may
    // capture owners whose lifetime ended before this native window was destroyed.
    _paint = {};
    _input = {};
    _imeCaret = {};
    _cursorProvider = {};
    _wakeHook = {};
    _systemMenuHandler = {};
    _settingChangeHook = {};
    _options.isNonCaptionHit = {};
    _options.isMaximizeButtonHit = {};
    _renderer.shutdown();
    if (_hwnd) ::DestroyWindow(_hwnd);
}

bool Window::create(std::wstring title, int width, int height, WindowOptions options) {
    processStartMs();
    _options = options;
    if (_rendererReady) {
        _renderer.shutdown();
        _rendererReady = false;
    }

    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Window::proc;
    wc.hInstance = instance;
    wc.hIcon = ::LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClass;
    if (!::RegisterClassExW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!options.resizable) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP;
    if (options.alwaysOnTop) exStyle |= WS_EX_TOPMOST;

    const UINT sysDpi = safeDpiForSystem();
    int w = options.scaleInitialSizeForDpi ? ::MulDiv(width, static_cast<int>(sysDpi), 96) : width;
    int h = options.scaleInitialSizeForDpi ? ::MulDiv(height, static_cast<int>(sysDpi), 96) : height;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (options.centerAndFitToWorkArea) {
        RECT work{};
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int ww = work.right - work.left;
        const int wh = work.bottom - work.top;
        const float s = static_cast<float>(sysDpi) / 96.0f;
        if (w > ww * 95 / 100 || h > wh * 95 / 100) {
            const int minW = options.minimumClientWidthDip > 0
                                 ? (std::min)(static_cast<int>(options.minimumClientWidthDip * s), ww)
                                 : 320;
            const int minH = options.minimumClientHeightDip > 0
                                 ? (std::min)(static_cast<int>(options.minimumClientHeightDip * s), wh)
                                 : 240;
            w = (std::max)((std::min)(w, ww * 92 / 100), minW);
            h = (std::max)((std::min)(h, wh * 92 / 100), minH);
        }
        x = work.left + (ww - w) / 2;
        y = work.top + (wh - h) / 2;
    }

    _hwnd = ::CreateWindowExW(exStyle, kWindowClass, title.c_str(), style, x, y, w, h, nullptr, nullptr, instance, this);
    if (!_hwnd) return false;

    if (options.centerAndFitToWorkArea) {
        const UINT wDpi = safeDpiForWindow(_hwnd);
        if (wDpi != sysDpi && options.scaleInitialSizeForDpi) {
            w = ::MulDiv(width, static_cast<int>(wDpi), 96);
            h = ::MulDiv(height, static_cast<int>(wDpi), 96);
        }
        RECT fit = fitToWorkArea({x, y, x + w, y + h});
        ::SetWindowPos(_hwnd, nullptr, fit.left, fit.top, fit.right - fit.left, fit.bottom - fit.top,
                       SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        ::SetWindowPos(_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    applyCorners(_options.cornerRadius);
    setDarkFrame(_darkFrame);

    allWindows().push_back(this);
    _sessionNotify = ::WTSRegisterSessionNotification(_hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
    _displayNotify = ::RegisterPowerSettingNotification(_hwnd, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!g_cloakHook) {
        g_cloakHook = ::SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr,
                                        &Window::cloakEventHook, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (g_cloakHook) g_cloakHookThreadId = ::GetCurrentThreadId();
    }

    RECT client{};
    ::GetClientRect(_hwnd, &client);
    const float dpiScale = static_cast<float>(safeDpiForWindow(_hwnd)) / 96.0f * _zoom;
    if (options.backdrop && backdropAvailability() != BackdropAvailability::NeedsWindows11) {
        _renderer.useComposition(true);
    }
    _rendererReady = _options.shareResourcesFrom
                         ? _renderer.initializeShared(_hwnd, client.right - client.left, client.bottom - client.top,
                                                      dpiScale, *_options.shareResourcesFrom)
                         : _renderer.initialize(_hwnd, client.right - client.left, client.bottom - client.top, dpiScale);
    if (_rendererReady && options.backdrop) setBackdrop(true);
    return _rendererReady;
}

void Window::show() {
    if (!_hwnd) return;
    setCloaked(cloakedNow(_hwnd));
    if (_rendererReady && !_renderer.hasSwapChain() && !isMinimized()) frameNow();
    ::ShowWindow(_hwnd, SW_SHOWNORMAL);
    ::UpdateWindow(_hwnd);
    _hwndReadyMs = realNowMs() - processStartMs();
}

void Window::closeNow() {
    if (_hwnd) ::DestroyWindow(_hwnd);
}

void Window::invalidate() { _dirty = true; }

void Window::invalidateAfter(double ms) {
    const double target = realNowMs() + (std::max)(0.0, ms);
    if (target < _wakeAt) _wakeAt = target;
}

void Window::setAnimating(bool on) {
    _explicitAnimating = on;
    _animating = on;
}

bool Window::isShown() const { return _hwnd && ::IsWindowVisible(_hwnd) && !::IsIconic(_hwnd); }
bool Window::isMaximized() const { return _hwnd && ::IsZoomed(_hwnd) != FALSE; }
bool Window::isMinimized() const { return _hwnd && ::IsIconic(_hwnd) != FALSE; }
bool Window::userCanSee() const { return isShown() && !g_sessionLocked && !g_displayOff && !_cloaked && !_occluded; }

void Window::setCloaked(bool on) {
    if (_cloaked == on) return;
    _cloaked = on;
    visibilityChanged();
}

void Window::setOccluded(bool on) {
    if (_occluded == on) return;
    _occluded = on;
    _coverCheckAt = realNowMs() + (on ? kUncoverCheckMs : kCoverCheckMs);
}

void Window::visibilityChanged() {
    if (!isShown() || g_sessionLocked || g_displayOff || _cloaked) return;
    setOccluded(false);
    invalidate();
}

bool Window::coveredByOthers() const {
    if (!_hwnd) return false;
    RECT mine{};
    if (!visibleBounds(_hwnd, mine) || ::IsRectEmpty(&mine)) return false;
    HRGN left = ::CreateRectRgnIndirect(&mine);
    HRGN screens = ::CreateRectRgn(0, 0, 0, 0);
    if (!left || !screens) {
        if (left) ::DeleteObject(left);
        if (screens) ::DeleteObject(screens);
        return false;
    }
    ::EnumDisplayMonitors(nullptr, nullptr, &addMonitorRgn, reinterpret_cast<LPARAM>(screens));
    int kind = ::CombineRgn(left, left, screens, RGN_AND);
    ::DeleteObject(screens);

    int n = 0;
    for (HWND h = ::GetWindow(_hwnd, GW_HWNDPREV); h && kind != NULLREGION && kind != ERROR && n < 4096;
         h = ::GetWindow(h, GW_HWNDPREV), ++n) {
        RECT r{};
        if (!hidesBelow(h) || !visibleBounds(h, r) || ::IsRectEmpty(&r)) continue;
        HRGN other = ::CreateRectRgnIndirect(&r);
        if (other) {
            kind = ::CombineRgn(left, left, other, RGN_DIFF);
            ::DeleteObject(other);
        }
    }
    ::DeleteObject(left);
    return kind == NULLREGION;
}

bool Window::needsFrame() const {
    if (!_rendererReady || !isShown() || g_sessionLocked || g_displayOff || _cloaked) return false;
    const double now = realNowMs();
    if (now < _retryAt) return false;
    const bool wanted = _dirty || _animating || now >= _wakeAt;
    return wanted && (!_occluded || now >= _coverCheckAt);
}

double Window::nextWakeMs() const {
    if (!_rendererReady || !isShown() || g_sessionLocked || g_displayOff || _cloaked) return 1e300;
    const double now = realNowMs();
    if (now < _retryAt) return _retryAt;
    if (_occluded) return _dirty || _animating ? _coverCheckAt : (std::max)(_wakeAt, _coverCheckAt);
    return _wakeAt;
}

bool Window::paintFrame(bool capture, const fs::path& captureFile) {
    if (!_rendererReady || !_paint) return false;
    const double dueWake = _wakeAt;
    if (realNowMs() >= _wakeAt) _wakeAt = 1e300;

    FrameClock::begin(FrameClock::vblankAlignedFrameTime(_lastFrameAt, _periodMs));
    ensureRendererSize();
    if (capture) _renderer.savePng(captureFile);

    if (!_renderer.beginFrame()) {
        _wakeAt = (std::min)(_wakeAt, dueWake);
        return false;
    }
    _paint(_renderer);
    const uint32_t interval = static_cast<uint32_t>(FrameClock::presentInterval());
    const bool keepAnimating = FrameClock::consumeRequest();
    const bool ok = _renderer.endFrame(true, interval);
    _dirty = !ok;
    if (ok && _hwnd) ::ValidateRect(_hwnd, nullptr);
    _animating = _explicitAnimating || keepAnimating;

    if (_dwmOffPending && ok) {
        _dwmOffPending = false;
        setDwmBackdrop(false);
    }
    return ok && (!capture || _renderer.captureSucceeded());
}

bool Window::render() {
    if (!_rendererReady || g_sessionLocked || g_displayOff || _cloaked) return false;
    if (isShown()) {
        const double now = realNowMs();
        if (_occluded || now >= _coverCheckAt) {
            const bool covered = coveredByOthers();
            setOccluded(covered);
            _coverCheckAt = now + (covered ? kUncoverCheckMs : kCoverCheckMs);
            if (covered) return false;
        }
    }

    if (HANDLE h = _renderer.frameLatencyWaitable()) ::WaitForSingleObjectEx(h, 50, TRUE);
    if (paintFrame()) {
        _failedFrames = 0;
        _retryAt = 0.0;
        return true;
    }

    _renderer.abandonTarget();
    ++_failedFrames;
    const double delay = (std::min)(2000.0, 50.0 * static_cast<double>(1 << (std::min)(_failedFrames - 1, 6)));
    _retryAt = realNowMs() + delay;
    _dirty = true;
    return false;
}

void Window::frameNow() {
    if (!_hwnd || !_rendererReady) return;
    setOccluded(false);
    _dirty = true;
    render();
}

bool Window::paintOnce(bool capture, const fs::path& captureFile) {
    if (!_rendererReady || !_paint) return false;
    return paintFrame(capture, captureFile);
}

int Window::run() {
    MSG message{};
    for (;;) {
        while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }

        const double now = realNowMs();
        double wake = 1e300;
        if (_wakeHook) {
            const double hookWake = _wakeHook(now);
            if (hookWake < wake) wake = hookWake;
        }

        bool drew = false;
        const auto snapshot = allWindows();
        for (Window* w : snapshot) {
            if (!w || !w->needsFrame()) continue;
            if (w->render()) drew = true;
        }
        if (drew) continue;

        for (Window* w : allWindows()) {
            if (w) wake = (std::min)(wake, w->nextWakeMs());
        }
        const DWORD timeout = wake >= 1e200
                                    ? INFINITE
                                    : static_cast<DWORD>(std::clamp(wake - realNowMs(), 0.0, 60000.0));
        ::MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

void Window::ensureRendererSize() {
    RECT client{};
    ::GetClientRect(_hwnd, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width > 0 && height > 0 && (width != _renderer.width() || height != _renderer.height())) {
        _renderer.resize(width, height);
    }
}

void Window::resized() {
    RECT client{};
    ::GetClientRect(_hwnd, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const float dpiScale = static_cast<float>(safeDpiForWindow(_hwnd)) / 96.0f * _zoom;
    _renderer.setDpiScale(dpiScale);
    if (width > 0 && height > 0) _renderer.resize(width, height);
    invalidate();
}

void Window::setZoom(float zoom) {
    zoom = std::clamp(zoom, 0.5f, 3.0f);
    if (std::fabs(zoom - _zoom) < 1e-4f) return;
    _zoom = zoom;
    _renderer.clearSvgCache();
    if (_rendererReady && _hwnd) resized();
}

void Window::applyCorners(int cornerSetting) {
    _options.cornerRadius = corners::clampSetting(cornerSetting);
    if (!_hwnd || _fullscreen) return;
    const DWORD pref = static_cast<DWORD>(corners::dwmPreference(_options.cornerRadius));
    ::DwmSetWindowAttribute(_hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof pref);
}

void Window::setDarkFrame(bool dark) {
    _darkFrame = dark;
    if (!_hwnd) return;
    const BOOL d = dark ? TRUE : FALSE;
    ::DwmSetWindowAttribute(_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &d, sizeof d);
}

Window::BackdropAvailability Window::backdropAvailability() {
    if (windowsBuild() < kFirstBackdropBuild) return BackdropAvailability::NeedsWindows11;
    if (highContrastOn()) return BackdropAvailability::HighContrast;
    if (!transparencyEffectsOn()) return BackdropAvailability::TransparencyOff;
    return BackdropAvailability::Available;
}

void Window::setBackdrop(bool on) {
    _backdropWanted = on;
    updateBackdrop();
}

void Window::updateBackdrop() {
    const bool on = _backdropWanted && _renderer.usingComposition() &&
                    backdropAvailability() == BackdropAvailability::Available;
    if (on == _backdropOn) return;
    _backdropOn = on;
    _dwmOffPending = false;
    if (on || !_renderer.hasSwapChain()) setDwmBackdrop(on);
    else _dwmOffPending = true;
    if (!on) checkFrame();
    invalidate();
}

void Window::setDwmBackdrop(bool on) {
    if (!_hwnd) return;
    const int type = on ? kBackdropMica : kBackdropNone;
    ::DwmSetWindowAttribute(_hwnd, kDwmSystemBackdropType, &type, sizeof type);
    const COLORREF border = DWMWA_COLOR_DEFAULT;
    ::DwmSetWindowAttribute(_hwnd, DWMWA_BORDER_COLOR, &border, sizeof border);
    if (on) {
        checkFrame();
        if (frameFunctionHooked() && isShown()) {
            ::SetTimer(_hwnd, kFrameGuardTimerId, kFrameGuardMs, nullptr);
        } else {
            ::KillTimer(_hwnd, kFrameGuardTimerId);
        }
    } else {
        ::KillTimer(_hwnd, kFrameGuardTimerId);
    }
}

void Window::checkFrame() {
    if (!_hwnd) return;
    if (_backdropOn && frameFunctionHooked()) {
        MARGINS m{-1, -1, -1, -1};
        ::DwmExtendFrameIntoClientArea(_hwnd, &m);
        _systemCaption = 1;
    } else {
        MARGINS m{0, 0, 0, 0};
        ::DwmExtendFrameIntoClientArea(_hwnd, &m);
        _systemCaption = 0;
    }
}

void Window::setFullscreen(bool on) {
    if (on == _fullscreen || !_hwnd) return;
    if (on) {
        _savedMaximized = isMaximized();
        if (_savedMaximized) ::SendMessageW(_hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
        _savedStyle = static_cast<DWORD>(::GetWindowLongPtrW(_hwnd, GWL_STYLE));
        ::GetWindowRect(_hwnd, &_savedRect);
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        ::GetMonitorInfoW(::MonitorFromWindow(_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        _fullscreen = true;
        ::SetWindowLongPtrW(_hwnd, GWL_STYLE, _savedStyle & ~(WS_CAPTION | WS_THICKFRAME));
        const DWORD square = 1;   // DWMWCP_DONOTROUND
        ::DwmSetWindowAttribute(_hwnd, 33, &square, sizeof square);
        const RECT& m = mi.rcMonitor;
        ::SetWindowPos(_hwnd, nullptr, m.left, m.top, m.right - m.left, m.bottom - m.top,
                       SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        _fullscreen = false;
        ::SetWindowLongPtrW(_hwnd, GWL_STYLE, _savedStyle);
        applyCorners(_options.cornerRadius);
        ::SetWindowPos(_hwnd, nullptr, _savedRect.left, _savedRect.top, _savedRect.right - _savedRect.left,
                       _savedRect.bottom - _savedRect.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (_savedMaximized) ::SendMessageW(_hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    }
    invalidate();
}

void Window::placeImeWindowsAt(const Rect& r) {
    if (!_hwnd) return;
    HIMC imc = ::ImmGetContext(_hwnd);
    if (!imc) return;
    const float s = _renderer.dpiScale() > 0 ? _renderer.dpiScale() : 1.0f;
    const LONG x = std::lround(r.left * s), top = std::lround(r.top * s), bottom = std::lround(r.bottom * s);
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = {x, top};
    ::ImmSetCompositionWindow(imc, &cf);
    CANDIDATEFORM cand{};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_EXCLUDE;
    cand.ptCurrentPos = {x, bottom};
    cand.rcArea = {x, top, x + 1, bottom};
    ::ImmSetCandidateWindow(imc, &cand);
    LOGFONTW lf{};
    lf.lfHeight = -std::max(8L, std::lround(r.height() * s * 0.72f));
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    ::ImmSetCompositionFontW(imc, &lf);
    ::ImmReleaseContext(_hwnd, imc);
}

void Window::placeImeWindows() {
    if (!_imeCaret) return;
    Rect r;
    if (!_imeCaret(r) || r.empty()) return;
    placeImeWindowsAt(r);
}

LRESULT CALLBACK Window::proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* self = reinterpret_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->_hwnd = hwnd;
        return TRUE;
    }
    auto* self = reinterpret_cast<Window*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return ::DefWindowProcW(hwnd, message, wparam, lparam);
    return self->handle(hwnd, message, wparam, lparam);
}

LRESULT Window::handle(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_IME_STARTCOMPOSITION || message == WM_IME_COMPOSITION) {
        placeImeWindows();   // then DefWindowProc: the composition window, the result as WM_CHARs
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (message == WM_SETCURSOR) {
        if (LOWORD(lparam) == HTCLIENT) {
            const LPCWSTR cursor = _cursorProvider ? _cursorProvider() : IDC_ARROW;
            ::SetCursor(::LoadCursorW(nullptr, cursor ? cursor : IDC_ARROW));
            return TRUE;
        }
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (message == WM_KEYUP || message == WM_SYSKEYUP) {
        if (static_cast<UINT>(wparam) == _consumedVk) _consumedVk = 0;
        if (_input) _input(message, wparam, lparam);
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
        const UINT vk = static_cast<UINT>(wparam);
        const bool repeat = (lparam & (1 << 30)) != 0;
        const bool activationKey = vk == VK_RETURN || vk == VK_SPACE;
        bool handled = false;
        if (repeat && activationKey && vk == _consumedVk) {
            // Holding Enter / Space after its press was handled must not submit again or type into a field.
            handled = true;
        } else if (_input) {
            handled = _input(message, wparam, lparam);
        }
        if (activationKey && !repeat) _consumedVk = handled ? vk : 0;
        if (handled) {
            // TranslateMessage already queued this key's WM_CHAR: a handled key must not also type.
            MSG pending{};
            ::PeekMessageW(&pending, hwnd, WM_CHAR, WM_CHAR, PM_REMOVE | PM_NOYIELD);
            invalidate();
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (message == WM_SYSKEYDOWN && vk != VK_F4) return 0;   // no menu-bar beep on Alt combos
        if (message == WM_KEYDOWN && vk == VK_ESCAPE && _options.closeOnEscape) {
            if (_options.postQuitOnDestroy) ::PostQuitMessage(0);
            else ::DestroyWindow(hwnd);
            return 0;
        }
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (message == WM_UNICHAR) {
        if (wparam == UNICODE_NOCHAR) return TRUE;
        const bool handled = _input && wparam <= 0xFFFF && _input(WM_CHAR, wparam, lparam);
        if (handled) {
            invalidate();
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (message == WM_CAPTURECHANGED) {
        if (_input) _input(message, wparam, lparam);
        invalidate();
        return 0;
    }
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_DEADCHAR || message == WM_SYSCHAR) {
        if (_input) _input(message, wparam, lparam);
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (_input && _input(message, wparam, lparam)) {
        invalidate();
        ::InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    switch (message) {
        case WM_NCCALCSIZE:
            if (_options.customChrome && wparam == TRUE) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
                if (::IsZoomed(hwnd)) {
                    const UINT dpi = safeDpiForWindow(hwnd);
                    const int fx = ::GetSystemMetricsForDpi(SM_CXFRAME, dpi) +
                                   ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    const int fy = ::GetSystemMetricsForDpi(SM_CYFRAME, dpi) +
                                   ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    params->rgrc[0].left += fx;
                    params->rgrc[0].right -= fx;
                    params->rgrc[0].top += fy;
                    params->rgrc[0].bottom -= fy;
                }
                return 0;
            }
            break;

        case WM_NCHITTEST: {
            if (!_options.customChrome) break;
            if (_fullscreen) return HTCLIENT;

            RECT window{};
            ::GetWindowRect(hwnd, &window);
            const long x = GET_X_LPARAM(lparam);
            const long y = GET_Y_LPARAM(lparam);
            const UINT dpi = safeDpiForWindow(hwnd);
            const int resizeBorder =
                ::GetSystemMetricsForDpi(SM_CXFRAME, dpi) + ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            const int dragHeight = static_cast<int>(std::lround(
                static_cast<float>(_options.dragRegionHeight) * static_cast<float>(dpi) / 96.0f * _zoom));
            const int dragWidth = _options.dragRegionWidth > 0
                                      ? ::MulDiv(_options.dragRegionWidth, static_cast<int>(dpi), 96)
                                      : _options.dragRegionWidth;

            if (_options.resizable && !::IsZoomed(hwnd)) {
                const bool left = x < window.left + resizeBorder;
                const bool right = x >= window.right - resizeBorder;
                const bool top = y < window.top + resizeBorder;
                const bool bottom = y >= window.bottom - resizeBorder;
                if (top && left) return HTTOPLEFT;
                if (top && right) return HTTOPRIGHT;
                if (bottom && left) return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bottom) return HTBOTTOM;
            }

            if (_systemCaption > 0) {
                LRESULT ht = 0;
                if (::DwmDefWindowProc(hwnd, WM_NCHITTEST, 0, lparam, &ht)) return ht;
            }

            const float xDip = static_cast<float>(x - window.left) * 96.0f / static_cast<float>(dpi) / _zoom;
            const float yDip = static_cast<float>(y - window.top) * 96.0f / static_cast<float>(dpi) / _zoom;
            if (_options.resizable && _options.isMaximizeButtonHit && _options.isMaximizeButtonHit(xDip, yDip)) {
                return HTMAXBUTTON;
            }

            if (y < window.top + dragHeight) {
                const int controlsWidth = _options.captionControlsWidth > 0
                                              ? ::MulDiv(_options.captionControlsWidth, static_cast<int>(dpi), 96)
                                              : 0;
                if (controlsWidth > 0 && x >= window.right - controlsWidth) return HTCLIENT;
                if (_options.isNonCaptionHit && _options.isNonCaptionHit(xDip, yDip)) return HTCLIENT;
                if (dragWidth <= 0 || x < window.left + dragWidth) return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_NCMOUSEMOVE:
            if (wparam == HTMAXBUTTON && _systemCaption == 0 && _input) {
                POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                ::ScreenToClient(hwnd, &pt);
                _input(WM_MOUSEMOVE, 0, MAKELPARAM(pt.x, pt.y));
                invalidate();
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;

        case WM_NCLBUTTONDOWN:
            if (wparam == HTMAXBUTTON && _systemCaption == 0 && _input) {
                // The non-client window manager owns this gesture through its non-client release.
                return 0;
            }
            break;

        case WM_NCLBUTTONUP:
            if (wparam == HTMAXBUTTON && _systemCaption == 0) {
                ::ShowWindow(hwnd, ::IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            break;

        case WM_NCRBUTTONUP:
            if (wparam == HTCAPTION) {
                if (_systemMenuHandler) _systemMenuHandler(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                return 0;
            }
            break;

        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
            const UINT dpi = safeDpiForWindow(hwnd);
            const float dpiS = static_cast<float>(dpi) / 96.0f;
            const float s = dpiS * _zoom;
            MONITORINFO mi{};
            mi.cbSize = sizeof mi;
            const bool hasMonitor = ::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) != FALSE;

            if (_options.minimumClientWidthDip > 0 && _options.minimumClientHeightDip > 0) {
                LONG mw = static_cast<LONG>(std::lround(_options.minimumClientWidthDip * s));
                LONG mh = static_cast<LONG>(std::lround(_options.minimumClientHeightDip * s));
                if (hasMonitor) {
                    mw = (std::min)(mw, (std::max)(static_cast<LONG>(std::lround(_options.minimumClientWidthDip * dpiS)),
                                                   mi.rcWork.right - mi.rcWork.left));
                    mh = (std::min)(mh, (std::max)(static_cast<LONG>(std::lround(_options.minimumClientHeightDip * dpiS)),
                                                   mi.rcWork.bottom - mi.rcWork.top));
                }
                limits->ptMinTrackSize = {mw, mh};
            }
            if (_options.maximumClientWidthDip > 0 && _options.maximumClientHeightDip > 0) {
                limits->ptMaxTrackSize = {static_cast<LONG>(std::lround(_options.maximumClientWidthDip * s)),
                                          static_cast<LONG>(std::lround(_options.maximumClientHeightDip * s))};
            }
            return 0;
        }

        case WM_SIZING: {
            if (!_options.squareSizing) break;
            auto* rectangle = reinterpret_cast<RECT*>(lparam);
            const UINT dpi = safeDpiForWindow(hwnd);
            const int frameWidth = _options.customChrome ? 0 : (::GetSystemMetricsForDpi(SM_CXFRAME, dpi) * 2);
            const int frameHeight = _options.customChrome ? 0 : (::GetSystemMetricsForDpi(SM_CYFRAME, dpi) * 2);
            const int minimumClient = ::MulDiv(_options.minimumClientWidthDip, static_cast<int>(dpi), 96);
            const int maximumClient = ::MulDiv(_options.maximumClientWidthDip, static_cast<int>(dpi), 96);
            const int proposedWidth = rectangle->right - rectangle->left;
            const int proposedHeight = rectangle->bottom - rectangle->top;
            int sideClient = (std::max)(proposedWidth - frameWidth, proposedHeight - frameHeight);
            switch (wparam) {
                case WMSZ_LEFT: case WMSZ_RIGHT: sideClient = proposedWidth - frameWidth; break;
                case WMSZ_TOP: case WMSZ_BOTTOM: sideClient = proposedHeight - frameHeight; break;
                default: break;
            }
            sideClient = maximumClient > 0 ? std::clamp(sideClient, minimumClient, maximumClient)
                                           : (std::max)(sideClient, minimumClient);
            const int sideWidth = sideClient + frameWidth;
            const int sideHeight = sideClient + frameHeight;

            switch (wparam) {
                case WMSZ_LEFT:
                    rectangle->left = rectangle->right - sideWidth;
                    rectangle->bottom = rectangle->top + sideHeight;
                    break;
                case WMSZ_RIGHT:
                    rectangle->right = rectangle->left + sideWidth;
                    rectangle->bottom = rectangle->top + sideHeight;
                    break;
                case WMSZ_TOP:
                    rectangle->top = rectangle->bottom - sideHeight;
                    rectangle->right = rectangle->left + sideWidth;
                    break;
                case WMSZ_BOTTOM:
                    rectangle->bottom = rectangle->top + sideHeight;
                    rectangle->right = rectangle->left + sideWidth;
                    break;
                case WMSZ_TOPLEFT:
                    rectangle->left = rectangle->right - sideWidth;
                    rectangle->top = rectangle->bottom - sideHeight;
                    break;
                case WMSZ_TOPRIGHT:
                    rectangle->right = rectangle->left + sideWidth;
                    rectangle->top = rectangle->bottom - sideHeight;
                    break;
                case WMSZ_BOTTOMLEFT:
                    rectangle->left = rectangle->right - sideWidth;
                    rectangle->bottom = rectangle->top + sideHeight;
                    break;
                case WMSZ_BOTTOMRIGHT:
                    rectangle->right = rectangle->left + sideWidth;
                    rectangle->bottom = rectangle->top + sideHeight;
                    break;
                default: break;
            }
            return TRUE;
        }

        case WM_SIZE: {
            if (_rendererReady && wparam != SIZE_MINIMIZED) {
                resized();
                frameNow();   // synchronous live-resize paint prevents rubber-band black borders
            }
            return 0;
        }

        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            if (suggested) {
                ::SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                               suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            const float wantScale = static_cast<float>(safeDpiForWindow(hwnd)) / 96.0f * _zoom;
            if (_rendererReady && std::abs(wantScale - _renderer.dpiScale()) > 1e-4f) {
                resized();
            }
            if (_backdropOn) checkFrame();
            return 0;
        }

        case WM_SHOWWINDOW:
            if (wparam) {
                setCloaked(cloakedNow(hwnd));
                if (lparam == 0 && _rendererReady && !_renderer.hasSwapChain() && !isMinimized()) frameNow();
            }
            break;

        case WM_WINDOWPOSCHANGED: {
            const auto* wp = reinterpret_cast<const WINDOWPOS*>(lparam);
            if (wp && (wp->flags & SWP_HIDEWINDOW) && _renderer.hasSwapChain()) {
                _renderer.releaseTarget();
            } else if (wp && !(wp->flags & SWP_HIDEWINDOW)) {
                setOccluded(false);
            }
            break;
        }

        case WM_WTSSESSION_CHANGE:
            if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
                const bool locked = (wparam == WTS_SESSION_LOCK);
                if (locked != g_sessionLocked) {
                    g_sessionLocked = locked;
                    visibilityChanged();
                }
            }
            break;

        case WM_POWERBROADCAST:
            if (wparam == PBT_POWERSETTINGCHANGE) {
                const auto* ps = reinterpret_cast<const POWERBROADCAST_SETTING*>(lparam);
                if (ps && ps->PowerSetting == GUID_CONSOLE_DISPLAY_STATE && ps->DataLength >= sizeof(DWORD)) {
                    DWORD state = 1;
                    std::memcpy(&state, ps->Data, sizeof state);
                    if (const bool off = (state == 0); off != g_displayOff) {
                        g_displayOff = off;
                        visibilityChanged();
                    }
                }
                return TRUE;
            }
            break;

        case WM_SETTINGCHANGE:
            if (_settingChangeHook) _settingChangeHook();
            if (_backdropWanted) updateBackdrop();
            break;

        case WM_ACTIVATE:
            _active = (LOWORD(wparam) != WA_INACTIVE);
            if (_active) {
                setOccluded(false);
                if (_backdropOn) checkFrame();
            } else {
                _consumedVk = 0;   // its key-up goes to another window
                _coverCheckAt = (std::min)(_coverCheckAt, realNowMs() + kCoverCheckMs / 4.0);
            }
            invalidate();
            break;

        case WM_TIMER:
            if (wparam == kFrameGuardTimerId) {
                checkFrame();
                return 0;
            }
            break;

        case WM_PAINT: {
            PAINTSTRUCT paint{};
            ::BeginPaint(hwnd, &paint);
            ::EndPaint(hwnd, &paint);
            if (userCanSee()) frameNow();
            else ::ValidateRect(hwnd, nullptr);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE) {
                if (_options.closeOnEscape) {
                    if (_options.postQuitOnDestroy) ::PostQuitMessage(0);
                    else ::DestroyWindow(hwnd);
                }
                return 0;
            }
            break;

        case WM_DESTROY:
            if (_options.postQuitOnDestroy) ::PostQuitMessage(0);
            return 0;

        case WM_NCDESTROY:
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (_hwnd == hwnd) _hwnd = nullptr;
            return ::DefWindowProcW(hwnd, message, wparam, lparam);

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, message, wparam, lparam);
}

} // namespace ot::gfx
