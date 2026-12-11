#include "gfx/Window.h"

#include <dwmapi.h>
#include <windowsx.h>

namespace ot::gfx {

namespace {

constexpr wchar_t kWindowClass[] = L"OmniTune.MainWindow";
constexpr int kResizeBorder = 6;
constexpr int kTitleBarHeight = 34;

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

bool Window::create(std::wstring title, int width, int height) {
    processStartMs();   // anchor the cold-start clock before any window work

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
    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
    ::AdjustWindowRectExForDpi(&rect, style, FALSE, 0, ::GetDpiForSystem());

    _hwnd = ::CreateWindowExW(0, kWindowClass, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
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
    _rendererReady = _renderer.initialize(_hwnd, client.right - client.left, client.bottom - client.top, dpiScale);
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
            const bool left = x < window.left + kResizeBorder;
            const bool right = x >= window.right - kResizeBorder;
            const bool top = y < window.top + kResizeBorder;
            const bool bottom = y >= window.bottom - kResizeBorder;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            if (y < window.top + kTitleBarHeight) return HTCAPTION;   // drag anywhere on the custom title bar
            return HTCLIENT;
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
            RECT client{};
            ::GetClientRect(hwnd, &client);
            _renderer.setDpiScale(static_cast<float>(::GetDpiForWindow(hwnd)) / 96.0f);
            _renderer.resize(client.right, client.bottom);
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
                ::PostQuitMessage(0);
                return 0;
            }
            break;

        case WM_DESTROY:
            ::PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, message, wparam, lparam);
}

} // namespace ot::gfx
