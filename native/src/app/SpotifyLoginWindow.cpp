#include "app/SpotifyLoginWindow.h"

#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <wrl.h>
// <wrl.h> must precede <WebView2.h>.
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ot::app {
namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kClassName[] = L"OmniTune.SpotifyLoginWindow";
constexpr wchar_t kStartUrl[] = L"https://accounts.spotify.com/en/login?continue=https%3A%2F%2Fopen.spotify.com%2F";
constexpr wchar_t kCookieUrl[] = L"https://open.spotify.com";
constexpr UINT kCloseAfterCapture = WM_APP + 0x61;

std::string takeUtf8(LPWSTR text, bool wipeSource = false) {
    if (!text) return {};
    const size_t wideLen = ::wcslen(text);
    const int length = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, nullptr, 0, nullptr, nullptr);
    std::string result;
    if (length > 0) {
        result.resize(static_cast<size_t>(length));
        ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, result.data(), length, nullptr, nullptr);
        if (!result.empty() && result.back() == '\0') result.pop_back();
    }
    if (wipeSource && wideLen > 0) ::SecureZeroMemory(text, wideLen * sizeof(wchar_t));
    ::CoTaskMemFree(text);
    return result;
}

bool isHttpsUrl(const wchar_t* uri) {
    if (!uri) return false;
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256]{}, user[256]{}, password[256]{};
    parts.lpszHostName = host; parts.dwHostNameLength = 255;
    parts.lpszUserName = user; parts.dwUserNameLength = 255;
    parts.lpszPassword = password; parts.dwPasswordLength = 255;
    return ::WinHttpCrackUrl(uri, 0, 0, &parts) && parts.nScheme == INTERNET_SCHEME_HTTPS &&
           parts.dwUserNameLength == 0 && parts.dwPasswordLength == 0 && parts.dwHostNameLength > 0;
}

bool isVerifiedSpotifyCookieDomain(std::string_view domain) {
    std::string d(domain);
    std::transform(d.begin(), d.end(), d.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return d == "open.spotify.com" || d == ".spotify.com" || d == "spotify.com";
}

void wipeString(std::string& s) {
    if (!s.empty()) ::SecureZeroMemory(s.data(), s.size());
    s.clear();
}

bool allowedSpotifyOrigin(const wchar_t* uri, bool& webUrl) {
    webUrl = false;
    if (!uri) return false;
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256]{}, user[256]{}, password[256]{};
    parts.lpszHostName = host; parts.dwHostNameLength = 255;
    parts.lpszUserName = user; parts.dwUserNameLength = 255;
    parts.lpszPassword = password; parts.dwPasswordLength = 255;
    if (!::WinHttpCrackUrl(uri, 0, 0, &parts) || parts.dwUserNameLength || parts.dwPasswordLength) return false;
    webUrl = parts.nScheme == INTERNET_SCHEME_HTTP || parts.nScheme == INTERNET_SCHEME_HTTPS;
    if (!webUrl || parts.nScheme != INTERNET_SCHEME_HTTPS || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT) return false;
    const std::wstring_view name(host, parts.dwHostNameLength);
    return _wcsicmp(std::wstring(name).c_str(), L"accounts.spotify.com") == 0 ||
           _wcsicmp(std::wstring(name).c_str(), L"open.spotify.com") == 0;
}

class Impl : public std::enable_shared_from_this<Impl> {
public:
    Impl(HWND parent, std::wstring userDataDirectory, std::function<void(std::string)> onComplete)
        : parent_(parent), userDataDirectory_(std::move(userDataDirectory)), onComplete_(std::move(onComplete)) {}

    static std::mutex& registryMutex() {
        static auto* m = new std::mutex();
        return *m;
    }

    static std::vector<std::weak_ptr<Impl>>& activeWindows() {
        static auto* list = new std::vector<std::weak_ptr<Impl>>();
        return *list;
    }

    static void open(HWND parent, std::wstring userDataDirectory, std::function<void(std::string)> onComplete) {
        std::shared_ptr<Impl> self;
        const auto fallback = onComplete;
        try {
            self = std::make_shared<Impl>(parent, std::move(userDataDirectory), std::move(onComplete));
            {
                std::lock_guard lock(registryMutex());
                std::erase_if(activeWindows(), [](const std::weak_ptr<Impl>& w) { return w.expired(); });
                activeWindows().push_back(self);
            }
            std::thread([self] { self->run(); }).detach();
        } catch (...) {
            if (self) {
                std::lock_guard lock(registryMutex());
                std::erase_if(activeWindows(), [&](const std::weak_ptr<Impl>& w) {
                    const auto sp = w.lock();
                    return !sp || sp == self;
                });
            }
            if (fallback) fallback({});
        }
    }

    static void closeAllActive() {
        std::vector<std::shared_ptr<Impl>> snapshot;
        {
            std::lock_guard lock(registryMutex());
            for (const auto& weak : activeWindows()) {
                if (auto sp = weak.lock()) snapshot.push_back(std::move(sp));
            }
        }
        for (const auto& inst : snapshot) {
            inst->requestShutdownClose();
        }
        for (const auto& inst : snapshot) {
            inst->waitDone(std::chrono::milliseconds(2000));
        }
    }

    ~Impl() { wipeString(cookie_); }

private:
    void requestShutdownClose() {
        shutdownRequested_.store(true, std::memory_order_release);
        HWND hwnd = nullptr;
        {
            std::lock_guard lock(stateMutex_);
            hwnd = hwnd_;
        }
        if (hwnd && ::IsWindow(hwnd)) {
            ::PostMessageW(hwnd, kCloseAfterCapture, 0, 0);
        }
    }

    void waitDone(std::chrono::milliseconds timeout) {
        std::unique_lock lock(stateMutex_);
        doneCv_.wait_for(lock, timeout, [&] { return threadDone_; });
    }

    void markDone() {
        {
            std::lock_guard lock(stateMutex_);
            threadDone_ = true;
            hwnd_ = nullptr;
        }
        doneCv_.notify_all();
        std::lock_guard lock(registryMutex());
        std::erase_if(activeWindows(), [this](const std::weak_ptr<Impl>& w) {
            const auto sp = w.lock();
            return !sp || sp.get() == this;
        });
    }

    void run() {
        const HRESULT apartment = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(apartment)) {
            closeAndComplete({});
            markDone();
            return;
        }
        const HRESULT initResult = ::CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
                                                           RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE, nullptr);
        (void)initResult; // S_FALSE/RPC_E_TOO_LATE are normal when another COM client initialized security first.
        if (!shutdownRequested_.load(std::memory_order_acquire) && createWindow()) {
            MSG message{};
            while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
        } else {
            closeAndComplete({});
        }
        ::CoUninitialize();
        markDone();
    }

    bool createWindow() {
        static const ATOM atom = [] {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = &Impl::windowProc;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
            wc.lpszClassName = kClassName;
            wc.hIcon = ::LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
            return ::RegisterClassExW(&wc);
        }();
        if (!atom && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        RECT anchor{};
        const bool parentAlive = parent_ && ::IsWindow(parent_);
        if (!parentAlive || !::GetWindowRect(parent_, &anchor)) ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &anchor, 0);
        RECT bounds{0, 0, 560, 780};
        constexpr DWORD style = WS_OVERLAPPEDWINDOW;
        ::AdjustWindowRectEx(&bounds, style, FALSE, 0);
        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;
        const int x = anchor.left + ((anchor.right - anchor.left) - width) / 2;
        const int y = anchor.top + ((anchor.bottom - anchor.top) - height) / 2;
        // Avoid cross-thread window ownership (AttachThreadInput risks deadlock during shutdown waits).
        HWND created = ::CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"Connect to Spotify", style, x, y, width,
                                         height, nullptr, nullptr, ::GetModuleHandleW(nullptr),
                                         this);
        {
            std::lock_guard lock(stateMutex_);
            hwnd_ = created;
        }
        if (!created) return false;
        if (shutdownRequested_.load(std::memory_order_acquire)) {
            ::PostMessageW(created, kCloseAfterCapture, 0, 0);
            return true;
        }

        std::error_code ec;
        std::filesystem::create_directories(userDataDirectory_, ec);
        ::ShowWindow(created, SW_SHOWNORMAL);
        ::UpdateWindow(created);
        createWebView();
        return true;
    }

    void createWebView() {
        ComPtr<CoreWebView2EnvironmentOptions> options;
        const auto self = shared_from_this();
        const HRESULT hr = ::CreateCoreWebView2EnvironmentWithOptions(
            nullptr, userDataDirectory_.c_str(), options.Get(),
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [self](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                    if (FAILED(result) || !environment) {
                        self->finish({});
                        return S_OK;
                    }
                    self->environment_ = environment;
                    const HRESULT createResult = environment->CreateCoreWebView2Controller(
                        self->hwnd_, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                                         [self](HRESULT controllerResult,
                                                ICoreWebView2Controller* controller) -> HRESULT {
                                             return self->onController(controllerResult, controller);
                                         })
                                         .Get());
                    if (FAILED(createResult)) self->finish({});
                    return S_OK;
                })
                .Get());
        if (FAILED(hr)) finish({});
    }

    HRESULT onController(HRESULT result, ICoreWebView2Controller* controller) {
        if (FAILED(result) || !controller) {
            finish({});
            return S_OK;
        }
        controller_ = controller;
        resizeWebView();
        if (FAILED(controller_->get_CoreWebView2(&webview_)) || !webview_) {
            finish({});
            return S_OK;
        }

        const auto self = shared_from_this();
        HRESULT addResult = webview_->add_NavigationCompleted(
            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [self](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                    self->pollCookie();
                    return S_OK;
                })
                .Get(),
            &navigationToken_);
        if (FAILED(addResult)) {
            finish({});
            return S_OK;
        }
        addResult = webview_->add_NewWindowRequested(
            Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [self](ICoreWebView2* sender, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                    LPWSTR uri = nullptr;
                    args->get_Uri(&uri);
                    BOOL userInitiated = FALSE;
                    args->get_IsUserInitiated(&userInitiated);
                    args->put_Handled(TRUE);
                    bool webUrl = false;
                    if (userInitiated) {
                        if (allowedSpotifyOrigin(uri, webUrl)) sender->Navigate(uri);
                        else if (isHttpsUrl(uri)) ::ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    if (uri) ::CoTaskMemFree(uri);
                    return S_OK;
                })
                .Get(),
            &newWindowToken_);
        if (FAILED(addResult)) {
            finish({});
            return S_OK;
        }
        webview_->Navigate(kStartUrl);
        return S_OK;
    }

    void pollCookie() {
        ComPtr<ICoreWebView2_2> webview2;
        if (FAILED(webview_.As(&webview2)) || !webview2) return;
        ComPtr<ICoreWebView2CookieManager> manager;
        if (FAILED(webview2->get_CookieManager(&manager)) || !manager) return;
        const auto self = shared_from_this();
        manager->GetCookies(kCookieUrl,
                            Callback<ICoreWebView2GetCookiesCompletedHandler>(
                                [self](HRESULT result, ICoreWebView2CookieList* cookies) -> HRESULT {
                                    if (FAILED(result) || !cookies || self->finished_) return S_OK;
                                    UINT count = 0;
                                    cookies->get_Count(&count);
                                    for (UINT i = 0; i < count; ++i) {
                                        ComPtr<ICoreWebView2Cookie> cookie;
                                        if (FAILED(cookies->GetValueAtIndex(i, &cookie)) || !cookie) continue;
                                        LPWSTR name = nullptr;
                                        cookie->get_Name(&name);
                                        const std::string cookieName = takeUtf8(name);
                                        if (cookieName != "sp_dc") continue;
                                        LPWSTR domain = nullptr;
                                        cookie->get_Domain(&domain);
                                        const std::string cookieDomain = takeUtf8(domain);
                                        BOOL isSecure = FALSE;
                                        cookie->get_IsSecure(&isSecure);
                                        if (!isSecure || !isVerifiedSpotifyCookieDomain(cookieDomain)) continue;
                                        LPWSTR value = nullptr;
                                        cookie->get_Value(&value);
                                        std::string cookieValue = takeUtf8(value, true);
                                        if (!cookieValue.empty()) self->finish(std::move(cookieValue));
                                        wipeString(cookieValue);
                                        break;
                                    }
                                    return S_OK;
                                })
                                .Get());
    }

    void resizeWebView() {
        if (!controller_ || !hwnd_) return;
        RECT bounds{};
        ::GetClientRect(hwnd_, &bounds);
        controller_->put_Bounds(bounds);
    }

    void finish(std::string cookie) {
        if (finished_) return;
        finished_ = true;
        cookie_ = std::move(cookie);
        HWND hwnd = nullptr;
        {
            std::lock_guard lock(stateMutex_);
            hwnd = hwnd_;
        }
        if (hwnd && ::IsWindow(hwnd)) {
            ::PostMessageW(hwnd, kCloseAfterCapture, 0, 0);
        } else {
            closeAndComplete({});
        }
    }

    void closeAndComplete(std::string cookie) {
        finished_ = true;
        if (navigationToken_.value && webview_) webview_->remove_NavigationCompleted(navigationToken_);
        if (newWindowToken_.value && webview_) webview_->remove_NewWindowRequested(newWindowToken_);
        if (controller_) controller_->Close();
        controller_.Reset();
        webview_.Reset();
        environment_.Reset();
        HWND closing = nullptr;
        {
            std::lock_guard lock(stateMutex_);
            closing = hwnd_;
            hwnd_ = nullptr;
        }
        if (closing && ::IsWindow(closing)) {
            ::SetWindowLongPtrW(closing, GWLP_USERDATA, 0);
            ::DestroyWindow(closing);
        }
        if (parent_ && ::IsWindow(parent_)) {
            ::SetForegroundWindow(parent_);
        }
        std::error_code ec;
        std::filesystem::remove_all(userDataDirectory_, ec);
        auto callback = std::move(onComplete_);
        if (callback) callback(std::move(cookie));
        wipeString(cookie);
        wipeString(cookie_);
        ::PostQuitMessage(0);
    }

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<Impl*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            if (message == WM_SIZE) {
                self->resizeWebView();
                return 0;
            }
            if (message == WM_CLOSE) {
                self->finish({});
                return 0;
            }
            if (message == WM_DESTROY) {
                {
                    std::lock_guard lock(self->stateMutex_);
                    self->hwnd_ = nullptr;
                }
                ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                if (!self->finished_) {
                    self->finished_ = true;
                    auto callback = std::move(self->onComplete_);
                    if (callback) callback({});
                }
                ::PostQuitMessage(0);
                return 0;
            }
            if (message == kCloseAfterCapture) {
                self->closeAndComplete(std::move(self->cookie_));
                return 0;
            }
        }
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    }

    std::mutex stateMutex_;
    std::condition_variable doneCv_;
    std::atomic<bool> shutdownRequested_{false};
    bool threadDone_ = false;
    HWND parent_ = nullptr;
    HWND hwnd_ = nullptr;
    std::wstring userDataDirectory_;
    std::function<void(std::string)> onComplete_;
    ComPtr<ICoreWebView2Environment> environment_;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2> webview_;
    EventRegistrationToken navigationToken_{};
    EventRegistrationToken newWindowToken_{};
    std::string cookie_;
    bool finished_ = false;
};

} // namespace

void SpotifyLoginWindow::open(HWND parent, std::wstring userDataDirectory,
                              std::function<void(std::string)> onComplete) {
    Impl::open(parent, std::move(userDataDirectory), std::move(onComplete));
}

void SpotifyLoginWindow::closeActive() {
    Impl::closeAllActive();
}

} // namespace ot::app
