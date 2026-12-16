#pragma once

#include "gfx/Renderer.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ot::ui {

// Client DIPs shared by painting and retained input.
struct NowPlayingLayout {
    gfx::Rect host{}, close{}, cover{}, title{}, artist{}, album{}, seek{}, timeLeft{}, timeRight{};
    gfx::Rect volume{}, stage{};
    std::array<gfx::Rect, 6> transport{}; // shuffle, previous, play, next, repeat, stop
    std::array<gfx::Rect, 4> tools{}; // like, queue, cast, mini-player
    std::array<gfx::Rect, 10> actions{}; // lyrics, match, romanize, earlier, later, reset, video, pop-out, video match, credits
    bool wide = false;

    NowPlayingLayout(float width, float height) {
        width = (std::max)(0.0f, width);
        height = (std::max)(40.0f, height);
        host = {0, 40, width, height};
        const float pad = width < 600 ? 16.0f : (std::clamp)(std::round(width * .045f), 24.0f, 72.0f);
        close = {pad, 48, pad + 112, 84};
        wide = width >= 900 && height - 40 >= 520;
        float left = pad, right = width - pad;
        if (wide) {
            const float gap = (std::clamp)(width * .05f, 40.0f, 96.0f);
            const float column = (std::clamp)((width - 2 * pad - gap) * .44f, 340.0f, 560.0f);
            right = left + column;
            const float size = (std::max)(0.0f, (std::min)(column, height - 310));
            const float x = left + (column - size) * .5f;
            cover = {x, 96, x + size, 96 + size};
            title = {left, cover.bottom + 10, right, cover.bottom + 42};
            artist = {left, title.bottom, right, title.bottom + 24};
            album = {left, artist.bottom, right, artist.bottom + 20};
            stage = {right + gap, 96, width - pad, height - 24};
        } else {
            const float size = (std::clamp)(height * .20f, 64.0f, 144.0f);
            cover = {left, 96, left + size, 96 + size};
            title = {cover.right + 16, 104, right, 138};
            artist = {title.left, 140, right, 164};
            album = {title.left, 166, right, 188};
            stage = {left, 0, right, height - 12};
        }
        const float base = wide ? album.bottom + 8 : cover.bottom + 8;
        seek = {left, base, right, base + 20};
        timeLeft = {left, seek.bottom, left + 72, seek.bottom + 16};
        timeRight = {right - 72, seek.bottom, right, seek.bottom + 16};
        const float transportY = seek.bottom + 18;
        const float cell = (std::min)(48.0f, (right - left) / 6);
        const float tx = (left + right - 6 * cell) * .5f;
        for (int i = 0; i < 6; ++i)
            transport[i] = {tx + i * cell + 2, transportY, tx + (i + 1) * cell - 2, transportY + 36};
        const float toolY = transportY + 40;
        const float toolCell = (std::min)(40.0f, (right - left) / 6);
        for (int i = 0; i < 4; ++i)
            tools[i] = {left + i * toolCell, toolY, left + (i + 1) * toolCell - 2, toolY + 32};
        const float volLeft = left + 4 * toolCell + 6;
        volume = {volLeft, toolY, right, toolY + 32};
        const float actionsLeft = stage.left, actionsRight = stage.right;
        const int columns = actionsRight - actionsLeft >= 320 ? 5 : 3;
        const float actionCell = (actionsRight - actionsLeft) / columns;
        const float actionsY = wide ? 136.0f : toolY + 38;
        for (int i = 0; i < 10; ++i) {
            const float x = actionsLeft + (i % columns) * actionCell;
            const float y = actionsY + (i / columns) * 28;
            actions[i] = {x + 1, y, x + actionCell - 2, y + 26};
        }
        stage.top = actionsY + ((10 + columns - 1) / columns) * 28 + 6;
        if (stage.top > stage.bottom) stage.top = stage.bottom;
    }
};

} // namespace ot::ui
