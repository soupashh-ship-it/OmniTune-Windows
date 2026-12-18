#include "ui/TrackTable.h"
#include "ui/Popups.h"

#include "ui/Controls.h"
#include "ui/Layout.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

namespace ot::ui {
namespace {
using Sort = core::TrackSortKey;
Rect box(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }
Rect slot(float x, Rect r) { return box(x, r.cy() - 14, 28, 28); }
Rect iconAt(float x, Rect r) { return box(x + 6, r.cy() - 8, 16, 16); }
std::wstring dateText(int64_t seconds) {
    if (seconds <= 0 || seconds > 253402300799LL) return {};
    using namespace std::chrono;
    const year_month_day date{floor<days>(sys_seconds{std::chrono::seconds{seconds}})};
    if (!date.ok()) return {};
    wchar_t out[24];
    swprintf_s(out, L"%04d-%02u-%02u", int(date.year()), unsigned(date.month()), unsigned(date.day()));
    return out;
}
std::wstring numberText(double n) {
    if (!std::isfinite(n) || n <= 0 || n > 10000) return {};
    return std::to_wstring(static_cast<int>(std::lround(n)));
}
}

TrackTable::TrackTable(Options options) : options_(options) { focusable = false; }

void TrackTable::changed(bool clearText) {
    if (pressed() && window()) window()->cancelPointerCapture();
    if (clearText) textCache_.clear();
    hover_ = pressedRow_ = drop_ = collapse_ = -1;
    dragging_ = false;
    nearEnd_ = false;
    if (model_.size() == 0 && focused()) window()->setFocus(nullptr);
    focusable = model_.size() > 0;
    requestLayout();
    invalidate();
}
void TrackTable::setRows(std::vector<TrackTableRow> rows) { model_.setRows(std::move(rows)); changed(true); }
void TrackTable::appendRows(std::vector<TrackTableRow> rows) { model_.append(std::move(rows)); changed(false); }
void TrackTable::setFilter(std::wstring filter) { model_.setFilter(std::move(filter)); changed(false); }
void TrackTable::setBpmRange(double low, double high) { model_.setBpmRange(low, high); changed(false); }
void TrackTable::setSort(Sort key, bool desc) { model_.setSort(key, desc); changed(false); }
void TrackTable::setColumns(uint32_t columns) { options_.columns = columns & app::trackcols::kAll; invalidate(); }
void TrackTable::setCompactRows(bool compact) {
    if (compact_ == compact) return;
    compact_ = compact;
    textCache_.clear();
    requestLayout();
    invalidate();
}
void TrackTable::setLoadingRows(int count) {
    loading_ = (std::clamp)(count, 0, 1000);
    requestLayout();
    invalidate();
}
void TrackTable::setHeaderDocked(bool docked) { docked_ = docked; invalidate(); }
void TrackTable::setCurrentTrack(std::string id, bool playing) {
    if (currentId_ == id && playing_ == playing) return;
    currentId_ = std::move(id);
    playing_ = playing;
    invalidate();
}
bool TrackTable::isCurrent(const TrackTableRow& row) const {
    return !currentId_.empty() && row.id == currentId_;
}

void TrackTable::selectRows(const std::vector<size_t>& indices) {
    model_.clearSelection();
    bool first = true;
    std::unordered_set<size_t> seen;
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
        const size_t i = *it;
        if (i >= model_.size() || !seen.insert(i).second) continue;
        model_.select(static_cast<int>(i), false, !first);
        first = false;
    }
    invalidate();
    notifySelectionChanged();
}

void TrackTable::notifySelectionChanged() {
    const auto fn = onSelectionChanged;
    if (fn) fn(model_.selectedRows());
}

TrackTable::RowMetrics TrackTable::rowMetrics() const {
    return compact_ ? RowMetrics{40, 28, 10, 4, 17, 21, 15} : RowMetrics{56, 40, 12, 9, 20, 29, 16};
}
float TrackTable::headerSpace() const { return options_.showHeader && (model_.size() || loading_) ? headerHeight : 0; }
float TrackTable::preferredHeight(float) {
    return headerSpace() + static_cast<float>(model_.size() + static_cast<size_t>(loading_)) * rowMetrics().height +
           (headerSpace() || model_.size() || loading_ ? 8.f : 0.f);
}
Rect TrackTable::rowRect(size_t index) const {
    const Rect r = rect();
    const float h = rowMetrics().height;
    return box(r.left, r.top + headerSpace() + static_cast<float>(index) * h, r.width(), h);
}
app::trackcols::Layout TrackTable::columnLayout() const {
    uint32_t cols = options_.columns;
    if (!model_.hasPlays()) cols &= ~static_cast<uint32_t>(app::trackcols::Plays);
    return app::trackcols::layout({rect().left, rect().width(), cols, compact_});
}

float TrackTable::headerY() const {
    float y = rect().top;
    if (docked_ || !headerSpace()) return y;
    for (const Widget* p = parent(); p; p = p->parent()) {
        if (const auto* scroll = dynamic_cast<const ScrollView*>(p)) {
            const Rect viewport = scroll->toWindow(scroll->rect());
            const float top = fromWindow({viewport.left, viewport.top + scroll->topInset}).y;
            y = (std::clamp)(top, y, (std::max)(y, rect().bottom - headerHeight - 8));
            break;
        }
    }
    return y;
}
int TrackTable::rowAt(float y) const {
    const float top = rect().top + headerSpace();
    if (!std::isfinite(y) || y < top) return -1;
    const float hy = headerY();
    if (headerSpace() && y >= hy && y < hy + headerLineHeight) return -1;
    const double index = std::floor((static_cast<double>(y) - top) / rowMetrics().height);
    return index >= 0 && index < static_cast<double>(model_.size()) ? static_cast<int>(index) : -1;
}

TrackTable::Hit TrackTable::hitAt(size_t i, Point p) const {
    const Rect r = rowRect(i);
    const auto col = columnLayout();
    if (options_.showMenu && slot(col.more, r).contains(p)) return Hit::More;
    if (options_.showLike && slot(col.heart, r).contains(p)) return Hit::Like;
    if (col.queueW > 0 && slot(col.queue, r).contains(p)) return Hit::Queue;
    if (col.numW > 0 && p.x >= col.num && p.x < col.num + col.numW) return Hit::Number;
    const float x = col.title + (options_.showArt ? rowMetrics().art + rowMetrics().artGap : 0);
    const auto m = rowMetrics();
    const auto* row = model_.row(i);
    if (row && !row->artist.empty() && p.x >= x && p.x < x + static_cast<float>(row->artist.size()) * 7 &&
        p.y >= r.top + m.artistY && p.y < r.top + m.artistY + m.artistH) return Hit::Artist;
    return Hit::Body;
}

Sort TrackTable::columnAt(float x) const {
    const auto c = columnLayout();
    auto in = [x](float left, float width) { return width > 0 && x >= left - 4 && x < left + width + 4; };
    if (in(c.title, c.titleW)) return Sort::Title;
    if (in(c.album, c.albumW)) return Sort::Album;
    if (in(c.year, c.yearW)) return Sort::Year;
    if (in(c.added, c.addedW)) return Sort::Added;
    if (in(c.plays, c.playsW)) return Sort::Plays;
    if (in(c.bpm, c.bpmW)) return Sort::Bpm;
    if (in(c.key, c.keyW)) return Sort::Key;
    if (in(c.dur, c.durW)) return Sort::Duration;
    return Sort::None;
}
void TrackTable::sortColumn(Sort key) {
    if (key == Sort::None) return;
    const bool firstDesc = key == Sort::Added || key == Sort::Plays || key == Sort::Duration;
    Sort next = key;
    bool desc = firstDesc;
    if (model_.sort() == key) {
        if (model_.descending() == firstDesc) desc = !firstDesc;
        else { next = Sort::None; desc = false; }
    }
    setSort(next, desc);
    const auto fn = onSortChanged;
    if (fn) fn(next, desc);
}
bool TrackTable::headerPress(Point pos, bool right) {
    if (!headerSpace()) return false;
    if (right) {
        const auto fn = onColumnMenu;
        if (fn) fn(pos);
    } else sortColumn(columnAt(fromWindow(pos).x));
    return true;
}

void TrackTable::paintHeader(Canvas& c, const Rect& bounds) {
    const auto cols = columnLayout();
    const float dx = bounds.left - rect().left;
    const auto& ink = colors();
    auto label = [&](float x, float width, const wchar_t* text, Sort key) {
        if (width <= 0) return;
        const bool active = key != Sort::None && model_.sort() == key;
        std::wstring s = text;
        if (active) s += model_.descending() ? L" ↓" : L" ↑";
        c.text(s, gfx::type::monoLabel, box(x + dx, bounds.top, width, headerLineHeight),
               active ? ink.fgPrimary : ink.fgTertiary, gfx::VAlign::Center);
    };
    label(cols.num, cols.numW, L"#", Sort::None);
    label(cols.title, cols.titleW, L"TITLE", Sort::Title);
    label(cols.album, cols.albumW, L"ALBUM", Sort::Album);
    label(cols.year, cols.yearW, L"YEAR", Sort::Year);
    label(cols.added, cols.addedW, L"ADDED", Sort::Added);
    label(cols.plays, cols.playsW, L"PLAYS", Sort::Plays);
    label(cols.bpm, cols.bpmW, L"BPM", Sort::Bpm);
    label(cols.key, cols.keyW, L"KEY", Sort::Key);
    label(cols.dur, cols.durW, L"TIME", Sort::Duration);
    c.hline(bounds.left, bounds.right, bounds.top + headerLineHeight, ink.hairDefault);
}

TrackTable::Texts& TrackTable::texts(size_t i) {
    const size_t source = model_.sourceIndex(i);
    auto it = textCache_.find(source);
    if (it != textCache_.end()) return it->second;
    if (textCache_.size() >= 256) textCache_.clear();
    const auto& r = *model_.row(i);
    Texts t;
    t.title = gfx::Text(r.title, gfx::type::body.withSize(compact_ ? 13.f : 14.f));
    t.artist = gfx::Text(r.artist, gfx::type::caption.withSize(compact_ ? 11.f : 12.f));
    t.album = gfx::Text(r.album, gfx::type::secondary);
    t.added = gfx::Text(dateText(r.addedAt), gfx::type::caption);
    t.year = gfx::Text(r.year > 0 ? std::to_wstring(r.year) : L"", gfx::type::caption);
    t.plays = gfx::Text(r.plays > 0 ? std::to_wstring(r.plays) : L"", gfx::type::caption);
    t.bpm = gfx::Text(numberText(r.bpm), gfx::type::caption);
    t.key = gfx::Text(r.musicalKey, gfx::type::caption);
    t.duration = gfx::Text(r.durationMs > 0 ? formatDuration(r.durationMs) : L"", gfx::type::monoDuration);
    return textCache_.emplace(source, std::move(t)).first->second;
}

void TrackTable::paintRow(Canvas& c, size_t i, Rect r, const app::trackcols::Layout& col) {
    const auto& row = *model_.row(i);
    auto& t = texts(i);
    const auto& ink = colors();
    const auto m = rowMetrics();
    const bool hot = hover_ == static_cast<int>(i) || (keyboardFocused() && model_.cursor() == static_cast<int>(i));
    const float alpha = row.playable ? 1.f : 0.38f;
    if (isCurrent(row) && !model_.selected(i)) c.fillRounded(r, 2, accent().tint06);
    if (model_.selected(i)) {
        c.fillRounded(r, 2, accent().tint12);
        c.fillRect(box(r.left, r.top, 2, r.height()), accent().base);
    } else if (hot) c.fillRounded(r, 2, ink.overlayHover);
    if (col.numW > 0) {
        if (model_.selectionCount() > 1 && model_.selected(i))
            c.icon("check", box(col.num, r.cy() - 8, 16, 16), accent().base);
        else if (hot && row.playable)
            c.icon(isCurrent(row) && playing_ ? "pause" : "play", box(col.num, r.cy() - 8, 16, 16), ink.fgPrimary);
        else if (isCurrent(row)) c.icon("volume-2", box(col.num, r.cy() - 8, 16, 16), accent().base);
        else c.text(std::to_wstring(options_.albumNumbering && row.number > 0 ? row.number : static_cast<int>(i + 1)),
                    gfx::type::monoDuration, box(col.num, r.top, col.numW, r.height()), ink.fgTertiary, gfx::VAlign::Center);
    }
    if (!row.provider.empty()) {
        const Rect art = box(r.left + 12, r.cy() - 20, 40, 40);
        if (row.cover.empty() || !c.renderer().drawCachedCover(row.cover, art, alpha, 4))
            c.fillRounded(art, 4, ink.bgRaised);
        const float x = art.right + 12;
        const float right = (std::max)(x, col.queue - 12);
        const float labelWidth = 64;
        c.text(row.title, gfx::type::body, box(x, r.top + 7, (std::max)(0.f, right - x - labelWidth), 22), ink.fgPrimary);
        c.text(row.provider, gfx::type::monoLabel, box((std::max)(x, right - labelWidth), r.top + 12, labelWidth, 18),
               ink.fgTertiary);
        std::wstring sub = row.artist;
        if (!sub.empty() && !row.album.empty()) sub += L"  -  ";
        const auto delta = static_cast<uint32_t>(sub.size());
        sub += row.album;
        const Rect subRect = box(x, r.top + 30, right - x, 19);
        if (row.subtitleHighlights.empty()) {
            c.text(sub, gfx::type::caption, subRect, ink.fgSecondary);
        } else {
            auto ranges = row.subtitleHighlights;
            for (auto& range : ranges) { range.first += delta; range.second += delta; }
            c.renderer().drawHighlightedText(sub, subRect, 11, ink.fgSecondary, accent().base,
                                              accent().tint12, ranges);
        }
        if (hot && col.queueW > 0) c.icon("search", iconAt(col.queue, r), ink.fgSecondary);
        return;
    }
    float x = col.title;
    if (options_.showArt) {
        const Rect art = box(x, r.cy() - m.art * 0.5f, m.art, m.art);
        if (row.cover.empty() || !c.renderer().drawCachedCover(row.cover, art, alpha, 2)) c.fillRounded(art, 2, ink.bgRaised);
        x += m.art + m.artGap;
    }
    float width = (std::max)(0.f, col.title + col.titleW - x);
    if (row.explicitContent && width > 36) {
        const Rect badge = box(x + width - 18, r.cy() - 8, 16, 16);
        c.strokeRounded(badge, 3, ink.hairDefault);
        c.text(L"E", gfx::type::monoLabel, badge, ink.fgSecondary, gfx::VAlign::Center, gfx::TextAlign::Center);
        width -= 24;
    }
    const bool alone = row.artist.empty();
    c.text(t.title, box(x, alone ? r.top : r.top + m.titleY, width, alone ? r.height() : m.titleH),
           (isCurrent(row) ? accent().base : ink.fgPrimary).mulAlpha(alpha), alone ? gfx::VAlign::Center : gfx::VAlign::Top);
    if (!alone) c.text(t.artist, box(x, r.top + m.artistY, width, m.artistH), ink.fgSecondary.mulAlpha(alpha));
    auto cell = [&](const gfx::Text& text, float left, float w) {
        if (w > 0) c.text(text, box(left, r.top, w, r.height()), ink.fgSecondary.mulAlpha(alpha), gfx::VAlign::Center);
    };
    cell(t.album, col.album, col.albumW);
    cell(t.year, col.year, col.yearW);
    cell(t.added, col.added, col.addedW);
    cell(t.plays, col.plays, col.playsW);
    cell(t.bpm, col.bpm, col.bpmW);
    cell(t.key, col.key, col.keyW);
    cell(t.duration, col.dur, col.durW);
    if (row.recommended && options_.recommendations) {
        c.icon("plus", iconAt(col.heart, r), ink.fgPrimary);
        if (hot && col.queueW > 0) c.icon("close", iconAt(col.queue, r), ink.fgSecondary);
    } else {
        if (options_.showLike && (row.liked || hot)) c.icon(row.liked ? "heart-filled" : "heart", iconAt(col.heart, r),
                                     row.liked ? accent().base : ink.fgSecondary);
        if (hot && col.queueW > 0 && row.playable) c.icon("queue", iconAt(col.queue, r), ink.fgSecondary);
    }
    if (options_.showMenu && hot) c.icon("more", iconAt(col.more, r), ink.fgSecondary);
}

void TrackTable::paint(Canvas& c) {
    const Rect clip = c.clip();
    const float top = rect().top + headerSpace();
    const auto range = TrackTableModel::visibleRange(top, rowMetrics().height, model_.size(), clip.top, clip.bottom);
    const auto cols = columnLayout();
    for (size_t i = range.first; i < range.end; ++i) paintRow(c, i, rowRect(i), cols);
    const auto loading = TrackTableModel::visibleRange(top + static_cast<float>(model_.size()) * rowMetrics().height,
                                                        rowMetrics().height, static_cast<size_t>(loading_),
                                                        clip.top, clip.bottom);
    for (size_t i = loading.first; i < loading.end; ++i) {
        const Rect r = rowRect(model_.size() + i);
        if (options_.showArt) c.fillRounded(box(cols.title, r.cy() - 14, 28, 28), 2, colors().skeletonBase);
        const float x = cols.title + (options_.showArt ? rowMetrics().art + rowMetrics().artGap : 0);
        c.fillRounded(box(x, r.cy() - 10, (std::min)(140.f, (std::max)(0.f, cols.title + cols.titleW - x)), 8), 2, colors().skeletonBase);
        c.fillRounded(box(x, r.cy() + 3, (std::min)(80.f, (std::max)(0.f, cols.title + cols.titleW - x)), 6), 2, colors().skeletonBase);
    }
    if (drop_ >= 0) c.hline(rect().left, rect().right, rowRect(static_cast<size_t>(drop_)).top, accent().base);
    if (headerSpace() && !docked_) {
        const float y = headerY();
        const Rect h = box(rect().left, y, rect().width(), headerLineHeight);
        if (h.intersects(clip)) {
            if (y > rect().top) c.fillRect(h, colors().bgBase);
            paintHeader(c, h);
        }
    }
    if (onNearEnd && !nearEnd_ && range.first < range.end && range.end >= model_.size() - (std::min)(model_.size(), size_t{30})) {
        nearEnd_ = true;
        const auto fn = onNearEnd;
        fn();
    }
}

void TrackTable::action(TrackAction kind, size_t index, bool selection) {
    if (!onAction || !model_.row(index)) return;
    std::vector<TrackTableRow> rows;
    if (selection && model_.selected(index) && model_.selectionCount() > 1) rows = model_.selectedRows();
    else rows.push_back(*model_.row(index));
    if (kind == TrackAction::Queue)
        for (auto& r : rows) r.recommended = false;
    if (kind == TrackAction::Queue)
        std::erase_if(rows, [](const auto& r) { return !r.playable; });
    if (kind == TrackAction::Remove)
        std::erase_if(rows, [](const auto& r) { return r.recommended; });
    const auto fn = onAction;
    if (!rows.empty()) fn(kind, rows);
}

void TrackTable::enableContextMenu(bool queue, bool artist, bool remove) {
    onTrackMenu = [this, queue, artist, remove](Point pos, const std::vector<TrackTableRow>& rows) {
        if (!window() || !onAction || rows.empty()) return;
        const auto dispatch = onAction;
        std::vector<MenuItem> items;
        const auto add = [&](const wchar_t* label, const char* icon, TrackAction action, bool destructive = false) {
            MenuItem item{label, icon, {}, [dispatch, rows, action] { dispatch(action, rows); }};
            item.destructive = destructive;
            items.push_back(std::move(item));
        };
        if (rows.front().playable) add(L"Play", "play", TrackAction::Play);
        if (queue && rows.front().playable) add(L"Add to queue", "queue", TrackAction::Queue);
        if (artist && !rows.front().artist.empty()) add(L"Go to artist", "artist", TrackAction::Artist);
        if (onTrackInfo) {
            const auto info = onTrackInfo;
            items.push_back({L"Track info", "info", {}, [info, row = rows.front()] { info(row); }});
        }
        if (remove) { items.push_back(MenuItem::sep()); add(L"Remove from playlist", "trash", TrackAction::Remove, true); }
        if (!items.empty()) Menu::open(window(), pos, std::move(items));
    };
}

void TrackTable::trackMenu(size_t index, Point pos) {
    if (!model_.row(index)) return;
    if (!model_.selected(index)) {
        model_.select(static_cast<int>(index));
        notifySelectionChanged();
    }
    invalidate();
    const auto fn = onTrackMenu;
    if (fn) {
        const auto rows = model_.selectedRows();
        fn(pos, rows);
    } else action(TrackAction::Menu, index, true);
}
bool TrackTable::canReorder() const {
    return reorderable_ && onReorder && model_.canReorder();
}

bool TrackTable::onMouseDown(const MouseEvent& e) {
    pressedRow_ = -1;
    pressedClicks_ = e.clicks;
    pressedCtrl_ = e.ctrl;
    pressedShift_ = e.shift;
    collapse_ = drop_ = -1;
    dragging_ = false;
    if (!docked_ && headerSpace() && e.pos.y >= headerY() && e.pos.y < headerY() + headerLineHeight) {
        if (e.button == MouseButton::Left || e.button == MouseButton::Right) {
            pressedRow_ = -2;
            pressedButton_ = e.button;
            pressPos_ = e.windowPos;
            return true;
        }
        return false;
    }
    const int i = rowAt(e.pos.y);
    if (i < 0 || (e.button != MouseButton::Left && e.button != MouseButton::Right)) return false;
    pressedRow_ = i;
    pressedButton_ = e.button;
    pressedHit_ = hitAt(static_cast<size_t>(i), e.pos);
    pressPos_ = e.windowPos;
    if (e.button == MouseButton::Right) {
        if (!model_.selected(i)) model_.select(i);
    } else if (pressedHit_ == Hit::Body && e.clicks == 1) {
        if (!e.ctrl && !e.shift && model_.selected(i) && model_.selectionCount() > 1) collapse_ = i;
        else model_.select(i, e.shift, e.ctrl);
    }
    invalidate();
    return true;
}

void TrackTable::onMouseMove(const MouseEvent& e) {
    hover_ = rowAt(e.pos.y);
    if (pressed() && pressedRow_ >= 0 && pressedButton_ == MouseButton::Left && pressedHit_ == Hit::Body &&
        canReorder() && std::hypot(e.windowPos.x - pressPos_.x, e.windowPos.y - pressPos_.y) > 6) {
        dragging_ = true;
        collapse_ = -1;
    }
    if (dragging_) {
        const float at = (e.pos.y - rect().top - headerSpace()) / rowMetrics().height;
        drop_ = static_cast<int>((std::clamp)(std::floor(at + 0.5f), 0.f, static_cast<float>(model_.size())));
    }
    invalidate();
}
void TrackTable::onMouseLeave() { hover_ = -1; invalidate(); }
void TrackTable::onPointerCancel() {
    pressedRow_ = drop_ = collapse_ = -1;
    dragging_ = false;
    pressedCtrl_ = pressedShift_ = false;
    notifySelectionChanged();
    invalidate();
}

void TrackTable::onMouseUp(const MouseEvent& e) {
    const int i = pressedRow_, drop = drop_, collapse = collapse_;
    const bool drag = dragging_;
    const Hit hit = pressedHit_;
    const bool modifiedSelection = pressedCtrl_ || pressedShift_;
    onPointerCancel();
    if (i == -2) {
        if (headerSpace() && e.pos.y >= headerY() && e.pos.y < headerY() + headerLineHeight)
            headerPress(e.windowPos, pressedButton_ == MouseButton::Right);
        return;
    }
    if (i < 0 || static_cast<size_t>(i) >= model_.size()) return;
    if (drag && drop >= 0 && canReorder()) {
        std::vector<size_t> rows;
        if (model_.selected(i)) {
            for (size_t n = 0; n < model_.size(); ++n) if (model_.selected(n)) rows.push_back(model_.sourceIndex(n));
        } else rows.push_back(model_.sourceIndex(i));
        const size_t before = static_cast<size_t>(drop) < model_.size() ? model_.sourceIndex(drop) :
            (model_.size() ? model_.sourceIndex(model_.size() - 1) + 1 : 0);
        const auto fn = onReorder;
        if (fn) fn(std::move(rows), before);
        return;
    }
    if (rowAt(e.pos.y) != i || hitAt(i, e.pos) != hit) return;
    if (e.button == MouseButton::Right) { if (options_.showMenu || onTrackMenu) trackMenu(i, e.windowPos); return; }
    switch (hit) {
    case Hit::Number:
        if (model_.selectionCount() > 1 && model_.selected(i)) {
            model_.select(i, false, true);
            notifySelectionChanged();
            invalidate();
        } else if (model_.row(i)->playable) {
            action(isCurrent(*model_.row(i)) ? TrackAction::TogglePlayback : TrackAction::Play, i, false);
        }
        break;
    case Hit::Artist: action(TrackAction::Artist, i, false); break;
    case Hit::Like:
        action(model_.row(i)->recommended && options_.recommendations ? TrackAction::AddRecommended : TrackAction::Like, i, false);
        break;
    case Hit::Queue:
        if (model_.row(i)->recommended && options_.recommendations) action(TrackAction::HideRecommended, i, false);
        else if (model_.row(i)->playable) action(TrackAction::Queue, i, true);
        break;
    case Hit::More: trackMenu(i, e.windowPos); break;
    case Hit::Body:
        if ((pressedClicks_ == 2 || (options_.singleClickPlay && !modifiedSelection)) &&
            model_.row(i)->playable) action(TrackAction::Play, i, false);
        else if (collapse >= 0) { model_.select(collapse); notifySelectionChanged(); }
        break;
    }
}

Rect TrackTable::focusRect() const {
    return model_.size() ? rowRect(static_cast<size_t>((std::max)(0, model_.cursor()))) : rect();
}
bool TrackTable::onKeyDown(const KeyEvent& e) {
    if (!model_.size() || e.alt) return false;
    const int n = static_cast<int>(model_.size()), cur = model_.cursor();
    if (e.ctrl && e.vk == 'A') { model_.selectAll(); notifySelectionChanged(); invalidate(); return true; }
    if (e.vk == VK_ESCAPE) {
        if (dragging_) { if (window()) window()->cancelPointerCapture(); else onPointerCancel(); return true; }
        if (model_.selectionCount() > 1) { model_.collapseSelection(); notifySelectionChanged(); invalidate(); return true; }
        return false;
    }
    if (options_.shiftEnterQueues && e.shift && !e.ctrl && e.vk == VK_RETURN && !e.repeat) {
        action(TrackAction::Queue, (std::max)(0, cur), false);
        return true;
    }
    if (e.ctrl && e.vk == VK_RETURN && !e.repeat) {
        if (cur < 0) return false;
        action(TrackAction::Queue, cur, true);
        return true;
    }
    if (e.ctrl) return false;
    if ((e.vk == VK_UP || e.vk == VK_DOWN) && !e.shift && onEdge &&
        ((e.vk == VK_UP && cur <= 0) || (e.vk == VK_DOWN && cur >= n - 1))) {
        const auto fn = onEdge;
        if (fn(e.vk == VK_UP ? -1 : 1)) return true;
    }
    int next = cur;
    switch (e.vk) {
    case VK_UP: next = (std::max)(0, cur - 1); break;
    case VK_DOWN: next = (std::min)(n - 1, cur + 1); break;
    case VK_PRIOR: next = (std::max)(0, cur - 10); break;
    case VK_NEXT: next = (std::min)(n - 1, (std::max)(0, cur) + 10); break;
    case VK_HOME: next = 0; break;
    case VK_END: next = n - 1; break;
    case VK_RETURN:
        next = (std::max)(0, cur);
        if (model_.row(next)->playable) action(TrackAction::Play, next, false);
        return true;
    case VK_APPS: case VK_F10: {
        if ((!options_.showMenu && !onTrackMenu) || (e.vk == VK_F10 && !e.shift)) return false;
        next = (std::max)(0, cur);
        if (!model_.selected(next)) model_.select(next);
        const Rect r = toWindow(rowRect(next));
        trackMenu(next, {r.left + 48, r.bottom});
        return true;
    }
    case VK_DELETE:
        if (!onAction || !model_.selectionCount() || e.repeat) return false;
        if (onAction) {
            const auto fn = onAction;
            auto rows = model_.selectedRows();
            std::erase_if(rows, [](const auto& r) { return r.recommended; });
            if (!rows.empty()) fn(TrackAction::Remove, rows);
        }
        return true;
    default: return false;
    }
    model_.select(next, e.shift);
    notifySelectionChanged();
    scrollIntoView(rowRect(static_cast<size_t>(next)));
    invalidate();
    return true;
}

} // namespace ot::ui
