#pragma once

#include "ui/Anim.h"
#include "ui/Widget.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ot::ui {

struct LibraryCell {
    std::string key; // Stable identity across filtering, sorting and refreshes.
    std::wstring title, gridSubtitle, listSubtitle, meta, cover;
    std::wstring creator;
    std::wstring badge;
    std::wstring genre, folderName;
    std::string context, icon = "playlist";
    int64_t recent = 0, added = 0;
    std::string released;
    bool circle = false, likedTile = false, playable = true, pinned = false, downloaded = false;
};

enum class LibrarySort { Recents, Added, Alpha, Creator };
// Flat collection ordering. Folder-aware callers can supply their own order to setCells.
std::vector<uint32_t> libraryOrder(const std::vector<LibraryCell>& cells, LibrarySort sort,
                                   std::wstring_view filter = {}, std::wstring_view locale = {});

struct LibraryGeometry {
    static constexpr float gap = 16, rowHeight = 64, compactRowHeight = 48;
    static constexpr float art = 48, compactArt = 36, captionHeight = 48;
    static constexpr float minCell = 160, compactMinCell = 140;
    static int columns(float width, float minimum);
    static float cellWidth(float width, float minimum);
    static float gridHeight(float width, float minimum);
};

class LibraryCardPainter {
public:
    void clear() { texts_.clear(); }
    void paint(Canvas& c, uint32_t index, const LibraryCell& cell, Rect bounds, bool list,
               bool compact, float hover, bool current, bool playing);

private:
    struct Texts { gfx::Text title, sub, meta; };
    std::unordered_map<uint32_t, Texts> texts_;
};

class LibraryView final : public Widget {
public:
    enum class Mode { Grid, List };
    explicit LibraryView(Mode mode = Mode::Grid);
    void setCells(std::shared_ptr<const std::vector<LibraryCell>> cells, std::vector<uint32_t> order);
    void setMode(Mode mode);
    void setCompact(bool compact);
    void setCurrent(std::string context, bool playing);
    size_t count() const { return order_.size(); }
    int cursorIndex() const { return cursor_; }
    int columns(float width) const;
    Rect cellRect(size_t displayIndex) const;
    Rect artRect(size_t displayIndex) const;
    Rect playRect(size_t displayIndex) const;
    int cellAt(Point p) const;
    float preferredHeight(float width) override;

    std::function<void(uint32_t)> onOpen, onPlay, onHoldPreview;
    std::function<void(uint32_t, Point)> onContext;

    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseLeave() override;
    void onPointerCancel() override;
    bool onKeyDown(const KeyEvent& e) override;
    Rect focusRect() const override;
    FocusShape focusShape() const override;

private:
    const LibraryCell& cell(size_t i) const { return (*cells_)[order_[i]]; }
    bool playHit(int i, Point p) const;
    void activate(int i, bool play);
    void context(int i, Point pos);
    float minimum() const { return compact_ ? LibraryGeometry::compactMinCell : LibraryGeometry::minCell; }

    Mode mode_;
    bool compact_ = false, playing_ = false;
    std::string current_;
    std::shared_ptr<const std::vector<LibraryCell>> cells_;
    std::vector<uint32_t> order_;
    LibraryCardPainter painter_;
    int cursor_ = 0, hot_ = -1, pressed_ = -1;
    bool pressedPlay_ = false;
    int64_t pressedAtMs_ = 0;
    Anim hover_;
};

} // namespace ot::ui
