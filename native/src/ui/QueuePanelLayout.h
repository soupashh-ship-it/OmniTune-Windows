#pragma once

#include "ui/PageHost.h"

namespace ot::ui {

// Client DIP geometry shared by the painter, scroll view and input slots.
struct QueuePanelLayout {
    static constexpr float width = 320, rowHeight = 52, rowGap = 0, listTop = 196;
    gfx::Rect panel, viewport;

    static bool docked(float windowWidth, float sidebarWidth, bool open) {
        return open && windowWidth >= SidebarLayout::compactBreakpoint &&
               windowWidth - sidebarWidth >= width + SidebarLayout::minPageWidth;
    }
    QueuePanelLayout(float windowWidth, float windowHeight, bool fullscreen = false) {
        const float top = PageHostLayout::titleHeight;
        const float bottom = fullscreen ? windowHeight : windowHeight - PlayerBarLayout::height(windowWidth) -
            (windowWidth < SidebarLayout::compactBreakpoint ? SidebarLayout::compactNavHeight : 0);
        const float left = windowWidth < SidebarLayout::compactBreakpoint ? 0 : (std::max)(0.0f, windowWidth - width);
        panel = {left, top, windowWidth, (std::max)(top, bottom)};
        viewport = {left + 8, (std::min)(panel.bottom, top + listTop), windowWidth - 8,
                    (std::max)((std::min)(panel.bottom, top + listTop), panel.bottom - 8)};
    }
    gfx::Rect at(float x, float y, float w, float h) const {
        return {panel.left + x, panel.top + y, panel.left + x + w, panel.top + y + h};
    }
    gfx::Rect row(int index, float offset) const {
        const float y = viewport.top + index * rowHeight - offset;
        return {viewport.left, y, viewport.right, y + rowHeight};
    }
};

} // namespace ot::ui
