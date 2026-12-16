#pragma once

#include "ui/LibraryView.h"

namespace ot::ui {

// A horizontally scrolling row of media cards. Its cards share one keyboard stop.
class ShelfTrack final : public Widget {
public:
    static constexpr float padTop = 12, padBottom = 4, arrowSize = 36;
    explicit ShelfTrack(bool compact = false);
    void setCells(std::vector<LibraryCell> cells);
    void setCompact(bool compact);
    void setCurrent(std::string context, bool playing);
    float preferredHeight(float width) override;
    void layout() override;
    float cardWidth() const;
    float maxScroll() const;
    float scrollTarget() const { return scroll_.target(); }
    float scrollPosition() const { return scroll_.value(); }
    int cursorIndex() const { return cursor_; }
    void restorePosition(float offset, int cursor);
    Rect cardRect(size_t index) const;
    int cardAt(Point pos) const;
    void page(int direction);
    void reveal(size_t index);

    std::function<void(uint32_t)> onOpen, onPlay;
    std::function<void(uint32_t, Point)> onContext;

    void paint(Canvas& c) override;
    bool onWheel(float dy, float dx, const MouseEvent& e) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseLeave() override;
    void onPointerCancel() override;
    bool onKeyDown(const KeyEvent& e) override;
    Rect focusRect() const override;

private:
    float minimum() const { return compact_ ? LibraryGeometry::compactMinCell : LibraryGeometry::minCell; }
    Rect arrowRect(int direction) const;
    int arrowAt(Point p) const;
    bool playHit(int i, Point p) const;
    void activate(int i, bool play);
    void context(int i, Point p);
    void updateBounds();

    std::vector<LibraryCell> cells_;
    LibraryCardPainter painter_;
    SmoothScroll scroll_;
    Anim hover_;
    std::string current_;
    bool compact_ = false, playing_ = false, over_ = false, pressPlay_ = false, wasMoving_ = false;
    int cursor_ = 0, hot_ = -1, pressed_ = -1, pressedArrow_ = 0;
};

} // namespace ot::ui
