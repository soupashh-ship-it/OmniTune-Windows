#include "ui/ArtistTrackInfoPage.h"

#include "core/I18n.h"
#include "core/Wave3BHelpers.h"
#include "ui/CollapsingHeader.h"
#include "ui/Controls.h"
#include "ui/DetailActions.h"
#include "ui/LibraryView.h"
#include "ui/Popups.h"
#include "ui/ShelfTrack.h"
#include "ui/Shell.h"
#include "ui/ShellInternal.h"
#include "ui/TrackTable.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::ui::detail {
namespace {

void addSectionTitle(Column& body, std::wstring title) {
    auto* label = body.add<Label>(std::move(title), gfx::type::title);
    label->setVAlign(gfx::VAlign::Center);
}

void addMessage(Column& body, std::wstring title, std::wstring detail = {}) {
    auto* heading = body.add<Label>(std::move(title), gfx::type::body);
    heading->setWrap(true, 2);
    if (!detail.empty()) {
        auto* description = body.add<Label>(std::move(detail), gfx::type::secondary, Tone::Secondary);
        description->setWrap(true, 3);
    }
}

Button* addFlowButton(Column& body, ButtonKind kind, std::wstring label) {
    auto* row = body.add<Box>();
    row->hitTestVisible = false;
    auto* button = row->add<Button>(kind, std::move(label));
    row->onPreferredHeight = [](float) { return 40.f; };
    row->onLayout = [button](Box& owner) {
        const float width = (std::min)(owner.rect().width(), (std::max)(84.f, button->naturalWidth()));
        button->setRect(gfx::makeRect(0.f, 0.f, width, 40.f));
    };
    return button;
}

void openArtistByName(ShellState& state, std::wstring name) {
    if (name.empty()) return;
    if (state.route != Route::Artist) state.artistBackRoute = state.route;
    state.requestOpenArtistName = name;
    state.artistName = std::move(name);
    state.artistId.clear();
    state.artistBio.clear();
    state.artistCountry.clear();
    state.artistImage.clear();
    state.artistBanner.clear();
    state.artistMonthlyListeners = 0;
    state.artistTopTracks.clear();
    state.artistAlbums.clear();
    state.artistSingles.clear();
    state.artistCompilations.clear();
    state.artistAppearsOn.clear();
    state.artistUpcomingReleases.clear();
    state.artistAppearsOnLoaded = false;
    state.artistSimilar.clear();
    state.artistEvents.clear();
    state.artistLoading = true;
    state.artistStatus = L"Finding artist details…";
    state.scrolls[scrollIndexFor(ScrollSurface::Artist)] = {};
}

void openArtistRelease(ShellState& state, const ArtistReleaseUiState& release, Rect cover) {
    if (release.id.empty()) return;
    std::string id = release.id;
    if (id.find(':') == std::string::npos && id.size() == 22) id = "spotify:album:" + id;
    armCollectionCoverFlight(state, Route::Artist, cover, release.cover, 6.f);
    state.requestOpenAlbumId = id;
    state.albumId = id;
    state.albumIsPlaylist = id.rfind("spotify:playlist:", 0) == 0;
    state.albumBackRoute = Route::Artist;
    state.albumName.clear();
    state.albumArtist.clear();
    state.albumDate.clear();
    state.albumLabel.clear();
    state.albumCover.clear();
    state.albumTracks.clear();
    state.albumLoading = true;
    state.albumStatus = state.albumIsPlaylist ? L"Loading playlist tracks…" : L"Loading album details…";
    state.scrolls[scrollIndexFor(ScrollSurface::Album)] = {};
    state.route = Route::Album;
}

LibraryCell releaseCell(const ArtistReleaseUiState& release, size_t index, bool single) {
    LibraryCell cell;
    cell.key = (single ? "artist-single:" : "artist-album:") +
               (release.id.empty() ? std::to_string(index) : release.id);
    cell.title = release.title;
    cell.gridSubtitle = release.year;
    cell.listSubtitle = release.year;
    cell.meta = release.year;
    cell.cover = release.cover;
    cell.creator = {};
    cell.context = single ? "artist-single" : "artist-album";
    cell.playable = !release.id.empty();
    return cell;
}

void addReleaseShelf(CollapsingHeader& page, ShellState& state,
                     const std::vector<ArtistReleaseUiState>& releases,
                     std::wstring title, bool single) {
    if (releases.empty()) return;
    Column& body = page.page().body();
    addSectionTitle(body, std::move(title));
    auto* shelf = body.add<ShelfTrack>(state.windowWidth < 600);
    std::vector<LibraryCell> cells;
    cells.reserve(releases.size());
    for (size_t i = 0; i < releases.size(); ++i) cells.push_back(releaseCell(releases[i], i, single));
    shelf->setCells(std::move(cells));
    shelf->onOpen = [&state, shelf, single](uint32_t index) {
        const auto& items = single ? state.artistSingles : state.artistAlbums;
        if (index >= items.size()) return;
        const Rect card = shelf->toWindow(shelf->cardRect(index));
        const Rect art{card.left, card.top, card.left + card.width(), card.top + card.width()};
        openArtistRelease(state, items[index], art);
    };
}

class DiscographyTabs final : public Widget {
public:
    explicit DiscographyTabs(ShellState& state) : state_(state) {
        constexpr const wchar_t* names[] = {L"Albums", L"Singles", L"Compilations", L"Appears On"};
        for (int i = 0; i < 4; ++i) {
            tabs_[i] = add<Button>(ButtonKind::Tab, names[i]);
            tabs_[i]->setActive(i == 0);
            tabs_[i]->onClick = [this, i] { select(i); };
            shelves_[i] = add<ShelfTrack>(state.windowWidth < 600);
            rebuildShelf(i);
            shelves_[i]->setVisible(i == 0);
        }
        sortBtn_ = add<Button>(ButtonKind::Ghost, state_.artistDiscographySortAlpha ? ot::core::trW(L"Sort: A\u2013Z") : ot::core::trW(L"Sort: Newest"));
        sortBtn_->onClick = [this] {
            state_.artistDiscographySortAlpha = !state_.artistDiscographySortAlpha;
            sortBtn_->setLabel(state_.artistDiscographySortAlpha ? L"Sort: A\u2013Z" : L"Sort: Newest");
            for (int n = 0; n < 4; ++n) rebuildShelf(n);
            requestLayout(); invalidate();
        };
        viewAllBtn_ = add<Button>(ButtonKind::Ghost, state_.artistDiscographyViewAll ? ot::core::trW(L"Show fewer") : ot::core::trW(L"View all"));
        viewAllBtn_->onClick = [this] {
            state_.artistDiscographyViewAll = !state_.artistDiscographyViewAll;
            viewAllBtn_->setLabel(state_.artistDiscographyViewAll ? L"Show fewer" : L"View all");
            for (int n = 0; n < 4; ++n) rebuildShelf(n);
            requestLayout(); invalidate();
        };
    }
    float preferredHeight(float width) override {
        return 48 + (releases(active_).empty() ? 44 : shelves_[active_]->preferredHeight(width));
    }
    void layout() override {
        const float w = rect().width();
        const float tabW = (std::min)(124.f, (std::max)(74.f, (w - 220.f) / 4.f));
        for (int i = 0; i < 4; ++i) {
            tabs_[i]->setRect(gfx::makeRect(i * (tabW + 6.f), 0, tabW, 34));
            shelves_[i]->setRect(gfx::makeRect(0, 48, w, shelves_[i]->preferredHeight(w)));
        }
        if (w >= 640.f) {
            viewAllBtn_->setRect(gfx::makeRect(w - 92.f, 1, 92.f, 32));
            sortBtn_->setRect(gfx::makeRect(w - 208.f, 1, 108.f, 32));
        } else {
            sortBtn_->setRect({});
            viewAllBtn_->setRect({});
        }
    }
    void paint(Canvas& c) override {
        if (releases(active_).empty())
            c.text(active_ == 3 && !state_.artistAppearsOnLoaded
                       ? ot::core::trW(L"Fetching appearances\u2026")
                       : ot::core::trW(L"No releases available in this category."),
                   gfx::type::secondary, gfx::makeRect(0, rect().top + 48, rect().width(), 36), colors().fgTertiary);
        paintChildren(c);
    }
private:
    const std::vector<ArtistReleaseUiState>& releases(int i) const {
        if (i == 0) return state_.artistAlbums;
        if (i == 1) return state_.artistSingles;
        if (i == 2) return state_.artistCompilations;
        return state_.artistAppearsOn;
    }
    void rebuildShelf(int i) {
        std::vector<ArtistReleaseUiState> copy = releases(i);
        if (state_.artistDiscographySortAlpha) {
            std::sort(copy.begin(), copy.end(), [](const auto& a, const auto& b) { return a.title < b.title; });
        } else {
            std::sort(copy.begin(), copy.end(), [](const auto& a, const auto& b) { return a.year > b.year; });
        }
        if (!state_.artistDiscographyViewAll && copy.size() > 12) copy.resize(12);
        std::vector<LibraryCell> cells;
        cells.reserve(copy.size());
        for (size_t n = 0; n < copy.size(); ++n) cells.push_back(releaseCell(copy[n], n, i == 1));
        shelves_[i]->setCells(std::move(cells));
        shelves_[i]->onOpen = [this, copy, i](uint32_t n) {
            if (n < copy.size()) openArtistRelease(state_, copy[n], shelves_[i]->toWindow(shelves_[i]->cardRect(n)));
        };
    }
    void select(int i) {
        active_ = i;
        if (i == 3 && !state_.artistAppearsOnLoaded && !state_.artistId.empty()) {
            state_.requestArtistAppearsOn = true; // lazy fetch on tab click
        }
        for (int n = 0; n < 4; ++n) { tabs_[n]->setActive(n == i); shelves_[n]->setVisible(n == i); }
        requestLayout(); invalidate();
    }
    ShellState& state_;
    int active_ = 0;
    Button* tabs_[4]{};
    ShelfTrack* shelves_[4]{};
    Button* sortBtn_ = nullptr;
    Button* viewAllBtn_ = nullptr;
};

TrackTable* setArtistTrackTable(Widget& body, ShellState& state) {
    TrackTable::Options options;
    options.showArt = true;
    options.showLike = false;
    options.showMenu = false;
    options.singleClickPlay = true;
    options.shiftEnterQueues = true;
    options.columns = 0;
    auto* table = body.add<TrackTable>(options);
    table->enableFullContextMenu(state, false);
    enableDetailInfo(*table, state);
    table->setCompactRows(state.windowWidth < 600);
    std::vector<TrackTableRow> rows;
    const size_t maxVisible = state.artistTopTracksExpanded
        ? (std::min<size_t>)(10, state.artistTopTracks.size())
        : (std::min<size_t>)(5, state.artistTopTracks.size());
    rows.reserve(maxVisible);
    for (size_t i = 0; i < state.artistTopTracks.size() && rows.size() < maxVisible; ++i) {
        const auto& track = state.artistTopTracks[i];
        ot::core::TrackFilterContext fctx{};
        fctx.artistIsAi = state.artistIsAi;
        fctx.hideAiTracks = (state.aiFilter == "hide");
        if (ot::core::shouldHideArtistTrack(fctx)) continue;
        TrackTableRow row;
        row.id = track.id.empty() && !track.videoId.empty() ? "yt:" + track.videoId : track.id;
        row.key = "artist-top:" + std::to_string(i);
        row.title = track.title;
        row.artist = state.artistName;
        row.album = track.album;
        row.cover = track.cover;
        row.durationMs = track.durationMs;
        row.plays = track.plays; row.explicitContent = track.explicitContent;
        row.number = static_cast<int>(i + 1);
        row.playable = !track.id.empty() || !track.videoId.empty() || !track.title.empty();
        rows.push_back(std::move(row));
    }
    table->setRows(std::move(rows));
    table->setLoadingRows(state.artistLoading ? 5 : 0);
    table->setCurrentTrack(state.currentTrackId, state.playbackPlaying);
    table->onAction = [&state](TrackAction action, const std::vector<TrackTableRow>& selected) {
        if (selected.empty()) return;
        const auto& row = selected.front();
        size_t index = 0;
        constexpr std::string_view prefix = "artist-top:";
        if (!std::string_view(row.key).starts_with(prefix)) return;
        const std::string_view suffix(row.key.data() + prefix.size(), row.key.size() - prefix.size());
        const auto [end, error] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), index);
        if (error != std::errc{} || end != suffix.data() + suffix.size() || index >= state.artistTopTracks.size()) return;
        const auto& track = state.artistTopTracks[index];
        if (action == TrackAction::TogglePlayback) {
            state.requestTogglePlayback = true;
        } else if (action == TrackAction::Play) {
            state.requestPlayTrack = {};
            state.requestPlayTrack.active = true;
            state.requestPlayTrack.trackId = row.id;
            state.requestPlayTrack.videoId = track.videoId;
            state.requestPlayTrack.title = track.title;
            state.requestPlayTrack.artist = state.artistName;
            state.requestPlayTrack.album = track.album;
            state.requestPlayTrack.durationMs = track.durationMs;
        } else if (action == TrackAction::Queue && !track.videoId.empty()) {
            state.requestQueueVideoId = track.videoId;
            state.requestQueueVideoTitle = track.title;
            state.requestQueueVideoArtist = state.artistName;
            state.requestQueueVideoDurationMs = track.durationMs;
        }
    };
    return table;
}

class LatestReleaseCard final : public Widget {
public:
    explicit LatestReleaseCard(ShellState& state) : state_(state) { focusable = true; }
    const ArtistReleaseUiState* pickLatest() const {
        const std::string today = core::todayIsoDateUtc();
        for (const auto& r : state_.artistAlbums) {
            if (!r.releaseDateIso.empty() && core::isFutureReleaseDate(r.releaseDateIso, today)) continue;
            return &r;
        }
        return state_.artistAlbums.empty() ? nullptr : &state_.artistAlbums.front();
    }
    Rect playButtonRect() const {
        const Rect r = rect();
        const float artSize = (std::min)(84.f, (std::max)(48.f, r.height() - 28.f));
        const Rect art{r.left + 14.f, r.cy() - artSize * 0.5f, r.left + 14.f + artSize, r.cy() + artSize * 0.5f};
        return {art.right - 30.f, art.bottom - 30.f, art.right - 4.f, art.bottom - 4.f};
    }
    bool activatable() const override { return true; }
    bool onActivate() override {
        const auto* release = pickLatest();
        if (!release) return false;
        openArtistRelease(state_, *release, toWindow(rect()));
        return true;
    }
    bool onMouseDown(const MouseEvent& e) override { return e.button == MouseButton::Left; }
    void onMouseUp(const MouseEvent& e) override {
        if (!rect().contains(e.pos)) return;
        const auto* release = pickLatest();
        if (release && hovered() && playButtonRect().contains(e.pos)) {
            state_.requestPlayArtistRelease = true;
            state_.requestPlayArtistReleaseId = release->id;
            return;
        }
        onActivate();
    }
    void paint(Canvas& c) override {
        const auto* release = pickLatest();
        if (!release) return;
        const Rect r = rect();
        const std::string today = core::todayIsoDateUtc();
        const bool isNew = !release->releaseDateIso.empty() && core::isReleaseNewWithinDays(release->releaseDateIso, today, 30);
        c.fillRounded(r, radii().surface, colors().bgRaised);
        if (hovered()) c.fillRounded(r, radii().surface, colors().overlayHover);
        c.strokeRounded(r, radii().surface, hovered() ? accent().base : colors().hairDefault);
        const float artSize = (std::min)(84.f, (std::max)(48.f, r.height() - 28.f));
        const Rect art{r.left + 14.f, r.cy() - artSize * 0.5f, r.left + 14.f + artSize, r.cy() + artSize * 0.5f};
        if (release->cover.empty() || !c.renderer().drawCachedCover(release->cover, art, 1, radii().art)) {
            c.fillRounded(art, radii().art, colors().bgOverlay);
            c.strokeRounded(art, radii().art, colors().hairSubtle);
        }
        if (hovered()) {
            const Rect pb = playButtonRect();
            c.fillRounded(pb, pb.width() * 0.5f, accent().base);
            c.icon("play", pb.inset(6.f), colors().fgInverse);
        }
        const float tx = art.right + 14.f;
        const float tw = (std::max)(0.f, r.right - 14.f - tx);
        if (isNew) {
            const Rect pill{tx, r.cy() - 32.f, tx + 38.f, r.cy() - 14.f};
            c.fillRounded(pill, radii().badge, accent().base);
            c.text(gfx::Text(L"NEW", gfx::type::monoLabel), pill, colors().fgInverse);
            const std::wstring eyebrow = release->year.empty() ? L"LATEST RELEASE" : (L"LATEST \u00b7 " + release->year);
            c.text(eyebrow, gfx::type::monoLabel, {pill.right + 6.f, r.cy() - 30.f, tx + tw, r.cy() - 12.f}, colors().fgTertiary);
        } else {
            const std::wstring eyebrow = release->year.empty() ? L"LATEST RELEASE" : (L"LATEST RELEASE \u00b7 " + release->year);
            c.text(eyebrow, gfx::type::monoLabel, {tx, r.cy() - 30.f, tx + tw, r.cy() - 12.f}, colors().fgTertiary);
        }
        c.text(release->title, gfx::type::body.withSize(15), {tx, r.cy() - 10.f, tx + tw, r.cy() + 14.f}, colors().fgPrimary);
        c.text(ot::core::trW(L"Album"), gfx::type::caption, {tx, r.cy() + 14.f, tx + tw, r.cy() + 32.f}, colors().fgSecondary);
    }
private:
    ShellState& state_;
};

class ArtistOverview final : public Widget {
public:
    explicit ArtistOverview(ShellState& state) : state_(state) {
        table_ = setArtistTrackTable(*this, state);
        if (state.artistTopTracks.size() > 5) {
            expandBtn_ = add<Button>(ButtonKind::Ghost, state.artistTopTracksExpanded ? ot::core::trW(L"Show less") : ot::core::trW(L"Show more (10)"));
            expandBtn_->onClick = [&state] {
                state.artistTopTracksExpanded = !state.artistTopTracksExpanded;
            };
        }
        if (!state.artistAlbums.empty()) latest_ = add<LatestReleaseCard>(state);
    }
    float preferredHeight(float width) override {
        const bool side = latest_ && width >= 720;
        const float tw = side ? width - 328 : width;
        const float expandH = expandBtn_ ? 38.f : 0.f;
        return (std::max)(36 + table_->preferredHeight(tw) + expandH, side ? 152.f : 0.f) + (latest_ && !side ? 132.f : 0.f);
    }
    void layout() override {
        const float w = rect().width();
        const bool side = latest_ && w >= 720;
        const float tw = side ? w - 328 : w;
        const float th = table_->preferredHeight(tw);
        table_->setRect(gfx::makeRect(0, 36, tw, th));
        float belowTable = 36 + th;
        if (expandBtn_) {
            expandBtn_->setRect(gfx::makeRect(0, belowTable + 6.f, 136.f, 30.f));
            belowTable += 38.f;
        }
        if (latest_) latest_->setRect(gfx::makeRect(side ? tw + 20 : 0, side ? 36 : belowTable + 16.f,
                                                    side ? 308 : (std::min)(w, 420.f), 112));
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.text(ot::core::trW(L"Popular tracks"), gfx::type::sectionTitle, {r.left,r.top,r.right,r.top+30}, colors().fgPrimary);
        paintChildren(c);
    }
private:
    ShellState& state_;
    TrackTable* table_ = nullptr;
    Button* expandBtn_ = nullptr;
    LatestReleaseCard* latest_ = nullptr;
};

void addArtistSimilar(CollapsingHeader& page, ShellState& state) {
    if (state.artistSimilar.empty()) return;
    Column& body = page.page().body();
    addSectionTitle(body, L"Fans also like");
    auto* shelf = body.add<ShelfTrack>(state.windowWidth < 600);
    std::vector<LibraryCell> cells;
    cells.reserve(state.artistSimilar.size());
    for (size_t i = 0; i < state.artistSimilar.size(); ++i) {
        LibraryCell cell;
        cell.key = "artist-similar:" + std::to_string(i) + ":" + std::to_string(std::hash<std::wstring>{}(state.artistSimilar[i]));
        cell.title = state.artistSimilar[i];
        cell.gridSubtitle = L"Artist";
        cell.listSubtitle = L"Artist";
        cell.context = "artist-similar";
        cell.circle = true;
        cell.playable = true;
        cells.push_back(std::move(cell));
    }
    shelf->setCells(std::move(cells));
    shelf->onOpen = [&state](uint32_t index) {
        if (index < state.artistSimilar.size()) openArtistByName(state, state.artistSimilar[index]);
    };
}

void addBackButton(Column& body, ShellState& state, Route backRoute) {
    auto* back = addFlowButton(body, ButtonKind::Ghost, L"Back");
    back->setIcon("arrow-back");
    back->onClick = [&state, backRoute] {
        state.routeTransitionDirection = -1;
        state.routeTransitionDirectionExplicit = true;
        state.route = backRoute;
    };
}

void addCreditRows(Column& body, const ShellState& state) {
    addSectionTitle(body, L"Recording credits");
    auto* provider = body.add<Label>(state.trackInfoProvider.empty() ? L"MusicBrainz" : state.trackInfoProvider,
                                    gfx::type::secondary, Tone::Accent);
    provider->setWrap(true, 2);
    if (state.trackCredits.empty()) {
        addMessage(body, L"No recording credits were returned for this track.");
        return;
    }
    const size_t count = (std::min<size_t>)(13, state.trackCredits.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& credit = state.trackCredits[i];
        auto* row = body.add<Column>(4.f);
        row->add<Label>(credit.group, gfx::type::monoLabel, Tone::Tertiary);
        auto* name = row->add<Label>(credit.name, gfx::type::body);
        name->setWrap(true, 2);
        if (!credit.roles.empty()) {
            auto* roles = row->add<Label>(credit.roles, gfx::type::secondary, Tone::Secondary);
            roles->setWrap(true, 2);
        }
    }
}

void addGeniusFacts(Column& body, const ShellState& state) {
    addSectionTitle(body, L"Genius lyric facts");
    if (state.geniusFacts.empty()) {
        addMessage(body, L"No matching Genius lyric snippets were found.");
        return;
    }
    const size_t count = (std::min<size_t>)(4, state.geniusFacts.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& fact = state.geniusFacts[i];
        auto* card = body.add<Column>(6.f);
        auto* title = card->add<Label>(fact.title, gfx::type::body);
        title->setWrap(true, 2);
        auto* artist = card->add<Label>(fact.artist, gfx::type::secondary, Tone::Accent);
        artist->setWrap(true, 2);
        auto* snippet = card->add<Label>(fact.snippet, gfx::type::secondary, Tone::Secondary);
        snippet->setWrap(true);
    }
}

} // namespace

std::wstring formatCompactListeners(int64_t count) {
    if (count <= 0) return {};
    auto formatScaled = [](int64_t value, int64_t unit, const wchar_t* suffix) {
        const int64_t whole = value / unit;
        const int64_t tenth = ((value % unit) * 10 + unit / 2) / unit;
        if (tenth >= 10) return std::to_wstring(whole + 1) + suffix;
        if (whole >= 100 || tenth == 0) return std::to_wstring(whole) + suffix;
        return std::to_wstring(whole) + L"." + std::to_wstring(tenth) + suffix;
    };
    if (count >= 1'000'000'000) return formatScaled(count, 1'000'000'000, L"B");
    if (count >= 1'000'000) return formatScaled(count, 1'000'000, L"M");
    if (count >= 1'000) return formatScaled(count, 1'000, L"K");
    return std::to_wstring(count);
}

void populateArtistPage(CollapsingHeader& page, ShellState& state) {
    const bool hasPlayableTopTrack = std::any_of(state.artistTopTracks.begin(), state.artistTopTracks.end(),
        [](const ArtistTrackUiState& track) { return !track.videoId.empty(); });
    DetailHeaderData header;
    header.label = state.artistVerified ? L"\u2713 VERIFIED ARTIST" : L"ARTIST";
    if (state.artistIsAi) header.label += L" \u00b7 AI FLAGGED";
    if (state.artistIsBlocked) header.label += L" \u00b7 BLOCKED";
    header.title = state.artistName.empty() ? (state.artistLoading ? L"Loading artist\u2026" : L"Artist") : state.artistName;
    header.description = state.artistCountry;
    header.cover = state.artistImage;
    header.banner = state.artistBanner;
    header.cinematic = true;
    if (state.artistMonthlyListeners > 0)
        header.metadata = formatCompactListeners(state.artistMonthlyListeners) + L" monthly listeners";
    else if (!state.artistId.empty())
        header.metadata = std::to_wstring(state.artistTopTracks.size()) + L" top tracks";
    if (state.artistFollowers > 0) {
        if (!header.metadata.empty()) header.metadata += L" \u00b7 ";
        header.metadata += formatCompactListeners(state.artistFollowers) + L" followers";
    }
    header.stacked = state.windowWidth < 600;
    header.actions.push_back({L"Play", "play", true, hasPlayableTopTrack, [&state] {
        if (state.artistTopTracks.empty()) return;
        const auto& track = state.artistTopTracks.front();
        if (track.videoId.empty() && track.id.empty()) return;
        state.requestPlayTrack = {};
        state.requestPlayTrack.active = true;
        state.requestPlayTrack.trackId = track.id.empty() && !track.videoId.empty() ? "yt:" + track.videoId : track.id;
        state.requestPlayTrack.videoId = track.videoId;
        state.requestPlayTrack.title = track.title;
        state.requestPlayTrack.artist = state.artistName;
        state.requestPlayTrack.album = track.album;
        state.requestPlayTrack.durationMs = track.durationMs;
    }});
    header.actions.push_back({state.artistFollowed ? L"Following" : L"Follow", {}, false,
        state.artistFollowAvailable, [&state] { state.requestArtistFollow = true; }});
    header.actions.push_back({L"Shuffle", "shuffle", false, hasPlayableTopTrack,
        [&state] { state.requestArtistShuffle = true; }});
    header.actions.push_back({L"Radio", "radio", false, !state.artistId.empty(),
        [&state] { state.requestArtistStartRadio = true; }});
    header.actions.push_back({L"More", "more", false, true, [weakPage = page.weakSelf(), &state] {
        auto token = weakPage.lock();
        if (!token || !*token) return;
        auto& livePage = static_cast<CollapsingHeader&>(**token);
        auto* button = livePage.frame().buttons > .5f ? livePage.compactAction(4) : livePage.header().actionButton(4);
        if (!button || !button->window()) return;
        const Rect r = button->toWindow(button->rect());
        const bool pinned = std::any_of(state.homePins.begin(), state.homePins.end(),
                                        [&state](const auto& p) { return p.kind == "artist" && p.id == state.artistId; });
        std::vector<MenuItem> items;
        items.push_back({L"Play next", "play", {}, [&state] { state.requestArtistPlayNextTopTracks = true; }});
        items.push_back({L"Add to queue", "queue", {}, [&state] { state.requestArtistQueueTopTracks = true; }});
        items.push_back({L"Start artist radio", "radio", {}, [&state] { state.requestArtistStartRadio = true; }});
        items.push_back(MenuItem::sep());
        items.push_back({pinned ? L"Unpin from Home" : L"Pin to Home", "pin", {}, [&state] {
            state.requestPinTarget = {"artist", state.artistId, state.artistName, state.artistCountry, state.artistImage};
            state.requestTogglePin = true;
        }});
        items.push_back({state.artistFollowed ? L"Unfollow artist" : L"Follow artist", "heart", {}, [&state] {
            state.requestArtistFollow = true;
        }});
        items.push_back(MenuItem::sep());
        items.push_back({L"Copy artist link", "link", {}, [&state] {
            state.requestCardId = state.artistId;
            state.requestCardKind = "artist";
            state.requestCardAction = "copy-link";
            state.requestCardMenuAction = true;
        }});
        items.push_back({L"Share artist", "share", {}, [&state] { state.requestArtistShare = true; }});
        MenuItem block{L"Block artist", "stop", {}, [&state] { state.requestArtistBlock = true; }};
        block.destructive = true;
        items.push_back(std::move(block));
        Menu::open(button->window(), {r.left, r.bottom + 4}, std::move(items));
    }});
    page.setData(std::move(header));
    page.page().body().setGap(20.f);

    if (state.artistId.empty() && !state.artistLoading) {
        addMessage(page.page().body(), L"Choose an artist from Search to see top songs, releases, biography and similar artists.");
        return;
    }

    if (!state.artistTopTracks.empty() || state.artistLoading) {
        page.page().body().add<ArtistOverview>(state);
    } else {
        addMessage(page.page().body(), L"No top tracks are available for this artist.");
    }

    if (!state.artistFeaturingPlaylists.empty()) {
        addSectionTitle(page.page().body(), L"Playlists featuring " + (state.artistName.empty() ? L"this artist" : state.artistName));
        auto* shelf = page.page().body().add<ShelfTrack>(state.windowWidth < 600);
        std::vector<LibraryCell> cells;
        cells.reserve(state.artistFeaturingPlaylists.size());
        for (size_t i = 0; i < state.artistFeaturingPlaylists.size(); ++i) {
            const auto& pl = state.artistFeaturingPlaylists[i];
            LibraryCell cell;
            cell.key = "artist-feat:" + (pl.id.empty() ? std::to_string(i) : pl.id);
            cell.title = pl.title;
            cell.gridSubtitle = pl.year.empty() ? L"Playlist" : pl.year;
            cell.listSubtitle = cell.gridSubtitle;
            cell.cover = pl.cover;
            cell.icon = "playlist";
            cell.context = "artist-featuring";
            cell.playable = !pl.id.empty();
            cells.push_back(std::move(cell));
        }
        shelf->setCells(std::move(cells));
        shelf->onOpen = [&state, shelf](uint32_t idx) {
            if (idx < state.artistFeaturingPlaylists.size()) {
                openArtistRelease(state, state.artistFeaturingPlaylists[idx], shelf->toWindow(shelf->cardRect(idx)));
            }
        };
    }

    if (!state.artistBio.empty() || !state.artistTopCities.empty() || !state.artistGenres.empty()) {
        addSectionTitle(page.page().body(), L"About");
        auto* aboutCard = page.page().body().add<Column>(8.f);
        if (state.artistMonthlyListeners > 0 || state.artistFollowers > 0) {
            std::wstring stats;
            if (state.artistMonthlyListeners > 0) stats += formatCompactListeners(state.artistMonthlyListeners) + L" monthly listeners";
            if (state.artistFollowers > 0) {
                if (!stats.empty()) stats += L" \u00b7 ";
                stats += formatCompactListeners(state.artistFollowers) + L" followers";
            }
            aboutCard->add<Label>(std::move(stats), gfx::type::body, Tone::Primary);
        }
        if (!state.artistBio.empty()) {
            auto* bio = aboutCard->add<Label>(state.artistBio, gfx::type::secondary, Tone::Secondary);
            bio->setWrap(true, state.artistBioExpanded ? 0 : 3);
            if (state.artistBio.size() > 180) {
                auto* toggle = addFlowButton(*aboutCard, ButtonKind::Ghost, state.artistBioExpanded ? L"Show less" : L"Read more");
                toggle->onClick = [&state] { state.artistBioExpanded = !state.artistBioExpanded; };
            }
        }
        if (!state.artistTopCities.empty()) {
            std::wstring cities = L"Top cities: ";
            for (size_t i = 0; i < state.artistTopCities.size(); ++i) {
                if (i > 0) cities += L" \u00b7 ";
                cities += state.artistTopCities[i];
            }
            auto* cLbl = aboutCard->add<Label>(std::move(cities), gfx::type::caption, Tone::Secondary);
            cLbl->setWrap(true, 2);
        }
        if (!state.artistGenres.empty()) {
            std::wstring genres = L"Genres: ";
            for (size_t i = 0; i < state.artistGenres.size(); ++i) {
                if (i > 0) genres += L" \u00b7 ";
                genres += state.artistGenres[i];
            }
            auto* gLbl = aboutCard->add<Label>(std::move(genres), gfx::type::caption, Tone::Accent);
            gLbl->setWrap(true, 2);
        }
        if (!state.artistExternalLinks.empty()) {
            std::wstring links = L"Links: ";
            for (size_t i = 0; i < state.artistExternalLinks.size(); ++i) {
                if (i > 0) links += L" \u00b7 ";
                links += state.artistExternalLinks[i].first;
            }
            aboutCard->add<Label>(std::move(links), gfx::type::caption, Tone::Tertiary);
        }
    } else if (!state.artistLoading && !state.artistId.empty()) {
        addSectionTitle(page.page().body(), L"About");
        addMessage(page.page().body(), L"Artist biography is not available from this catalog.");
    }

    if (!state.artistStatus.empty()) {
        auto* status = page.page().body().add<Label>(state.artistStatus, gfx::type::secondary, Tone::Tertiary);
        status->setWrap(true, 3);
    }
    if (!state.artistLoading && !state.artistStatus.empty()) {
        auto* retry = addFlowButton(page.page().body(), ButtonKind::Secondary, L"Retry");
        retry->onClick = [&state] {
            if (state.artistId.starts_with("lookup:")) {
                if (state.artistName.empty()) {
                    state.artistStatus = L"No artist name available to retry.";
                    return;
                }
                state.requestOpenArtistName = state.artistName;
                state.artistLoading = true;
                state.artistStatus = L"Finding artist details…";
            } else if (!state.artistId.empty()) {
                state.requestOpenArtistId = state.artistId;
                state.artistLoading = true;
                state.artistStatus = L"Loading artist details…";
            } else if (!state.artistName.empty()) {
                state.requestOpenArtistName = state.artistName;
                state.artistLoading = true;
                state.artistStatus = L"Finding artist details…";
            } else {
                state.artistLoading = false;
                state.artistStatus = L"No artist selected to retry.";
            }
        };
    }

    if (!state.artistUpcomingReleases.empty()) {
        addSectionTitle(page.page().body(), L"Coming soon");
        auto* shelf = page.page().body().add<ShelfTrack>(state.windowWidth < 600);
        std::vector<LibraryCell> cells;
        for (size_t i = 0; i < state.artistUpcomingReleases.size(); ++i) {
            const auto& u = state.artistUpcomingReleases[i];
            LibraryCell c;
            c.key = "artist-upcoming:" + std::to_string(i);
            c.title = u.title;
            c.gridSubtitle = L"Announced release";
            c.listSubtitle = u.year;
            c.badge = u.year; // Aged Brass countdown badge (e.g. "7 JAN 2027")
            c.cover = u.cover;
            c.playable = false;
            cells.push_back(std::move(c));
        }
        shelf->setCells(std::move(cells));
    }

    addSectionTitle(page.page().body(), L"Discography");
    page.page().body().add<DiscographyTabs>(state);
    addArtistSimilar(page, state);
    if (!state.artistEvents.empty()) {
        addSectionTitle(page.page().body(), L"Upcoming events");
        for (const auto& event : state.artistEvents) {
            auto* line = page.page().body().add<Label>(event, gfx::type::secondary, Tone::Secondary);
            line->setWrap(true, 2);
        }
    }
}

struct AudioFacts {
    std::wstring bitrate, sampleRate;
};

AudioFacts readAudioFacts(const std::wstring& path, int64_t durationMs) {
    AudioFacts facts;
    if (path.empty()) return facts;
    std::ifstream input(std::filesystem::path(path), std::ios::binary);
    std::array<unsigned char, 64> bytes{};
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) return facts;
    const auto le32 = [&](int i) -> uint32_t {
        return uint32_t(bytes[i]) | uint32_t(bytes[i+1])<<8 | uint32_t(bytes[i+2])<<16 | uint32_t(bytes[i+3])<<24;
    };
    uint32_t rate = 0, bitrate = 0;
    if (std::string_view(reinterpret_cast<const char*>(bytes.data()), 4) == "RIFF" &&
        std::string_view(reinterpret_cast<const char*>(bytes.data()+8), 4) == "WAVE" &&
        std::string_view(reinterpret_cast<const char*>(bytes.data()+12), 4) == "fmt ") {
        rate = le32(24); bitrate = le32(28) * 8 / 1000;
    } else if (std::string_view(reinterpret_cast<const char*>(bytes.data()), 4) == "fLaC") {
        rate = (uint32_t(bytes[18]) << 12) | (uint32_t(bytes[19]) << 4) | (bytes[20] >> 4);
    }
    if (!bitrate && durationMs > 0) {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (!error) bitrate = static_cast<uint32_t>(size * 8 / durationMs);
    }
    if (rate) facts.sampleRate = std::to_wstring(rate) + L" Hz";
    if (bitrate) facts.bitrate = std::to_wstring(bitrate) + L" kbps";
    return facts;
}

void populateTrackInfoPage(Column& body, ShellState& state) {
    body.setGap(16.f);
    addBackButton(body, state, state.trackInfoBackRoute);
    auto* header = body.add<DetailHeader>();
    DetailHeaderData data;
    data.standalone = true;
    data.stacked = state.windowWidth < 600;
    data.label = ot::core::trW(L"TRACK INFO");
    data.title = state.trackInfoTitle.empty() ? L"Track info" : state.trackInfoTitle;
    data.description = state.trackInfoArtist;
    data.cover = state.trackInfoCover;
    data.metadata = state.trackInfoAlbum;
    header->setData(std::move(data));
    addSectionTitle(body, L"Audio details");
    auto* specs = body.add<Grid>(190.f, 12.f, [](float) { return 76.f; });
    const auto spec = [&](std::wstring label, std::wstring value) {
        auto* card = specs->add<Column>(6.f);
        card->add<Label>(std::move(label), gfx::type::monoLabel, Tone::Tertiary);
        auto* text = card->add<Label>(value.empty() ? ot::core::trW(L"Unavailable") : std::move(value), gfx::type::body);
        text->setWrap(true, 2);
    };
    spec(L"CODEC", state.trackInfoPath.empty() ? L"" : std::filesystem::path(state.trackInfoPath).extension().wstring());
    const auto facts = readAudioFacts(state.trackInfoPath, state.trackInfoDurationMs);
    spec(L"BITRATE", facts.bitrate);
    spec(L"SAMPLE RATE", facts.sampleRate);
    spec(L"DURATION", state.trackInfoDurationMs > 0 ? formatDuration(state.trackInfoDurationMs) : L"");
    spec(L"BPM / AUTOMIX", state.trackInfoBpm > 0 ? std::to_wstring(static_cast<int>(state.trackInfoBpm + .5)) : L"");
    auto* pathLabel = body.add<Label>(ot::core::trW(L"FILE PATH"), gfx::type::monoLabel, Tone::Tertiary);
    auto* path = body.add<Label>(state.trackInfoPath.empty() ? ot::core::trW(L"Unavailable") : state.trackInfoPath,
                                 gfx::type::secondary, Tone::Secondary);
    path->setWrap(true, 3);
    (void)pathLabel;
    if (state.trackInfoLoading) {
        auto* status = body.add<Label>(ot::core::trW(L"Looking up credits and Genius facts…"), gfx::type::secondary, Tone::Secondary);
        status->setWrap(true, 2);
        body.add<Spinner>(20.f);
        return;
    }

    if (!state.trackInfoStatus.empty()) {
        auto* status = body.add<Label>(state.trackInfoStatus, gfx::type::secondary, Tone::Tertiary);
        status->setWrap(true, 3);
        auto* retry = addFlowButton(body, ButtonKind::Secondary, L"Retry");
        retry->onClick = [&state] {
            state.trackInfoSelected = true;
            state.requestOpenTrackInfo = true;
            state.trackInfoLoading = true;
            state.trackInfoStatus.clear();
        };
    }

    addCreditRows(body, state);
    addGeniusFacts(body, state);
}

} // namespace ot::ui::detail
