#pragma once

#include "gfx/Renderer.h"

#include <algorithm>
#include <cmath>

namespace ot::ui {

// Client DIPs. The stored width is independent of temporary window constraints.
struct SidebarLayout {
    static constexpr float compactBreakpoint = 600.0f;
    static constexpr float railWidth = 72.0f;
    static constexpr float minWidth = 200.0f;
    static constexpr float maxWidth = 420.0f;
    static constexpr float defaultWidth = 240.0f;
    static constexpr float minPageWidth = 400.0f;
    static constexpr float collapseThreshold = 150.0f;
    static constexpr float expandThreshold = 160.0f;
    static constexpr float compactNavHeight = 60.0f;

    bool compact;
    bool collapsed;
    float width;

    SidebarLayout(float windowWidth, float preferredWidth, bool isCollapsed)
        : compact(windowWidth < compactBreakpoint), collapsed(isCollapsed),
          width(compact ? 0.0f : isCollapsed ? railWidth :
                (std::min)(validWidth(preferredWidth), availableWidth(windowWidth))) {}

    static float validWidth(float value) {
        return std::isfinite(value) ? (std::clamp)(value, minWidth, maxWidth) : defaultWidth;
    }
    static float availableWidth(float windowWidth) {
        return (std::clamp)(windowWidth - minPageWidth, minWidth, maxWidth);
    }
    // Hysteresis prevents the rail flickering while the pointer crosses the boundary.
    static void resize(float pointerX, float windowWidth, float& preferredWidth, bool& collapsed) {
        if (!std::isfinite(pointerX)) return;
        if (collapsed && pointerX <= expandThreshold) return;
        if (!collapsed && pointerX < collapseThreshold) {
            collapsed = true;
            return;
        }
        collapsed = false;
        preferredWidth = (std::min)(validWidth(pointerX), availableWidth(windowWidth));
    }
    static ot::gfx::Rect scrollViewport(float sidebarWidth, float windowHeight) {
        return {0.0f, 40.0f, sidebarWidth, (std::max)(40.0f, windowHeight - 146.0f)};
    }
};

} // namespace ot::ui
