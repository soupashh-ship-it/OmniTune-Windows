#include "ui/StatsReleasesPage.h"
#include "core/I18n.h"
#include "core/Util.h"
#include "core/WorldMap.h"

#include "ui/Anim.h"
#include "ui/Controls.h"
#include "ui/PageHost.h"
#include "ui/ShellInternal.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string_view>

namespace ot::ui::detail {
namespace {

using gfx::Rect;

constexpr std::array<std::wstring_view, 4> kRangeLabels{
    L"7D", L"30D", L"6M", L"ALL TIME"};
constexpr std::array<int, 4> kRangeIndices{0, 1, 3, 2};
constexpr std::array<const wchar_t*, 7> kDayLabels{
    L"MON", L"TUE", L"WED", L"THU", L"FRI", L"SAT", L"SUN"};

void openSearch(ShellState& state, std::wstring query, SearchFilterMode filter) {
    state.query = std::move(query);
    state.searchFilter = filter;
    state.searchResults.clear();
    state.searchError.clear();
    state.searchHasMore = false;
    state.searchContinuation.clear();
    state.scrolls[scrollIndexFor(ScrollSurface::Search)] = {};
    state.route = Route::Search;
}

void openRankedItem(ShellState& state, const ListeningStatsRowState& row, int kind) {
    if (kind == 3) { openSearch(state, row.title, SearchFilterMode::YouTubeAll); return; }
    if (kind == 0 && !row.id.empty()) {
        state.requestPlayTrack = {};
        state.requestPlayTrack.active = true;
        state.requestPlayTrack.trackId = row.id;
        state.requestPlayTrack.title = row.title;
        state.requestPlayTrack.artist = row.artist;
        state.requestPlayTrack.album = row.album;
        state.requestPlayTrack.coverSource = row.coverSource;
        return;
    }

    if (kind == 1) {
        state.artistBackRoute = Route::Stats;
        state.artistLoading = true;
        state.artistStatus = L"Loading artist details…";
        if (row.id.empty()) state.requestOpenArtistName = row.title;
        else state.requestOpenArtistId = row.id;
        state.route = Route::Artist;
        return;
    }

    if (kind == 2 && !row.id.empty()) {
        std::string id = row.id;
        if (id.find(':') == std::string::npos && id.size() == 22) id = "spotify:album:" + id;
        state.requestOpenAlbumId = id;
        state.albumBackRoute = Route::Stats;
        state.albumId = id;
        state.albumIsPlaylist = false;
        state.albumName.clear();
        state.albumArtist.clear();
        state.albumDate.clear();
        state.albumLabel.clear();
        state.albumCover.clear();
        state.albumTracks.clear();
        state.albumLoading = true;
        state.albumStatus = L"Loading album details…";
        state.scrolls[scrollIndexFor(ScrollSurface::Album)] = {};
        state.route = Route::Album;
        return;
    }

    std::wstring query = row.title;
    if (!row.artist.empty() && row.artist != row.title) query += L" " + row.artist;
    openSearch(state, std::move(query), SearchFilterMode::YouTubeAll);
}

class MetricCard final : public Widget {
public:
    MetricCard(std::wstring label, std::wstring value)
        : label_(std::move(label), gfx::type::monoLabel), value_(std::move(value), gfx::type::displayS.withSize(32)) {
        hitTestVisible = false;
    }
    float preferredHeight(float) override { return 96.0f; }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.fillRounded(r, radii().surface, colors().bgRaised);
        c.strokeRounded(r, radii().surface, colors().hairDefault);
        c.text(label_, {r.left + 14.0f, r.top + 12.0f, r.right - 12.0f, r.top + 28.0f},
               colors().fgSecondary, gfx::VAlign::Center);
        c.text(value_, {r.left + 14.0f, r.top + 34.0f, r.right - 12.0f, r.bottom - 8.0f},
               colors().fgPrimary, gfx::VAlign::Center);
    }

private:
    gfx::Text label_, value_;
};

class MetricGrid final : public Widget {
public:
    MetricGrid() { hitTestVisible = false; }
    float preferredHeight(float width) override {
        const int columns = columnsFor(width);
        const int rows = (static_cast<int>(children().size()) + columns - 1) / columns;
        return rows * 96.0f + (std::max)(0, rows - 1) * 12.0f;
    }
    void layout() override {
        constexpr float gap = 12.0f;
        const int columns = columnsFor(rect().width());
        const float cellWidth = (rect().width() - (columns - 1) * gap) / columns;
        for (std::size_t i = 0; i < children().size(); ++i) {
            const int row = static_cast<int>(i) / columns;
            const int column = static_cast<int>(i) % columns;
            const float x = column * (cellWidth + gap);
            const float y = row * (96.0f + gap);
            children()[i]->setRect({x, y, x + cellWidth, y + 96.0f});
        }
    }

private:
    static int columnsFor(float width) { return width >= 850 ? 4 : width >= 340 ? 2 : 1; }
};

class StatsHeatmap final : public Widget {
public:
    explicit StatsHeatmap(ShellState& state) : state_(&state) {
        focusable = true;
    }
    float preferredHeight(float width) override {
        const float cellHeight = cellHeightFor(width);
        return 52.0f + 7.0f * cellHeight + 6.0f * kGap + 12.0f + 20.0f + 16.0f;
    }
    Rect focusRect() const override { return cellRect(activeCell() / 24, activeCell() % 24); }
    std::wstring tooltip() const override { return readout(activeCell()); }
    bool activatable() const override { return true; }
    bool onActivate() override { return true; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        const int cell = cellAt(e.pos);
        if (cell < 0) return false;
        state_->listeningStatsHeatmapCursor = cell;
        invalidate();
        return true;
    }
    void onMouseUp(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return;
        if (const int cell = cellAt(e.pos); cell >= 0) {
            state_->listeningStatsHeatmapCursor = cell;
            invalidate();
        }
    }
    void onMouseMove(const MouseEvent& e) override {
        const int cell = cellAt(e.pos);
        if (cell == hot_) return;
        hot_ = cell;
        invalidate();
    }
    void onMouseLeave() override {
        if (hot_ < 0) return;
        hot_ = -1;
        invalidate();
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.ctrl || e.alt) return false;
        int day = activeCell() / 24;
        int hour = activeCell() % 24;
        switch (e.vk) {
        case VK_LEFT: hour = (std::max)(0, hour - 1); break;
        case VK_RIGHT: hour = (std::min)(23, hour + 1); break;
        case VK_UP: day = (std::max)(0, day - 1); break;
        case VK_DOWN: day = (std::min)(6, day + 1); break;
        case VK_HOME: hour = 0; break;
        case VK_END: hour = 23; break;
        default: return false;
        }
        state_->listeningStatsHeatmapCursor = day * 24 + hour;
        invalidate();
        return true;
    }
    void paint(Canvas& c) override {
        if (!state_) return;
        const Rect r = rect();
        c.fillRounded(r, radii().surface, colors().bgRaised);
        c.strokeRounded(r.inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        c.text(ot::core::trW(L"Listening Hours Heatmap"), gfx::type::sectionTitle,
               {r.left + 16.0f, r.top + 10.0f, r.right - 16.0f, r.top + 31.0f},
               colors().fgPrimary, gfx::VAlign::Center);
        c.text(ot::core::trW(L"Local time · Monday to Sunday"), gfx::type::monoLabel,
               {r.left + 16.0f, r.top + 32.0f, r.right - 16.0f, r.top + 48.0f},
               colors().fgTertiary, gfx::VAlign::Center);

        const auto& values = range().heatmapMs;
        const int64_t maxCell = *std::max_element(values.begin(), values.end());
        const float cellWidth = cellWidthFor(r.width());
        const float cellHeight = cellHeightFor(r.width());
        const float gridLeft = r.left + kLabelWidth;
        const float gridTop = r.top + kGridTop;
        const float step = cellWidth + kGap;
        const int selected = activeCell();
        const int shown = hot_ >= 0 ? hot_ : keyboardFocused() ? selected : busiest(values);

        for (int hour = 0; hour < 24; hour += cellWidth < 14.0f ? 6 : 3) {
            const float x = gridLeft + hour * step;
            c.text(std::to_wstring(hour), gfx::type::monoLabel,
                   {x, r.top + 48.0f, x + 30.0f, r.top + 63.0f}, colors().fgTertiary,
                   gfx::VAlign::Center);
        }
        for (int day = 0; day < 7; ++day) {
            const float y = gridTop + day * (cellHeight + kGap);
            c.text(kDayLabels[static_cast<std::size_t>(day)], gfx::type::monoLabel,
                   {r.left + 12.0f, y, r.left + 42.0f, y + cellHeight}, colors().fgTertiary,
                   gfx::VAlign::Center);
            for (int hour = 0; hour < 24; ++hour) {
                const std::size_t index = static_cast<std::size_t>(day * 24 + hour);
                const int64_t value = values[index];
                const float strength = maxCell > 0
                    ? std::sqrt(static_cast<float>(value) / static_cast<float>(maxCell)) : 0.0f;
                const Color fill = value > 0 ? accent().base.mulAlpha(0.16f + 0.84f * strength)
                                             : colors().bgBase;
                const Rect cell = cellRect(day, hour);
                c.fillRounded(cell, radii().badge, fill);
                if (static_cast<int>(index) == hot_)
                    c.strokeRounded(cell.inset(-1.0f), radii().badge, colors().fgPrimary, 1.5f);
            }
        }
        const float readoutTop = gridTop + 7.0f * cellHeight + 6.0f * kGap + 10.0f;
        const std::wstring line = shown >= 0 ? readout(shown)
            : maxCell > 0 ? L"Busiest hour: " + readout(busiest(values)) : L"No listening recorded in this period.";
        c.text(line, gfx::type::secondary,
               {r.left + 16.0f, readoutTop, r.right - 16.0f, readoutTop + 20.0f},
               colors().fgSecondary, gfx::VAlign::Center);
    }

private:
    static constexpr float kGap = 3.0f;
    static constexpr float kLabelWidth = 44.0f;
    static constexpr float kGridTop = 67.0f;
    int activeCell() const { return std::clamp(state_->listeningStatsHeatmapCursor, 0, 167); }
    const ListeningStatsRangeState& range() const {
        const int index = std::clamp(state_->listeningStatsRange, 0, 3);
        return state_->listeningStats[static_cast<std::size_t>(index)];
    }
    static float cellWidthFor(float width) {
        return (std::max)(6.0f, (width - kLabelWidth - 23.0f * kGap) / 24.0f);
    }
    static float cellHeightFor(float width) { return std::clamp(cellWidthFor(width), 14.0f, 22.0f); }
    Rect cellRect(int day, int hour) const {
        const Rect r = rect();
        const float width = cellWidthFor(r.width());
        const float height = cellHeightFor(r.width());
        return {r.left + kLabelWidth + hour * (width + kGap),
                r.top + kGridTop + day * (height + kGap),
                r.left + kLabelWidth + hour * (width + kGap) + width,
                r.top + kGridTop + day * (height + kGap) + height};
    }
    int cellAt(Point point) const {
        const Rect r = rect();
        const float width = cellWidthFor(r.width());
        const float height = cellHeightFor(r.width());
        const float x = point.x - r.left - kLabelWidth;
        const float y = point.y - r.top - kGridTop;
        if (x < 0 || y < 0) return -1;
        const int hour = static_cast<int>(x / (width + kGap));
        const int day = static_cast<int>(y / (height + kGap));
        if (hour < 0 || hour >= 24 || day < 0 || day >= 7) return -1;
        if (x - hour * (width + kGap) > width || y - day * (height + kGap) > height) return -1;
        return day * 24 + hour;
    }
    static int busiest(const std::array<int64_t, 7 * 24>& values) {
        return static_cast<int>(std::max_element(values.begin(), values.end()) - values.begin());
    }
    std::wstring readout(int index) const {
        index = std::clamp(index, 0, 167);
        const int day = index / 24;
        const int hour = index % 24;
        const int64_t minutes = range().heatmapMs[static_cast<std::size_t>(index)] / 60'000;
        std::wstring time = hour < 10 ? L"0" : L"";
        time += std::to_wstring(hour) + L":00";
        return std::wstring(kDayLabels[static_cast<std::size_t>(day)]) + L" · " + time + L" · " +
               std::to_wstring(minutes) + L" min";
    }

    ShellState* state_;
    int hot_ = -1;
};

class StatsRankRow final : public Widget {
public:
    StatsRankRow(ShellState& state, ListeningStatsRowState row, int kind, size_t rank, float ratio)
        : state_(state), row_(std::move(row)), kind_(kind), rank_(rank), ratio_(ratio) { focusable = true; setTooltip(row_.title); }
    bool activatable() const override { return true; }
    bool onActivate() override { openRankedItem(state_, row_, kind_); return true; }
    bool onMouseDown(const MouseEvent& e) override { return e.button == MouseButton::Left; }
    void onMouseUp(const MouseEvent& e) override { if (rect().contains(e.pos)) onActivate(); }
    void paint(Canvas& c) override {
        const Rect r = rect();
        if (hovered()) c.fillRounded(r, radii().surface, colors().overlayHover);
        c.text(std::to_wstring(rank_ + 1), gfx::type::monoDuration, {r.left+8,r.top,r.left+34,r.bottom-6},
               colors().fgTertiary, gfx::VAlign::Center);
        c.text(row_.title, gfx::type::body, {r.left+40,r.top,r.right-72,r.bottom-6},
               colors().fgPrimary, gfx::VAlign::Center);
        c.text(std::to_wstring(row_.streams), gfx::type::monoDuration, {r.right-64,r.top,r.right-8,r.bottom-6},
               colors().fgSecondary, gfx::VAlign::Center);
        const float y = r.bottom-5;
        c.fillRect({r.left+40,y,r.right-8,y+2}, colors().hairSubtle);
        c.fillRect({r.left+40,y,r.left+40+(r.width()-48)*ratio_,y+2}, accent().base);
    }
private:
    ShellState& state_;
    ListeningStatsRowState row_;
    int kind_;
    size_t rank_;
    float ratio_;
};

class StatsRankPanel final : public Widget {
public:
    StatsRankPanel(ShellState& state, std::wstring title, const std::vector<ListeningStatsRowState>& rows, int kind)
        : title_(add<Label>(std::move(title), gfx::type::sectionTitle)),
          rowCount_((std::min)(rows.size(), std::size_t{5})) {
        for (size_t i = 0; i < rowCount_; ++i)
            add<StatsRankRow>(state, rows[i], kind, i, rows.front().streams > 0 ? float(rows[i].streams)/rows.front().streams : 0);
        if (!rowCount_) empty_ = add<Label>(ot::core::trW(L"No tagged plays in this period."), gfx::type::secondary, Tone::Tertiary);
        hitTestVisible = false;
    }
    float preferredHeight(float) override { return 82.f + static_cast<float>(rowCount_) * 44.f; }
    void layout() override {
        const float w = rect().width();
        title_->setRect({16,10,w-16,36});
        if (empty_) { empty_->setRect({16,42,w-16,70}); return; }
        for (size_t i = 0; i < rowCount_; ++i)
            children()[i+1]->setRect({8, 42+float(i)*44, w-8, 86+float(i)*44});
    }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), radii().surface, colors().bgRaised);
        c.strokeRounded(rect(), radii().surface, colors().hairDefault);
        paintChildren(c);
    }
private:
    Label* title_;
    Label* empty_ = nullptr;
    size_t rowCount_;
};

class StatsRankColumns final : public Widget {
public:
    StatsRankColumns(ShellState& state, const ListeningStatsRangeState& stats) {
        panels_[0] = add<StatsRankPanel>(state, L"Top Artists", stats.topArtists, 1);
        panels_[1] = add<StatsRankPanel>(state, L"Top Tracks", stats.topTracks, 0);
        panels_[2] = add<StatsRankPanel>(state, L"Top Albums", stats.topAlbums, 2);
        panels_[3] = add<StatsRankPanel>(state, L"Top Genres", stats.topGenres, 3);
        hitTestVisible = false;
    }
    float preferredHeight(float width) override {
        const int cols = columns(width), rows = (4 + cols - 1) / cols;
        return rows * 302.f + (rows-1)*12;
    }
    void layout() override {
        const int cols = columns(rect().width());
        const float width = (rect().width() - (cols-1)*12) / cols;
        for (int i=0;i<4;++i) {
            const float x = (i%cols)*(width+12), y = (i/cols)*314.f;
            panels_[i]->setRect({x,y,x+width,y+302});
        }
    }
private:
    static int columns(float width) { return width >= 1200 ? 4 : width >= 680 ? 2 : 1; }
    StatsRankPanel* panels_[4]{};
};

class RangeStrip final : public Widget {
public:
    explicit RangeStrip(ShellState& state) {
        for (std::size_t i = 0; i < kRangeLabels.size(); ++i) {
            auto* button = add<Button>(ButtonKind::Chip, std::wstring(kRangeLabels[i]));
            button->setActive(state.listeningStatsRange == kRangeIndices[i]);
            button->onClick = [&state, i] { state.listeningStatsRange = kRangeIndices[i]; };
        }
        hitTestVisible = false;
    }
    float preferredHeight(float) override { return 38.0f; }
    void layout() override {
        constexpr float gap = 6.0f;
        float left = 0.0f;
        for (const auto& child : children()) {
            auto* button = static_cast<Button*>(child.get());
            const float width = (std::min)(button->naturalWidth(), (rect().width() - gap * 3) / 4);
            child->setRect({left, 0.0f, left + width, 36.0f});
            left += width + gap;
        }
    }

private:
};

class ImportButtons final : public Widget {
public:
    explicit ImportButtons(ShellState& state) {
        auto* importLastFm = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Import Last.fm files"));
        auto* clearLastFm = add<Button>(ButtonKind::Secondary,
            L"Clear Last.fm · " + std::to_wstring(state.lastfmImportedCount));
        auto* importListenBrainz = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Import ListenBrainz files"));
        auto* clearListenBrainz = add<Button>(ButtonKind::Secondary,
            L"Clear ListenBrainz · " + std::to_wstring(state.listenBrainzImportedCount));
        clearLastFm->setEnabled(state.lastfmImportedCount > 0 && !state.analyticsImportBusy);
        clearListenBrainz->setEnabled(state.listenBrainzImportedCount > 0 && !state.analyticsImportBusy);
        importLastFm->setEnabled(!state.analyticsImportBusy);
        importListenBrainz->setEnabled(!state.analyticsImportBusy);
        importLastFm->onClick = [&state] {
            if (!state.analyticsImportBusy) state.requestImportLastfmHistory = true;
        };
        clearLastFm->onClick = [&state] {
            if (state.lastfmImportedCount > 0 && !state.analyticsImportBusy)
                state.requestClearLastfmHistory = true;
        };
        importListenBrainz->onClick = [&state] {
            if (!state.analyticsImportBusy) state.requestImportListenBrainzHistory = true;
        };
        clearListenBrainz->onClick = [&state] {
            if (state.listenBrainzImportedCount > 0 && !state.analyticsImportBusy)
                state.requestClearListenBrainzHistory = true;
        };
        hitTestVisible = false;
    }
    float preferredHeight(float width) override {
        const int columns = width >= 720.0f ? 4 : 2;
        const int rows = (4 + columns - 1) / columns;
        return rows * 36.0f + (rows - 1) * 8.0f;
    }
    void layout() override {
        constexpr float gap = 8.0f;
        const int columns = rect().width() >= 720.0f ? 4 : 2;
        const int rows = (4 + columns - 1) / columns;
        const float width = (rect().width() - (columns - 1) * gap) / columns;
        for (int i = 0; i < 4; ++i) {
            const int row = i / columns;
            const int column = i % columns;
            const float left = column * (width + gap);
            const float top = row * 44.0f;
            children()[static_cast<std::size_t>(i)]->setRect({left, top, left + width, top + 36.0f});
        }
        (void)rows;
    }

private:
};

class ReleaseCard final : public Widget {
public:
    ReleaseCard(ShellState& state, NewReleaseCardState release)
        : state_(&state), release_(std::move(release)), title_(release_.title, gfx::type::body),
          subtitle_(release_.subtitle, gfx::type::caption) {
        focusable = true;
        setTooltip(release_.subtitle.empty() ? release_.title : release_.title + L" · " + release_.subtitle);
    }
    float preferredHeight(float) override { return 276.0f; }
    bool activatable() const override { return true; }
    bool onActivate() override { open(); return true; }
    bool onMouseDown(const MouseEvent& e) override { return e.button == MouseButton::Left; }
    void onMouseUp(const MouseEvent& e) override { if (e.button == MouseButton::Left && rect().contains(e.pos)) open(); }
    LPCWSTR cursor() const override { return IDC_HAND; }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.fillRounded(r, radii().surface, colors().bgRaised);
        c.strokeRounded(r.inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        const Rect art = artRect();
        paintCoverArt(c.renderer(), *state_, art, release_.coverSource, radii().art, L"♫");
        c.text(title_, {r.left + 12.0f, art.bottom + 10.0f, r.right - 12.0f, art.bottom + 32.0f},
               colors().fgPrimary, gfx::VAlign::Center);
        c.text(subtitle_, {r.left + 12.0f, art.bottom + 34.0f, r.right - 12.0f, r.bottom - 10.0f},
               colors().fgSecondary, gfx::VAlign::Top);
    }

private:
    Rect artRect() const {
        const Rect r = rect();
        const float side = (std::min)(190.0f, (std::max)(64.0f, r.width() - 28.0f));
        const float left = r.left + (r.width() - side) * 0.5f;
        return {left, r.top + 14.0f, left + side, r.top + 14.0f + side};
    }
    void open() {
        if (!state_) return;
        if (release_.kind == "album" && !release_.id.empty()) {
            std::string id = release_.id;
            if (id.find(':') == std::string::npos && id.size() == 22) id = "spotify:album:" + id;
            armCollectionCoverFlight(*state_, Route::Album, toWindow(artRect()), release_.coverSource, 8.0f);
            state_->requestOpenAlbumId = id;
            state_->albumId = id;
            state_->albumBackRoute = Route::NewReleases;
            state_->albumName.clear();
            state_->albumArtist.clear();
            state_->albumDate.clear();
            state_->albumLabel.clear();
            state_->albumCover.clear();
            state_->albumTracks.clear();
            state_->albumLoading = true;
            state_->albumIsPlaylist = false;
            state_->albumStatus = L"Loading album details…";
            state_->scrolls[scrollIndexFor(ScrollSurface::Album)] = {};
            state_->route = Route::Album;
            return;
        }
        const SearchFilterMode filter = release_.kind == "artist" ? SearchFilterMode::YouTubeArtists
            : release_.kind == "playlist" ? SearchFilterMode::YouTubePlaylists
                                            : SearchFilterMode::YouTubeSongs;
        openSearch(*state_, release_.searchQuery.empty() ? release_.title : release_.searchQuery, filter);
    }

    ShellState* state_;
    NewReleaseCardState release_;
    gfx::Text title_, subtitle_;
};

class ReleaseGrid final : public Grid {
public:
    explicit ReleaseGrid(float minCellWidth) : Grid(minCellWidth, 18.0f, [](float) { return 276.0f; }) {}
};

class YearReviewCard final : public Widget {
public:
    explicit YearReviewCard(ShellState& state) : state_(&state) { hitTestVisible = false; }
    void paint(Canvas& c) override {
        if (!state_) return;
        const Rect card = rect();
        c.fillRounded(card, radii().surface, colors().bgRaised);
        c.strokeRounded(card.inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        if (state_->yearReviewSlides.empty()) {
            c.text(ot::core::trW(L"No listening history for a Year Review yet."), gfx::type::title,
                   {card.left + 32.0f, card.top + 78.0f, card.right - 32.0f, card.top + 118.0f},
                   colors().fgPrimary, gfx::VAlign::Center, gfx::TextAlign::Center);
            c.text(ot::core::trW(L"Play music or import a Last.fm / ListenBrainz history file from Library."), gfx::type::secondary,
                   {card.left + 32.0f, card.top + 130.0f, card.right - 32.0f, card.top + 170.0f},
                   colors().fgSecondary, gfx::VAlign::Center, gfx::TextAlign::Center);
            return;
        }

        const int slideIndex = std::clamp(state_->yearReviewSlide, 0,
                                          static_cast<int>(state_->yearReviewSlides.size()) - 1);
        const auto& slide = state_->yearReviewSlides[static_cast<std::size_t>(slideIndex)];
        const uint64_t elapsed = state_->animationTimeMs >= state_->yearReviewSlideStartedAtMs
            ? state_->animationTimeMs - state_->yearReviewSlideStartedAtMs : 0;
        const float fade = state_->reduceMotion || state_->yearReviewSlideStartedAtMs == 0
            ? 1.0f : std::clamp(static_cast<float>(elapsed) / 300.0f, 0.0f, 1.0f);
        if (!state_->reduceMotion && state_->yearReviewSlideStartedAtMs != 0 && elapsed < 300) frame::requestNext();
        const float inset = card.width() < 700.0f ? 22.0f : 36.0f;
        const bool compact = card.height() < 340.0f;
        const float coverRight = card.width() < 700.0f ? card.left + 178.0f : card.left + 232.0f;
        const Rect cover{card.left + inset, card.top + inset, coverRight, card.bottom - inset};
        c.fillRounded(cover, radii().art, accent().base.mulAlpha(0.22f));
        c.strokeRounded(cover, radii().art, accent().base.mulAlpha(0.48f), 1.0f);
        c.text(L"OT", gfx::type::displayS.withSize(compact ? 40.0f : 50.0f),
               {cover.left + 8.0f, cover.top + (compact ? 14.0f : 20.0f), cover.right - 8.0f, cover.top + 82.0f},
               accent().base.mulAlpha(fade), gfx::VAlign::Center, gfx::TextAlign::Center);
        c.text(std::to_wstring(slideIndex + 1) + L" / " + std::to_wstring(state_->yearReviewSlides.size()),
               gfx::type::monoLabel,
               {cover.left + 8.0f, cover.bottom - 40.0f, cover.right - 8.0f, cover.bottom - 14.0f},
               colors().fgSecondary, gfx::VAlign::Center, gfx::TextAlign::Center);
        const float textLeft = cover.right + (card.width() < 700.0f ? 28.0f : 48.0f);
        const float textRight = card.right - inset;
        const float eyebrowTop = card.top + (compact ? 26.0f : 72.0f);
        const float headlineTop = card.top + (compact ? 52.0f : 112.0f);
        const float headlineBottom = card.top + (compact ? 140.0f : 236.0f);
        const float detailTop = card.top + (compact ? 146.0f : 246.0f);
        c.text(slide.eyebrow, gfx::type::monoLabel,
               {textLeft, eyebrowTop, textRight, eyebrowTop + 24.0f}, accent().base.mulAlpha(fade), gfx::VAlign::Center);
        c.text(slide.headline, gfx::type::displayS.withSize(compact ? 26.0f : 36.0f),
               {textLeft, headlineTop, textRight, headlineBottom}, colors().fgPrimary, gfx::VAlign::Center);
        c.text(slide.detail, gfx::type::secondary,
               {textLeft, detailTop, textRight, card.bottom - 40.0f}, colors().fgSecondary, gfx::VAlign::Top);
        constexpr float dotGap = 14.0f;
        const float dotStart = (card.left + card.right - static_cast<float>(state_->yearReviewSlides.size() - 1) * dotGap) * 0.5f;
        for (std::size_t i = 0; i < state_->yearReviewSlides.size(); ++i) {
            const float x = dotStart + static_cast<float>(i) * dotGap;
            c.fillRounded({x, card.bottom - 24.0f, x + 6.0f, card.bottom - 18.0f}, 3.0f,
                          static_cast<int>(i) == slideIndex ? accent().base : colors().fgTertiary.mulAlpha(0.42f));
        }
    }

private:
    ShellState* state_;
};

class YearReviewRoutePage final : public Widget {
public:
    YearReviewRoutePage(ShellState& state) : state_(&state) {
        title_ = add<Label>(ot::core::trW(L"Your Year in Music"), gfx::type::displayS.withSize(30.0f));
        subtitle_ = add<Label>(yearLabel(), gfx::type::secondary, Tone::Secondary);
        card_ = add<YearReviewCard>(state);
        back_ = add<Button>(ButtonKind::Ghost, ot::core::trW(L"Back to Library"));
        previous_ = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Previous"));
        next_ = add<Button>(ButtonKind::Primary, ot::core::trW(L"Next"));
        local_ = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Save local list"));
        spotify_ = add<Button>(ButtonKind::Secondary, state.yearReviewExportBusy ? ot::core::trW(L"Saving…") : L"Spotify");
        status_ = add<Label>(state.yearReviewStatus, gfx::type::caption, Tone::Tertiary);
        back_->onClick = [&state] { goBack(state); };
        previous_->onClick = [&state] { moveSlide(state, -1); };
        next_->onClick = [&state] { moveSlide(state, 1); };
        local_->setEnabled(!state.yearReviewTracks.empty());
        local_->onClick = [&state] {
            if (!state.yearReviewTracks.empty()) state.requestYearReviewLocalExport = true;
        };
        spotify_->setEnabled(!state.yearReviewTracks.empty() && !state.yearReviewExportBusy);
        spotify_->onClick = [&state] {
            if (!state.yearReviewTracks.empty() && !state.yearReviewExportBusy)
                state.requestYearReviewSpotifyExport = true;
        };
        hitTestVisible = false;
    }
    void layout() override {
        const float width = rect().width();
        const float height = rect().height();
        title_->setRect({0.0f, 20.0f, width, 58.0f});
        subtitle_->setRect({0.0f, 62.0f, width, 86.0f});
        const float cardBottom = (std::max)(106.0f, height - 82.0f);
        card_->setRect({0.0f, 106.0f, width, cardBottom});
        back_->setRect({0.0f, height - 52.0f, 154.0f, height - 12.0f});
        previous_->setRect({width - 394.0f, height - 52.0f, width - 308.0f, height - 12.0f});
        next_->setRect({width - 298.0f, height - 52.0f, width - 212.0f, height - 12.0f});
        local_->setRect({width - 198.0f, height - 52.0f, width - 104.0f, height - 12.0f});
        spotify_->setRect({width - 92.0f, height - 52.0f, width, height - 12.0f});
        status_->setRect({168.0f, height - 44.0f, (std::max)(168.0f, width - 410.0f), height - 18.0f});
        previous_->setEnabled(state_->yearReviewSlides.size() > 1);
        next_->setEnabled(state_->yearReviewSlides.size() > 1);
    }

private:
    static std::wstring yearLabel(const ShellState& state) {
        return state.yearReviewYear > 0
            ? std::to_wstring(state.yearReviewYear) + L" · a look back at your listening"
            : L"A look back at your listening";
    }
    std::wstring yearLabel() const { return yearLabel(*state_); }
    static void moveSlide(ShellState& state, int delta) {
        if (state.yearReviewSlides.empty()) return;
        const int count = static_cast<int>(state.yearReviewSlides.size());
        state.yearReviewSlide = (state.yearReviewSlide + delta + count) % count;
        state.yearReviewSlideStartedAtMs = state.animationTimeMs;
    }
    static void goBack(ShellState& state) {
        state.routeTransitionDirection = -1;
        state.routeTransitionDirectionExplicit = true;
        state.route = Route::Library;
    }

    ShellState* state_;
    Label* title_ = nullptr;
    Label* subtitle_ = nullptr;
    YearReviewCard* card_ = nullptr;
    Button* back_ = nullptr;
    Button* previous_ = nullptr;
    Button* next_ = nullptr;
    Button* local_ = nullptr;
    Button* spotify_ = nullptr;
    Label* status_ = nullptr;
};

// Wave 2C (D7-30): Native Direct2D Artist Geography World Map (Equal Earth projection)
class WorldMapPanel final : public Widget {
public:
    explicit WorldMapPanel(ShellState& state) : state_(&state) { focusable = true; }
    float preferredHeight(float) override { return 300.0f; }
    bool onMouseDown(const MouseEvent& e) override { return e.button == MouseButton::Left; }
    void onMouseUp(const MouseEvent& e) override {
        if (e.button != MouseButton::Left || !state_) return;
        const int hit = countryAt(e.pos);
        if (hit >= 0 && static_cast<std::size_t>(hit) < state_->worldMapCountries.size()) {
            state_->selectedWorldMapCountryCode = state_->worldMapCountries[static_cast<std::size_t>(hit)].code;
            state_->requestOpenWorldMapCountry = true;
            invalidate();
        }
    }
    void paint(Canvas& c) override {
        if (!state_) return;
        const Rect r = rect();
        c.fillRounded(r, radii().surface, colors().bgRaised);
        c.strokeRounded(r.inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        c.text(ot::core::trW(L"Artist World Map"), gfx::type::sectionTitle,
               {r.left + 16.0f, r.top + 10.0f, r.right - 16.0f, r.top + 32.0f},
               colors().fgPrimary, gfx::VAlign::Center);
        c.text(ot::core::trW(L"Equal Earth projection · Click a country marker to discover artists"), gfx::type::monoLabel,
               {r.left + 16.0f, r.top + 32.0f, r.right - 16.0f, r.top + 48.0f},
               colors().fgTertiary, gfx::VAlign::Center);

        const Rect map{r.left + 16.0f, r.top + 54.0f, r.right - 16.0f, r.bottom - 44.0f};
        c.fillRounded(map, radii().surface, colors().bgBase);
        c.strokeRounded(map, radii().surface, colors().hairSubtle, 1.0f);

        // Subtle latitude/longitude graticule
        for (int lat = -60; lat <= 60; lat += 30) {
            const auto pL = mapPoint(map, static_cast<double>(lat), -180.0);
            const auto pR = mapPoint(map, static_cast<double>(lat), 180.0);
            c.renderer().fillRect({pL.first, pL.second, pR.first, pL.second + 1.0f}, colors().hairSubtle.mulAlpha(0.35f), 0.0f);
        }
        // Faint baseline dots for known world regions
        for (const auto& geo : ot::core::knownWorldMapCountries()) {
            const auto pt = mapPoint(map, geo.latDeg, geo.lonDeg);
            c.renderer().fillCircle(pt.first, pt.second, 3.0f, colors().fgTertiary.mulAlpha(0.18f));
        }

        int maxPlays = 1;
        for (const auto& item : state_->worldMapCountries) maxPlays = (std::max)(maxPlays, item.playCount);
        for (const auto& item : state_->worldMapCountries) {
            const auto pt = mapPoint(map, item.latDeg, item.lonDeg);
            const float ratio = std::sqrt(static_cast<float>(item.playCount) / static_cast<float>(maxPlays));
            const float radius = 6.0f + 13.0f * ratio;
            const bool selected = (item.code == state_->selectedWorldMapCountryCode);
            c.renderer().fillCircle(pt.first, pt.second, radius, accent().base.mulAlpha(selected ? 0.92f : 0.62f));
            if (selected) {
                c.renderer().fillCircle(pt.first, pt.second, radius + 3.0f, accent().base.mulAlpha(0.24f));
            }
            const std::wstring codeW(item.code.begin(), item.code.end());
            c.text(codeW, gfx::type::monoLabel,
                   {pt.first - 14.0f, pt.second - 8.0f, pt.first + 14.0f, pt.second + 8.0f},
                   colors().bgBase, gfx::VAlign::Center, gfx::TextAlign::Center);
        }

        std::wstring footer = ot::core::trW(L"Play or import music to map artist origins across the globe.");
        if (!state_->worldMapCountries.empty()) {
            const auto* shown = &state_->worldMapCountries.front();
            for (const auto& item : state_->worldMapCountries) {
                if (item.code == state_->selectedWorldMapCountryCode) { shown = &item; break; }
            }
            footer = ot::core::I18n::countryName(ot::core::I18n::get().current(), shown->code, ot::core::toUtf8(shown->name)) +
                     L" (" + std::to_wstring(shown->playCount) + L" " + ot::core::trW(L"plays") + L")";
            if (!shown->topArtists.empty()) footer += L"  ·  Top: " + shown->topArtists;
        }
        c.text(footer, gfx::type::secondary,
               {r.left + 16.0f, r.bottom - 34.0f, r.right - 16.0f, r.bottom - 10.0f},
               colors().fgSecondary, gfx::VAlign::Center);
    }

private:
    static std::pair<float, float> mapPoint(const Rect& map, double latDeg, double lonDeg) {
        const auto p = ot::core::projectEqualEarth(latDeg, lonDeg);
        const float nx = (p.x + 2.71f) / 5.42f;
        const float ny = (1.32f - p.y) / 2.64f;
        return {map.left + 12.0f + nx * (map.width() - 24.0f),
                map.top + 10.0f + ny * (map.height() - 20.0f)};
    }
    int countryAt(Point pos) const {
        const Rect r = rect();
        const Rect map{r.left + 16.0f, r.top + 54.0f, r.right - 16.0f, r.bottom - 44.0f};
        for (std::size_t i = 0; i < state_->worldMapCountries.size(); ++i) {
            const auto& item = state_->worldMapCountries[i];
            const auto pt = mapPoint(map, item.latDeg, item.lonDeg);
            const float dx = pos.x - pt.first, dy = pos.y - pt.second;
            if (dx * dx + dy * dy <= 22.0f * 22.0f) return static_cast<int>(i);
        }
        return -1;
    }
    ShellState* state_;
};

} // namespace

void populateListeningStatsPage(Column& body, ShellState& state) {
    body.add<Label>(ot::core::trW(L"LISTENING STATS · YEAR IN REVIEW · HEATMAP · IMPORTS"),
                    gfx::type::monoLabel, Tone::Tertiary);
    body.add<Label>(ot::core::trW(L"Listening Stats"), gfx::type::displayS.withSize(36.0f));

    body.add<RangeStrip>(state);


    if (!state.analyticsImportStatus.empty())
        body.add<Label>(state.analyticsImportStatus, gfx::type::secondary, Tone::Tertiary)->setWrap(true, 2);

    const int period = std::clamp(state.listeningStatsRange, 0, 3);
    const auto& stats = state.listeningStats[static_cast<std::size_t>(period)];
    std::wostringstream hours;
    hours << std::fixed << std::setprecision(1) << static_cast<double>(stats.totalPlayedMs) / 3'600'000.0 << L" hrs";
    auto* tiles = body.add<MetricGrid>();
    tiles->add<MetricCard>(L"LISTENING TIME", hours.str());
    tiles->add<MetricCard>(L"STREAMS", std::to_wstring(stats.streams));
    tiles->add<MetricCard>(L"DISTINCT SONGS", std::to_wstring(stats.distinctTracks));
    tiles->add<MetricCard>(L"DISTINCT ARTISTS", std::to_wstring(stats.distinctArtists));

    if (stats.streams == 0)
        body.add<Label>(ot::core::trW(L"No plays in this period. Import listening history or choose a longer period."),
                        gfx::type::secondary, Tone::Tertiary)->setWrap(true, 2);
    if (stats.streams > 0) {
        body.add<StatsHeatmap>(state);
        body.add<StatsRankColumns>(state, stats);
    }
    body.add<WorldMapPanel>(state);
    {
        auto* yrRow = body.add<Box>();
        yrRow->onPreferredHeight = [](float) { return 40.0f; };
        auto* yearReview = yrRow->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Open Year Review \u2192"));
        yearReview->onClick = [&state] { state.requestOpenYearReview = true; };
        yrRow->onLayout = [yearReview](Box& b) {
            const float bw = (std::min)(b.rect().width(), (std::max)(180.0f, yearReview->naturalWidth() + 24.0f));
            yearReview->setRect({0.0f, 0.0f, bw, 38.0f});
        };
    }
    body.add<Label>(ot::core::trW(L"History sources"), gfx::type::sectionTitle);
    body.add<ImportButtons>(state);

    if (!state.libraryHistory.empty()) {
        body.add<Label>(ot::core::trW(L"Recent Plays"), gfx::type::sectionTitle);
        const std::size_t count = (std::min)(state.libraryHistory.size(), std::size_t{8});
        for (std::size_t i = 0; i < count; ++i) {
            const auto& item = state.libraryHistory[state.libraryHistory.size() - 1 - i];
            std::wstring label = item.track;
            auto* row = body.add<Button>(ButtonKind::Ghost, std::move(label));
            row->setTrailing(item.artist);
            row->setTooltip(item.album);
            row->onClick = [&state, item] {
                std::wstring query = item.track;
                if (!item.artist.empty()) query += L" " + item.artist;
                openSearch(state, std::move(query), SearchFilterMode::YouTubeSongs);
            };
        }
    }
}

void populateNewReleasesPage(Column& body, ShellState& state) {
    body.add<Label>(ot::core::trW(L"NEW RELEASES · SPOTIFY & OPEN CATALOG"), gfx::type::monoLabel, Tone::Tertiary);
    body.add<Label>(ot::core::trW(L"New Releases"), gfx::type::displayS.withSize(40.0f));
    if (state.newReleases.empty()) {
        if (state.newReleasesLoading) body.add<Spinner>(20.0f);
        const std::wstring message = state.newReleasesLoading ? L"Finding new releases…"
            : !state.newReleasesStatus.empty() ? state.newReleasesStatus
                                               : L"No new releases are available right now.";
        body.add<Label>(message, gfx::type::secondary, state.newReleasesLoading ? Tone::Tertiary : Tone::Secondary)
            ->setWrap(true, 3);
        return;
    }
    if (state.newReleasesLoading || !state.newReleasesStatus.empty()) {
        if (state.newReleasesLoading) body.add<Spinner>(16.0f);
        body.add<Label>(state.newReleasesStatus.empty() ? ot::core::trW(L"Refreshing releases…") : state.newReleasesStatus,
                        gfx::type::caption, Tone::Tertiary)->setWrap(true, 2);
    }

    const Rect host = shellPageHostRect(state);
    const PageMargins margins = PageMargins::forWidth(static_cast<float>(state.windowWidth));
    const float bodyWidth = (std::max)(1.0f, host.width() - 2.0f * margins.x);
    const float cappedMinCell = (std::max)(176.0f, (bodyWidth + 18.0f) / 6.0f - 18.0f);
    auto* grid = body.add<ReleaseGrid>(cappedMinCell);
    for (const auto& release : state.newReleases) grid->add<ReleaseCard>(state, release);
}

void populateYearReviewPage(Widget& parent, ShellState& state, const Rect& content) {
    auto* page = parent.add<YearReviewRoutePage>(state);
    page->setRect({content.left, content.top, content.right, content.bottom});
}

} // namespace ot::ui::detail
