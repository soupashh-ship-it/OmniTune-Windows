// System tray icon & native popup context menu with TaskbarCreated recovery and theme-aware menu/icon support.
#include "winshell/Tray.h"

#include "winshell/WinShell.h"

#include <shellapi.h>
#include <windowsx.h>

#include <utility>

namespace ot::winshell {
namespace {

constexpr wchar_t kClassName[] = L"OmniTune.TrayWindow";
constexpr UINT kCallback = WM_APP + 0x54;
constexpr UINT kIconId = 1;
enum : UINT { kCmdPlay = 1, kCmdNext, kCmdPrev, kCmdMini, kCmdPrivateSession, kCmdShow, kCmdQuit };

void applyMenuTheme(bool dark) {
    HMODULE ux = ::LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(
        reinterpret_cast<void*>(::GetProcAddress(ux, MAKEINTRESOURCEA(135))));
    auto flush = reinterpret_cast<FlushMenuThemesFn>(
        reinterpret_cast<void*>(::GetProcAddress(ux, MAKEINTRESOURCEA(136))));
    if (setMode) setMode(dark ? 2 : 3);
    if (flush) flush();
    ::FreeLibrary(ux);
}

} // namespace

Tray::Tray(bool darkMenus) : accent_(kDefaultAccentRgb) {
    applyMenuTheme(darkMenus);
    const HINSTANCE inst = ::GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        registered = true;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = &Tray::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kClassName;
        ::RegisterClassExW(&wc);
    }
    hwnd_ = ::CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"OmniTune.Tray", WS_POPUP, 0, 0, 0, 0,
                              nullptr, nullptr, inst, this);
    if (!hwnd_) return;
    taskbarCreated_ = ::RegisterWindowMessageW(L"TaskbarCreated");
    if (taskbarCreated_) ::ChangeWindowMessageFilterEx(hwnd_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
    loadIcon();
    add();
}

Tray::~Tray() {
    if (hwnd_) {
        if (added_) {
            NOTIFYICONDATAW nid{sizeof(nid)};
            nid.hWnd = hwnd_;
            nid.uID = kIconId;
            ::Shell_NotifyIconW(NIM_DELETE, &nid);
        }
        ::SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        ::DestroyWindow(hwnd_);
    }
    if (icon_) ::DestroyIcon(icon_);
}

void Tray::loadIcon() {
    const UINT dpi = hwnd_ ? ::GetDpiForWindow(hwnd_) : 96;
    const int px = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : 96);
    monoLight_ = systemUsesLightTheme();
    HICON next = mono_ ? trayMarkIcon(px, glyphColor(monoLight_)) : nullptr;
    if (!next) next = appIcon(px, accent_);
    if (!next) next = static_cast<HICON>(::CopyIcon(::LoadIconW(nullptr, IDI_APPLICATION)));
    if (icon_) ::DestroyIcon(icon_);
    icon_ = next;
}

bool Tray::add() {
    if (!hwnd_) return false;
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kCallback;
    nid.hIcon = icon_;
    ::wcsncpy_s(nid.szTip, tip_.c_str(), _TRUNCATE);
    if (!::Shell_NotifyIconW(NIM_ADD, &nid)) {
        added_ = false;
        return false;
    }
    nid.uVersion = NOTIFYICON_VERSION_4;
    ::Shell_NotifyIconW(NIM_SETVERSION, &nid);
    added_ = true;
    return true;
}

void Tray::refreshIcon() {
    loadIcon();
    if (!added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_ICON | NIF_SHOWTIP;
    nid.hIcon = icon_;
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Tray::setTooltip(const std::wstring& tip) {
    std::wstring trimmed = tip.empty() ? L"OmniTune" : tip;
    if (trimmed.size() > 127) {
        trimmed.resize(124);
        trimmed += L"...";
    }
    if (trimmed == tip_) return;
    tip_ = std::move(trimmed);
    if (!added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    ::wcsncpy_s(nid.szTip, tip_.c_str(), _TRUNCATE);
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Tray::balloon(const std::wstring& title, const std::wstring& text, bool error) {
    if (!added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_INFO | NIF_SHOWTIP;
    nid.dwInfoFlags = (error ? NIIF_ERROR : NIIF_INFO) | NIIF_NOSOUND;
    ::wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    ::wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Tray::setDarkMenus(bool dark) {
    applyMenuTheme(dark);
}

void Tray::setAccent(uint32_t rgb) {
    rgb &= 0xFFFFFFu;
    if (rgb == accent_) return;
    accent_ = rgb;
    if (!mono_) refreshIcon();
}

void Tray::setMono(bool on) {
    if (on == mono_) return;
    mono_ = on;
    refreshIcon();
}

void Tray::refreshThemeOrDpi() {
    const bool light = systemUsesLightTheme();
    if (!mono_ || light != monoLight_) refreshIcon();
}

void Tray::showMenu(POINT anchor) {
    if (!hwnd_) return;
    HMENU menu = ::CreatePopupMenu();
    if (!menu) return;
    const MenuState st = menuState ? menuState() : MenuState{};
    const UINT transportFlag = st.hasTrack ? MF_STRING : (MF_STRING | MF_GRAYED);
    ::AppendMenuW(menu, transportFlag, kCmdPlay, st.playing ? L"Pause" : L"Play");
    ::AppendMenuW(menu, transportFlag, kCmdNext, L"Next");
    ::AppendMenuW(menu, transportFlag, kCmdPrev, L"Previous");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING | (st.privateSession ? MF_CHECKED : 0), kCmdPrivateSession, L"Private session");
    ::AppendMenuW(menu, MF_STRING, kCmdMini, L"Mini player");
    ::AppendMenuW(menu, MF_STRING, kCmdShow, L"Show OmniTune");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, kCmdQuit, L"Quit");

    ::SetForegroundWindow(hwnd_);
    const UINT cmd = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                      anchor.x, anchor.y, 0, hwnd_, nullptr);
    ::PostMessageW(hwnd_, WM_NULL, 0, 0);
    ::DestroyMenu(menu);

    if (!cmd || !onCommand) return;
    switch (cmd) {
        case kCmdPlay: onCommand(Command::TogglePlay); break;
        case kCmdNext: onCommand(Command::Next); break;
        case kCmdPrev: onCommand(Command::Previous); break;
        case kCmdPrivateSession: onCommand(Command::TogglePrivateSession); break;
        case kCmdMini: onCommand(Command::MiniPlayer); break;
        case kCmdShow: onCommand(Command::Show); break;
        case kCmdQuit: onCommand(Command::Quit); break;
        default: break;
    }
}

LRESULT CALLBACK Tray::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Tray* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<Tray*>(cs->lpCreateParams);
        if (self) self->hwnd_ = hwnd;
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Tray*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->handle(msg, wp, lp) : ::DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Tray::handle(UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbarCreated_ && msg == taskbarCreated_) {
        add();
        return 0;
    }
    if (msg == WM_SETTINGCHANGE && lp &&
        ::CompareStringOrdinal(reinterpret_cast<LPCWSTR>(lp), -1, L"ImmersiveColorSet", -1, TRUE) == CSTR_EQUAL) {
        refreshThemeOrDpi();
        return 0;
    }
    if (msg == kCallback) {
        const UINT ev = LOWORD(lp);
        if (ev == NIN_SELECT || ev == NIN_KEYSELECT || ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
            if (onActivate) onActivate();
        } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
            POINT pt{};
            ::GetCursorPos(&pt);
            showMenu(pt);
        }
        return 0;
    }
    return ::DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace ot::winshell
