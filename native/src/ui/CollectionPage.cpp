#include "audio/KeyNotation.h"
#include "core/I18n.h"
#include "ui/CollectionPage.h"

#include "app/TrackColumns.h"
#include "core/Util.h"
#include "ui/CollapsingHeader.h"
#include "ui/Controls.h"
#include "ui/DetailActions.h"
#include "ui/LibraryView.h"
#include "ui/ShellInternal.h"
#include "ui/TrackTable.h"
#include "ui/TextBox.h"
#include "ui/Window.h"
#include "ui/Popups.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cwctype>
#include <cstdlib>
#include <memory>
#include <set>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ot::ui::detail {
namespace {

Rect box(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }

struct UnifiedTrack {
    std::string id;
    std::wstring title, artist, album, cover, localPath;
    int64_t durationMs = 0, timestamp = 0;
    double bpm = 0;
    std::wstring camelot, musical;
    int plays = 0;
};

struct Group {
    std::wstring name, subtitle, cover;
    int count = 0;
};

void openPlaylistDetail(ShellState& state, const LocalPlaylistRowState& playlist, std::size_t index, Rect art);

bool matchesFilter(const ShellState& state, std::wstring_view a, std::wstring_view b = {},
                   std::wstring_view c = {}) {
    if (state.libraryFilter.empty()) return true;
    const auto query = core::foldForSearch(core::toUtf8(state.libraryFilter));
    if (query.empty()) return true;
    const auto contains = [&](std::wstring_view value) {
        return core::foldForSearch(core::toUtf8(value)).find(query) != std::string::npos;
    };
    return contains(a) || contains(b) || contains(c);
}

void addTitle(Column& body, std::wstring title, std::wstring subtitle = {}) {
    auto* heading = body.add<Label>(std::move(title), gfx::type::displayXL.withSize(32));
    heading->setVAlign(gfx::VAlign::Center);
    if (!subtitle.empty()) {
        auto* sub = body.add<Label>(std::move(subtitle), gfx::type::secondary, Tone::Secondary);
        sub->setWrap(true, 2);
    }
}

void addMessage(Column& body, std::wstring title, std::wstring detail = {}) {
    auto* panel = body.add<Box>();
    const bool hasDetail = !detail.empty();
    panel->onPreferredHeight = [hasDetail](float) { return hasDetail ? 96.f : 72.f; };
    auto* label = panel->add<Label>(std::move(title), gfx::type::title);
    label->setRect(box(0, 8, 0, 32));
    Label* subtitle = nullptr;
    if (!detail.empty()) {
        subtitle = panel->add<Label>(std::move(detail), gfx::type::secondary, Tone::Secondary);
        subtitle->setWrap(true, 2);
        subtitle->setRect(box(0, 42, 0, 44));
    }
    panel->onLayout = [label, subtitle](Box& owner) {
        label->setRect(box(0, 8, owner.rect().width(), 32));
        if (subtitle) subtitle->setRect(box(0, 42, owner.rect().width(), 44));
    };
}

struct ActionButton {
    std::wstring label;
    std::function<void()> invoke;
    ButtonKind kind = ButtonKind::Secondary;
    bool enabled = true;
    std::string icon;
    bool active = false;
};

void addButtonFlow(Column& body, std::vector<ActionButton> actions, float buttonHeight = 40.f) {
    if (actions.empty()) return;
    auto* flow = body.add<Box>();
    std::vector<Button*> buttons;
    buttons.reserve(actions.size());
    for (auto& action : actions) {
        auto* button = flow->add<Button>(action.kind, std::move(action.label));
        if (!action.icon.empty()) button->setIcon(std::move(action.icon));
        button->onClick = std::move(action.invoke);
        button->setEnabled(action.enabled);
        button->setActive(action.active);
        buttons.push_back(button);
    }
    const auto measure = [buttons, buttonHeight](float width, bool apply, Box* owner) {
        const float gap = 8.f;
        float x = 0, y = 0, lineHeight = buttonHeight;
        for (auto* button : buttons) {
            const float w = (std::min)((std::max)(buttonHeight, button->naturalWidth()), (std::max)(0.f, width));
            if (x > 0 && x + w > width) { x = 0; y += lineHeight + gap; }
            if (apply) button->setRect(box(x, y, w, lineHeight));
            x += w + gap;
        }
        (void)owner;
        return y + lineHeight;
    };
    flow->onPreferredHeight = [measure](float width) { return measure(width, false, nullptr); };
    flow->onLayout = [measure](Box& owner) { measure(owner.rect().width(), true, &owner); };
}

void addLibraryFilterToolbar(Column& body, ShellState& state) {
    auto* row = body.add<Box>();
    row->onPreferredHeight = [](float width) { return width < 560.f ? 96.f : 48.f; };
    auto* filter = row->add<TextBox>(TextBox::Look::Search, L"Filter library");
    filter->setTooltip(L"collection.library-filter");
    filter->setText(state.libraryFilter);
    filter->onChange = [&state](const std::wstring& value) {
        state.libraryFilter = value;
        state.scrolls[scrollIndexFor(ScrollSurface::Library)] = {};
    };
    filter->onFocus = [&state] { state.libraryFilterFocused = true; };
    filter->onBlur = [&state] { state.libraryFilterFocused = false; };
    filter->onEscape = [weakFilter = filter->weakSelf()] {
        auto token = weakFilter.lock();
        if (!token || !*token) return;
        if (auto* window = (*token)->window()) window->setFocus(nullptr);
    };
    auto* sort = row->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Sort"));
    sort->setDropdown(true);
    sort->onClick = [weakSort = sort->weakSelf(), &state] {
        auto token = weakSort.lock();
        if (!token || !*token) return;
        auto* liveSort = static_cast<Button*>(*token);
        auto* window = liveSort->window();
        if (!window) return;
        const Rect bounds = liveSort->toWindow(liveSort->rect());
        std::vector<MenuItem> items;
        items.push_back({L"Recents", "clock", {}, [&state] {
            state.librarySortMode = LibrarySortMode::Recent;
            state.requestLibraryPreferencesChange = true;
        }});
        items.back().checked = state.librarySortMode == LibrarySortMode::Recent;
        items.push_back({L"Recently added", "plus", {}, [&state] {
            state.librarySortMode = LibrarySortMode::RecentlyAdded;
            state.requestLibraryPreferencesChange = true;
        }});
        items.back().checked = state.librarySortMode == LibrarySortMode::RecentlyAdded;
        items.push_back({L"Track A–Z", "music-note", {}, [&state] {
            state.librarySortMode = LibrarySortMode::Track;
            state.requestLibraryPreferencesChange = true;
        }});
        items.back().checked = state.librarySortMode == LibrarySortMode::Track;
        items.push_back({L"Artist A–Z", "artist", {}, [&state] {
            state.librarySortMode = LibrarySortMode::Artist;
            state.requestLibraryPreferencesChange = true;
        }});
        items.back().checked = state.librarySortMode == LibrarySortMode::Artist;
        Menu::open(window, {bounds.left, bounds.bottom + 4}, std::move(items));
    };
    sort->setTrailing(state.librarySortMode == LibrarySortMode::Recent ? L"Recents" :
                      state.librarySortMode == LibrarySortMode::RecentlyAdded ? L"Recently added" :
                      state.librarySortMode == LibrarySortMode::Track ? L"Track A–Z" : L"Artist A–Z");
    auto* view = row->add<Button>(ButtonKind::Secondary,
        state.libraryViewMode == LibraryViewMode::Grid ? ot::core::trW(L"Grid") : ot::core::trW(L"List"),
        state.libraryViewMode == LibraryViewMode::Grid ? "grid" : "list");
    view->onClick = [&state] {
        state.libraryViewMode = state.libraryViewMode == LibraryViewMode::Grid
            ? LibraryViewMode::List : LibraryViewMode::Grid;
        state.scrolls[scrollIndexFor(ScrollSurface::Library)] = {};
        state.requestLibraryPreferencesChange = true;
    };
    view->setActive(state.libraryViewMode == LibraryViewMode::List);
    row->onLayout = [filter, sort, view](Box& owner) {
        const float w = owner.rect().width(), gap = 8.f;
        const float sw = (std::min)(150.f, sort->naturalWidth());
        const float vw = (std::min)(112.f, view->naturalWidth());
        if (w < 560.f) {
            filter->setRect(box(0, 0, w, 48));
            sort->setRect(box(0, 56, sw, 40));
            view->setRect(box(sw + gap, 56, vw, 40));
        } else {
            const float fw = (std::max)(120.f, w - sw - vw - 2 * gap);
            filter->setRect(box(0, 0, fw, 48));
            sort->setRect(box(fw + gap, 4, sw, 40));
            view->setRect(box(fw + gap + sw + gap, 4, vw, 40));
        }
    };
}

std::vector<UnifiedTrack> unifiedTracks(const ShellState& state) {
    std::vector<UnifiedTrack> result;
    result.reserve(state.likedTracks.size() + state.libraryHistory.size());
    std::set<std::pair<std::wstring, std::wstring>> seen;
    for (const auto& track : state.likedTracks) {
        if (!matchesFilter(state, track.title, track.artist, track.album)) continue;
        seen.emplace(track.title, track.artist);
        result.push_back({track.id, track.title, track.artist, track.album, track.coverSource,
                          track.localPath, track.durationMs, track.addedAtUnix, track.bpm,
                          track.camelotKey, track.musicalKey, track.playCount});
    }
    for (const auto& track : state.libraryHistory) {
        if (!matchesFilter(state, track.track, track.artist, track.album)) continue;
        if (!seen.emplace(track.track, track.artist).second) continue;
        result.push_back({track.id, track.track, track.artist, track.album, track.coverSource,
                          track.localPath, track.durationMs, track.addedAtUnix, track.bpm,
                          track.camelotKey, track.musicalKey, track.playCount});
    }
    return result;
}

std::vector<Group> libraryGroups(const ShellState& state, bool byAlbum) {
    std::vector<Group> groups;
    std::unordered_map<std::wstring, std::size_t> groupIndices;
    const auto add = [&](std::wstring_view name, std::wstring_view secondary, std::wstring_view cover) {
        if (!matchesFilter(state, name, secondary)) return;
        const std::wstring key = name.empty() ? (byAlbum ? L"Unknown Album" : L"Unknown Artist") : std::wstring(name);
        const auto found = groupIndices.find(key);
        if (found == groupIndices.end()) {
            groupIndices.emplace(key, groups.size());
            groups.push_back({key, std::wstring(secondary), std::wstring(cover), 1});
        } else {
            auto& group = groups[found->second];
            ++group.count;
            if (group.cover.empty() && !cover.empty()) group.cover = cover;
        }
    };
    for (const auto& track : state.likedTracks)
        add(byAlbum ? track.album : track.artist, byAlbum ? track.artist : track.album, track.coverSource);
    for (const auto& track : state.libraryHistory)
        add(byAlbum ? track.album : track.artist, byAlbum ? track.artist : track.album, track.coverSource);
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](wchar_t x, wchar_t y) { return std::towlower(x) < std::towlower(y); });
    });
    return groups;
}

void requestPlayback(ShellState& state, const UnifiedTrack& track) {
    state.libraryHighlightTrack = track.title;
    if (!track.localPath.empty()) {
        state.requestPlaybackPath = track.localPath;
        state.requestPlaybackTitle = track.title;
        state.requestPlaybackArtist = track.artist;
        state.requestPlaybackDurationMs = track.durationMs;
    } else if (!track.title.empty() || !track.id.empty()) {
        state.requestPlayTrack = {};
        state.requestPlayTrack.active = true;
        state.requestPlayTrack.trackId = track.id;
        state.requestPlayTrack.title = track.title;
        state.requestPlayTrack.artist = track.artist;
        state.requestPlayTrack.album = track.album;
        state.requestPlayTrack.coverSource = track.cover;
        state.requestPlayTrack.durationMs = track.durationMs;
    }
}

LibraryView* addLibraryView(Column& body, ShellState& state, std::vector<LibraryCell> cells,
                           LibrarySort sort, std::function<void(uint32_t)> open,
                           std::function<void(uint32_t)> play,
                           std::vector<uint32_t> order = {}) {
    if (cells.empty()) return nullptr;
    auto shared = std::make_shared<const std::vector<LibraryCell>>(std::move(cells));
    if (order.empty()) order = libraryOrder(*shared, sort, state.libraryFilter, {});
    auto* view = body.add<LibraryView>(state.libraryViewMode == LibraryViewMode::Grid
                                       ? LibraryView::Mode::Grid : LibraryView::Mode::List);
    view->setCompact(state.windowWidth < 600);
    view->setCells(shared, std::move(order));
    view->setCurrent(state.currentTrackId, state.playbackPlaying);
    view->onOpen = std::move(open);
    view->onPlay = std::move(play);
    view->onHoldPreview = [&state, shared](uint32_t i) {
        if (i >= shared->size()) return;
        const auto& c = (*shared)[i];
        state.requestHoldPreviewId = c.context.empty() ? c.key : c.context;
        state.requestHoldPreviewTitle = c.title;
        state.requestHoldPreviewArtist = c.creator;
        state.requestHoldPreviewCard = true;
    };
    view->onContext = [&state, shared](uint32_t i, gfx::Point pos) {
        if (i >= shared->size()) return;
        const auto& cell = (*shared)[i];
        CardMenuTarget target;
        target.id = cell.context.empty() ? cell.key : cell.context;
        if (cell.circle) target.kind = "artist";
        else if (cell.icon == "playlist" || cell.likedTile) target.kind = "playlist";
        else if (cell.key.rfind("album:", 0) == 0) target.kind = "album";
        else if (cell.key.rfind("artist:", 0) == 0) target.kind = "artist";
        else target.kind = "song";
        target.title = cell.title;
        target.subtitle = cell.gridSubtitle;
        target.coverSource = cell.cover;
        target.playable = cell.playable || target.kind == "album" || target.kind == "playlist";
        openCardContextMenu(state, pos.x, pos.y, target);
    };
    return view;
}

void openArtist(ShellState& state, std::wstring name) {
    state.libraryHighlightTrack = name;
    state.requestOpenArtistName = name;
    state.artistBackRoute = Route::Library;
    state.artistName = std::move(name);
    state.artistId.clear();
    state.artistLoading = true;
    state.artistStatus = L"Loading artist details…";
    state.route = Route::Artist;
}

void addLibraryHistoryTools(Column& body, ShellState& state) {
    addButtonFlow(body, {
        {L"Import Last.fm", [&state] { state.requestImportLastfmHistory = true; }},
        {L"Clear Last.fm", [&state] { if (state.lastfmImportedCount > 0) state.requestClearLastfmHistory = true; },
            ButtonKind::Secondary, state.lastfmImportedCount > 0},
        {L"Import ListenBrainz", [&state] { state.requestImportListenBrainzHistory = true; }},
        {L"Clear ListenBrainz", [&state] {
            if (state.listenBrainzImportedCount > 0) state.requestClearListenBrainzHistory = true;
        }, ButtonKind::Secondary, state.listenBrainzImportedCount > 0},
        {L"Year Review", [&state] { state.requestOpenYearReview = true; }},
        {L"Smart Lists", [&state] {
            state.route = Route::SmartLists;
            state.smartListNameInput.clear();
            state.requestSmartListSave = true;
        }},
        {state.analyseNowBusy ? L"Analysing…" : L"Analyse Now", [&state] {
            if (!state.analyseNowBusy) state.requestAnalyseNow = true;
        }, ButtonKind::Secondary, !state.analyseNowBusy}
    });
    auto* row = body.add<Box>();
    row->onPreferredHeight = [](float) { return 44.f; };
    auto* input = row->add<TextBox>(TextBox::Look::Field, L"ListenBrainz username");
    input->setTooltip(L"collection.listenbrainz-username");
    input->setText(state.listenBrainzUsername);
    input->onChange = [&state](const std::wstring& text) { state.listenBrainzUsername = text; };
    input->onFocus = [&state] { state.listenBrainzUsernameFocused = true; };
    input->onBlur = [&state] { state.listenBrainzUsernameFocused = false; };
    input->onSubmit = [&state, input](const std::wstring&) {
        if (!state.analyticsImportBusy) state.requestImportListenBrainzUsername = true;
        if (auto* window = input->window()) window->setFocus(nullptr);
    };
    input->onEscape = [input] { if (auto* window = input->window()) window->setFocus(nullptr); };
    auto* import = row->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Import username"));
    import->setEnabled(!state.analyticsImportBusy);
    import->onClick = [&state] { if (!state.analyticsImportBusy) state.requestImportListenBrainzUsername = true; };
    row->onLayout = [input, import](Box& owner) {
        const float w = owner.rect().width();
        const float bw = (std::min)(160.f, import->naturalWidth());
        input->setRect(box(0, 0, (std::max)(0.f, w - bw - 8), 44));
        import->setRect(box((std::max)(0.f, w - bw), 0, bw, 44));
    };
    if (!state.analyticsImportStatus.empty()) {
        auto* status = body.add<Label>(state.analyticsImportStatus, gfx::type::secondary, Tone::Secondary);
        status->setWrap(true, 2);
    }
    if (!state.analyseNowStatus.empty()) {
        auto* status = body.add<Label>(state.analyseNowStatus, gfx::type::caption, Tone::Tertiary);
        status->setWrap(true, 2);
    }
}

void addLibraryPage(Column& body, ShellState& state) {
    // ShadeTube-style header: Your Library on left, Import + New playlist cleanly on right.
    {
        auto* header = body.add<Box>();
        header->onPreferredHeight = [](float) { return 56.f; };
        auto* title = header->add<Label>(ot::core::trW(L"Your Library"), gfx::type::displayM.withSize(40));
        auto* importBtn = header->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Import"), "playlist");
        importBtn->onClick = [&state] {
            state.route = Route::Playlists;
            state.selectedPlaylistId.clear();
            state.playlistImportUrlFocused = true;
            state.playlistNameFocused = false;
            state.playlistDescriptionFocused = false;
            state.scrolls[scrollIndexFor(ScrollSurface::Playlists)] = {};
        };
        auto* newBtn = header->add<Button>(ButtonKind::Primary, ot::core::trW(L"New playlist"), "plus");
        newBtn->setEnabled(state.playlistStoreReady);
        newBtn->onClick = [&state] {
            if (!state.playlistStoreReady) state.playlistStatus = L"Playlist storage is read-only.";
            else {
                state.playlistNameInput = L"Playlist " + std::to_wstring(state.localPlaylists.size() + 1);
                state.playlistDescriptionInput.clear();
                state.requestCreatePlaylist = true;
            }
        };
        header->onLayout = [title, importBtn, newBtn](Box& b) {
            const float w = b.rect().width();
            const float nw = (std::min)(156.f, newBtn->naturalWidth() + 16.f);
            const float iw = (std::min)(118.f, importBtn->naturalWidth() + 16.f);
            const bool showActions = w >= 520.f;
            importBtn->setLayoutVisible(showActions);
            newBtn->setLayoutVisible(showActions);
            if (showActions) {
                title->setRect(box(0, 0, (std::max)(0.f, w - nw - iw - 24.f), 50));
                importBtn->setRect(box(w - nw - iw - 10.f, 8, iw, 36));
                newBtn->setRect(box(w - nw, 8, nw, 36));
            } else {
                title->setRect(box(0, 0, w, 50));
            }
        };
    }
    // Clean ShadeTube underline tab strip (no clipped pills).
    {
        auto* strip = body.add<Box>();
        strip->onPreferredHeight = [](float) { return 40.f; };
        const std::array<std::pair<LibraryTab, const wchar_t*>, 5> values{{
            {LibraryTab::Playlists, L"Playlists"}, {LibraryTab::Albums, L"Albums"},
            {LibraryTab::Artists, L"Artists"}, {LibraryTab::History, L"History"},
            {LibraryTab::Tracks, L"Tracks"}}};
        struct TabEntry { Button* btn; bool active; };
        auto entries = std::make_shared<std::vector<TabEntry>>();
        for (const auto& [tab, label] : values) {
            const bool active = state.libraryTab == tab;
            auto* b = strip->add<Button>(ButtonKind::Ghost, label);
            b->setActive(active);
            b->onClick = [&state, tab] {
                if (state.libraryTab == tab) return;
                state.libraryTab = tab;
                state.scrolls[scrollIndexFor(ScrollSurface::Library)] = {};
            };
            entries->push_back({b, active});
        }
        strip->onLayout = [entries](Box& owner) {
            float x = 0.f;
            for (const auto& entry : *entries) {
                const float tw = entry.btn->naturalWidth() + 8.f;
                entry.btn->setRect(box(x, 0, tw, 36));
                x += tw + 16.f;
            }
        };
        strip->onPaint = [entries](Box& owner, Canvas& c) {
            const Rect r = owner.rect();
            c.hline(r.left, r.right, r.bottom - 1.f, colors().hairSubtle);
            for (const auto& entry : *entries) {
                if (!entry.active) continue;
                const Rect br = entry.btn->rect();
                c.fillRounded(box(r.left + br.left, r.bottom - 2.f, br.width(), 2.f), 1.f, accent().base);
            }
        };
    }
    addLibraryFilterToolbar(body, state);

    if (state.libraryTab == LibraryTab::History) addLibraryHistoryTools(body, state);
    if (state.libraryTab == LibraryTab::Playlists) {
        std::vector<LibraryCell> cells;
        std::vector<std::function<void(Rect)>> opens;
        LibraryCell liked;
        liked.key = "liked"; liked.title = ot::core::trW(L"Liked Songs");
        liked.gridSubtitle = std::to_wstring(state.likedTracks.size()) + (state.likedTracks.size() == 1 ? L" song" : L" songs");
        liked.listSubtitle = liked.gridSubtitle;
        liked.icon = "heart-filled"; liked.likedTile = true; liked.playable = false; liked.context = "liked";
        if (matchesFilter(state, liked.title, liked.listSubtitle)) {
            cells.push_back(std::move(liked));
            opens.push_back([&state](Rect) { state.route = Route::LikedSongs; state.libraryHighlightTrack.clear(); });
        }
        for (size_t i = 0; i < state.localPlaylists.size(); ++i) {
            const auto& playlist = state.localPlaylists[i];
            if (!matchesFilter(state, playlist.name, playlist.description)) continue;
            LibraryCell cell;
            cell.key = playlist.id; cell.title = playlist.name;
            cell.gridSubtitle = playlist.description.empty()
                ? (std::to_wstring(playlist.tracks.size()) + (playlist.tracks.size() == 1 ? L" song" : L" songs")) : playlist.description;
            cell.listSubtitle = std::to_wstring(playlist.tracks.size()) + (playlist.tracks.size() == 1 ? L" song" : L" songs");
            cell.cover = playlist.coverPath;
            if (cell.cover.empty()) {
                for (const auto& tr : playlist.tracks) {
                    if (!tr.cover.empty()) { cell.cover = tr.cover; break; }
                }
            }
            cell.icon = "playlist"; cell.playable = false; cell.context = playlist.id;
            cells.push_back(std::move(cell));
            opens.push_back([&state, i](Rect art) {
                if (i >= state.localPlaylists.size()) return;
                const auto& selected = state.localPlaylists[i];
                openPlaylistDetail(state, selected, i, art);
                state.route = Route::Playlists;
            });
        }
        if (cells.empty()) addMessage(body, L"No playlists match this filter", L"Clear the filter to see your saved playlists.");
        else {
            auto* view = addLibraryView(body, state, std::move(cells), LibrarySort::Alpha, {}, {});
            if (view) view->onOpen = [view, opens = std::move(opens)](uint32_t i) {
                if (i >= opens.size() || !opens[i]) return;
                const Rect art = view->toWindow(view->artRect(i));
                opens[i](art);
            };
            if (view) view->setCurrent(state.currentTrackId, state.playbackPlaying);
        }
        return;
    }
    if (state.libraryTab == LibraryTab::History) {
        std::vector<LibraryCell> cells(state.libraryHistory.size());
        std::vector<uint32_t> order;
        const auto historyOrder = libraryHistoryOrder(state);
        order.reserve(historyOrder.size());
        for (size_t i = 0; i < state.libraryHistory.size(); ++i) {
            const auto& track = state.libraryHistory[i];
            auto& cell = cells[i];
            cell.key = track.id.empty() ? "history:" + std::to_string(i) : track.id;
            cell.title = track.track; cell.gridSubtitle = track.artist; cell.listSubtitle = track.artist;
            cell.meta = track.album; cell.cover = track.coverSource; cell.icon = "music-note";
            cell.context = track.id; cell.recent = track.addedAtUnix;
            cell.playable = !track.id.empty() || !track.track.empty();
        }
        for (size_t index : historyOrder) order.push_back(static_cast<uint32_t>(index));
        if (historyOrder.empty()) addMessage(body, L"No listening history yet", L"Import play history or play music to build your library.");
        else addLibraryView(body, state, std::move(cells), LibrarySort::Recents,
            [&state](uint32_t i) { if (i < state.libraryHistory.size()) state.libraryHighlightTrack = state.libraryHistory[i].track; },
            [&state](uint32_t i) {
                if (i >= state.libraryHistory.size()) return;
                const auto& track = state.libraryHistory[i];
                requestPlayback(state, {track.id, track.track, track.artist, track.album, track.coverSource,
                    track.localPath, track.durationMs, track.addedAtUnix, track.bpm, track.camelotKey,
                    track.musicalKey, track.playCount});
            }, std::move(order));
        return;
    }
    if (state.libraryTab == LibraryTab::Tracks) {
        const auto tracks = unifiedTracks(state);
        std::vector<LibraryCell> cells;
        cells.reserve(tracks.size());
        for (size_t i = 0; i < tracks.size(); ++i) {
            LibraryCell cell;
            cell.key = tracks[i].id.empty() ? "track:" + std::to_string(i) : tracks[i].id;
            cell.title = tracks[i].title; cell.gridSubtitle = tracks[i].artist;
            cell.listSubtitle = tracks[i].artist + (tracks[i].album.empty() ? L"" : L" · " + tracks[i].album);
            cell.meta = tracks[i].album; cell.cover = tracks[i].cover; cell.context = tracks[i].id;
            cell.creator = tracks[i].artist; cell.recent = tracks[i].timestamp; cell.playable = true;
            cells.push_back(std::move(cell));
        }
        if (cells.empty()) addMessage(body, L"No tracks to show yet", L"Tracks you like or play will appear here.");
        else {
            const LibrarySort sort = state.librarySortMode == LibrarySortMode::Recent ? LibrarySort::Recents :
                state.librarySortMode == LibrarySortMode::RecentlyAdded ? LibrarySort::Added :
                state.librarySortMode == LibrarySortMode::Track ? LibrarySort::Alpha : LibrarySort::Creator;
            addLibraryView(body, state, std::move(cells), sort,
                [&state, tracks](uint32_t i) { if (i < tracks.size()) requestPlayback(state, tracks[i]); },
                [&state, tracks](uint32_t i) { if (i < tracks.size()) requestPlayback(state, tracks[i]); });
        }
        return;
    }
    const bool albums = state.libraryTab == LibraryTab::Albums;
    const auto groups = libraryGroups(state, albums);
    std::vector<LibraryCell> cells;
    cells.reserve(groups.size());
    for (size_t i = 0; i < groups.size(); ++i) {
        LibraryCell cell;
        cell.key = (albums ? "album:" : "artist:") + core::toUtf8(groups[i].name);
        cell.title = groups[i].name; cell.gridSubtitle = groups[i].subtitle;
        cell.listSubtitle = groups[i].subtitle + L" · " + std::to_wstring(groups[i].count) + L" tracks";
        cell.meta = std::to_wstring(groups[i].count) + L" tracks"; cell.cover = groups[i].cover;
        cell.creator = groups[i].subtitle; cell.icon = albums ? "album" : "artist";
        cell.circle = !albums; cell.context = albums ? "album-group" : "artist-group";
        cell.playable = false;
        cells.push_back(std::move(cell));
    }
    if (cells.empty()) addMessage(body, albums ? L"No albums to show yet" : L"No artists to show yet",
                                  L"Collections appear as tracks are liked or played.");
    else addLibraryView(body, state, std::move(cells), albums ? LibrarySort::Creator : LibrarySort::Alpha,
        [&state, groups, albums](uint32_t i) {
            if (i >= groups.size()) return;
            state.libraryHighlightTrack = groups[i].name;
            if (albums) {
                state.libraryTab = LibraryTab::Tracks;
                state.scrolls[scrollIndexFor(ScrollSurface::Library)] = {};
            } else openArtist(state, groups[i].name);
        }, {});
}

TrackTableRow likedRow(const LikedTrackRowState& track, size_t index, const ShellState& state) {
    TrackTableRow row;
    row.id = track.id;
    row.key = "liked:" + std::to_string(index);
    row.title = track.title;
    if (isTrackSnoozed(state, track.id)) row.title += L"  [SNOOZED]";
    row.artist = track.artist; row.album = track.album; row.cover = track.coverSource; row.localPath = track.localPath;
    row.durationMs = track.durationMs; row.addedAt = track.addedAtUnix;
    row.year = track.releaseYear; row.plays = track.playCount; row.bpm = track.bpm;
    row.musicalKey = ot::core::toWide(ot::audio::key::formatForNotation(
        ot::core::toUtf8(track.camelotKey), ot::core::toUtf8(track.musicalKey), state.keyNotation));
    row.liked = true; row.playable = !track.localPath.empty() || !track.id.empty() || !track.title.empty();
    return row;
}

core::TrackSortKey likedSort(TrackSortColumn column) {
    switch (column) {
    case TrackSortColumn::Title: return core::TrackSortKey::Title;
    case TrackSortColumn::Album: return core::TrackSortKey::Album;
    case TrackSortColumn::Added: return core::TrackSortKey::Added;
    case TrackSortColumn::Year: return core::TrackSortKey::Year;
    case TrackSortColumn::Plays: return core::TrackSortKey::Plays;
    case TrackSortColumn::Bpm: return core::TrackSortKey::Bpm;
    case TrackSortColumn::Key: return core::TrackSortKey::Key;
    case TrackSortColumn::Duration: return core::TrackSortKey::Duration;
    default: return core::TrackSortKey::None;
    }
}

TrackSortColumn shellSort(core::TrackSortKey sort) {
    switch (sort) {
    case core::TrackSortKey::Title: return TrackSortColumn::Title;
    case core::TrackSortKey::Album: return TrackSortColumn::Album;
    case core::TrackSortKey::Added: return TrackSortColumn::Added;
    case core::TrackSortKey::Year: return TrackSortColumn::Year;
    case core::TrackSortKey::Plays: return TrackSortColumn::Plays;
    case core::TrackSortKey::Bpm: return TrackSortColumn::Bpm;
    case core::TrackSortKey::Key: return TrackSortColumn::Key;
    case core::TrackSortKey::Duration: return TrackSortColumn::Duration;
    default: return TrackSortColumn::None;
    }
}

std::pair<double, double> bpmRange(BpmPresetFilter preset) {
    switch (preset) {
    case BpmPresetFilter::Calm: return {60, 90};
    case BpmPresetFilter::Walk: return {100, 125};
    case BpmPresetFilter::Upbeat: return {125, 145};
    case BpmPresetFilter::Run: return {150, 175};
    default: return {0, 0};
    }
}

void requestLikedPlayback(ShellState& state, const TrackTableRow& row) {
    const auto found = std::find_if(state.likedTracks.begin(), state.likedTracks.end(),
        [&](const LikedTrackRowState& track) { return track.id == row.id; });
    if (found == state.likedTracks.end()) return;
    if (!found->localPath.empty()) {
        state.requestPlaybackPath = found->localPath;
        state.requestPlaybackTitle = found->title;
        state.requestPlaybackArtist = found->artist;
        state.requestPlaybackDurationMs = found->durationMs;
    } else if (!found->title.empty() || !found->id.empty()) {
        state.requestPlayTrack = {};
        state.requestPlayTrack.active = true;
        state.requestPlayTrack.trackId = found->id;
        state.requestPlayTrack.title = found->title;
        state.requestPlayTrack.artist = found->artist;
        state.requestPlayTrack.album = found->album;
        state.requestPlayTrack.durationMs = found->durationMs;
        state.requestPlayTrack.coverSource = found->coverSource;
    }
}

void setBatchAction(ShellState& state, int action) {
    if (state.selectedTrackIds.empty()) return;
    state.requestBatchTrackIds = state.selectedTrackIds;
    if (action == 0) state.requestBatchPlayNext = true;
    else if (action == 1) state.requestBatchQueue = true;
    else if (action == 2) {
        state.requestBatchSnooze = true;
        for (const auto& id : state.selectedTrackIds)
            if (!isTrackSnoozed(state, id)) state.snoozedTrackIds.push_back(id);
    } else {
        state.requestBatchUnsnooze = true;
        for (const auto& id : state.selectedTrackIds) std::erase(state.snoozedTrackIds, id);
    }
}

void addLikedPage(Column& body, ShellState& state) {
    auto* header = body.add<DetailHeader>();
    DetailHeaderData data;
    data.standalone = true;
    data.stacked = state.windowWidth < 600;
    data.label = ot::core::trW(L"LIKED SONGS");
    data.title = ot::core::trW(L"Liked Songs");
    int64_t duration = 0;
    for (const auto& track : state.likedTracks) duration += (std::max)(int64_t{0}, track.durationMs);
    data.metadata = std::to_wstring(state.likedTracks.size()) + (state.likedTracks.size() == 1 ? L" SONG · " : L" SONGS · ") +
                    std::to_wstring((duration + 59'999) / 60'000) + L" MIN";
    data.actions.push_back({L"Play", "play", true, !state.likedTracks.empty(), [&state] {
        if (!state.likedTracks.empty()) requestLikedPlayback(state, likedRow(state.likedTracks.front(), 0, state));
    }});
    data.actions.push_back({L"Queue all", "queue", false, !state.likedTracks.empty(), [&state] {
        state.requestBatchTrackIds.clear();
        for (const auto& track : state.likedTracks) if (!track.id.empty()) state.requestBatchTrackIds.push_back(track.id);
        state.requestBatchQueue = !state.requestBatchTrackIds.empty();
    }});
    data.actions.push_back({L"Shuffle", "shuffle", false, !state.likedTracks.empty(), [&state] {
        if (state.likedTracks.empty()) return;
        std::mt19937 random(std::random_device{}());
        std::uniform_int_distribution<size_t> pick(0, state.likedTracks.size()-1);
        const size_t first = pick(random);
        requestLikedPlayback(state, likedRow(state.likedTracks[first], first, state));
        if (!state.queueShuffle) state.requestShuffleToggle = true;
    }});
    data.actions.push_back({L"Download All", "download", false, !state.likedTracks.empty(), [&state] {
        if (!state.likedTracks.empty()) state.requestDownloadLikedAll = true;
    }});
    data.actions.push_back({L"Export", "share", false, !state.likedTracks.empty(), [&state] {
        if (!state.likedTracks.empty()) {
            state.requestExportSource = "liked";
            state.requestExportPlaylist = true;
        }
    }});
    header->setData(std::move(data));
    auto* filters = body.add<Box>();
    filters->onPreferredHeight = [](float) { return 40.f; };
    auto* filterButton = filters->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Filters"), "filter");
    filterButton->setDropdown(true);
    filters->onLayout = [filterButton](Box&) { filterButton->setRect(gfx::makeRect(0,0,120,40)); };
    filterButton->onClick = [weakFilter = filterButton->weakSelf(), &state] {
        auto token = weakFilter.lock();
        if (!token || !*token) return;
        auto* liveFilter = static_cast<Button*>(*token);
        if (!liveFilter->window()) return;
        const Rect r = liveFilter->toWindow(liveFilter->rect());
        Menu::open(liveFilter->window(), {r.left, r.bottom+4}, {
            {L"Cycle columns", "grid", {}, [&state] {
                state.trackColumnsMask = state.trackColumnsMask == 11u ? 49u : state.trackColumnsMask == 49u ? 63u :
                    state.trackColumnsMask == 63u ? 0u : 11u;
                state.requestTrackColumnsChange = true;
            }},
            {L"Cycle BPM preset", "sliders", {}, [&state] {
                switch (state.bpmPresetFilter) {
                case BpmPresetFilter::All: state.bpmPresetFilter = BpmPresetFilter::Calm; break;
                case BpmPresetFilter::Calm: state.bpmPresetFilter = BpmPresetFilter::Walk; break;
                case BpmPresetFilter::Walk: state.bpmPresetFilter = BpmPresetFilter::Upbeat; break;
                case BpmPresetFilter::Upbeat: state.bpmPresetFilter = BpmPresetFilter::Run; break;
                case BpmPresetFilter::Run: state.bpmPresetFilter = BpmPresetFilter::All; break;
                }
                state.scrolls[scrollIndexFor(ScrollSurface::LikedSongs)] = {};
            }},
            {L"Cycle key notation", "music-note", {}, [&state] {
                state.keyNotation = state.keyNotation == "camelot" ? "musical"
                    : state.keyNotation == "musical" ? "openkey"
                    : state.keyNotation == "openkey" ? "both" : "camelot";
                state.requestTrackColumnsChange = true;
            }},
            MenuItem::sep(),
            {L"Back to Library", "arrow-back", {}, [&state] { state.selectedTrackIds.clear(); state.selectionAnchorTrackId.clear(); state.route = Route::Library; }}
        });
    };
    if (!state.selectedTrackIds.empty()) {
        addButtonFlow(body, {
            {L"Play Next", [&state] { setBatchAction(state, 0); }, ButtonKind::Primary},
            {L"Queue", [&state] { setBatchAction(state, 1); }},
            {L"Snooze", [&state] { setBatchAction(state, 2); }},
            {L"Unsnooze", [&state] { setBatchAction(state, 3); }}
        });
    }
    if (state.likedTracks.empty()) {
        addMessage(body, L"No liked tracks yet", L"Tracks you save will appear here.");
        return;
    }
    TrackTable::Options options;
    options.showLike = false; options.showMenu = false; options.singleClickPlay = true;
    options.shiftEnterQueues = true; options.columns = state.trackColumnsMask;
    auto* table = body.add<TrackTable>(options);
    table->enableFullContextMenu(state, false);
    enableDetailInfo(*table, state);
    table->setCompactRows(state.windowWidth < 600);
    table->setRows([&state] {
        std::vector<TrackTableRow> rows;
        rows.reserve(state.likedTracks.size());
        for (size_t i = 0; i < state.likedTracks.size(); ++i) rows.push_back(likedRow(state.likedTracks[i], i, state));
        return rows;
    }());
    const auto [low, high] = bpmRange(state.bpmPresetFilter);
    table->setBpmRange(low, high);
    table->setSort(likedSort(state.trackSortColumn), !state.trackSortAscending);
    table->setCurrentTrack(state.currentTrackId, state.playbackPlaying);
    std::vector<size_t> selected;
    if (!state.selectedTrackIds.empty()) {
        std::unordered_set<std::string_view> selectedIds;
        selectedIds.reserve(state.selectedTrackIds.size());
        for (const auto& id : state.selectedTrackIds) selectedIds.insert(id);
        for (size_t i = 0; i < table->model().size(); ++i) {
            const auto* row = table->model().row(i);
            if (row && selectedIds.contains(row->id)) selected.push_back(i);
        }
    }
    table->selectRows(selected);
    table->onSelectionChanged = [&state](const std::vector<TrackTableRow>& rows) {
        state.selectedTrackIds.clear();
        for (const auto& row : rows) if (!row.id.empty()) state.selectedTrackIds.push_back(row.id);
        if (!rows.empty()) state.selectionAnchorTrackId = rows.back().id;
        else state.selectionAnchorTrackId.clear();
    };
    table->onSortChanged = [&state](core::TrackSortKey key, bool descending) {
        state.trackSortColumn = shellSort(key);
        state.trackSortAscending = !descending;
        state.scrolls[scrollIndexFor(ScrollSurface::LikedSongs)] = {};
    };
    table->onAction = [&state](TrackAction action, const std::vector<TrackTableRow>& rows) {
        if (rows.empty()) return;
        if (action == TrackAction::Play || action == TrackAction::TogglePlayback) {
            requestLikedPlayback(state, rows.front());
            state.selectedTrackIds.clear(); state.selectionAnchorTrackId.clear();
        } else if (action == TrackAction::Queue) {
            state.requestBatchTrackIds.clear();
            for (const auto& row : rows) state.requestBatchTrackIds.push_back(row.id);
            state.requestBatchQueue = !state.requestBatchTrackIds.empty();
        } else if (action == TrackAction::Artist) {
            openArtist(state, rows.front().artist);
        }
    };
    if (table->model().size() == 0)
        addMessage(body, L"No tracks in this BPM range", L"Choose another BPM preset or clear the filter.");
}

int rowIndex(const TrackTableRow& row, std::string_view prefix) {
    if (!row.key.starts_with(prefix)) return -1;
    const std::string text(std::string_view(row.key).substr(prefix.size()));
    char* end = nullptr;
    const auto index = std::strtol(text.c_str(), &end, 10);
    return end && *end == '\0' && index >= 0 && index <= INT_MAX ? static_cast<int>(index) : -1;
}

TrackTableRow albumRow(const AlbumTrackUiState& track, size_t i) {
    TrackTableRow row;
    row.id = track.id; row.key = "album:" + std::to_string(i); row.title = track.title;
    row.artist = track.artist; row.localPath = track.localPath; row.cover = track.cover; row.album = track.album; row.explicitContent = track.explicitContent; row.durationMs = track.durationMs; row.number = track.trackNumber > 0
        ? track.trackNumber : static_cast<int>(i + 1);
    row.playable = !track.title.empty() || !track.id.empty() || !track.localPath.empty();
    return row;
}

void addAlbumPage(Column& body, ShellState& state) {
    addButtonFlow(body, {{L"Back", [&state] {
        if (state.coverFlightArmed && !state.coverFlightSource.empty()) {
            state.coverFlightReverse = true;
            if (!state.albumCover.empty()) state.coverFlightSource = state.albumCover;
            state.coverFlightStartedAtMs = 0;
        }
        state.routeTransitionDirection = -1; state.routeTransitionDirectionExplicit = true;
        state.route = state.albumBackRoute;
    }, ButtonKind::Ghost, true, "arrow-back"}});
    // D4-14: Ambient cover wash tint + collapsing header bar on Album page.
    auto* wash = body.add<Box>();
    wash->hitTestVisible = false;
    wash->onPreferredHeight = [](float) { return 8.f; };
    wash->onPaint = [&state](Box& b, Canvas& c) {
        const Rect r = b.rect();
        const gfx::Color tint = state.coverAccent.a > 0.05f ? state.coverAccent : accent().base;
        c.renderer().fillVerticalGradient({r.left - 24.f, r.top - 12.f, r.right + 24.f, r.bottom + 180.f},
                                          tint.withAlpha(0.18f), tint.withAlpha(0.0f));
    };
    const float albumScroll = state.scrolls[scrollIndexFor(ScrollSurface::Album)].offset;
    if (albumScroll > 140.0f && !state.albumName.empty()) {
        auto* sticky = body.add<Box>();
        sticky->hitTestVisible = false;
        sticky->onPreferredHeight = [](float) { return 40.f; };
        sticky->onPaint = [&state](Box& b, Canvas& c) {
            const Rect r = b.rect();
            c.fillRounded(r, radii().surface, colors().bgRaised);
            c.strokeRounded(r, radii().surface, colors().hairSubtle);
            c.text(gfx::Text(state.albumName, gfx::type::body), {r.left + 12.f, r.top + 8.f, r.right - 12.f, r.bottom - 8.f}, colors().fgPrimary);
        };
    }
    auto* header = body.add<DetailHeader>();
    DetailHeaderData data;
    data.standalone = true;
    data.label = state.albumId.starts_with("blend:") ? L"BLEND" : state.albumIsPlaylist ? L"PLAYLIST" : L"ALBUM";
    data.title = state.albumName.empty() ? (state.albumLoading ? L"Loading collection…" : L"Album") : state.albumName;
    data.description = state.albumArtist;
    data.cover = state.albumCover;
    std::wstring metadata = std::to_wstring(state.albumTracks.size()) + L" tracks";
    if (!state.albumDate.empty()) metadata += L" · " + state.albumDate;
    if (!state.albumLabel.empty()) metadata += L" · " + state.albumLabel;
    data.metadata = std::move(metadata);
    data.stacked = state.windowWidth < 600;
    data.actions.push_back({L"Play", "play", true, !state.albumLoading && !state.albumTracks.empty(), [&state] {
        if (!state.albumLoading && !state.albumTracks.empty()) state.requestPlayAlbumTrackIndex = 0;
    }});
    data.actions.push_back({L"Shuffle", "shuffle", false, !state.albumLoading && !state.albumTracks.empty(), [&state] {
        if (state.albumLoading || state.albumTracks.empty()) return;
        std::mt19937 random(std::random_device{}());
        std::uniform_int_distribution<int> pick(0, static_cast<int>(state.albumTracks.size()) - 1);
        state.requestPlayAlbumTrackIndex = pick(random);
        if (!state.queueShuffle) state.requestShuffleToggle = true;
    }});
    if (!state.albumIsPlaylist) {
        data.actions.push_back({state.albumSaved ? L"Saved" : L"Save", "heart", false,
            !state.albumLoading && !state.albumId.empty(), [&state] {
                state.requestToggleSaveAlbum = true;
            }});
    }
    data.actions.push_back({L"Offline", "download", false, !state.albumLoading && !state.albumTracks.empty(), [&state] {
        if (!state.albumLoading && !state.albumTracks.empty()) state.requestDownloadAlbumAll = true;
    }});
    data.actions.push_back({L"Add to playlist", "playlist", false,
        !state.albumLoading && !state.albumTracks.empty() && state.playlistStoreReady, [&state] {
            state.requestAddAlbumToPlaylist = true;
        }});
    data.actions.push_back({L"More", "more", false, true, [weakHeader = header->weakSelf(), &state] {
        auto token = weakHeader.lock();
        if (!token || !*token) return;
        auto* liveHeader = static_cast<DetailHeader*>(*token);
        auto* btn = liveHeader->actionButton(state.albumIsPlaylist ? 4 : 5);
        if (!btn || !btn->window()) return;
        const Rect r = btn->toWindow(btn->rect());
        const std::string pKind = state.albumIsPlaylist ? "playlist" : "album";
        const bool pinned = std::any_of(state.homePins.begin(), state.homePins.end(),
                                        [&state, &pKind](const auto& p) { return p.kind == pKind && p.id == state.albumId; });
        std::vector<MenuItem> items;
        items.push_back({L"Queue all", "queue", {}, [&state] { state.requestQueueAlbumAll = true; }});
        items.push_back({pinned ? L"Unpin from Home" : L"Pin to Home", "pin", {}, [&state, pKind] {
            state.requestPinTarget = {pKind, state.albumId, state.albumName, state.albumArtist, state.albumCover};
            state.requestTogglePin = true;
        }});
        items.push_back({L"Export\u2026", "share", {}, [&state] {
            state.requestExportSource = "album";
            state.requestExportPlaylist = true;
        }});
        if (!state.albumArtist.empty()) {
            items.push_back({L"Go to artist", "artist", {}, [&state] {
                state.requestOpenArtistName = state.albumArtist;
                state.route = Route::Artist;
            }});
        }
        items.push_back({L"Copy link", "link", {}, [&state, pKind] {
            state.requestCardId = state.albumId;
            state.requestCardKind = pKind;
            state.requestCardAction = "copy-link";
            state.requestCardMenuAction = true;
        }});
        Menu::open(btn->window(), {r.left, r.bottom + 4}, std::move(items));
    }});
    header->setData(std::move(data));
    if (!state.albumStatus.empty()) {
        auto* status = body.add<Label>(state.albumStatus, gfx::type::secondary, Tone::Secondary);
        status->setWrap(true, 2);
    }
    if (state.albumTracks.empty() && !state.albumLoading) {
        addMessage(body, state.albumStatus.empty() ? L"No tracks available" : state.albumStatus);
        return;
    }
    std::vector<int> discs;
    if (!state.albumIsPlaylist) {
        for (const auto& t : state.albumTracks) {
            const int d = t.discNumber > 0 ? t.discNumber : 1;
            if (std::find(discs.begin(), discs.end(), d) == discs.end()) discs.push_back(d);
        }
        std::sort(discs.begin(), discs.end());
    }
    const bool multiDisc = discs.size() > 1;
    auto buildDiscTable = [&](int filterDisc, bool showDiscHeader) {
        if (showDiscHeader) {
            auto* hdr = body.add<Box>();
            hdr->hitTestVisible = false;
            hdr->onPreferredHeight = [](float) { return 30.f; };
            hdr->onPaint = [filterDisc](Box& b, Canvas& c) {
                const Rect r = b.rect();
                c.fillRect({r.left, r.bottom - 1.f, r.right, r.bottom}, colors().hairSubtle);
                c.text(L"DISC " + std::to_wstring(filterDisc), gfx::type::monoLabel,
                       {r.left + 4.f, r.top + 6.f, r.right, r.bottom - 4.f}, accent().base);
            };
        }
        TrackTable::Options options;
        options.albumNumbering = !state.albumIsPlaylist; options.showArt = state.albumIsPlaylist;
        options.showLike = false; options.showMenu = false;
        options.singleClickPlay = true; options.shiftEnterQueues = true;
        if (!state.albumIsPlaylist) options.columns = 0;
        auto* table = body.add<TrackTable>(options);
        table->enableFullContextMenu(state, false);
        enableDetailInfo(*table, state);
        table->setCompactRows(state.windowWidth < 600);
        std::vector<TrackTableRow> rows;
        int discOrdinal = 1;
        for (size_t i = 0; i < state.albumTracks.size(); ++i) {
            const int d = state.albumTracks[i].discNumber > 0 ? state.albumTracks[i].discNumber : 1;
            if (filterDisc > 0 && d != filterDisc) continue;
            auto row = albumRow(state.albumTracks[i], i);
            if (multiDisc && row.number <= 0) row.number = discOrdinal;
            ++discOrdinal;
            if (!state.albumIsPlaylist) { row.album = state.albumName; if (row.cover.empty()) row.cover = state.albumCover; }
            rows.push_back(std::move(row));
        }
        table->setRows(std::move(rows));
        table->setLoadingRows(state.albumLoading ? 5 : 0);
        table->onAction = [&state](TrackAction action, const std::vector<TrackTableRow>& selected) {
            if (selected.empty()) return;
            const int index = rowIndex(selected.front(), "album:");
            if (index < 0 || static_cast<size_t>(index) >= state.albumTracks.size()) return;
            const auto& track = state.albumTracks[static_cast<size_t>(index)];
            if (action == TrackAction::Queue) state.requestQueueAlbumTrackIndex = index;
            else if (action == TrackAction::Play || action == TrackAction::TogglePlayback) {
                if (!track.localPath.empty()) {
                    state.requestPlaybackPath = track.localPath; state.requestPlaybackTitle = track.title;
                    state.requestPlaybackArtist = track.artist; state.requestPlaybackDurationMs = track.durationMs;
                } else state.requestPlayAlbumTrackIndex = index;
            }
        };
    };
    if (multiDisc) {
        for (int d : discs) buildDiscTable(d, true);
    } else {
        buildDiscTable(0, false);
    }
    auto* footer = body.add<Label>(L"RELEASE  ·  " + (state.albumDate.empty() ? L"Date unavailable" : state.albumDate) +
        (state.albumLabel.empty() ? L"" : L"  ·  " + state.albumLabel), gfx::type::monoLabel, Tone::Tertiary);
    footer->setWrap(true, 2);

}

void openPlaylistDetail(ShellState& state, const LocalPlaylistRowState& playlist, std::size_t index, Rect art) {
    armCollectionCoverFlight(state, Route::Playlists, art, playlist.coverPath, 6.f);
    state.selectedPlaylistId = playlist.id;
    state.selectedPlaylistIndex = index;
    state.playlistNameInput = playlist.name;
    state.playlistDescriptionInput = playlist.description;
    state.selectedPlaylistTrack = 0;
    state.playlistStatus.clear();
    state.scrolls[scrollIndexFor(ScrollSurface::PlaylistTracks)] = {};
}

LocalPlaylistRowState* playlistById(ShellState& state, std::string_view id) {
    const auto found = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
        [&](const LocalPlaylistRowState& playlist) { return playlist.id == id; });
    return found == state.localPlaylists.end() ? nullptr : &*found;
}

TrackTableRow playlistRow(const PlaylistTrackRowState& track, size_t index) {
    TrackTableRow row;
    row.id = track.id; row.key = "playlist:" + std::to_string(index); row.title = track.title;
    row.artist = track.artist; row.album = track.album; row.localPath = track.localPath; row.durationMs = track.durationMs;
    row.cover = track.cover; row.explicitContent = track.explicitContent;
    row.number = static_cast<int>(index + 1); row.playable = !track.localPath.empty() || !track.id.empty() || !track.title.empty();
    return row;
}

void playPlaylistTrack(ShellState& state, const PlaylistTrackRowState& track) {
    if (!track.localPath.empty()) {
        state.requestPlaybackPath = track.localPath; state.requestPlaybackTitle = track.title;
        state.requestPlaybackArtist = track.artist; state.requestPlaybackDurationMs = track.durationMs;
    } else if (!track.id.empty() || !track.title.empty()) {
        state.requestPlayTrack = {};
        state.requestPlayTrack.active = true;
        state.requestPlayTrack.trackId = track.id;
        state.requestPlayTrack.title = track.title;
        state.requestPlayTrack.artist = track.artist;
        state.requestPlayTrack.album = track.album;
        state.requestPlayTrack.durationMs = track.durationMs;
    } else state.playlistStatus = L"This playlist entry cannot be played.";
}

void addPlaylistList(Column& body, ShellState& state) {
    addTitle(body, L"Playlists", state.playlistStoreReady
        ? L"Your local playlists are shared with OmniTune v0.2.1."
        : L"The playlist file could not be read. It is open in read-only mode.");
    addButtonFlow(body, {
        {L"Back to Library", [&state] {
            state.routeTransitionDirection = -1; state.routeTransitionDirectionExplicit = true;
            state.route = Route::Library;
        }},
        {L"Import Spotify / Files\u2026", [&state] {
            state.importDialogTitle.clear();
            state.importDialogSummary.clear();
            state.importDialogDetail.clear();
            state.importDialogError = false;
            openShellOverlay(state, ShellOverlayId::ImportDialog);
        }, ButtonKind::Secondary, state.playlistStoreReady}
    });
    auto* importRow = body.add<Box>();
    importRow->onPreferredHeight = [](float width) { return width < 520.f ? 100.f : 48.f; };
    auto* url = importRow->add<TextBox>(TextBox::Look::Search, L"Paste a playlist link");
    url->setTooltip(L"collection.playlist-import");
    url->setConfig({2048, false, false, true, false});
    url->setText(state.playlistImportUrl);
    url->onChange = [&state](const std::wstring& text) { state.playlistImportUrl = text; };
    url->onFocus = [&state] { state.playlistImportUrlFocused = true; };
    url->onBlur = [&state] { state.playlistImportUrlFocused = false; };
    url->onEscape = [url] { if (auto* window = url->window()) window->setFocus(nullptr); };
    url->onSubmit = [&state, url](const std::wstring&) {
        if (state.playlistImportBusy) return;
        if (state.playlistImportUrl.empty()) state.playlistStatus = L"Paste a service playlist link first.";
        else {
            state.requestImportPlaylistLink = true;
            if (auto* window = url->window()) window->setFocus(nullptr);
        }
    };
    auto* fetch = importRow->add<Button>(ButtonKind::Secondary,
        state.playlistImportBusy ? ot::core::trW(L"Fetching…") : ot::core::trW(L"Fetch & Import"));
    fetch->setEnabled(!state.playlistImportBusy);
    fetch->onClick = [&state] {
        if (state.playlistImportBusy) return;
        if (state.playlistImportUrl.empty()) state.playlistStatus = L"Paste a service playlist link first.";
        else state.requestImportPlaylistLink = true;
    };
    auto* create = importRow->add<Button>(ButtonKind::Primary, ot::core::trW(L"Create Playlist"));
    create->setEnabled(state.playlistStoreReady);
    create->onClick = [&state] {
        if (!state.playlistStoreReady) { state.playlistStatus = L"Playlist storage is read-only."; return; }
        state.playlistNameInput = L"Playlist " + std::to_wstring(state.localPlaylists.size() + 1);
        state.playlistDescriptionInput.clear(); state.requestCreatePlaylist = true;
    };
    importRow->onLayout = [url, fetch, create](Box& owner) {
        const float w = owner.rect().width(), gap = 8.f;
        const float fw = (std::min)(148.f, fetch->naturalWidth());
        const float cw = (std::min)(148.f, create->naturalWidth());
        if (w < 520.f) {
            url->setRect(box(0, 0, w, 48));
            fetch->setRect(box(0, 56, fw, 40));
            create->setRect(box(fw + gap, 56, cw, 40));
        } else {
            const float uw = (std::max)(120.f, w - fw - cw - 2 * gap);
            url->setRect(box(0, 0, uw, 48)); fetch->setRect(box(uw + gap, 4, fw, 40));
            create->setRect(box(uw + fw + 2 * gap, 4, cw, 40));
        }
    };
    if (!state.playlistStatus.empty()) {
        auto* status = body.add<Label>(state.playlistStatus, gfx::type::secondary,
                                       state.playlistStatus.find(L"could not") != std::wstring::npos ? Tone::Error : Tone::Secondary);
        status->setWrap(true, 2);
    }
    std::vector<LibraryCell> cells;
    cells.reserve(state.localPlaylists.size());
    for (const auto& playlist : state.localPlaylists) {
        LibraryCell cell;
        cell.key = playlist.id; cell.title = playlist.name; cell.gridSubtitle = playlist.description;
        cell.listSubtitle = std::to_wstring(playlist.tracks.size()) + L" tracks";
        cell.cover = playlist.coverPath; cell.icon = "playlist"; cell.playable = false;
        cells.push_back(std::move(cell));
    }
    if (cells.empty()) addMessage(body, L"No local playlists yet", L"Import a playlist or create one to get started.");
    else {
        auto* view = addLibraryView(body, state, std::move(cells), LibrarySort::Alpha, {}, {});
        if (view) view->onOpen = [&state, view](uint32_t i) {
            if (i >= state.localPlaylists.size()) return;
            const Rect art = view->toWindow(view->artRect(i));
            openPlaylistDetail(state, state.localPlaylists[i], i, art);
        };
    }
}

void addPlaylistDetail(Column& body, ShellState& state, LocalPlaylistRowState& playlist) {
    const std::string playlistId = playlist.id;
    addButtonFlow(body, {{L"Back to Playlists", [&state] {
        if (state.coverFlightArmed && !state.coverFlightSource.empty()) {
            state.coverFlightReverse = true;
            state.coverFlightStartedAtMs = 0;
        }
        state.selectedPlaylistId.clear();
        state.selectedPlaylistIndex = 0;
        state.playlistNameFocused = state.playlistDescriptionFocused = false;
        state.scrolls[scrollIndexFor(ScrollSurface::Playlists)] = {};
    }, ButtonKind::Ghost, true, "arrow-back"}});
    auto* header = body.add<DetailHeader>();
    DetailHeaderData data;
    data.standalone = true;
    data.label = L"PLAYLIST"; data.title = playlist.name; data.description = playlist.description;
    data.cover = playlist.coverPath; data.stacked = state.windowWidth < 600;
    int64_t duration = 0;
    for (const auto& track : playlist.tracks) duration += (std::max)(int64_t{0}, track.durationMs);
    data.metadata = std::to_wstring(playlist.tracks.size()) + (playlist.tracks.size() == 1 ? L" SONG · " : L" SONGS · ") +
                    std::to_wstring((duration + 59'999) / 60'000) + L" MIN";
    data.actions.push_back({L"Play", "play", true, !playlist.tracks.empty(), [&state, playlistId] {
        if (auto* current = playlistById(state, playlistId); current && !current->tracks.empty())
            playPlaylistTrack(state, current->tracks.front());
    }});
    data.actions.push_back({L"Add Current", "plus", false, state.playbackActive && state.playlistStoreReady, [&state] {
        if (!state.playbackActive) state.playlistStatus = L"Start a local track before adding it.";
        else if (state.playlistStoreReady) state.requestAddCurrentTrackToPlaylist = true;
        else state.playlistStatus = L"Playlist storage is read-only.";
    }});
    data.actions.push_back({L"Shuffle", "shuffle", false, !playlist.tracks.empty(), [&state, playlistId] {
        auto* current = playlistById(state, playlistId);
        if (!current || current->tracks.empty()) return;
        std::mt19937 random(std::random_device{}());
        std::uniform_int_distribution<size_t> pick(0, current->tracks.size()-1);
        playPlaylistTrack(state, current->tracks[pick(random)]);
        if (!state.queueShuffle) state.requestShuffleToggle = true;
    }});
    data.actions.push_back({L"Download All", "download", false, !playlist.tracks.empty(), [&state] {
        state.requestDownloadPlaylistAll = true;
    }});
    data.actions.push_back({L"Export", "share", false, !playlist.tracks.empty(), [&state] {
        state.requestExportSource = "playlist";
        state.requestExportPlaylist = true;
    }});
    const bool isEnhanced = std::find(state.enhancedPlaylistIds.begin(), state.enhancedPlaylistIds.end(),
                                      playlistId) != state.enhancedPlaylistIds.end();
    data.actions.push_back({isEnhanced ? L"Enhanced" : L"Enhance", "sparkle", false, !playlist.tracks.empty(),
        [&state] { state.requestToggleEnhancePlaylist = true; }});
    data.actions.push_back({L"Smart reorder", "sort", false, playlist.tracks.size() >= 3,
        [&state] { state.requestOpenSmartReorder = true; }});
    data.actions.push_back({L"Remove duplicates", "trash", false, playlist.tracks.size() >= 2,
        [&state] { state.requestRemovePlaylistDuplicates = true; }});
    if (state.smartReorderUndoPlaylistId == playlistId && !state.smartReorderUndoBackup.empty()) {
        data.actions.push_back({L"Undo reorder", "refresh", false, true,
            [&state] { state.requestUndoSmartReorder = true; }});
    }
    header->setData(std::move(data));
    if (state.smartReorderPreviewOpen && state.selectedPlaylistId == playlistId) {
        auto* card = body.add<Box>();
        card->onPreferredHeight = [](float) { return 188.f; };
        card->onPaint = [&state](Box& b, Canvas& c) {
            const Rect r = b.rect();
            c.fillRounded(r, radii().surface, colors().bgRaised);
            c.strokeRounded(r, radii().surface, accent().base.withAlpha(0.55f));
            c.text(ot::core::trW(L"SMART REORDER PREVIEW"), gfx::type::monoLabel, {r.left + 16, r.top + 12, r.right - 16, r.top + 28}, accent().base);
            c.text(state.smartReorderSummary, gfx::type::secondary, {r.left + 16, r.top + 30, r.right - 16, r.top + 48}, colors().fgSecondary);
            const float half = (r.width() - 48.f) * 0.5f;
            c.text(L"BEFORE", gfx::type::monoLabel, {r.left + 16, r.top + 56, r.left + 16 + half, r.top + 72}, colors().fgTertiary);
            c.text(L"AFTER", gfx::type::monoLabel, {r.left + 32 + half, r.top + 56, r.right - 16, r.top + 72}, accent().base);
            const std::size_t maxRows = (std::min<std::size_t>)(4, (std::max)(state.smartReorderBefore.size(), state.smartReorderAfter.size()));
            for (std::size_t i = 0; i < maxRows; ++i) {
                const float y = r.top + 76.f + static_cast<float>(i) * 20.f;
                if (i < state.smartReorderBefore.size())
                    c.text(std::to_wstring(i + 1) + L". " + state.smartReorderBefore[i], gfx::type::caption,
                           {r.left + 16, y, r.left + 16 + half, y + 18}, colors().fgSecondary);
                if (i < state.smartReorderAfter.size())
                    c.text(std::to_wstring(i + 1) + L". " + state.smartReorderAfter[i], gfx::type::caption,
                           {r.left + 32 + half, y, r.right - 16, y + 18}, colors().fgPrimary);
            }
        };
        auto* applyBtn = card->add<Button>(ButtonKind::Primary, ot::core::trW(L"Apply order"));
        auto* cancelBtn = card->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Cancel"));
        applyBtn->onClick = [&state] { state.requestApplySmartReorder = true; };
        cancelBtn->onClick = [&state] { state.smartReorderPreviewOpen = false; };
        card->onLayout = [applyBtn, cancelBtn](Box& b) {
            const Rect r = b.rect();
            applyBtn->setRect(box(r.width() - 224.f, r.height() - 44.f, 114.f, 32.f));
            cancelBtn->setRect(box(r.width() - 100.f, r.height() - 44.f, 84.f, 32.f));
        };
    }
    const auto addEditor = [&] {
        body.add<Label>(ot::core::trW(L"Playlist management"), gfx::type::sectionTitle);
        auto* fields = body.add<Box>();
        fields->onPreferredHeight = [](float width) { return width < 600.f ? 96.f : 44.f; };
        auto* name = fields->add<TextBox>(TextBox::Look::Field, L"Playlist name");
        name->setTooltip(L"collection.playlist-name");
        name->setConfig({100, false, false, false, false}); name->setText(state.playlistNameInput);
        name->onChange = [&state](const std::wstring& text) { state.playlistNameInput = text; };
        name->onFocus = [&state] { state.playlistNameFocused = true; };
        name->onBlur = [&state] { state.playlistNameFocused = false; };
        name->onEscape = [name] { if (auto* window = name->window()) window->setFocus(nullptr); };
        auto* description = fields->add<TextBox>(TextBox::Look::Field, L"Description");
        description->setTooltip(L"collection.playlist-description");
        description->setConfig({500, false, false, false, false}); description->setText(state.playlistDescriptionInput);
        description->onChange = [&state](const std::wstring& text) { state.playlistDescriptionInput = text; };
        description->onFocus = [&state] { state.playlistDescriptionFocused = true; };
        description->onBlur = [&state] { state.playlistDescriptionFocused = false; };
        description->onEscape = [description] { if (auto* window = description->window()) window->setFocus(nullptr); };
        fields->onLayout = [name, description](Box& owner) {
            const float w = owner.rect().width();
            if (w < 600.f) { name->setRect(box(0, 0, w, 44)); description->setRect(box(0, 52, w, 44)); }
            else { const float half = (w - 12.f) / 2; name->setRect(box(0, 0, half, 44)); description->setRect(box(half + 12, 0, half, 44)); }
        };
        addButtonFlow(body, {
            {L"Save", [&state] {
                if (state.playlistStoreReady) state.requestSavePlaylistDetails = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
            }, ButtonKind::Primary, state.playlistStoreReady},
            {L"Delete", [&state] {
                if (state.playlistStoreReady) state.requestDeletePlaylist = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
            }, ButtonKind::Secondary, state.playlistStoreReady},
            {L"Choose Cover", [&state] {
                if (state.playlistStoreReady) state.requestChoosePlaylistCover = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
            }, ButtonKind::Secondary, state.playlistStoreReady},
            {L"Remove Cover", [&state] {
                if (state.playlistStoreReady) state.requestRemovePlaylistCover = true;
            }, ButtonKind::Secondary, state.playlistStoreReady && !playlist.coverPath.empty()},
            {L"Add Current Track", [&state] {
                if (!state.playbackActive) state.playlistStatus = L"Start a local track before adding it.";
                else if (state.playlistStoreReady) state.requestAddCurrentTrackToPlaylist = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
            }, ButtonKind::Secondary, state.playlistStoreReady},
            {L"Move Up", [&state] {
                if (state.playlistStoreReady && state.selectedPlaylistTrack > 0) state.requestMovePlaylistTrackUp = true;
            }, ButtonKind::Secondary, state.playlistStoreReady && state.selectedPlaylistTrack > 0},
            {L"Move Down", [&state, playlistId] {
                const auto* current = playlistById(state, playlistId);
                if (state.playlistStoreReady && current && state.selectedPlaylistTrack + 1 < current->tracks.size())
                    state.requestMovePlaylistTrackDown = true;
            }, ButtonKind::Secondary, state.playlistStoreReady && state.selectedPlaylistTrack + 1 < playlist.tracks.size()},
            {L"Remove Track", [&state] {
                if (state.playlistStoreReady) state.requestRemovePlaylistTrack = true;
            }, ButtonKind::Secondary, state.playlistStoreReady && !playlist.tracks.empty()},
            {L"Undo", [&state] {
                if (state.playlistUndoAvailable && state.playlistStoreReady) state.requestUndoPlaylistEdit = true;
            }, ButtonKind::Secondary, state.playlistUndoAvailable && state.playlistStoreReady}
        });
    };
    if (!state.playlistStatus.empty()) {
        auto* status = body.add<Label>(state.playlistStatus, gfx::type::secondary, Tone::Secondary);
        status->setWrap(true, 2);
    }
    if (playlist.tracks.empty()) {
        addMessage(body, L"This playlist is empty", L"Add the current track, import a playlist file, or drag tracks here.");
        addEditor();
        return;
    }
    TrackTable::Options options;
    options.showLike = false; options.showMenu = false; options.singleClickPlay = true;
    options.columns = app::trackcols::kDefault;
    auto* table = body.add<TrackTable>(options);
    table->setCompactRows(state.windowWidth < 600);
    table->enableFullContextMenu(state, state.playlistStoreReady);
    enableDetailInfo(*table, state);
    table->setReorderable(state.playlistStoreReady);
    std::vector<TrackTableRow> rows;
    rows.reserve(playlist.tracks.size());
    std::unordered_map<std::string, std::wstring> covers;
    for (const auto& track : state.likedTracks)
        if (!track.id.empty() && !track.coverSource.empty()) covers.emplace(track.id, track.coverSource);
    for (const auto& track : state.localFileTracks)
        if (!track.id.empty() && !track.coverSource.empty()) covers.emplace(track.id, track.coverSource);
    for (size_t i = 0; i < playlist.tracks.size(); ++i) {
        auto row = playlistRow(playlist.tracks[i], i);
        if (row.cover.empty()) {
            if (const auto found = covers.find(row.id); found != covers.end()) row.cover = found->second;
        }
        rows.push_back(std::move(row));
    }
    table->setRows(std::move(rows));
    if (state.selectedPlaylistTrack < playlist.tracks.size()) table->selectRows({state.selectedPlaylistTrack});
    table->onSelectionChanged = [&state](const std::vector<TrackTableRow>& selected) {
        if (!selected.empty()) {
            const int index = rowIndex(selected.back(), "playlist:");
            if (index >= 0) state.selectedPlaylistTrack = static_cast<size_t>(index);
        }
    };
    table->onAction = [&state, playlistId](TrackAction action, const std::vector<TrackTableRow>& selected) {
        if (selected.empty()) return;
        const int index = rowIndex(selected.front(), "playlist:");
        auto* current = playlistById(state, playlistId);
        if (index < 0 || !current || static_cast<size_t>(index) >= current->tracks.size()) return;
        state.selectedPlaylistTrack = static_cast<size_t>(index);
        if (action == TrackAction::Play || action == TrackAction::TogglePlayback)
            playPlaylistTrack(state, current->tracks[static_cast<size_t>(index)]);
        else if (action == TrackAction::Remove && state.playlistStoreReady) state.requestRemovePlaylistTrack = true;
    };
    table->onReorder = [&state, playlistId](std::vector<size_t> rows, size_t before) {
        const auto* current = playlistById(state, playlistId);
        if (!state.playlistStoreReady || !current || rows.size() != 1) return;
        const size_t source = rows.front();
        size_t target = before > source ? before - 1 : before;
        if (target >= current->tracks.size() && !current->tracks.empty()) target = current->tracks.size() - 1;
        if (source == target || source >= current->tracks.size()) return;
        state.playlistReorderSource = source;
        state.playlistReorderTarget = target;
        state.selectedPlaylistTrack = target;
        state.requestReorderPlaylistTrack = true;
    };
    addEditor();
}

void addPlaylistsPage(Column& body, ShellState& state) {
    if (state.selectedPlaylistId.empty()) { addPlaylistList(body, state); return; }
    auto found = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
        [&](const LocalPlaylistRowState& item) { return item.id == state.selectedPlaylistId; });
    if (found == state.localPlaylists.end()) { addPlaylistList(body, state); return; }
    addPlaylistDetail(body, state, *found);
}

} // namespace

bool isCollectionPageRoute(Route route) {
    return route == Route::Library || route == Route::Album || route == Route::LikedSongs || route == Route::Playlists;
}

void populateCollectionPage(Column& body, ShellState& state) {
    switch (state.route) {
    case Route::Library: addLibraryPage(body, state); break;
    case Route::Album: addAlbumPage(body, state); break;
    case Route::LikedSongs: addLikedPage(body, state); break;
    case Route::Playlists: addPlaylistsPage(body, state); break;
    default: break;
    }
}

} // namespace ot::ui::detail
