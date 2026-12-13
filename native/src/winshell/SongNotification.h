#pragma once
// Pure decision logic and XML builder for WinRT song-change notifications (DWM occlusion, media-control
// suppression, burst guard, NotificationState busy check, 256px art appLogoOverride, Next & Like actions).

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace ot::winshell::songnotify {

inline constexpr int kDebounceMs = 1500;
inline constexpr double kMediaControlMs = 3000;
inline constexpr double kStormWindowMs = 10000;
inline constexpr int kStormChanges = 2;

struct Input {
    bool enabled = false;
    bool song = true;
    bool playing = true;
    bool repeat = false;
    bool inView = false;
    double sinceMediaControlMs = 1e12;
    bool guest = false;
    int recentChanges = 0;
    bool busy = false;
};

enum class Verdict { Show, Off, NotASong, Paused, Repeat, InView, WindowsShows, SyncStorm, Busy };

Verdict decide(const Input& in);
const char* name(Verdict v);

struct Content {
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::filesystem::path image;
    bool likeButton = false;
    std::wstring nextLabel = L"Next";
    std::wstring likeLabel = L"Like";
};

std::wstring xmlEscape(std::wstring_view s);
std::wstring fileUri(const std::filesystem::path& p);
std::wstring toastXml(const Content& c);

bool isAnyThreadWindowInView();
bool isUserNotificationBusy();

} // namespace ot::winshell::songnotify
