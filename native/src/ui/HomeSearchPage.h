#pragma once

#include "ui/LibraryView.h"
#include "ui/Layout.h"
#include "ui/Shell.h"

#include <functional>
#include <vector>

namespace ot::ui::detail {

struct PageAction {
    LibraryCell cell;
    std::function<void()> open, play;
    std::function<void(Rect)> openAt;
    std::function<void(ot::gfx::Point)> context;
    std::wstring artist, album, provider;
    std::vector<std::pair<uint32_t, uint32_t>> highlights;
    int64_t durationMs = 0;
    uint32_t tintRgb = 0;
};

struct HomeSearchSection {
    enum class Kind { Hero, Tiles, Shelf, Tracks, Results, Top, Loading, Message };
    Kind kind = Kind::Message;
    std::wstring title, subtitle;
    std::function<void()> action;
    std::wstring actionLabel;
    std::vector<PageAction> items;
    std::wstring eyebrow;
    bool currentPlayback = false, playbackPlaying = false;
};

struct HomeSearchModel {
    std::wstring greeting, prompt, telemetryDate, librarySummary;
    std::vector<HomeSearchSection> sections;
    std::vector<PageAction> filters;
};

// Actions use the same request paths as the legacy route controls.
HomeSearchModel makeHomeSearchModel(ShellState& state);
void populateHomeSearchPage(Column& body, HomeSearchModel model, bool home);
std::vector<Rect> searchFilterRects(float width);
Rect searchAdvancedRect(float width);
float searchHeaderHeight(float width);
void setSearchFilter(ShellState& state, SearchFilterMode mode);

struct HomeSearchGeometry {
    static constexpr float quickGap = 12, searchHeight = 48, searchTop = 28;
    static int quickColumns(float width) { return width >= 880 ? 4 : width >= 600 ? 3 : 2; }
    static bool wideSearchResults(float width) { return width >= 920; }
    static float heroHeight(float width) { return width >= 720 ? 216.f : width >= 480 ? 176.f : 148.f; }
    static float greetingSize(float width) { return width >= 900 ? 56.f : width >= 560 ? 44.f : 36.f; }
};

} // namespace ot::ui::detail
