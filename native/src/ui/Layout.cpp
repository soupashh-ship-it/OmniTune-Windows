#include "ui/Layout.h"

#include "ui/Tokens.h"
#include "ui/Window.h"
#include "ui/PageHost.h"

#include <algorithm>
#include <cmath>

namespace ot::ui {

// ---------------------------------------------------------------------------------------------------
// Column

void Column::childReleased(Widget* child) {
    std::erase_if(spacing_, [child](const auto& entry) { return entry.first == child; });
}

void Column::setSpacingBefore(Widget* child, float space) {
    if (!child || child->parent() != this) return;
    for (auto& [w, s] : spacing_)
        if (w == child) {
            s = space;
            requestLayout();
            return;
        }
    spacing_.emplace_back(child, space);
    requestLayout();
}

float Column::spaceBefore(Widget* w) const {
    for (const auto& [c, s] : spacing_)
        if (c == w) return s;
    return -1;
}

void Column::layout() {
    const Rect r = rect();
    const float w = (std::max)(0.f, r.width() - padX_ * 2);
    float y = padTop_;
    bool first = true;
    for (auto& child : children()) {
        if (!child->visible()) continue;
        const float extra = spaceBefore(child.get());
        if (!first) y += extra >= 0 ? extra : gap_;
        else if (extra > 0) y += extra;
        const float h = child->preferredHeight(w);
        child->setRect(gfx::makeRect(padX_, y, w, h));
        y += h;
        first = false;
    }
}

float Column::preferredHeight(float width) {
    const float w = (std::max)(0.f, width - padX_ * 2);
    float y = padTop_;
    bool first = true;
    for (auto& child : children()) {
        if (!child->visible()) continue;
        const float extra = spaceBefore(child.get());
        if (!first) y += extra >= 0 ? extra : gap_;
        else if (extra > 0) y += extra;
        y += child->preferredHeight(w);
        first = false;
    }
    return y + padBottom_;
}

// ---------------------------------------------------------------------------------------------------
// Grid

int Grid::columnsFor(float width) const {
    if (!std::isfinite(width) || width <= 0) return 1;
    const double count = (static_cast<double>(width) + gap_) / (static_cast<double>(minCell_) + gap_);
    return static_cast<int>((std::clamp)(count, 1.0, 1000000.0));
}

void Grid::layout() {
    const float width = (std::max)(0.f, rect().width());
    const int cols = columnsFor(width);
    const float cellW = (std::max)(0.f, (width - gap_ * (cols - 1)) / cols);
    const float measured = cellHeight_ ? cellHeight_(cellW) : cellW;
    const float cellH = std::isfinite(measured) ? (std::max)(0.f, measured) : 0.f;
    int i = 0;
    for (auto& child : children()) {
        if (!child->requestedVisible()) continue;
        const int row = i / cols, col = i % cols;
        const bool shown = maxRows_ <= 0 || row < maxRows_;
        child->setLayoutVisible(shown);
        if (shown) child->setRect(gfx::makeRect(col * (cellW + gap_), row * (cellH + gap_), cellW, cellH));
        ++i;
    }
}

float Grid::preferredHeight(float width) {
    int n = 0;
    for (const auto& child : children()) if (child->requestedVisible()) ++n;
    if (n == 0) return 0;
    const int cols = columnsFor(width);
    int rows = 1 + (n - 1) / cols;
    if (maxRows_ > 0) rows = (std::min)(rows, maxRows_);
    const float cellW = (std::max)(0.f, (width - gap_ * (cols - 1)) / cols);
    const float measured = cellHeight_ ? cellHeight_(cellW) : cellW;
    const float cellH = std::isfinite(measured) ? (std::max)(0.f, measured) : 0.f;
    return rows * cellH + (rows - 1) * gap_;
}

// ---------------------------------------------------------------------------------------------------
// ScrollView

ScrollView::ScrollView() {
    clipsChildren = true;
    hitTestVisible = true;
}

void ScrollView::layout() {
    if (!content_) return;
    const Rect r = rect();
    contentH_ = std::max(r.height(), content_->preferredHeight(r.width()));
    content_->setRect(gfx::makeRect(0, 0, r.width(), contentH_));
    clampOffset();
}

float ScrollView::maxScroll() const { return std::max(0.f, contentH_ - rect().height()); }

void ScrollView::clampOffset() { offset_.setBounds(0, maxScroll()); }

float ScrollView::pageStep() const { return std::max(40.f, (rect().height() - topInset) * 0.9f); }

void ScrollView::scrollTo(float y, bool animate) {
    clampOffset();
    y = std::clamp(y, 0.f, maxScroll());
    if (animate) offset_.glideTo(y);
    else offset_.snap(y);
    invalidate();
}

Rect ScrollView::viewport() const { return gfx::makeRect(0, offset_.value(), rect().width(), rect().height()); }

void ScrollView::revealRect(const Rect& r) {
    const float m = maxScroll();
    if (!content_ || m <= 0) return;
    constexpr float kMargin = 24;
    const float t = offset_.target();
    const float top = t + topInset, bottom = t + rect().height();
    if (r.top >= top && r.bottom <= bottom) return;
    if (r.top <= top && r.bottom >= bottom) return;
    float target = r.top - kMargin - topInset;
    if (r.top >= top && r.height() + kMargin * 2 <= bottom - top) target = r.bottom + kMargin - rect().height();
    target = std::clamp(target, 0.f, m);
    if (std::abs(target - t) < 0.5f) return;
    scrollTo(target);
    showScrollbar();
}

void ScrollView::showScrollbar() {
    lastActivity_ = frame::realNow();
    barAlpha_.to(1, motion::fast);
    if (auto* w = window()) w->invalidateAfter(1250);
}

bool ScrollView::onWheel(float dy, float, const MouseEvent&) {
    if (dy == 0) return false;
    if (maxScroll() <= 0) return false;
    clampOffset();
    if (!offset_.wheel(dy, notchDip, pageStep(), wheelSpeedMultiplier)) return false;
    showScrollbar();
    invalidate();
    return true;
}

bool ScrollView::onKeyDown(const KeyEvent& e) {
    if (e.ctrl || e.alt || e.shift || maxScroll() <= 0) return false;
    clampOffset();
    const float line = notchDip / 3.f;
    switch (e.vk) {
    case VK_PRIOR: offset_.scrollBy(-pageStep()); break;
    case VK_NEXT: offset_.scrollBy(pageStep()); break;
    case VK_UP: offset_.scrollBy(-line); break;
    case VK_DOWN: offset_.scrollBy(line); break;
    case VK_HOME: offset_.glideTo(0); break;
    case VK_END: offset_.glideTo(maxScroll()); break;
    default: return false;
    }
    showScrollbar();
    invalidate();
    return true;
}

Rect ScrollView::thumbRect() const {
    const Rect r = rect();
    const float trackTop = r.top + topInset + 2, trackH = r.height() - topInset - 4;
    const float ratio = r.height() / std::max(contentH_, 1.f);
    const float h = (std::clamp)((std::max)(32.f, trackH * ratio), 0.f, (std::max)(0.f, trackH));
    const float m = maxScroll();
    const float y = trackTop + (m > 0 ? (std::clamp(offset_.value(), 0.f, m) / m) * (trackH - h) : 0);
    return gfx::makeRect(r.right - 6 - 2, y, 6, h);
}

Widget* ScrollView::hitTest(Point p) {
    if (!visible() || !rect().contains(p)) return nullptr;
    if (maxScroll() > 0 && p.x >= rect().right - 12) return this;
    return Widget::hitTest(p);
}

bool ScrollView::onMouseDown(const MouseEvent& e) {
    if (maxScroll() <= 0 || e.pos.x < rect().right - 12) return false;
    const Rect thumb = thumbRect();
    if (thumb.height() <= 0) return false;
    const float py = e.pos.y;
    if (py < thumb.top || py > thumb.bottom) {
        scrollTo(offset_.target() + (py < thumb.top ? -rect().height() : rect().height()) * 0.9f);
        showScrollbar();
        return false;
    }
    draggingThumb_ = true;
    dragStartY_ = e.pos.y;
    dragStartOffset_ = offset_.value();
    offset_.snap(dragStartOffset_);
    return true;
}

void ScrollView::onMouseMove(const MouseEvent& e) {
    const bool overBar = e.pos.x >= rect().right - 12;
    if (overBar != thumbHover_) {
        thumbHover_ = overBar;
        invalidate();
    }
    if (overBar) showScrollbar();
    if (!draggingThumb_) return;
    const Rect thumb = thumbRect();
    const float trackH = rect().height() - topInset - 4 - thumb.height();
    if (trackH <= 0) return;
    const float y = dragStartOffset_ + (e.pos.y - dragStartY_) / trackH * maxScroll();
    offset_.snap(std::clamp(y, 0.f, maxScroll()));
    showScrollbar();
    invalidate();
}

void ScrollView::onMouseUp(const MouseEvent&) { draggingThumb_ = false; }

void ScrollView::onMouseEnter() {}
void ScrollView::onMouseLeave() {
    thumbHover_ = false;
    invalidate();
}

void ScrollView::paint(Canvas& c) {
    const float y = offset_.value();
    const bool moving = offset_.moving();
    if (y != reported_) {
        reported_ = y;
        if (onScroll) onScroll(y);
    }
    if (wasMoving_ && !moving && !draggingThumb_ && !scrollTraceOn()) {
        if (auto* w = window()) w->refreshHover();
    }
    paintChildren(c);
    if (scrollTraceOn() && (moving || wasMoving_))
        traceScrollFrame(this, y, offset_.target(), offset_.velocity(), offset_.feel(), moving);
    wasMoving_ = moving;
    if (maxScroll() <= 0) return;
    if (frame::realNow() - lastActivity_ > 1200 && !draggingThumb_ && !thumbHover_ && barAlpha_.target() > 0)
        barAlpha_.to(0, 400);
    const float a = barAlways ? 1.f : barAlpha_.value();
    if (a <= 0.01f) return;
    const Rect t = thumbRect();
    const float alpha = (thumbHover_ || draggingThumb_) ? 0.45f : 0.25f;
    c.fillRounded(t, radii().scrollbarThumb, colors().fgPrimary.withAlpha(alpha * a));
}

ScrollPage::ScrollPage(float gap) {
    setContent<Column>(gap);
}

void ScrollPage::setClientWidth(float width) {
    width = std::isfinite(width) ? (std::max)(0.f, width) : 0.f;
    if (width == clientWidth_) return;
    clientWidth_ = width;
    requestLayout();
}

void ScrollPage::layout() {
    if (content()) {
        const auto margins = PageMargins::forWidth(clientWidth_ > 0 ? clientWidth_ : rect().width());
        body().setPadding(margins.x, margins.top, PageHostLayout::bottomMargin);
    }
    ScrollView::layout();
}

void startScrollDemo(Window& w) { (void)w; }
bool scrollTraceOn() { return false; }
void traceScrollFrame(const ScrollView* view, float y, float target, float velocity, ScrollFeel feel, bool moving) {
    (void)view;
    (void)y;
    (void)target;
    (void)velocity;
    (void)feel;
    (void)moving;
}

} // namespace ot::ui
