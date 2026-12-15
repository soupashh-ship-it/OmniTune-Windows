// Frameless, per-monitor-DPI-aware Win32 window hosting the Direct2D renderer. Custom hit testing gives the resize
// borders a frameless window otherwise loses; WM_NCCALCSIZE is removed so the client area is the whole window.
#pragma once

#include "gfx/Renderer.h"

#include <functional>
#include <string>
#include <windows.h>

namespace ot::gfx {

struct WindowOptions {
    int dragRegionHeight = 34;
    int dragRegionWidth = -1;
    int captionControlsWidth = 0;
    std::function<bool(float xDip, float yDip)> isNonCaptionHit;
    bool resizable = true;
    bool postQuitOnDestroy = true;
    bool closeOnEscape = true;
    bool alwaysOnTop = false;
    bool scaleInitialSizeForDpi = false;
    int minimumClientWidthDip = 0;
    int minimumClientHeightDip = 0;
    int maximumClientWidthDip = 0;
    int maximumClientHeightDip = 0;
    bool squareSizing = false;
    Renderer* shareResourcesFrom = nullptr;
};

class Window {
public:
    using PaintFn = std::function<void(Renderer&)>;
    using InputFn = std::function<bool(UINT, WPARAM, LPARAM)>;

    ~Window();

    bool create(std::wstring title, int width, int height, WindowOptions options = {});
    void setPaint(PaintFn paint) { _paint = std::move(paint); }
    void setInput(InputFn input) { _input = std::move(input); }
    void show();
    void closeNow();

    // Runs until the window closes. Returns the process exit code.
    int run();

    // Paints one frame immediately (used by --screenshot and --perf).
    bool paintOnce(bool capture = false, const fs::path& captureFile = {});

    HWND hwnd() const { return _hwnd; }
    Renderer& renderer() { return _renderer; }

    // Milliseconds from process start to the first ShowWindow (the cold-start metric).
    double hwndReadyMs() const { return _hwndReadyMs; }
    static double processStartMs();

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handle(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    void ensureRendererSize();

    HWND _hwnd = nullptr;
    Renderer _renderer;
    PaintFn _paint;
    InputFn _input;
    double _hwndReadyMs = 0.0;
    bool _rendererReady = false;
    WindowOptions _options;
};

} // namespace ot::gfx
