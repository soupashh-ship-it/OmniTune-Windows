#pragma once
// System tray notification icon, native context menu, and TaskbarCreated re-registration.

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace ot::winshell {

class Tray {
public:
    enum class Command { TogglePlay, Next, Previous, MiniPlayer, TogglePrivateSession, Show, Quit };
    struct MenuState {
        bool playing = false;
        bool hasTrack = false;
        bool privateSession = false;
    };

    explicit Tray(bool darkMenus);
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    bool added() const { return added_; }
    void setTooltip(const std::wstring& tip);
    void balloon(const std::wstring& title, const std::wstring& text, bool error = false);
    void setDarkMenus(bool dark);
    void setAccent(uint32_t rgb);
    void setMono(bool on);
    void refreshThemeOrDpi();

    std::function<void()> onActivate;
    std::function<MenuState()> menuState;
    std::function<void(Command)> onCommand;

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    bool add();
    void loadIcon();
    void refreshIcon();
    void showMenu(POINT anchor);

    HWND hwnd_ = nullptr;
    HICON icon_ = nullptr;
    UINT taskbarCreated_ = 0;
    uint32_t accent_ = 0xE8E8EB;
    bool added_ = false;
    bool mono_ = false;
    bool monoLight_ = false;
    std::wstring tip_ = L"OmniTune";
};

} // namespace ot::winshell
