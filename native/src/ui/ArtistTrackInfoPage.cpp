#include "ui/ArtistTrackInfoPage.h"

#include "ui/CollapsingHeader.h"
#include "ui/Controls.h"
#include "ui/LibraryView.h"
#include "ui/ShelfTrack.h"
#include "ui/Shell.h"
#include "ui/ShellInternal.h"
#include "ui/TrackTable.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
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
    state.requestOpenArtistName = name;
    state.artistName = std::move(name);
    state.artistId.clear();
    state.artistBio.clear();
    state.artistCountry.clear();
    state.artistImage.clear();
    state.artistMonthlyListeners = 0;
    state.artistTopTracks.clear();
    state.artistAlbums.clear();
    state.artistSingles.clear();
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

void setArtistTrackTable(CollapsingHeader& page, ShellState& state) {
    Column& body = page.page().body();
    TrackTable::Options options;
    options.showArt = false;
    options.showLike = false;
    options.showMenu = false;
    options.singleClickPlay = true;
    options.shiftEnterQueues = true;
    auto* table = body.add<TrackTable>(options);
    table->setCompactRows(state.windowWidth < 600);
    std::vector<TrackTableRow> rows;
    rows.reserve(state.artistTopTracks.size());
    for (size_t i = 0; i < state.artistTopTracks.size(); ++i) {
        const auto& track = state.artistTopTracks[i];
        TrackTableRow row;
        row.id = track.id.empty() && !track.videoId.empty() ? "yt:" + track.videoId : track.id;
        row.key = "artist-top:" + std::to_string(i);
        row.title = track.title;
        row.artist = state.artistName;
        row.album = track.album;
        row.durationMs = track.durationMs;
        row.number = static_cast<int>(i + 1);
        row.playable = !track.id.empty() || !track.videoId.empty() || !track.title.empty();
        rows.push_back(std::move(row));
    }
    table->setRows(std::move(rows));
    table->setLoadingRows(state.artistLoading ? 5 : 0);
    table->setCurrentTrack(state.currentTrackId, state.playbackPlaying);
    if (!state.artistTopTracks.empty() || state.artistLoading) {
        table->setHeaderDocked(true);
        page.setColumnHeaderHeight(TrackTable::headerHeight);
        page.setDockPainter([table](Canvas& canvas, Rect bounds) { table->paintHeader(canvas, bounds); });
        page.setDockPress([table](const MouseEvent& event) {
            table->headerPress(event.windowPos, event.button == MouseButton::Right);
        });
    }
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
}

void addArtistSimilar(CollapsingHeader& page, ShellState& state) {
    if (state.artistSimilar.empty()) return;
    Column& body = page.page().body();
    addSectionTitle(body, L"Similar artists");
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

void populateArtistPage(CollapsingHeader& page, ShellState& state) {
    const bool hasPlayableTopTrack = std::any_of(state.artistTopTracks.begin(), state.artistTopTracks.end(),
        [](const ArtistTrackUiState& track) { return !track.videoId.empty(); });
    DetailHeaderData header;
    header.label = L"ARTIST";
    header.title = state.artistName.empty() ? (state.artistLoading ? L"Loading artist…" : L"Artist") : state.artistName;
    header.description = state.artistCountry;
    header.cover = state.artistImage;
    if (state.artistMonthlyListeners > 0)
        header.metadata = std::to_wstring(state.artistMonthlyListeners) + L" monthly listeners";
    else if (!state.artistId.empty())
        header.metadata = std::to_wstring(state.artistTopTracks.size()) + L" top tracks";
    header.stacked = state.windowWidth < 600;
    header.actions.push_back({L"Play top tracks", {}, true, hasPlayableTopTrack, [&state] {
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
    header.actions.push_back({L"Queue top tracks", {}, false, hasPlayableTopTrack, [&state] {
        if (!state.artistTopTracks.empty()) state.requestArtistQueueTopTracks = true;
    }});
    page.setData(std::move(header));
    page.page().body().setGap(20.f);

    if (state.artistId.empty() && !state.artistLoading) {
        addMessage(page.page().body(), L"Choose an artist from Search to see top songs, releases, biography and similar artists.");
        return;
    }

    if (!state.artistTopTracks.empty() || state.artistLoading) {
        setArtistTrackTable(page, state);
    } else {
        addMessage(page.page().body(), L"No top tracks are available for this artist.");
    }

    if (!state.artistBio.empty()) {
        addSectionTitle(page.page().body(), L"About");
        auto* bio = page.page().body().add<Label>(state.artistBio, gfx::type::secondary, Tone::Secondary);
        bio->setWrap(true);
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
            if (state.artistId.starts_with("lookup:")) state.requestOpenArtistName = state.artistName;
            else state.requestOpenArtistId = state.artistId;
            state.artistLoading = true;
            state.artistStatus = state.artistId.starts_with("lookup:") ? L"Finding artist details…" : L"Loading artist details…";
        };
    }

    addReleaseShelf(page, state, state.artistAlbums, L"Albums", false);
    addReleaseShelf(page, state, state.artistSingles, L"Singles & EPs", true);
    addArtistSimilar(page, state);
    if (!state.artistEvents.empty()) {
        addSectionTitle(page.page().body(), L"Upcoming events");
        for (const auto& event : state.artistEvents) {
            auto* line = page.page().body().add<Label>(event, gfx::type::secondary, Tone::Secondary);
            line->setWrap(true, 2);
        }
    }
}

void populateTrackInfoPage(Column& body, ShellState& state) {
    body.setGap(16.f);
    addBackButton(body, state, state.trackInfoBackRoute);
    auto* title = body.add<Label>(L"Credits & facts", gfx::type::displayXL.withSize(32));
    title->setVAlign(gfx::VAlign::Center);
    auto* metadata = body.add<Label>(
        state.trackInfoTitle + (state.trackInfoArtist.empty() ? L"" : L"  •  " + state.trackInfoArtist) +
            (state.trackInfoAlbum.empty() ? L"" : L"  •  " + state.trackInfoAlbum),
        gfx::type::secondary, Tone::Secondary);
    metadata->setWrap(true, 2);

    if (state.trackInfoLoading) {
        auto* status = body.add<Label>(L"Looking up credits and Genius facts…", gfx::type::secondary, Tone::Secondary);
        status->setWrap(true, 2);
        body.add<Spinner>(20.f);
        return;
    }

    if (!state.trackInfoStatus.empty()) {
        auto* status = body.add<Label>(state.trackInfoStatus, gfx::type::secondary, Tone::Tertiary);
        status->setWrap(true, 3);
        auto* retry = addFlowButton(body, ButtonKind::Secondary, L"Retry");
        retry->onClick = [&state] {
            state.requestOpenTrackInfo = true;
            state.trackInfoLoading = true;
            state.trackInfoStatus.clear();
        };
    }

    addCreditRows(body, state);
    addGeniusFacts(body, state);
}

} // namespace ot::ui::detail
