#include "ui/Widget.h"

#include "ui/Window.h"

#include <algorithm>

namespace ot::ui {

Widget::~Widget() {
    if (selfToken_) *selfToken_ = nullptr;
    if (auto* w = window()) w->forget(this);
}

std::weak_ptr<Widget*> Widget::weakSelf() const {
    if (!selfToken_) selfToken_ = std::make_shared<Widget*>(const_cast<Widget*>(this));
    return selfToken_;
}

Widget* Widget::adopt(std::unique_ptr<Widget> child) {
    child->parent_ = this;
    children_.push_back(std::move(child));
    requestLayout();
    return children_.back().get();
}

void Widget::moveChildBefore(Widget* child, Widget* before) {
    auto find = [&](Widget* w) {
        return std::find_if(children_.begin(), children_.end(), [w](const auto& p) { return p.get() == w; });
    };
    auto from = find(child), to = find(before);
    if (from != children_.end() && to != children_.end() && to < from)
        std::rotate(to, from, from + 1);
}

std::unique_ptr<Widget> Widget::release(Widget* child) {
    auto it = std::find_if(children_.begin(), children_.end(), [&](const auto& c) { return c.get() == child; });
    if (it == children_.end()) return nullptr;
    if (auto* w = window()) w->forget(child);
    childReleased(child);
    auto owned = std::move(*it);
    children_.erase(it);
    owned->parent_ = nullptr;
    owned->layoutVisible_ = true;
    requestLayout();
    return owned;
}

void Widget::removeChild(Widget* child) {
    auto owned = release(child);
    // Destroy after the current event dispatch: the child may be the one handling it (e.g. a close button).
    if (owned) {
        if (auto* w = window()) w->deferDelete(std::move(owned));
    }
}

void Widget::clearChildren() {
    while (!children_.empty()) removeChild(children_.back().get());
}

Window* Widget::window() const {
    const Widget* w = this;
    while (w->parent_) w = w->parent_;
    return w->window_;
}

void Widget::setRect(const Rect& r) {
    const bool resized = r.width() != rect_.width() || r.height() != rect_.height();
    rect_ = r;
    if (resized || layoutPending_) {
        layoutPending_ = false;
        layout();
    }
}

Rect Widget::toWindow(const Rect& local) const {
    Rect r = local;
    for (const Widget* p = parent_; p; p = p->parent_) {
        const Point o = p->contentOffset();
        r.left += p->rect_.left + o.x;
        r.right += p->rect_.left + o.x;
        r.top += p->rect_.top + o.y;
        r.bottom += p->rect_.top + o.y;
    }
    return r;
}

Point Widget::fromWindow(Point pos) const {
    const Rect origin = toWindow({0, 0, 0, 0});
    return {pos.x - origin.left, pos.y - origin.top};
}

void Widget::requestLayout() {
    for (Widget* w = this; w; w = w->parent_) w->layoutPending_ = true;
    if (auto* win = window()) win->scheduleLayout();
}

void Widget::invalidate() {
    const Widget* top = this;
    while (top->parent_) top = top->parent_;
    if (top->window_) top->window_->invalidateFrom(this, top);
}

void Widget::paint(Canvas& c) { paintChildren(c); }

void Widget::paintChildren(Canvas& c) {
    if (children_.empty()) return;
    const Point o = contentOffset();
    // Children are positioned in this widget's content space: translate by our origin + offset.
    const float dx = rect_.left + o.x, dy = rect_.top + o.y;
    if (clipsChildren) c.pushClip(rect_);
    c.pushTransform(dx, dy);
    const Rect visible = c.clip();   // already in our content space
    for (auto& child : children_) {
        if (!child->visible() || !child->rect_.intersects(visible)) continue;
        child->paint(c);
    }
    c.popTransform();
    if (clipsChildren) c.popClip();
}

void Widget::setVisible(bool v) {
    if (v == visible_) return;
    const bool wasVisible = visible();
    visible_ = v;
    if (wasVisible && !visible())
        if (auto* w = window()) w->widgetHidden(this);
    requestLayout();
    invalidate();
}

void Widget::setLayoutVisible(bool v) {
    if (v == layoutVisible_) return;
    const bool wasVisible = visible();
    layoutVisible_ = v;
    if (wasVisible && !visible())
        if (auto* w = window()) w->widgetHidden(this);
    invalidate();
}

void Widget::setEnabled(bool e) {
    if (e == enabled_) return;
    enabled_ = e;
    if (!e)
        if (auto* w = window()) w->widgetHidden(this);
    invalidate();
}

bool Widget::focused() const {
    auto* w = window();
    return w && w->focusedWidget() == this;
}

void Widget::focus() {
    if (auto* w = window()) w->setFocus(this);
}

bool Widget::keyboardFocused() const {
    auto* w = window();
    return w && w->focusedWidget() == this && w->focusVisible();
}

void Widget::scrollIntoView(const Rect& local) {
    // `r` walks up in the space of each ancestor's content; offsets use the settled (target) scroll position so
    // an outer ScrollView reveals where an inner one is heading, not where its animation currently is.
    Rect r = local;
    for (Widget* p = parent_; p; p = p->parent_) {
        p->revealRect(r);
        const Point o = p->settledContentOffset();
        r.left += p->rect_.left + o.x;
        r.right += p->rect_.left + o.x;
        r.top += p->rect_.top + o.y;
        r.bottom += p->rect_.top + o.y;
    }
}

Widget* Widget::hitTest(Point pos) {
    if (!visible() || !rect_.contains(pos)) return nullptr;
    const Point o = contentOffset();
    const Point local{pos.x - rect_.left - o.x, pos.y - rect_.top - o.y};
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        if (Widget* hit = (*it)->hitTest(local)) return hit;
    }
    return hitTestVisible ? this : nullptr;
}

} // namespace ot::ui
