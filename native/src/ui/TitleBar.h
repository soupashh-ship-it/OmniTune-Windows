#pragma once

#include "gfx/Renderer.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <cmath>

namespace ot::ui {

// All coordinates are client DIPs. Painting, retained input and non-client hit testing share these bounds.
struct TitleBarLayout {
    static constexpr float height = metrics::titleBarH;
    ot::gfx::Rect back{}, forward{}, account{}, nowPlayingCollapse{}, castPill{}, minimize{}, maximize{}, close{};

    explicit TitleBarLayout(float width, float systemCaptionWidth = 128.0f,
                            bool nowPlayingMode = false, bool castActive = false) {
        width = (std::max)(0.0f, width);
        const bool customButtons = systemCaptionWidth <= 0.0f || std::abs(systemCaptionWidth - 120.0f) < 0.5f ||
                                   std::abs(systemCaptionWidth - 128.0f) < 0.5f;
        const float rightInset = customButtons ? 8.0f : 0.0f;
        const float capW = customButtons ? 120.0f : std::clamp(systemCaptionWidth, 96.0f, 220.0f);
        const float btnW = customButtons ? 40.0f : capW / 3.0f;
        const float captionRight = (std::max)(0.0f, width - rightInset);
        const float captionLeft = (std::max)(0.0f, captionRight - capW);
        minimize = {(std::max)(0.0f, captionRight - btnW * 3.0f), 6.0f,
                    (std::max)(0.0f, captionRight - btnW * 2.0f), 34.0f};
        maximize = {(std::max)(0.0f, captionRight - btnW * 2.0f), 6.0f,
                    (std::max)(0.0f, captionRight - btnW), 34.0f};
        close = {(std::max)(0.0f, captionRight - btnW), 6.0f, captionRight, 34.0f};

        if (nowPlayingMode) {
            nowPlayingCollapse = {8.0f, 4.0f, 40.0f, 36.0f};
        }
        const bool compact = width < metrics::compactBreakpoint;
        if (!compact && !nowPlayingMode) {
            back = {130.0f, 8.0f, 154.0f, 32.0f};
            forward = {156.0f, 8.0f, 180.0f, 32.0f};
        }
        float rightLimit = captionLeft - 16.0f;
        if (castActive && width >= 640.0f) {
            const float pillW = 112.0f;
            if (rightLimit - pillW >= 320.0f) {
                castPill = {rightLimit - pillW, 8.0f, rightLimit, 32.0f};
                rightLimit = castPill.left - 8.0f;
            }
        }
        const float accountLeft = nowPlayingMode ? 52.0f : (compact ? 132.0f : 188.0f);
        const float accountRight = (std::min)(accountLeft + 260.0f, rightLimit);
        if (!nowPlayingMode && accountRight >= accountLeft + 32.0f) account = {accountLeft, 6.0f, accountRight, 34.0f};
    }

    bool isControl(float x, float y) const {
        return back.contains(x, y) || forward.contains(x, y) || account.contains(x, y) ||
               nowPlayingCollapse.contains(x, y) || castPill.contains(x, y) ||
               minimize.contains(x, y) || maximize.contains(x, y) || close.contains(x, y);
    }
};

} // namespace ot::ui
