#include "ui/TrackTableModel.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <limits>
#include <iterator>
#include <unordered_map>
#include <utility>

namespace ot::ui {
namespace {
std::wstring folded(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}
std::pair<int, int> keyOrder(const std::wstring& key) {
    if (key.size() < 2 || key.size() > 3) return {99, 0};
    int n = 0;
    for (size_t i = 0; i + 1 < key.size(); ++i) {
        if (key[i] < L'0' || key[i] > L'9') return {99, 0};
        n = n * 10 + (key[i] - L'0');
    }
    const wchar_t mode = static_cast<wchar_t>(std::towlower(key.back()));
    if (n < 1 || n > 12 || (mode != L'a' && mode != L'b')) return {99, 0};
    return {n, mode == L'a' ? 0 : 1};
}
}

void TrackTableModel::setRows(std::vector<TrackTableRow> rows) {
    rows_ = std::move(rows);
    rebuild();
}

void TrackTableModel::append(std::vector<TrackTableRow> rows) {
    rows_.insert(rows_.end(), std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
    rebuild();
}

void TrackTableModel::setFilter(std::wstring filter) {
    filter_ = folded(std::move(filter));
    rebuild();
}

void TrackTableModel::setBpmRange(double low, double high) {
    if (!std::isfinite(low) || !std::isfinite(high) || low <= 0 || high <= 0) low = high = 0;
    bpmLow_ = (std::min)(low, high);
    bpmHigh_ = (std::max)(low, high);
    rebuild();
}

void TrackTableModel::setSort(Sort sort, bool descending) {
    sort_ = sort;
    descending_ = sort != Sort::None && descending;
    rebuild();
}

void TrackTableModel::rebuild() {
    const std::string cursorKey = cursor_ >= 0 && static_cast<size_t>(cursor_) < view_.size()
        ? keys_[view_[cursor_]] : std::string{};
    const std::string anchorKey = anchor_ >= 0 && static_cast<size_t>(anchor_) < view_.size()
        ? keys_[view_[anchor_]] : std::string{};
    hasPlays_ = hasRecommendations_ = false;
    keys_.clear();
    keys_.reserve(rows_.size());
    std::unordered_map<std::string, size_t> occurrences;
    view_.clear();
    view_.reserve(rows_.size());
    for (size_t i = 0; i < rows_.size(); ++i) {
        const auto& r = rows_[i];
        hasPlays_ = hasPlays_ || r.plays > 0;
        hasRecommendations_ = hasRecommendations_ || r.recommended;
        const auto& id = r.key.empty() ? r.id : r.key;
        std::string base = (r.key.empty() ? "i" : "k") + std::to_string(id.size()) + ":" + id;
        const size_t occurrence = occurrences[base]++;
        keys_.push_back(base + ":" + std::to_string(occurrence));
        if (bpmHigh_ > 0 && (!std::isfinite(r.bpm) || r.bpm < bpmLow_ || r.bpm > bpmHigh_)) continue;
        if (!filter_.empty() && folded(r.title + L" " + r.artist + L" " + r.album).find(filter_) == std::wstring::npos)
            continue;
        view_.push_back(i);
    }
    if (sort_ != Sort::None) {
        // Fold text once per row, never inside the comparator.
        std::vector<std::wstring> text;
        if (sort_ == Sort::Title || sort_ == Sort::Album || sort_ == Sort::Key) {
            text.resize(rows_.size());
            for (size_t i : view_) {
                const auto& r = rows_[i];
                text[i] = folded(sort_ == Sort::Title ? r.title : sort_ == Sort::Album ? r.album : r.musicalKey);
            }
        }
        std::stable_sort(view_.begin(), view_.end(), [&](size_t a, size_t b) {
            const auto& x = rows_[a];
            const auto& y = rows_[b];
            int cmp = 0;
            auto compare = [&](const auto& l, const auto& r) { cmp = l < r ? -1 : r < l ? 1 : 0; };
            switch (sort_) {
            case Sort::Title: case Sort::Album: compare(text[a], text[b]); break;
            case Sort::Key: {
                const auto ka = keyOrder(text[a]), kb = keyOrder(text[b]);
                if ((ka.first == 99) != (kb.first == 99)) return ka.first != 99;
                compare(ka, kb);
                break;
            }
            case Sort::Added: compare(x.addedAt, y.addedAt); break;
            case Sort::Year: compare(x.year, y.year); break;
            case Sort::Plays: compare(x.plays, y.plays); break;
            case Sort::Duration: compare(x.durationMs, y.durationMs); break;
            case Sort::Bpm: {
                const bool ax = std::isfinite(x.bpm) && x.bpm > 0, by = std::isfinite(y.bpm) && y.bpm > 0;
                if (ax != by) return ax;
                if (ax) compare(x.bpm, y.bpm);
                break;
            }
            default: break;
            }
            return descending_ ? cmp > 0 : cmp < 0;
        });
    }
    cursor_ = anchor_ = -1;
    std::unordered_set<std::string> visibleSelection;
    for (size_t i = 0; i < view_.size(); ++i) {
        const auto& key = keys_[view_[i]];
        if (key == cursorKey) cursor_ = static_cast<int>(i);
        if (key == anchorKey) anchor_ = static_cast<int>(i);
        if (selected_.contains(key)) visibleSelection.insert(key);
    }
    selected_.swap(visibleSelection);
    if (anchor_ < 0) anchor_ = cursor_;
}

const TrackTableRow* TrackTableModel::row(size_t i) const {
    return i < view_.size() ? &rows_[view_[i]] : nullptr;
}
size_t TrackTableModel::sourceIndex(size_t i) const {
    return i < view_.size() ? view_[i] : rows_.size();
}
bool TrackTableModel::selected(size_t i) const {
    return i < view_.size() && selected_.contains(keys_[view_[i]]);
}

void TrackTableModel::select(int index, bool extend, bool toggle) {
    if (index < 0 || static_cast<size_t>(index) >= view_.size()) return;
    if (extend && anchor_ >= 0) {
        selected_.clear();
        for (int i = (std::min)(anchor_, index); i <= (std::max)(anchor_, index); ++i)
            selected_.insert(keys_[view_[i]]);
    } else {
        const auto& key = keys_[view_[index]];
        if (toggle) {
            if (!selected_.erase(key)) selected_.insert(key);
        } else {
            selected_.clear();
            selected_.insert(key);
        }
        anchor_ = index;
    }
    cursor_ = index;
}

void TrackTableModel::selectAll() {
    selected_.clear();
    for (size_t i : view_) selected_.insert(keys_[i]);
    if (!view_.empty() && cursor_ < 0) cursor_ = anchor_ = 0;
}

void TrackTableModel::clearSelection() {
    selected_.clear();
    cursor_ = anchor_ = -1;
}

void TrackTableModel::collapseSelection() {
    if (cursor_ >= 0) select(cursor_);
    else selected_.clear();
}

std::vector<TrackTableRow> TrackTableModel::displayedRows() const {
    std::vector<TrackTableRow> out;
    out.reserve(view_.size());
    for (size_t i : view_) out.push_back(rows_[i]);
    return out;
}

std::vector<TrackTableRow> TrackTableModel::selectedRows() const {
    std::vector<TrackTableRow> out;
    out.reserve(selected_.size());
    for (size_t i : view_) if (selected_.contains(keys_[i])) out.push_back(rows_[i]);
    return out;
}

TrackTableModel::Range TrackTableModel::visibleRange(float top, float h, size_t count, float a, float b) {
    if (!(h > 0) || !std::isfinite(top) || !std::isfinite(h) || !std::isfinite(a) || !std::isfinite(b) ||
        b <= a || b <= top || !count) return {};
    auto bounded = [count](double n) {
        if (n <= 0) return size_t{0};
        if (n >= static_cast<double>(count)) return count;
        return static_cast<size_t>(n);
    };
    const size_t first = bounded(std::floor((static_cast<double>(a) - top) / h));
    const size_t end = bounded(std::ceil((static_cast<double>(b) - top) / h));
    return {first, (std::max)(first, end)};
}

} // namespace ot::ui
