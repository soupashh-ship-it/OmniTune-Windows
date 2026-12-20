#pragma once

#include "ui/TrackTableModel.h"
#include "ui/Widget.h"

#include <functional>
#include <unordered_map>

namespace ot::ui {

struct ShellState;

enum class TrackAction { Play, TogglePlayback, Like, Queue, Menu, Artist, Remove, AddRecommended, HideRecommended };

class TrackTable final : public Widget {
public:
    struct Options {
        bool showArt = true, showHeader = true, albumNumbering = false, recommendations = false, shiftEnterQueues = false;
        bool showLike = true, showMenu = true, singleClickPlay = false;
        uint32_t columns = app::trackcols::kDefault;
    };
    struct RowMetrics {
        float height, art, artGap, titleY, titleH, artistY, artistH;
    };
    static constexpr float headerHeight = 36.f, headerLineHeight = 28.f;
    explicit TrackTable(Options options);
    TrackTable() : TrackTable(Options{}) {}

    void setRows(std::vector<TrackTableRow> rows);
    void appendRows(std::vector<TrackTableRow> rows);
    void setFilter(std::wstring filter);
    void setBpmRange(double low, double high);
    void setSort(core::TrackSortKey sort, bool descending);
    void setColumns(uint32_t columns);
    void setCompactRows(bool compact);
    void setLoadingRows(int count);
    void setHeaderDocked(bool docked);
    void setCurrentTrack(std::string id, bool playing);
    void setReorderable(bool enabled) { reorderable_ = enabled; }
    const TrackTableModel& model() const { return model_; }
    void selectRows(const std::vector<size_t>& displayIndices);
    RowMetrics rowMetrics() const;
    app::trackcols::Layout columnLayout() const;
    Rect rowRect(size_t index) const;
    float preferredHeight(float width) override;

    // Callbacks receive snapshots, so a handler can replace the table's rows.
    std::function<void(TrackAction, const std::vector<TrackTableRow>&)> onAction;
    std::function<void(const std::vector<TrackTableRow>&)> onSelectionChanged;
    std::function<void(core::TrackSortKey, bool)> onSortChanged;
    std::function<void(Point)> onColumnMenu;
    std::function<void(Point, const std::vector<TrackTableRow>&)> onTrackMenu;
    std::function<void()> onNearEnd;
    std::function<bool(int)> onEdge;
    std::function<void(std::vector<size_t>, size_t)> onReorder;

    void enableContextMenu(bool queue, bool artist, bool remove = false);
    void enableFullContextMenu(ShellState& state, bool allowRemove = false);
    std::function<void(const TrackTableRow&)> onTrackInfo;
    void paintHeader(Canvas& c, const Rect& bounds);
    bool headerPress(Point windowPos, bool right);
    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseLeave() override;
    void onPointerCancel() override;
    bool onKeyDown(const KeyEvent& e) override;
    Rect focusRect() const override;

private:
    enum class Hit { Body, Number, Artist, Like, Queue, More };
    struct Texts {
        gfx::Text title, artist, album, added, year, plays, bpm, key, duration;
    };
    float headerSpace() const;
    float headerY() const;
    int rowAt(float y) const;
    Hit hitAt(size_t index, Point p) const;
    core::TrackSortKey columnAt(float x) const;
    void sortColumn(core::TrackSortKey key);
    void action(TrackAction kind, size_t index, bool selection);
    void notifySelectionChanged();
    void trackMenu(size_t index, Point windowPos);
    bool isCurrent(const TrackTableRow& row) const;
    void changed(bool clearText);
    Texts& texts(size_t index);
    void paintRow(Canvas& c, size_t index, Rect r, const app::trackcols::Layout& cols);
    bool canReorder() const;

    Options options_;
    std::string currentId_;
    bool playing_ = false;
    TrackTableModel model_;
    std::unordered_map<size_t, Texts> textCache_;
    bool compact_ = false, docked_ = false, reorderable_ = false, nearEnd_ = false;
    int loading_ = 0, hover_ = -1, pressedRow_ = -1, drop_ = -1, collapse_ = -1;
    Hit pressedHit_ = Hit::Body;
    Point pressPos_{};
    MouseButton pressedButton_ = MouseButton::Left;
    int pressedClicks_ = 1;
    bool pressedCtrl_ = false, pressedShift_ = false;
    bool dragging_ = false;
    bool externalDragging_ = false;
    ShellState* shellState_ = nullptr;
};

} // namespace ot::ui
