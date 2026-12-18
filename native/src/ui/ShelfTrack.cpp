#include "ui/ShelfTrack.h"

#include "ui/Tokens.h"
#include "ui/Popups.h"
#include "ui/Window.h"

#include <algorithm>
#include <cmath>

namespace ot::ui {
namespace {
Rect box(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }
}

ShelfTrack::ShelfTrack(bool compact) : compact_(compact) { focusable = false; }

void ShelfTrack::setCells(std::vector<LibraryCell> cells) {
    std::string key = cursor_ >= 0 && static_cast<size_t>(cursor_) < cells_.size() ? cells_[cursor_].key : std::string{};
    if (pressed() && window()) window()->cancelPointerCapture();
    cells_ = std::move(cells);
    cursor_ = 0;
    if (!key.empty())
        for (size_t i = 0; i < cells_.size(); ++i) if (cells_[i].key == key) { cursor_ = static_cast<int>(i); break; }
    hot_ = pressed_ = -1; pressedArrow_ = 0; hover_.snap(0); painter_.clear();
    if (cells_.empty() && focused()) window()->setFocus(nullptr);
    focusable = !cells_.empty();
    updateBounds();
    requestLayout(); invalidate();
}
void ShelfTrack::restorePosition(float offset, int cursor) {
    updateBounds();
    scroll_.snap((std::clamp)(offset, 0.f, maxScroll()));
    cursor_ = cells_.empty() ? 0 : (std::clamp)(cursor, 0, static_cast<int>(cells_.size()) - 1);
    invalidate();
}
void ShelfTrack::setCompact(bool compact) {
    if (compact_ == compact) return;
    if (pressed() && window()) window()->cancelPointerCapture();
    compact_ = compact; painter_.clear(); updateBounds(); requestLayout(); invalidate();
}
void ShelfTrack::setCurrent(std::string context, bool playing) {
    if (current_ == context && playing_ == playing) return;
    current_ = std::move(context); playing_ = playing; invalidate();
}
float ShelfTrack::cardWidth() const {
    const float width = rect().width();
    const int cols = (std::max)(2, LibraryGeometry::columns(width, minimum()));
    return (std::max)(60.f, std::floor((width - LibraryGeometry::gap * (cols - 1)) / cols));
}
float ShelfTrack::preferredHeight(float width) {
    if (cells_.empty()) return 0;
    const int cols = (std::max)(2, LibraryGeometry::columns(width, minimum()));
    const float w = (std::max)(60.f, std::floor((width - LibraryGeometry::gap * (cols - 1)) / cols));
    return padTop + w + LibraryGeometry::captionHeight + padBottom;
}
float ShelfTrack::maxScroll() const {
    if (cells_.empty()) return 0;
    const double w = static_cast<double>(cells_.size()) * (cardWidth() + LibraryGeometry::gap) - LibraryGeometry::gap;
    return static_cast<float>((std::max)(0.0, std::round(w - rect().width())));
}
void ShelfTrack::updateBounds() { scroll_.setBounds(0, maxScroll()); }
void ShelfTrack::layout() { updateBounds(); }
Rect ShelfTrack::cardRect(size_t i) const {
    const Rect r = rect();
    const float w = cardWidth();
    return box(r.left + static_cast<float>(i) * (w + LibraryGeometry::gap) - scroll_.value(),
               r.top + padTop, w, w + LibraryGeometry::captionHeight);
}
int ShelfTrack::cardAt(Point p) const {
    const Rect r = rect();
    if (cells_.empty() || !r.contains(p) || p.y < r.top + padTop) return -1;
    const float w = cardWidth(), step = w + LibraryGeometry::gap;
    const float x = p.x - r.left + scroll_.value(), y = p.y - r.top - padTop;
    if (!std::isfinite(x) || x < 0 || y >= w + LibraryGeometry::captionHeight) return -1;
    const size_t i = static_cast<size_t>(x / step);
    return i < cells_.size() && x - static_cast<float>(i) * step < w ? static_cast<int>(i) : -1;
}
Rect ShelfTrack::arrowRect(int dir) const {
    const Rect r = rect();
    const float x = dir < 0 ? r.left + 4 : r.right - arrowSize - 4;
    return box(x, r.top + padTop + cardWidth() / 2 - arrowSize / 2, arrowSize, arrowSize);
}
int ShelfTrack::arrowAt(Point p) const {
    if (!over_ || !rect().contains(p)) return 0;
    if (scroll_.target() > 0.5f && arrowRect(-1).contains(p)) return -1;
    if (scroll_.target() < maxScroll() - 0.5f && arrowRect(1).contains(p)) return 1;
    return 0;
}
void ShelfTrack::page(int direction) {
    if (!direction || maxScroll() <= 0) return;
    hot_ = -1; hover_.snap(0);
    const float step = cardWidth() + LibraryGeometry::gap;
    const int cols = (std::max)(1, static_cast<int>((rect().width() + LibraryGeometry::gap) / step));
    updateBounds();
    scroll_.glideTo(std::round(scroll_.target() / step + (direction < 0 ? -cols : cols)) * step);
    invalidate();
}
void ShelfTrack::reveal(size_t i) {
    if (i >= cells_.size()) return;
    const float step = cardWidth() + LibraryGeometry::gap, left = static_cast<float>(i) * step;
    const float right = left + cardWidth(), target = scroll_.target(), width = rect().width();
    if (left >= target && right <= target + width) return;
    updateBounds();
    scroll_.glideTo(left < target ? left : right - width);
    invalidate();
}
bool ShelfTrack::onWheel(float dy, float dx, const MouseEvent& e) {
    if (maxScroll() <= 0 || (dx == 0 && (!e.shift || dy == 0))) return false;
    updateBounds();
    const bool moved = scroll_.wheel(dx != 0 ? -dx : dy, 120, rect().width() * 0.9f);
    if (moved) { hot_ = -1; hover_.snap(0); invalidate(); }
    return moved;
}
bool ShelfTrack::playHit(int i, Point p) const {
    if (i < 0 || static_cast<size_t>(i) >= cells_.size() || !cells_[i].playable || cells_[i].circle) return false;
    const Rect r = cardRect(i);
    return box(r.left + r.width() - 60, r.top + r.width() - 60, 48, 48).contains(p);
}
void ShelfTrack::paint(Canvas& c) {
    if (cells_.empty()) return;
    const Rect r = rect(), clip = c.clip();
    if (!r.intersects(clip)) return;
    const float offset = scroll_.value(), step = cardWidth() + LibraryGeometry::gap;
    const bool moving = scroll_.moving();
    if (wasMoving_ && !moving) if (auto* w = window()) w->refreshHover();
    wasMoving_ = moving;
    const float left = (std::max)(r.left, clip.left), right = (std::min)(r.right, clip.right);
    const size_t first = static_cast<size_t>((std::max)(0.f, std::floor((left - r.left + offset) / step)));
    const size_t end = (std::min)(cells_.size(), static_cast<size_t>((std::max)(0.f, std::ceil((right - r.left + offset) / step))) + 1);
    c.pushClip(r);
    const float h = hover_.value();
    int fades = 0;
    if (offset > 0.5f) {
        c.renderer().pushFadeAlong(r, {r.left + 2, 0}, {r.left + 40, 0}, 0, 1);
        ++fades;
    }
    if (offset < maxScroll() - 0.5f) {
        c.renderer().pushFadeAlong(r, {r.right - 2, 0}, {r.right - 40, 0}, 0, 1);
        ++fades;
    }
    for (size_t i = first; i < end; ++i) {
        const auto& cell = cells_[i];
        const float hot = static_cast<int>(i) == hot_ ? h : keyboardFocused() && static_cast<int>(i) == cursor_ ? 1.f : 0.f;
        painter_.paint(c, static_cast<uint32_t>(i), cell, cardRect(i), false, compact_, hot,
                       !current_.empty() && cell.context == current_, playing_);
    }
    while (fades-- > 0) c.renderer().popFade();
    if (over_) {
        const auto& col = colors();
        for (int dir : {-1, 1}) {
            if ((dir < 0 && scroll_.target() <= 0.5f) || (dir > 0 && scroll_.target() >= maxScroll() - 0.5f)) continue;
            const Rect a = arrowRect(dir);
            c.fillCircle({a.cx(), a.cy()}, arrowSize / 2, col.bgElevated);
            c.strokeCircle({a.cx(), a.cy()}, arrowSize / 2 - 0.5f, col.hairStrong);
            c.icon(dir < 0 ? "chevron-left" : "chevron-right", box(a.cx() - 8, a.cy() - 8, 16, 16), col.fgPrimary);
        }
    }
    c.popClip();
}
void ShelfTrack::activate(int i, bool play) {
    if (i < 0 || static_cast<size_t>(i) >= cells_.size()) return;
    const auto fn = play && cells_[i].playable && onPlay ? onPlay : onOpen;
    if (fn) fn(static_cast<uint32_t>(i));
}
void ShelfTrack::context(int i, Point p) {
    if (i < 0 || static_cast<size_t>(i) >= cells_.size()) return;
    const auto fn = onContext;
    const uint32_t index = static_cast<uint32_t>(i);
    if (fn) {
        fn(index, p);
        return;
    }
    if (!window()) return;
    std::vector<MenuItem> items;
    if (cells_[i].playable && onPlay) {
        const auto play = onPlay;
        items.push_back({L"Play", "play", L"", [play, index] { play(index); }});
    }
    if (onOpen) {
        const auto open = onOpen;
        items.push_back({L"Open", "open", L"", [open, index] { open(index); }});
    }
    if (!items.empty()) Menu::open(window(), p, std::move(items));
}
bool ShelfTrack::onMouseDown(const MouseEvent& e) {
    if (e.button != MouseButton::Left && e.button != MouseButton::Right) return false;
    over_ = true;
    pressedArrow_ = e.button == MouseButton::Left ? arrowAt(e.pos) : 0;
    if (pressedArrow_) return true;
    pressed_ = cardAt(e.pos);
    if (pressed_ < 0) return false;
    pressPlay_ = playHit(pressed_, e.pos);
    return true;
}
void ShelfTrack::onMouseUp(const MouseEvent& e) {
    const int i = pressed_, arrow = pressedArrow_; const bool play = pressPlay_;
    onPointerCancel();
    if (arrow) { if (arrowAt(e.pos) == arrow) page(arrow); return; }
    if (i < 0 || cardAt(e.pos) != i) return;
    cursor_ = i;
    if (e.button == MouseButton::Right) context(i, e.windowPos);
    else activate(i, play && playHit(i, e.pos));
}
void ShelfTrack::onPointerCancel() { pressed_ = -1; pressedArrow_ = 0; pressPlay_ = false; invalidate(); }
void ShelfTrack::onMouseMove(const MouseEvent& e) {
    const bool over = rect().contains(e.pos);
    const int i = arrowAt(e.pos) ? -1 : cardAt(e.pos);
    if (over_ == over && hot_ == i) return;
    over_ = over; hot_ = i; hover_.snap(0);
    if (i >= 0) hover_.to(1, motion::fast);
    invalidate();
}
void ShelfTrack::onMouseLeave() { over_ = false; hot_ = -1; hover_.snap(0); invalidate(); }
Rect ShelfTrack::focusRect() const { return cells_.empty() ? rect() : cardRect(static_cast<size_t>(cursor_)); }
bool ShelfTrack::onKeyDown(const KeyEvent& e) {
    if (cells_.empty() || e.ctrl || e.alt) return false;
    const int n = static_cast<int>(cells_.size());
    int next = cursor_;
    switch (e.vk) {
    case VK_LEFT: next = (std::max)(0, next - 1); break;
    case VK_RIGHT: next = (std::min)(n - 1, next + 1); break;
    case VK_HOME: next = 0; break;
    case VK_END: next = n - 1; break;
    case VK_PRIOR: page(-1); return true;
    case VK_NEXT: page(1); return true;
    case VK_RETURN: activate(next, e.shift); return true;
    case VK_APPS: case VK_F10:
        if (e.vk == VK_F10 && !e.shift) return false;
        { const Rect r = toWindow(cardRect(next)); context(next, {r.left + 12, r.bottom - 12}); }
        return true;
    default: return false;
    }
    cursor_ = next; reveal(next); invalidate(); return true;
}

} // namespace ot::ui
