#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace ot::app {

inline constexpr UINT kSpotifyAuthFinishedMessage = WM_APP + 0x62;

// Opens a modal Spotify login window on its own COM STA and returns only the sp_dc session cookie.
class SpotifyLoginWindow {
public:
    static void open(HWND parent, std::wstring userDataDirectory, std::function<void(std::string)> onComplete);
    static void closeActive();
};

} // namespace ot::app
