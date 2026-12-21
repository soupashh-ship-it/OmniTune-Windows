#pragma once
// Retained widget tree (ported from ShadeTube).
//
// Coordinates: every widget's `rect()` is expressed in its PARENT's content space. A widget may shift
// its children with contentOffset() (ScrollView returns {0, -scroll}); paint and hit-testing apply
// the offset, so scrolling never re-lays-out children. toWindow() maps a local rect to window DIPs.
//
// Layout: containers override layout() and position children with setRect(). Call requestLayout() when
// something that affects geometry changes; the Window re-runs layout for the whole tree before the next
// frame (cheap: layout is plain arithmetic, text measuring is cached).
#include "gfx/Renderer.h"
#include "ui/Canvas.h"
#include "ui/Platform.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ot::ui {

using gfx::Color;
using gfx::Point;
using gfx::Rect;

class Window;

enum class MouseButton { Left, Right, Middle, Back, Forward };

struct MouseEvent {
    Point pos;            // in the receiving widget's parent-content space (same space as rect())
    Point windowPos;      // window DIPs
    MouseButton button = MouseButton::Left;
    int clicks = 1;       // 2 = double click
    bool ctrl = false, shift = false, alt = false;
};

struct KeyEvent {
    UINT vk = 0;
    bool ctrl = false, shift = false, alt = false;
    bool repeat = false;
#ifndef _WIN32
    uint32_t ch = 0;
#endif
};

// Outline of the keyboard focus ring the Window draws around the focused widget.
enum class FocusShape {
    None,     // the widget shows focus itself
    Rect,     // radius 2 (surfaces, rows, cards)
    Pill,     // pill buttons, chips, toggles, segmented controls
    Circle,   // icon buttons, play button, knob
};

class Widget {
public:
    Widget() = default;
    virtual ~Widget();
    Widget(const Widget&) = delete;
    Widget& operator=(const Widget&) = delete;

    // --- tree ---------------------------------------------------------------------------------
    template <class T, class... Args>
    T* add(Args&&... args) {
        auto child = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = child.get();
        adopt(std::move(child));
        return raw;
    }
    Widget* adopt(std::unique_ptr<Widget> child);
    void moveChildBefore(Widget* child, Widget* before);
    std::unique_ptr<Widget> release(Widget* child);
    void removeChild(Widget* child);   // destroyed (deferred to end of the current event if needed)
    void clearChildren();
    Widget* parent() const { return parent_; }
    const std::vector<std::unique_ptr<Widget>>& children() const { return children_; }
    Window* window() const;

    // --- geometry ------------------------------------------------------------------------------
    const Rect& rect() const { return rect_; }
    void setRect(const Rect& r);       // runs layout() when the size changed or layout is pending
    virtual void layout() {}
    virtual float preferredHeight(float width) { return rect_.height(); }
    virtual Point contentOffset() const { return {}; }
    virtual Point settledContentOffset() const { return contentOffset(); }
    Rect toWindow(const Rect& local) const;   // local (parent-content) space -> window DIPs
    Point fromWindow(Point windowPos) const;  // window DIPs -> this widget's parent-content space
    void requestLayout();
    void invalidate();

    // --- painting --------------------------------------------------------------------------------
    virtual void paint(Canvas& c);            // default: paintChildren
    void paintChildren(Canvas& c);
    bool clipsChildren = false;

    // --- visibility / state ------------------------------------------------------------------------
    bool visible() const { return visible_ && layoutVisible_; }
    bool requestedVisible() const { return visible_; }
    // Layout suppression preserves the caller's visibility preference.
    void setLayoutVisible(bool v);
    void setVisible(bool v);
    bool enabled() const { return enabled_; }
    void setEnabled(bool e);
    bool hovered() const { return hovered_; }
    bool pressed() const { return pressed_; }
    bool focused() const;

    // --- input -----------------------------------------------------------------------------------
    virtual Widget* hitTest(Point pos);
    bool hitTestVisible = true;
    bool focusable = false;
    bool isDragRegion = false;
    bool isMaximizeButton = false;

    virtual void onMouseEnter() {}
    virtual void onMouseLeave() {}
    virtual bool onMouseDown(const MouseEvent&) { return false; }
    virtual void onMouseUp(const MouseEvent&) {}
    virtual void onPointerCancel() {}
    virtual void onMouseMove(const MouseEvent&) {}
    virtual bool onWheel(float deltaY, float deltaX, const MouseEvent&) { return false; }
    virtual bool onKeyDown(const KeyEvent&) { return false; }
    // Virtualized containers can materialize the next focus stop before Tab traversal.
    virtual bool advanceVirtualFocus(Widget*, bool) { return false; }
    virtual bool onChar(wchar_t) { return false; }
    virtual void onFocusChanged(bool) {}
    virtual LPCWSTR cursor() const { return IDC_ARROW; }
    virtual std::wstring tooltip() const { return tooltip_; }
    void setTooltip(std::wstring t) { tooltip_ = std::move(t); }

    // --- keyboard focus ----------------------------------------------------------------------------
    virtual bool activatable() const { return false; }
    virtual bool onActivate() { return false; }
    virtual Rect focusRect() const { return rect_; }
    virtual FocusShape focusShape() const { return FocusShape::Rect; }
    virtual void revealRect(const Rect& contentRect) { (void)contentRect; }
    void scrollIntoView(const Rect& local);
    void scrollIntoView() { scrollIntoView(focusRect()); }
    bool keyboardFocused() const;
    virtual bool caretRect(Rect& windowRect) const {
        (void)windowRect;
        return false;
    }

    void focus();
    std::weak_ptr<Widget*> weakSelf() const;

protected:
    virtual void childReleased(Widget*) {}

private:
    friend class Window;
    Widget* parent_ = nullptr;
    Window* window_ = nullptr;          // set only on roots
    std::vector<std::unique_ptr<Widget>> children_;
    Rect rect_{};
    bool visible_ = true;
    bool layoutVisible_ = true;
    bool enabled_ = true;
    bool hovered_ = false;
    bool pressed_ = false;
    bool layoutPending_ = true;
    std::wstring tooltip_;
    mutable std::shared_ptr<Widget*> selfToken_;
};

} // namespace ot::ui
