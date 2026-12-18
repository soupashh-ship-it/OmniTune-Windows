#pragma once

#include "gfx/Renderer.h"
#include "ui/Tokens.h"

#include <algorithm>

namespace ot::ui {

// All coordinates are client DIPs. Painting, retained input and non-client hit testing share these bounds.
struct TitleBarLayout {
    static constexpr float height = metrics::titleBarH;
    ot::gfx::Rect back{}, forward{}, account{}, minimize{}, maximize{}, close{};

    explicit TitleBarLayout(float width) {
        width = (std::max)(0.0f, width);
        const float captionLeft = (std::max)(0.0f, width - 120.0f);
        minimize = {(std::max)(0.0f, width - 120.0f), 6, (std::max)(0.0f, width - 80.0f), 34};
        maximize = {(std::max)(0.0f, width - 80.0f), 6, (std::max)(0.0f, width - 40.0f), 34};
        close = {(std::max)(0.0f, width - 40.0f), 6, width, 34};
        const bool compact = width < metrics::compactBreakpoint;
        if (!compact) {
            back = {142, 7, 168, 33};
            forward = {170, 7, 196, 33};
        }
        const float accountLeft = compact ? 132.0f : 204.0f;
        const float accountRight = (std::min)(accountLeft + 260.0f, captionLeft - 8.0f);
        if (accountRight >= accountLeft + 32.0f) account = {accountLeft, 6, accountRight, 34};
    }

    bool isControl(float x, float y) const {
        return back.contains(x, y) || forward.contains(x, y) || account.contains(x, y) ||
               minimize.contains(x, y) || maximize.contains(x, y) || close.contains(x, y);
    }
};

} // namespace ot::ui
