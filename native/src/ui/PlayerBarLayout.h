#pragma once

#include "ui/SidebarLayout.h"

#include <algorithm>

namespace ot::ui {

// Narrow layouts use the same bounds for painting, focus and input.
struct PlayerBarLayout {
    static constexpr float desktopHeight = metrics::playerBarH, compactHeight = 64;
    static constexpr float narrowBreakpoint = 960;
    static float height(float width) { return width < SidebarLayout::compactBreakpoint ? compactHeight : desktopHeight; }
    static bool narrow(float width) { return width < narrowBreakpoint; }

    gfx::Rect track{}, art{}, seek{}, play{}, next{}, previous{}, shuffle{}, repeat{}, like{};
    gfx::Rect expand{}, mini{}, queue{}, lyrics{}, cast{}, volume{};

    PlayerBarLayout(float width, float windowHeight) {
        const bool compact = width < SidebarLayout::compactBreakpoint;
        const float top = windowHeight - height(width) - (compact ? SidebarLayout::compactNavHeight : 0);
        if (compact) {
            seek = {0, top + 1, width, top + 13};
            next = {width - 48, top + 18, width - 8, top + 58};
            play = {width - 96, top + 16, width - 52, top + 60};
            art = {12, top + 16, 56, top + 60};
            track = {12, top + 14, (std::max)(56.0f, play.left - 8), top + 62};
            return;
        }
        float x = width - 12;
        const auto place = [&](float size, float gap) {
            const gfx::Rect r{x - size, top + (desktopHeight - size) / 2,
                              x, top + (desktopHeight + size) / 2};
            x -= size + gap;
            return r;
        };
        expand = place(28, 4);
        mini = place(28, 4);
        queue = place(28, 4);
        lyrics = place(28, 4);
        cast = place(28, 6);
        volume = {x - 86, top + 28, x, top + 60};
        x -= 92;
        const float cx = (152 + x) / 2;
        shuffle = {cx - 78, top + 18, cx - 50, top + 46};
        previous = {cx - 46, top + 18, cx - 18, top + 46};
        play = {cx - 16, top + 16, cx + 16, top + 48};
        next = {cx + 18, top + 18, cx + 46, top + 46};
        repeat = {cx + 50, top + 18, cx + 78, top + 46};
        const bool timeLabels = width >= 800;
        const float half = (std::max)(1.0f, (std::min)(timeLabels ? 125.0f : 92.0f,
                                                       (x - 152) / 2 - (timeLabels ? 50 : 4)));
        seek = {cx - half, top + 61, cx + half, top + 77};
        art = {12, top + 20, 60, top + 68};
        like = {cx - 124, top + 18, cx - 96, top + 46};
        const float trackRight = timeLabels ? (std::min)(like.left - 4, seek.left - 54) : like.left - 4;
        track = {12, top + 16, (std::max)(60.0f, trackRight), top + 72};
    }
};

} // namespace ot::ui
