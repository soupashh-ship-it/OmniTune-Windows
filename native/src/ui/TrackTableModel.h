#pragma once

#include "app/TrackColumns.h"
#include "core/TrackColumns.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ot::ui {

// A row key identifies a playlist occurrence. When omitted, id and its occurrence
// number identify the row. Supply keys when duplicate tracks can be reordered.
struct TrackTableRow {
    std::string id, key;
    std::wstring title, artist, album, cover, localPath;
    int64_t durationMs = 0, addedAt = 0, plays = 0;
    int year = 0, number = 0;
    double bpm = 0;
    std::wstring musicalKey;
    bool liked = false, playable = true, recommended = false, explicitContent = false;
    std::wstring provider;
    std::vector<std::pair<uint32_t, uint32_t>> subtitleHighlights;
};

class TrackTableModel {
public:
    using Sort = core::TrackSortKey;
    struct Range { size_t first = 0, end = 0; }; // half-open
    void setRows(std::vector<TrackTableRow> rows);
    void append(std::vector<TrackTableRow> rows);
    void setFilter(std::wstring filter);
    void setBpmRange(double low, double high);
    void setSort(Sort sort, bool descending);
    Sort sort() const { return sort_; }
    bool descending() const { return descending_; }
    size_t size() const { return view_.size(); }
    const TrackTableRow* row(size_t displayIndex) const;
    size_t sourceIndex(size_t displayIndex) const;
    int cursor() const { return cursor_; }
    bool selected(size_t displayIndex) const;
    size_t selectionCount() const { return selected_.size(); }
    void select(int index, bool extend = false, bool toggle = false);
    void selectAll();
    void clearSelection();
    void collapseSelection();
    std::vector<TrackTableRow> selectedRows() const;
    std::vector<TrackTableRow> displayedRows() const;
    bool hasPlays() const { return hasPlays_; }
    bool canReorder() const { return sort_ == Sort::None && filter_.empty() && bpmHigh_ == 0 && !hasRecommendations_; }
    static Range visibleRange(float top, float rowHeight, size_t count, float clipTop, float clipBottom);

private:
    void rebuild();
    std::vector<TrackTableRow> rows_;
    std::vector<size_t> view_;
    std::vector<std::string> keys_;
    std::unordered_set<std::string> selected_;
    std::wstring filter_;
    double bpmLow_ = 0, bpmHigh_ = 0;
    Sort sort_ = Sort::None;
    bool descending_ = false, hasPlays_ = false, hasRecommendations_ = false;
    int cursor_ = -1, anchor_ = -1;
};

} // namespace ot::ui
