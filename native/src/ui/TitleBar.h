#pragma once

#include "gfx/Renderer.h"
#include "ui/Tokens.h"

#include <algorithm>

namespace ot::ui {

// All coordinates are client DIPs. Painting, retained input and non-client hit testing share these bounds.
struct TitleBarLayout {
    static constexpr float height = metrics::titleBarH;
    ot::gfx::Rect back{}, forward{}, account{}, nowPlayingCollapse{}, castPill{}, minimize{}, maximize{}, close{};

    explicit TitleBarLayout(float width, float systemCaptionWidth = 120.0f,
                            bool nowPlayingMode = false, bool castActive = false) {
        width = (std::max)(0.0f, width);
        const float capW = std::clamp(systemCaptionWidth, 96.0f, 220.0f);
        const float btnW = capW / 3.0f;
        const float captionLeft = (std::max)(0.0f, width - capW);
        minimize = {(std::max)(0.0f, width - btnW * 3.0f), 6, (std::max)(0.0f, width - btnW * 2.0f), 34};
        maximize = {(std::max)(0.0f, width - btnW * 2.0f), 6, (std::max)(0.0f, width - btnW), 34};
        close = {(std::max)(0.0f, width - btnW), 6, width, 34};

        if (nowPlayingMode) {
            nowPlayingCollapse = {142, 7, 174, 33};
        }
        const bool compact = width < metrics::compactBreakpoint;
        if (!compact && !nowPlayingMode) {
            back = {142, 7, 168, 33};
            forward = {170, 7, 196, 33};
        }
        float rightLimit = captionLeft - 8.0f;
        if (castActive && width >= 640.0f) {
            const float pillW = 112.0f;
            if (rightLimit - pillW >= 320.0f) {
                castPill = {rightLimit - pillW, 8, rightLimit, 32};
                rightLimit = castPill.left - 8.0f;
            }
        }
        const float accountLeft = nowPlayingMode ? 182.0f : (compact ? 132.0f : 204.0f);
        const float accountRight = (std::min)(accountLeft + 260.0f, rightLimit);
        if (accountRight >= accountLeft + 32.0f) account = {accountLeft, 6, accountRight, 34};
    }

    bool isControl(float x, float y) const {
        return back.contains(x, y) || forward.contains(x, y) || account.contains(x, y) ||
               nowPlayingCollapse.contains(x, y) || castPill.contains(x, y) ||
               minimize.contains(x, y) || maximize.contains(x, y) || close.contains(x, y);
    }
};

} // namespace ot::ui
