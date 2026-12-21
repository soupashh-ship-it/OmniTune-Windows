#pragma once
// The track table's geometry (ported from ShadeTube app/TrackColumns), standalone so lists_test checks it without a
// window: which columns a width has room for, where each one sits, and the runs of a selection.
#include "core/TrackColumns.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ot::app::trackcols {

enum Column : uint32_t {
    Album = static_cast<uint32_t>(core::TrackColumn::Album),
    Added = static_cast<uint32_t>(core::TrackColumn::Added),
    Year = static_cast<uint32_t>(core::TrackColumn::Year),
    Plays = static_cast<uint32_t>(core::TrackColumn::Plays),
    Bpm = static_cast<uint32_t>(core::TrackColumn::Bpm),
    Key = static_cast<uint32_t>(core::TrackColumn::Key),
};
inline constexpr uint32_t kAll = static_cast<uint32_t>(core::TrackColumn::All);
inline constexpr uint32_t kDefault = static_cast<uint32_t>(core::TrackColumn::Default);
uint32_t parseColumns(std::string_view text);
std::string formatColumns(uint32_t cols);

struct Spec {
    float x = 0, width = 0;
    uint32_t wanted = 0;
    bool compact = false;
};

struct Layout {
    float num = 0, numW = 0;
    float title = 0, titleW = 0;
    float album = 0, albumW = 0;
    float year = 0, yearW = 0;
    float added = 0, addedW = 0;
    float plays = 0, playsW = 0;
    float bpm = 0, bpmW = 0;
    float key = 0, keyW = 0;
    float queue = 0, heart = 0;
    float queueW = 0;
    float dur = 0, durW = 0;
    float more = 0;
    uint32_t shown = 0;
};

inline constexpr float kPadX = 12, kGap = 16, kNumW = 40, kActionW = 28, kDurW = 56;
inline constexpr float kAddedW = 120, kYearW = 52, kPlaysW = 88, kBpmW = 48, kKeyW = 52;
inline constexpr float kAlbumMin = 140, kAlbumMax = 320;
float titleMin(bool compact);

Layout layout(const Spec& spec);

struct Run {
    int first, last;
};
template <class Pred>
std::vector<Run> selectionRuns(int first, int last, Pred selected) {
    std::vector<Run> out;
    int start = -1;
    for (int i = first; i <= last; ++i) {
        const bool s = selected(i);
        if (s && start < 0) start = i;
        if (!s && start >= 0) {
            out.push_back({start, i - 1});
            start = -1;
        }
    }
    if (start >= 0) out.push_back({start, last});
    return out;
}

} // namespace ot::app::trackcols

namespace ot::app::queuelist {

struct Sections {
    float rowH = 52, headH = 36;
    int count = 0;
    std::vector<int> breaks;
    std::vector<bool> queued;

    template <class Pred>
    void build(int slots, Pred isQueued) {
        count = std::max(0, slots);
        breaks.clear();
        queued.clear();
        for (int k = 0; k < count; ++k) {
            const bool q = isQueued(k);
            if (k == 0) queued.push_back(q);
            else if (q != queued.back()) {
                breaks.push_back(k);
                queued.push_back(q);
            }
        }
    }
    int runOf(int k) const;
    float rowY(int k) const;
    float headerY(int run) const;
    float height() const;
    int rowAt(float y) const;
    int insertAt(float y) const;
};

} // namespace ot::app::queuelist
