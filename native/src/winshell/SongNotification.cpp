// Pure WinRT toast notification decision tree, XML escape, file:/// URI builder, and DWM occlusion helper.
#include "winshell/SongNotification.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <cstdio>

namespace ot::winshell::songnotify {
namespace {

RECT frameOf(HWND h) {
    RECT r{};
    if (FAILED(::DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        ::GetWindowRect(h, &r);
    }
    return r;
}

bool coveredBy(HWND ours, HWND fg) {
    if (!fg || !::IsWindowVisible(fg) || ::IsIconic(fg)) return false;
    int guard = 0;
    for (HWND h = ::GetWindow(ours, GW_HWNDNEXT); h && guard < 4096; h = ::GetWindow(h, GW_HWNDNEXT), ++guard) {
        if (h == fg) return false;
    }
    const RECT a = frameOf(ours);
    const RECT b = frameOf(fg);
    RECT i{};
    if (!::IntersectRect(&i, &a, &b)) return false;
    const double area = static_cast<double>(a.right - a.left) * (a.bottom - a.top);
    const double covered = static_cast<double>(i.right - i.left) * (i.bottom - i.top);
    return area > 0.0 && covered >= 0.9 * area;
}

} // namespace

Verdict decide(const Input& in) {
    if (!in.enabled) return Verdict::Off;
    if (!in.song) return Verdict::NotASong;
    if (!in.playing) return Verdict::Paused;
    if (in.repeat) return Verdict::Repeat;
    if (in.inView) return Verdict::InView;
    if (in.sinceMediaControlMs < kMediaControlMs) return Verdict::WindowsShows;
    if (in.guest && in.recentChanges >= kStormChanges) return Verdict::SyncStorm;
    if (in.busy) return Verdict::Busy;
    return Verdict::Show;
}

const char* name(Verdict v) {
    switch (v) {
        case Verdict::Show: return "show";
        case Verdict::Off: return "off";
        case Verdict::NotASong: return "not a song";
        case Verdict::Paused: return "paused";
        case Verdict::Repeat: return "same song";
        case Verdict::InView: return "a window is in view";
        case Verdict::WindowsShows: return "Windows media overlay shows it";
        case Verdict::SyncStorm: return "listen-together sync burst";
        case Verdict::Busy: return "Windows says busy";
    }
    return "?";
}

std::wstring xmlEscape(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size() + 8);
    for (wchar_t c : s) {
        switch (c) {
            case L'&': out += L"&amp;"; break;
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'"': out += L"&quot;"; break;
            case L'\'': out += L"&apos;"; break;
            default:
                if (c < 0x20 && c != L'\t' && c != L'\n' && c != L'\r') break;
                out += c;
                break;
        }
    }
    return out;
}

std::wstring fileUri(const std::filesystem::path& p) {
    std::wstring out = L"file:///";
    for (wchar_t c : p.wstring()) {
        if (c == L'\\') out += L'/';
        else if (c == L' ' || c == L'#' || c == L'%' || c == L'?') {
            wchar_t buf[4]{};
            std::swprintf(buf, 4, L"%%%02X", static_cast<unsigned>(c));
            out += buf;
        } else {
            out += c;
        }
    }
    return out;
}

std::wstring toastXml(const Content& c) {
    std::wstring x = L"<toast launch=\"open\" duration=\"short\"><visual><binding template=\"ToastGeneric\">";
    if (!c.image.empty()) {
        x += L"<image placement=\"appLogoOverride\" src=\"" + xmlEscape(fileUri(c.image)) + L"\"/>";
    }
    x += L"<text hint-maxLines=\"1\">" + xmlEscape(c.title) + L"</text>";
    if (!c.artist.empty()) x += L"<text hint-maxLines=\"1\">" + xmlEscape(c.artist) + L"</text>";
    if (!c.album.empty()) x += L"<text placement=\"attribution\">" + xmlEscape(c.album) + L"</text>";
    x += L"</binding></visual><actions>";
    x += L"<action content=\"" + xmlEscape(c.nextLabel) + L"\" arguments=\"next\" activationType=\"foreground\"/>";
    if (c.likeButton) {
        x += L"<action content=\"" + xmlEscape(c.likeLabel) + L"\" arguments=\"like\" activationType=\"foreground\"/>";
    }
    x += L"</actions><audio silent=\"true\"/></toast>";
    return x;
}

bool isAnyThreadWindowInView() {
    HWND fg = ::GetForegroundWindow();
    if (fg) fg = ::GetAncestor(fg, GA_ROOT);
    DWORD pid = 0;
    if (fg) ::GetWindowThreadProcessId(fg, &pid);
    if (fg && pid == ::GetCurrentProcessId()) return true;

    struct Search {
        HWND fg = nullptr;
        bool inView = false;
    } search{fg, false};

    ::EnumThreadWindows(
        ::GetCurrentThreadId(),
        [](HWND h, LPARAM lp) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(lp);
            if (!::IsWindowVisible(h) || ::IsIconic(h)) return TRUE;
            BOOL cloaked = FALSE;
            if (SUCCEEDED(::DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
                return TRUE;
            const RECT r = frameOf(h);
            if (r.right - r.left < 48 || r.bottom - r.top < 32) return TRUE;
            if (coveredBy(h, s.fg)) return TRUE;
            s.inView = true;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.inView;
}

bool isUserNotificationBusy() {
    QUERY_USER_NOTIFICATION_STATE st{};
    if (FAILED(::SHQueryUserNotificationState(&st))) return false;
    return st != QUNS_ACCEPTS_NOTIFICATIONS;
}

} // namespace ot::winshell::songnotify
