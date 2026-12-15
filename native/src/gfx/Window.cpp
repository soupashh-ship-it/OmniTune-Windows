#include "gfx/Window.h"

#include <dwmapi.h>
#include <windowsx.h>

namespace ot::gfx {

namespace {

constexpr wchar_t kWindowClass[] = L"OmniTune.MainWindow";
constexpr int kResizeBorder = 6;

double g_processStartMs = 0.0;

double nowMs() {
    LARGE_INTEGER frequency{};
    LARGE_INTEGER counter{};
    ::QueryPerformanceFrequency(&frequency);
    ::QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

} // namespace

double Window::processStartMs() {
    if (g_processStartMs == 0.0) g_processStartMs = nowMs();
    return g_processStartMs;
}

Window::~Window() {
    _renderer.shutdown();
    if (_hwnd) ::DestroyWindow(_hwnd);
}

bool Window::create(std::wstring title, int width, int height, WindowOptions options) {
    processStartMs();   // anchor the cold-start clock before any window work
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

    RECT rect{0, 0, width, height};
    // Frameless: no WS_CAPTION / WS_BORDER, but keep the resize frame so user resizing and snapping still work.
    const DWORD style = WS_POPUP | WS_SYSMENU |
                        (options.resizable ? WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX : 0);
    const UINT dpi = ::GetDpiForSystem();
    if (options.scaleInitialSizeForDpi) {
        width = ::MulDiv(width, static_cast<int>(dpi), 96);
        height = ::MulDiv(height, static_cast<int>(dpi), 96);
        rect = {0, 0, width, height};
    }
    ::AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);

    const DWORD exStyle = options.alwaysOnTop ? WS_EX_TOPMOST : 0;
    _hwnd = ::CreateWindowExW(exStyle, kWindowClass, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                              rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, this);
    if (!_hwnd) return false;

    // Rounded corners + dark frame on Windows 11 (harmless no-ops on Windows 10).
    const DWORD round = 2;   // DWMWCP_ROUND
    ::DwmSetWindowAttribute(_hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
    const BOOL dark = TRUE;
    ::DwmSetWindowAttribute(_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);

    RECT client{};
    ::GetClientRect(_hwnd, &client);
    const float dpiScale = static_cast<float>(::GetDpiForWindow(_hwnd)) / 96.0f;
    _rendererReady = _options.shareResourcesFrom
                         ? _renderer.initializeShared(_hwnd, client.right - client.left, client.bottom - client.top,
                                                      dpiScale, *_options.shareResourcesFrom)
                         : _renderer.initialize(_hwnd, client.right - client.left, client.bottom - client.top, dpiScale);
    return _rendererReady;
}

void Window::show() {
    if (!_hwnd) return;
    ::ShowWindow(_hwnd, SW_SHOWNORMAL);
    ::UpdateWindow(_hwnd);
    _hwndReadyMs = nowMs() - processStartMs();
}

void Window::closeNow() {
    if (_hwnd) ::DestroyWindow(_hwnd);
}

bool Window::paintOnce(bool capture, const fs::path& captureFile) {
    if (!_rendererReady || !_paint) return false;
    ensureRendererSize();
    if (capture) _renderer.savePng(captureFile);

    if (!_renderer.beginFrame()) return false;
    _paint(_renderer);
    _renderer.endFrame(true);
    return !capture || _renderer.captureSucceeded();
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

int Window::run() {
    MSG message{};
    while (::GetMessageW(&message, nullptr, 0, 0)) {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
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
    if (_input && _input(message, wparam, lparam)) {
        ::InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    switch (message) {
        case WM_NCCALCSIZE:
            // The client area covers the whole window: that is what makes the frame invisible.
            if (wparam == TRUE) return 0;
            break;

        case WM_NCHITTEST: {
            RECT window{};
            ::GetWindowRect(hwnd, &window);
            const long x = GET_X_LPARAM(lparam);
            const long y = GET_Y_LPARAM(lparam);
            const int dpi = static_cast<int>(::GetDpiForWindow(hwnd));
            const int resizeBorder = ::MulDiv(kResizeBorder, dpi, 96);
            const int dragHeight = ::MulDiv(_options.dragRegionHeight, dpi, 96);
            const int dragWidth = _options.dragRegionWidth > 0
                                      ? ::MulDiv(_options.dragRegionWidth, dpi, 96)
                                      : _options.dragRegionWidth;
            const bool left = x < window.left + resizeBorder;
            const bool right = x >= window.right - resizeBorder;
            const bool top = y < window.top + resizeBorder;
            const bool bottom = y >= window.bottom - resizeBorder;
            if (_options.resizable && !::IsZoomed(hwnd)) {
                if (top && left) return HTTOPLEFT;
                if (top && right) return HTTOPRIGHT;
                if (bottom && left) return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bottom) return HTBOTTOM;
            }
            if (y < window.top + dragHeight) {
                const int controlsWidth = _options.captionControlsWidth > 0
                                              ? ::MulDiv(_options.captionControlsWidth, dpi, 96)
                                              : 0;
                if (controlsWidth > 0 && x >= window.right - controlsWidth) return HTCLIENT;
                if (_options.isNonCaptionHit) {
                    const float xDip = static_cast<float>(x - window.left) * 96.0f / static_cast<float>(dpi);
                    const float yDip = static_cast<float>(y - window.top) * 96.0f / static_cast<float>(dpi);
                    if (_options.isNonCaptionHit(xDip, yDip)) return HTCLIENT;
                }
                if (dragWidth <= 0 || x < window.left + dragWidth) return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
            const UINT dpi = ::GetDpiForWindow(hwnd);
            const auto outerSize = [&](int widthDip, int heightDip) {
                RECT rect{0, 0, ::MulDiv(widthDip, static_cast<int>(dpi), 96),
                          ::MulDiv(heightDip, static_cast<int>(dpi), 96)};
                const DWORD style = static_cast<DWORD>(::GetWindowLongPtrW(hwnd, GWL_STYLE));
                const DWORD exStyle = static_cast<DWORD>(::GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
                ::AdjustWindowRectExForDpi(&rect, style, FALSE, exStyle, dpi);
                return POINT{rect.right - rect.left, rect.bottom - rect.top};
            };
            if (_options.minimumClientWidthDip > 0 && _options.minimumClientHeightDip > 0) {
                const POINT minimum = outerSize(_options.minimumClientWidthDip,
                                                _options.minimumClientHeightDip);
                limits->ptMinTrackSize.x = minimum.x;
                limits->ptMinTrackSize.y = minimum.y;
            }
            if (_options.maximumClientWidthDip > 0 && _options.maximumClientHeightDip > 0) {
                const POINT maximum = outerSize(_options.maximumClientWidthDip,
                                                _options.maximumClientHeightDip);
                limits->ptMaxTrackSize.x = maximum.x;
                limits->ptMaxTrackSize.y = maximum.y;
            }
            return 0;
        }

        case WM_SIZING: {
            if (!_options.squareSizing) break;
            auto* rectangle = reinterpret_cast<RECT*>(lparam);
            const UINT dpi = ::GetDpiForWindow(hwnd);
            RECT frame{0, 0, 1, 1};
            const DWORD style = static_cast<DWORD>(::GetWindowLongPtrW(hwnd, GWL_STYLE));
            const DWORD exStyle = static_cast<DWORD>(::GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            ::AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, dpi);
            const int frameWidth = (frame.right - frame.left) - 1;
            const int frameHeight = (frame.bottom - frame.top) - 1;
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
            const int width = LOWORD(lparam);
            const int height = HIWORD(lparam);
            if (width > 0 && height > 0 && _rendererReady && wparam != SIZE_MINIMIZED) {
                _renderer.setDpiScale(static_cast<float>(::GetDpiForWindow(hwnd)) / 96.0f);
                _renderer.resize(width, height);
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            if (suggested) ::SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                                          suggested->right - suggested->left, suggested->bottom - suggested->top,
                                          SWP_NOZORDER | SWP_NOACTIVATE);
            if (_rendererReady) {
                RECT client{};
                ::GetClientRect(hwnd, &client);
                _renderer.setDpiScale(static_cast<float>(::GetDpiForWindow(hwnd)) / 96.0f);
                if (client.right > 0 && client.bottom > 0 &&
                    (client.right != _renderer.width() || client.bottom != _renderer.height())) {
                    _renderer.resize(client.right, client.bottom);
                }
            }
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT paint{};
            ::BeginPaint(hwnd, &paint);
            ::EndPaint(hwnd, &paint);
            if (_rendererReady && _paint) {
                ensureRendererSize();
                if (_renderer.beginFrame()) {
                    _paint(_renderer);
                    _renderer.endFrame(true);
                }
            }
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;   // the swapchain owns every pixel

        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE) {
                if (_options.postQuitOnDestroy) {
                    ::PostQuitMessage(0);
                } else if (_options.closeOnEscape) {
                    ::DestroyWindow(hwnd);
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
