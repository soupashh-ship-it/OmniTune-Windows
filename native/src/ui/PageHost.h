#pragma once

#include "ui/SidebarLayout.h"
#include "ui/PlayerBarLayout.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace ot::ui {

enum class Route;

struct PageMargins {
    float x, top;
    static PageMargins forWidth(float width) {
        return width < SidebarLayout::compactBreakpoint ? PageMargins{16, 16} : PageMargins{48, 36};
    }
};

// All bounds are client DIPs. The host includes the margins and owns the page clip.
struct PageHostLayout {
    static constexpr float titleHeight = 40.0f;
    static constexpr float playerHeight = 88.0f;
    static constexpr float bottomMargin = 16.0f;
    gfx::Rect host, content;
    PageHostLayout(float width, float height, float sidebarWidth, bool compact, float rightInset = 0) {
        const float bottom = (std::max)(titleHeight, height - PlayerBarLayout::height(width) -
            (compact ? SidebarLayout::compactNavHeight : 0.0f));
        const float left = (std::clamp)(sidebarWidth, 0.0f, (std::max)(0.0f, width));
        host = {left, titleHeight, (std::max)(left, width - rightInset), bottom};
        const auto margins = PageMargins::forWidth(width);
        const float x = (std::min)(host.right, host.left + margins.x);
        const float y = (std::min)(host.bottom, host.top + margins.top);
        content = {x, y, (std::max)(x, host.right - margins.x),
                   (std::max)(y, host.bottom - bottomMargin)};
    }
};

// History stores settled scroll targets, never widget pointers. Each visit has its own position.
class PageScrollHistory {
public:
    enum class Navigation { Push, Back, Forward };
    std::optional<float> navigate(Route from, Route to, Navigation nav, float offset) {
        offset = std::isfinite(offset) ? (std::max)(0.0f, offset) : 0.0f;
        if (nav == Navigation::Push) {
            push(back_, {from, offset});
            forward_.clear();
            return std::nullopt;
        }
        auto& source = nav == Navigation::Back ? back_ : forward_;
        auto& dest = nav == Navigation::Back ? forward_ : back_;
        if (source.empty() || source.back().route != to) {
            back_.clear();
            forward_.clear();
            return std::nullopt;
        }
        const float result = source.back().offset;
        source.pop_back();
        push(dest, {from, offset});
        return result;
    }
private:
    struct Entry { Route route; float offset; };
    static void push(std::vector<Entry>& entries, Entry entry) {
        entries.push_back(entry);
        if (entries.size() > 64) entries.erase(entries.begin());
    }
    std::vector<Entry> back_, forward_;
};

} // namespace ot::ui
