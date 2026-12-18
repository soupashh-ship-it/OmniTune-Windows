#pragma once
// Layout containers and the smooth ScrollView (ported from ShadeTube).
#include "ui/Anim.h"
#include "ui/Widget.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace ot::ui {

// Vertical stack: children full-width, heights from preferredHeight(), fixed gap. Supports per-child
// spacing overrides and hidden children (skipped).
class Column : public Widget {
public:
    explicit Column(float gap = 0, float padX = 0, float padTop = 0, float padBottom = 0)
        : gap_(gap), padX_(padX), padTop_(padTop), padBottom_(padBottom) {
        hitTestVisible = false;
    }
    void setPadding(float x, float top, float bottom) {
        if (padX_ == x && padTop_ == top && padBottom_ == bottom) return;
        padX_ = x; padTop_ = top; padBottom_ = bottom; requestLayout();
    }
    void setGap(float g) { gap_ = g; requestLayout(); }
    // Extra space before a particular child.
    void setSpacingBefore(Widget* child, float space);
    void layout() override;
    float preferredHeight(float width) override;

protected:
    void childReleased(Widget* child) override;

private:
    float gap_, padX_, padTop_, padBottom_;
    std::vector<std::pair<Widget*, float>> spacing_;
    float spaceBefore(Widget* w) const;
};

// Responsive grid: as many columns of >= minCellWidth as fit; cells square-ish via cellHeight(width).
class Grid : public Widget {
public:
    Grid(float minCellWidth, float gap, std::function<float(float cellWidth)> cellHeight, int maxRows = 0)
        : minCell_(std::isfinite(minCellWidth) ? (std::max)(1.f, minCellWidth) : 1.f),
          gap_(std::isfinite(gap) ? (std::max)(0.f, gap) : 0.f), cellHeight_(std::move(cellHeight)), maxRows_(maxRows) {
        hitTestVisible = false;
    }
    void setMaxRows(int rows) { maxRows_ = rows; requestLayout(); }
    int columnsFor(float width) const;
    void layout() override;
    float preferredHeight(float width) override;

private:
    float minCell_, gap_;
    std::function<float(float)> cellHeight_;
    int maxRows_;
};

// Custom layout via lambda (for one-off arrangements in pages).
class Box : public Widget {
public:
    std::function<void(Box&)> onLayout;
    std::function<float(float)> onPreferredHeight;
    std::function<void(Box&, Canvas&)> onPaint;       // background (children painted after)
    void layout() override { if (onLayout) onLayout(*this); }
    float preferredHeight(float w) override { return onPreferredHeight ? onPreferredHeight(w) : rect().height(); }
    void paint(Canvas& c) override {
        if (onPaint) onPaint(*this, c);
        paintChildren(c);
    }
};

// Scroll container with a single content widget. Smooth scrolling through SmoothScroll: wheel notches glide and
// accelerate, touchpads follow 1:1, keys, track clicks, scrollTo(animate) and revealRect glide with the same spring,
// the thumb drags 1:1. Content is laid out once at its preferred height; scrolling only changes contentOffset().
class ScrollView : public Widget {
public:
    ScrollView();
    template <class T, class... Args>
    T* setContent(Args&&... args) {
        clearChildren();
        content_ = add<T>(std::forward<Args>(args)...);
        return static_cast<T*>(content_);
    }
    Widget* content() const { return content_; }

    void layout() override;
    Point contentOffset() const override { return {0, -offset_.value()}; }
    Point settledContentOffset() const override { return {0, -offset_.target()}; }
    void revealRect(const Rect& r) override;
    void paint(Canvas& c) override;
    Widget* hitTest(Point p) override;
    bool onWheel(float dy, float dx, const MouseEvent& e) override;
    bool onKeyDown(const KeyEvent& e) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onPointerCancel() override { draggingThumb_ = false; thumbHover_ = false; invalidate(); }
    void onMouseEnter() override;
    void onMouseLeave() override;

    float scrollY() const { return offset_.value(); }
    float scrollTarget() const { return offset_.target(); }
    bool scrolling() const { return offset_.moving(); }
    bool dragging() const { return draggingThumb_; }
    float maxScroll() const;
    void scrollTo(float y, bool animate = true);
    Rect viewport() const;
    std::function<void(float)> onScroll;
    void contentChanged() { requestLayout(); }
    float topInset = 0;
    bool barAlways = false;
    float notchDip = 120;
    float wheelSpeedMultiplier = wheel::kDefaultSpeedMultiplier;

protected:
    void childReleased(Widget* child) override { if (child == content_) content_ = nullptr; }

private:
    Rect thumbRect() const;
    void clampOffset();
    void showScrollbar();
    float pageStep() const;

    Widget* content_ = nullptr;
    float contentH_ = 0;
    SmoothScroll offset_;
    Anim barAlpha_;
    double lastActivity_ = 0;
    bool draggingThumb_ = false;
    float dragStartY_ = 0, dragStartOffset_ = 0;
    bool thumbHover_ = false;
    float reported_ = -1;
    bool wasMoving_ = false;
};

// Responsive page body for new retained routes. Pass the client width when the
// page occupies only part of the window. Zero uses the page's own width.
class ScrollPage : public ScrollView {
public:
    explicit ScrollPage(float gap = 0);
    Column& body() { return *static_cast<Column*>(content()); }
    void setClientWidth(float width);
    void layout() override;

private:
    using ScrollView::setContent;
    float clientWidth_ = 0;
};

// Dev scroll demo hooks (kept as no-ops in Stage 1; the full Window trace lands with Stage 3).
void startScrollDemo(Window& w);
bool scrollTraceOn();
void traceScrollFrame(const ScrollView* view, float y, float target, float velocity, ScrollFeel feel, bool moving);

} // namespace ot::ui
