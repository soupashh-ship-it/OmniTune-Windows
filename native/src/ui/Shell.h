// Application shell: frameless title bar, sidebar navigation, content area and now-playing bar. Pages are drawn by
// the shell for now; each route is a separate painter so the real page widgets can replace them one at a time.
#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"

#include <string>
#include <vector>

namespace ot::ui {

enum class Route { Home, Search, Library, Settings, NowPlaying };

struct ShellState {
    ot::gfx::Theme theme;
    Route route = Route::Home;
    std::wstring greeting = L"Good evening";
    std::wstring subtitle = L"Ready when you are.";
    std::wstring query;
    int windowWidth = 1280;
    int windowHeight = 800;
};

Route routeFromName(std::string_view name, bool* recognized = nullptr);
std::string_view routeName(Route route);

void paint(ot::gfx::Renderer& renderer, const ShellState& state);

} // namespace ot::ui
