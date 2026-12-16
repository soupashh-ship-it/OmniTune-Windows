// Frameless, per-monitor-DPI-aware Win32 window hosting the Direct2D renderer:
// - WS_OVERLAPPEDWINDOW + WS_EX_NOREDIRECTIONBITMAP with proper maximized WM_NCCALCSIZE inset
// - Snap Layouts (HTMAXBUTTON), DWM corners/colors, optional Windows 11 Mica composition backdrop
// - Waitable DXGI flip-model MsgWaitForMultipleObjectsEx message loop with occlusion, lock, cloak &
//   display-off gating and exponential GPU failure retry backoff.
#pragma once

#include "gfx/Corners.h"
#include "gfx/Renderer.h"

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>

namespace ot::gfx {

struct WindowOptions {
    int dragRegionHeight = 34;
    int dragRegionWidth = -1;
    int captionControlsWidth = 0;
    std::function<bool(float xDip, float yDip)> isNonCaptionHit;
    std::function<bool(float xDip, float yDip)> isMaximizeButtonHit;
    bool resizable = true;
    bool postQuitOnDestroy = true;
    bool closeOnEscape = true;
    bool alwaysOnTop = false;
    bool scaleInitialSizeForDpi = false;
    bool centerAndFitToWorkArea = false;
    bool customChrome = true;
    bool backdrop = false;
    int cornerRadius = 2;
    int minimumClientWidthDip = 0;
    int minimumClientHeightDip = 0;
    int maximumClientWidthDip = 0;
    int maximumClientHeightDip = 0;
    bool squareSizing = false;
    Renderer* shareResourcesFrom = nullptr;
};

class Window {
public:
    enum class BackdropAvailability { Available, NeedsWindows11, TransparencyOff, HighContrast };

    using PaintFn = std::function<void(Renderer&)>;
    using InputFn = std::function<bool(UINT, WPARAM, LPARAM)>;
    using ImeCaretFn = std::function<bool(Rect&)>;
    using CursorFn = std::function<LPCWSTR()>;
    // Optional periodic maintenance hook invoked when nextWakeMs is due; returns next due qpcMs (or 1e300).
    using WakeHookFn = std::function<double(double nowMs)>;
    using SettingChangeFn = std::function<void()>;
    using SystemMenuFn = std::function<void(int screenX, int screenY)>;

    ~Window();

    bool create(std::wstring title, int width, int height, WindowOptions options = {});
    void setPaint(PaintFn paint) { _paint = std::move(paint); }
    void setInput(InputFn input) { _input = std::move(input); }
    void setImeCaretRect(ImeCaretFn fn) { _imeCaret = std::move(fn); }
    void setCursorProvider(CursorFn fn) { _cursorProvider = std::move(fn); }
    void setWakeHook(WakeHookFn hook) { _wakeHook = std::move(hook); }
    void setSettingChangeHook(SettingChangeFn hook) { _settingChangeHook = std::move(hook); }
    void setSystemMenuHandler(SystemMenuFn handler) { _systemMenuHandler = std::move(handler); }
    void show();
    void closeNow();

    // Runs waitable vsync + MsgWaitForMultipleObjectsEx loop with 0% idle wakeups until exit.
    int run();

    // Paints one frame immediately (used by --screenshot, --perf, --bench-ui, and SetupWizard captures).
    bool paintOnce(bool capture = false, const fs::path& captureFile = {});

    void invalidate();
    void invalidateAfter(double ms);
    void setAnimating(bool on);

    bool needsFrame() const;
    double nextWakeMs() const;
    bool render();
    void frameNow();
    int failedFrames() const { return _failedFrames; }

    bool isShown() const;
    bool isActive() const { return _active; }
    bool isMaximized() const;
    bool isMinimized() const;
    void placeImeWindows();
    bool userCanSee() const;
    bool coveredByOthers() const;

    void setFullscreen(bool on);
    bool isFullscreen() const { return _fullscreen; }
    void applyCorners(int cornerSetting);
    float cornerRadius() const { return corners::dwmRadius(_options.cornerRadius); }
    void setDarkFrame(bool dark);
    void setBackdrop(bool on);
    bool backdropActive() const { return _backdropOn; }
    static BackdropAvailability backdropAvailability();
    void setZoom(float zoom);
    float zoom() const { return _zoom; }

    HWND hwnd() const { return _hwnd; }
    Renderer& renderer() { return _renderer; }
    HANDLE frameWaitable() const { return _renderer.frameLatencyWaitable(); }

    double hwndReadyMs() const { return _hwndReadyMs; }
    static double processStartMs();

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    static void CALLBACK cloakEventHook(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                        DWORD thread, DWORD time);
    LRESULT handle(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    void ensureRendererSize();
    void updateBackdrop();
    void setDwmBackdrop(bool on);
    void checkFrame();
    void setCloaked(bool on);
    void setOccluded(bool on);
    void visibilityChanged();
    void resized();
    void placeImeWindowsAt(const Rect& r);
    bool paintFrame(bool capture = false, const fs::path& captureFile = {});

    HWND _hwnd = nullptr;
    Renderer _renderer;
    PaintFn _paint;
    InputFn _input;
    ImeCaretFn _imeCaret;
    CursorFn _cursorProvider;
    WakeHookFn _wakeHook;
    SystemMenuFn _systemMenuHandler;
    SettingChangeFn _settingChangeHook;
    double _hwndReadyMs = 0.0;
    bool _rendererReady = false;
    WindowOptions _options;

    bool _dirty = true;
    bool _animating = false;
    bool _explicitAnimating = false;
    bool _active = true;
    UINT _consumedVk = 0;
    bool _fullscreen = false;
    bool _savedMaximized = false;
    DWORD _savedStyle = 0;
    RECT _savedRect{};
    bool _backdropWanted = false;
    bool _backdropOn = false;
    bool _dwmOffPending = false;
    int _systemCaption = 0;
    float _zoom = 1.0f;
    bool _darkFrame = true;

    bool _sessionNotify = false;
    HPOWERNOTIFY _displayNotify = nullptr;
    bool _cloaked = false;
    bool _occluded = false;
    double _coverCheckAt = 0.0;
    double _wakeAt = 1e300;
    double _lastFrameAt = 0.0;
    double _periodMs = 1000.0 / 60.0;
    int _failedFrames = 0;
    double _retryAt = 0.0;
};

} // namespace ot::gfx
