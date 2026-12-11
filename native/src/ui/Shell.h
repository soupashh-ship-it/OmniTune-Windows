// Application shell: frameless title bar, sidebar navigation, content area and now-playing bar. Pages are drawn by
// the shell for now; each route is a separate painter so the real page widgets can replace them one at a time.
#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ot::ui {

enum class Route { Home, Search, Library, Downloads, Settings, NowPlaying };

struct DownloadRowState {
    uint64_t id = 0;
    std::wstring title;
    std::wstring status;
    std::wstring detail;
    float progress = 0.0f;
    bool canCancel = false;

    friend bool operator==(const DownloadRowState&, const DownloadRowState&) = default;
};

struct ShellState {
    ot::gfx::Theme theme;
    Route route = Route::Home;
    std::wstring greeting = L"Good evening";
    std::wstring subtitle = L"Ready when you are.";
    std::wstring query;
    std::wstring youtubeUrl;
    std::wstring downloadInputError;
    std::vector<DownloadRowState> downloads;
    bool searchFocused = false;
    bool youtubeUrlFocused = false;
    bool requestAddDownload = false;
    bool requestYouTubeDownload = false;
    uint64_t cancelDownloadId = 0;
    int windowWidth = 1280;
    int windowHeight = 800;
};

enum class ShellInputKind { PointerUp, Character, Key };
enum class ShellKey { Other, Search, Enter, Escape };

struct ShellInput {
    ShellInputKind kind = ShellInputKind::Key;
    float x = 0.0f;
    float y = 0.0f;
    wchar_t character = 0;
    ShellKey key = ShellKey::Other;
};

Route routeFromName(std::string_view name, bool* recognized = nullptr);
std::string_view routeName(Route route);
bool handleInput(ShellState& state, const ShellInput& input);

void paint(ot::gfx::Renderer& renderer, const ShellState& state);

} // namespace ot::ui
