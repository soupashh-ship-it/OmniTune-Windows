// Shell input dispatch: route clicks, Ctrl+K command palette, fuzzy matches and keyboard selection.
#include "ui/Shell.h"
#include "ui/MiniPlacement.h"
#include "TestHarness.h"

#include <cmath>
#include <string_view>

namespace {

void testSidebarNavigation() {
    ot::ui::ShellState state;
    const bool handled = ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 126.0f, 0, ot::ui::ShellKey::Other});
    EXPECT(handled);
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);
    state.searchFocused = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.searchFocused);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 80.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);
    EXPECT(!state.searchFocused);
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("liked-songs", &recognized) == ot::ui::Route::LikedSongs);
    EXPECT(recognized);
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::LikedSongs), std::string_view("liked-songs"));
}

void testLibraryLikedSongsNavigation() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 994.0f, 191.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::LikedSongs);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1172.0f, 141.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Library);
}

void testLocalPlaylistsCollectionAndEditor() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("playlists", &recognized) == ot::ui::Route::Playlists);
    EXPECT(recognized);
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::Playlists), std::string_view("playlists"));

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 820.0f, 191.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Playlists);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1170.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestCreatePlaylist);
    EXPECT_EQ(state.playlistNameInput, std::wstring(L"Playlist 1"));
    state.requestCreatePlaylist = false;

    state.localPlaylists.push_back({"local:mix", L"Road Mix", L"", {
        {"local:one", L"C:\\Music\\one.mp3", L"First Song", L"Singer", L"Album", 180'000},
        {"local:two", L"C:\\Music\\two.mp3", L"Second Song", L"Singer", L"Album", 200'000}}});
    state.selectedPlaylistId = "local:mix";
    state.playlistNameInput = L"Road Mix";
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 400.0f, 142.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.playlistNameFocused);
    for (wchar_t ch : std::wstring_view(L" Session"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(state.keyboardFocusActive);
    EXPECT(!state.playlistNameFocused);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestSavePlaylistDetails);
    state.requestSavePlaylistDetails = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 400.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.playlistDescriptionFocused);
    for (wchar_t ch : std::wstring_view(L"Driving songs"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestSavePlaylistDetails);
    EXPECT_EQ(state.playlistNameInput, std::wstring(L"Road Mix Session"));
    EXPECT_EQ(state.playlistDescriptionInput, std::wstring(L"Driving songs"));
    state.requestSavePlaylistDetails = false;

    state.playbackActive = true;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 500.0f, 252.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestAddCurrentTrackToPlaylist);
    state.requestAddCurrentTrackToPlaylist = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 500.0f, 339.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\one.mp3"));
    state.requestPlaybackPath.clear();
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1146.0f, 339.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestMovePlaylistTrackDown);
    state.requestMovePlaylistTrackDown = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerDown, 360.0f, 339.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerMove, 360.0f, 401.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.playlistTrackDragging);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 360.0f, 401.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestReorderPlaylistTrack);
    EXPECT_EQ(state.playlistReorderSource, static_cast<std::size_t>(0));
    EXPECT_EQ(state.playlistReorderTarget, static_cast<std::size_t>(1));
    state.requestReorderPlaylistTrack = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1205.0f, 339.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestRemovePlaylistTrack);
    state.requestRemovePlaylistTrack = false;
    state.playlistUndoAvailable = true;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 654.0f, 252.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestUndoPlaylistEdit);
    state.requestUndoPlaylistEdit = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Undo, false, 0, true}));
    EXPECT(state.requestUndoPlaylistEdit);
    state.requestUndoPlaylistEdit = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 800.0f, 252.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestChoosePlaylistCover);
    state.requestChoosePlaylistCover = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 950.0f, 252.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.requestRemovePlaylistCover);
    state.localPlaylists[0].coverPath = L"C:\\OmniTune\\playlist-covers\\mix.jpg";
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 950.0f, 252.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestRemovePlaylistCover);
    state.requestRemovePlaylistCover = false;

    state.playlistStoreReady = false;
    state.requestCreatePlaylist = false;
    state.selectedPlaylistId.clear();
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1170.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.requestCreatePlaylist);
    EXPECT(!state.playlistStatus.empty());
}

void testPlaylistListScrollSurface() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Playlists;
    for (int index = 0; index < 24; ++index)
        state.localPlaylists.push_back({"local:" + std::to_string(index), L"Playlist", L"", {}});
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Wheel, 500.0f, 260.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Playlists)].targetOffset > 0.0f);
    for (int frame = 0; frame < 120; ++frame) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Playlists)].offset > 0.0f);
}

void testHomeLikedSongsTileOpensCollection() {
    ot::ui::ShellState state;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 630.0f, 300.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::LikedSongs);
}

void testSearchKeyboardFlow() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    EXPECT(state.route == ot::ui::Route::Settings);
    EXPECT(state.commandPaletteOpen);
    EXPECT(!state.searchFocused);

    for (wchar_t ch : std::wstring_view(L"Jazz"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(state.commandPaletteQuery == L"Jazz");
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Character, 0, 0, L'\b', ot::ui::ShellKey::Other}));
    EXPECT(state.commandPaletteQuery == L"Jaz");

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.commandPaletteOpen);
    EXPECT(state.route == ot::ui::Route::Settings);
    EXPECT(!ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
}

void testCommandPaletteRouteRecentsAndFuzzyLibrary() {
    ot::ui::ShellState state;
    state.libraryHistory = {{L"Daft Punk - Digital Love", L"Daft Punk", L"Discovery"},
                            {L"Blue Monday", L"New Order", L"Power, Corruption & Lies"}};
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    for (wchar_t ch : std::wstring_view(L"dftp"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.commandPaletteOpen);
    EXPECT(state.route == ot::ui::Route::Library);
    EXPECT_EQ(state.libraryHighlightTrack, std::wstring(L"Daft Punk - Digital Love"));
    EXPECT_EQ(state.commandPaletteRecents.size(), static_cast<size_t>(1));

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.route == ot::ui::Route::Library);
    EXPECT_EQ(state.libraryHighlightTrack, std::wstring(L"Daft Punk - Digital Love"));
}

void testCommandPaletteFindsLikedTracks() {
    ot::ui::ShellState state;
    state.likedTracks.push_back({"local:liked", L"Moonlight Drive", L"The Doors", L"The Doors", L"C:\\Music\\Moonlight Drive.mp3", 191'000});
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    for (wchar_t ch : std::wstring_view(L"Moonlight Drive"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.route == ot::ui::Route::LikedSongs);
    EXPECT_EQ(state.libraryHighlightTrack, std::wstring(L"Moonlight Drive"));
}

void testLikedSongsRowsPlayAndScroll() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LikedSongs;
    for (int i = 0; i < 24; ++i) {
        const std::wstring title = L"Liked track " + std::to_wstring(i);
        state.likedTracks.push_back({"local:" + std::to_string(i), title, L"Artist", L"Album",
                                     L"C:\\Music\\Track " + std::to_wstring(i) + L".mp3", 180'000});
    }
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 205.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Track 0.mp3"));
    EXPECT_EQ(state.requestPlaybackTitle, std::wstring(L"Liked track 0"));

    state.requestPlaybackPath.clear();
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int tab = 0; tab < 12; ++tab)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Track 0.mp3"));

    state.requestPlaybackPath.clear();
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Wheel, 500.0f, 205.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LikedSongs)].targetOffset > 0.0f);
    for (int frame = 0; frame < 120; ++frame) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LikedSongs)].offset > 0.0f);
}

void testCommandPaletteArrowNavigation() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Results);
    EXPECT_EQ(state.commandPaletteSelection, 1);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.commandPaletteOpen);
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);
}

void testCommandPaletteFocusScopeTabTrap() {
    ot::ui::ShellState state;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Query);

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Results);
    EXPECT_EQ(state.commandPaletteSelection, 0);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Query);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Results);
    EXPECT(state.commandPaletteSelection > 0);
    for (int i = 0; i < 8 && state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Results; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Query);

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.commandPaletteOpen);
    EXPECT(state.commandPaletteFocus == ot::ui::CommandPaletteFocus::Query);
}

void testShellKeyboardFocusAcrossRoutesAndText() {
    ot::ui::ShellState state;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(state.keyboardFocusActive);
    EXPECT_EQ(state.keyboardFocusIndex, 0);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 1);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);
    EXPECT(!state.keyboardFocusActive);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'Q', ot::ui::ShellKey::Other}));
    EXPECT(state.query == L"Q");

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int i = 0; i < 11; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 11);
    EXPECT(state.searchFocused);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'Z', ot::ui::ShellKey::Other}));
    EXPECT(state.query == L"QZ");
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT_EQ(state.keyboardFocusIndex, 10);
    EXPECT(!state.searchFocused);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 11);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 0);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT_EQ(state.keyboardFocusIndex, 11);
}

void testSearchResultArrowFocusAndVolumeKeyboardControl() {
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.searchResults = {{"one", L"One", L"Artist", L"1:00", 60'000},
                            {"two", L"Two", L"Artist", L"2:00", 120'000}};
    for (int i = 0; i < 12; ++i)
        EXPECT(ot::ui::handleInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(search.searchFocused);
    EXPECT(ot::ui::handleInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT_EQ(search.keyboardFocusIndex, 12);
    EXPECT(ot::ui::handleInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT_EQ(search.keyboardFocusIndex, 13);
    EXPECT(ot::ui::handleInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
    EXPECT_EQ(search.keyboardFocusIndex, 12);
    EXPECT(ot::ui::handleInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
    EXPECT_EQ(search.keyboardFocusIndex, 11);

    ot::ui::ShellState settings;
    settings.route = ot::ui::Route::Settings;
    bool adjustedVolume = false;
    for (int i = 0; i < 36 && !adjustedVolume; ++i) {
        EXPECT(ot::ui::handleInput(settings, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
        adjustedVolume = ot::ui::handleInput(
            settings, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left});
    }
    EXPECT(adjustedVolume);
    EXPECT_EQ(settings.volumePercent, 65);
    EXPECT(settings.requestAudioSettingsChange);
}

void testEqualizerKeyboardFocusGridAndGain() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Equalizer;
    for (int i = 0; i < 16; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 15);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(state.keyboardFocusIndex, 16);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT_EQ(state.keyboardFocusIndex, 21);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right, true}));
    EXPECT_EQ(state.eqGainsDb[6], 0.5f);
    EXPECT(state.requestEqSettingsChange);
}

void testDownloadKeyboardFocusRows() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    state.downloads = {{41, L"First", L"Running", L"", 0.4f, true},
                       {42, L"Second", L"Queued", L"", 0.0f, true}};
    for (int i = 0; i < 15; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 14);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT_EQ(state.keyboardFocusIndex, 15);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
    EXPECT_EQ(state.keyboardFocusIndex, 14);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(state.cancelDownloadId, static_cast<uint64_t>(42));
}

void testKeyboardFocusScrollsSearchLibraryAndDownloads() {
    const auto key = [](ot::ui::ShellState& state, ot::ui::ShellKey value) {
        return ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, value});
    };

    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    for (int i = 0; i < 24; ++i)
        search.searchResults.push_back({std::to_string(i), L"Track", L"Artist", L"3:00", 180'000});
    for (int i = 0; i < 12; ++i) EXPECT(key(search, ot::ui::ShellKey::Tab));
    EXPECT(search.searchFocused);
    EXPECT(key(search, ot::ui::ShellKey::Down));
    for (int i = 0; i < 15; ++i) EXPECT(key(search, ot::ui::ShellKey::Down));
    EXPECT(search.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(search, 1.0f / 60.0f);
    EXPECT(search.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].offset > 0.0f);
    EXPECT(key(search, ot::ui::ShellKey::Enter));
    EXPECT_EQ(search.requestQueueVideoId, std::string("15"));

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    for (int i = 0; i < 24; ++i) library.libraryHistory.push_back({L"Track", L"Artist", L"Album"});
    for (int i = 0; i < 24; ++i) EXPECT(key(library, ot::ui::ShellKey::Tab));
    for (int i = 0; i < 12; ++i) EXPECT(key(library, ot::ui::ShellKey::Down));
    EXPECT(library.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(library, 1.0f / 60.0f);
    EXPECT(library.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].offset > 0.0f);
    EXPECT(key(library, ot::ui::ShellKey::Up));

    ot::ui::ShellState downloads;
    downloads.route = ot::ui::Route::Downloads;
    for (uint64_t i = 0; i < 24; ++i)
        downloads.downloads.push_back({100 + i, L"Track", L"Queued", L"", 0.0f, true});
    for (int i = 0; i < 15; ++i) EXPECT(key(downloads, ot::ui::ShellKey::Tab));
    for (int i = 0; i < 12; ++i) EXPECT(key(downloads, ot::ui::ShellKey::Down));
    EXPECT(downloads.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Downloads)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(downloads, 1.0f / 60.0f);
    EXPECT(downloads.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Downloads)].offset > 0.0f);
    EXPECT(key(downloads, ot::ui::ShellKey::Enter));
    EXPECT_EQ(downloads.cancelDownloadId, static_cast<uint64_t>(112));
}

void testDownloadsKeyboardInputField() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    for (int i = 0; i < 12; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(state.youtubeUrlFocused);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'x', ot::ui::ShellKey::Other}));
    EXPECT(state.youtubeUrl == L"x");
}

void testScrollWheelSpringAndSearchHitTesting() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    for (int i = 0; i < 20; ++i) {
        const std::string id = "result-" + std::to_string(i);
        state.searchResults.push_back({id, L"Track", L"Artist", L"3:00", 180'000});
    }

    ot::ui::ShellInput wheel;
    wheel.kind = ot::ui::ShellInputKind::Wheel;
    wheel.x = 600.0f;
    wheel.y = 300.0f;
    wheel.wheelDelta = -120;
    EXPECT(ot::ui::handleInput(state, wheel));
    EXPECT_EQ(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].targetOffset, 192.0f);
    EXPECT(ot::ui::scrollAnimationActive(state));
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    const auto& scroll = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)];
    EXPECT(std::abs(scroll.offset - scroll.targetOffset) < 1.0f);
    EXPECT(!ot::ui::scrollAnimationActive(state));

    ot::ui::ShellState reducedMotion = state;
    reducedMotion.reduceMotion = true;
    reducedMotion.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].targetOffset = 320.0f;
    EXPECT(ot::ui::advanceScrollAnimations(reducedMotion, 1.0f / 60.0f));
    const auto& snappedScroll = reducedMotion.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)];
    EXPECT_EQ(snappedScroll.offset, snappedScroll.targetOffset);
    EXPECT_EQ(snappedScroll.velocity, 0.0f);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1187.0f, 272.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestQueueVideoId, std::string("result-3"));

    ot::ui::ShellState dragged;
    dragged.route = ot::ui::Route::Search;
    dragged.searchResults = state.searchResults;
    ot::ui::ShellInput down;
    down.kind = ot::ui::ShellInputKind::PointerDown;
    down.x = 1244.0f;
    down.y = 320.0f;
    EXPECT(ot::ui::handleInput(dragged, down));
    EXPECT(dragged.scrollThumbDragging);
    ot::ui::ShellInput move;
    move.kind = ot::ui::ShellInputKind::PointerMove;
    move.x = down.x;
    move.y = 500.0f;
    EXPECT(ot::ui::handleInput(dragged, move));
    EXPECT(dragged.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].offset > 0.0f);
    EXPECT(ot::ui::handleInput(
        dragged, {ot::ui::ShellInputKind::PointerUp, down.x, move.y, 0, ot::ui::ShellKey::Other}));
    EXPECT(!dragged.scrollThumbDragging);
}

void testLibraryAndDownloadsScrollTargets() {
    ot::ui::ShellInput wheel;
    wheel.kind = ot::ui::ShellInputKind::Wheel;
    wheel.x = 600.0f;
    wheel.y = 380.0f;
    wheel.wheelDelta = -120;

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    for (int i = 0; i < 20; ++i) library.libraryHistory.push_back({L"Track", L"Artist", L"Album"});
    EXPECT(ot::ui::handleInput(library, wheel));
    EXPECT(library.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset > 0.0f);

    ot::ui::ShellState downloads;
    downloads.route = ot::ui::Route::Downloads;
    for (uint64_t i = 0; i < 20; ++i)
        downloads.downloads.push_back({i + 1, L"Track", L"Queued", L"", 0.0f, true});
    EXPECT(ot::ui::handleInput(downloads, wheel));
    EXPECT(downloads.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Downloads)].targetOffset > 0.0f);
}

void testCoverBackdropCurveIsBoundedAndAnimated() {
    const ot::gfx::Rect bounds{100.0f, 120.0f, 900.0f, 360.0f};
    const auto first = ot::ui::coverBackdropPoints(bounds, 0);
    const auto later = ot::ui::coverBackdropPoints(bounds, 1'000);
    EXPECT_EQ(first.size(), 48u);
    bool moved = false;
    for (std::size_t i = 0; i < first.size(); ++i) {
        EXPECT(bounds.contains(first[i].x, first[i].y));
        EXPECT(first[i].radius >= 15.0f && first[i].radius <= 30.0f);
        EXPECT(first[i].opacity >= 0.012f && first[i].opacity <= 0.024f);
        moved = moved || std::abs(first[i].x - later[i].x) > 0.1f ||
                         std::abs(first[i].y - later[i].y) > 0.1f;
    }
    EXPECT(moved);
}

void testCommandPaletteShiftEnterQueuesLiveVideoResult() {
    ot::ui::ShellState state;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    for (wchar_t ch : std::wstring_view(L"rick"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    state.searchResults.push_back({"dQw4w9WgXcQ", L"Never Gonna Give You Up", L"Rick Astley", L"3:33", 213'000});
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter, true}));
    EXPECT(!state.commandPaletteOpen);
    EXPECT_EQ(state.requestQueueVideoId, std::string("dQw4w9WgXcQ"));
    EXPECT_EQ(state.requestQueueVideoTitle, std::wstring(L"Never Gonna Give You Up"));
    EXPECT_EQ(state.requestQueueVideoArtist, std::wstring(L"Rick Astley"));
    EXPECT_EQ(state.requestQueueVideoDurationMs, static_cast<int64_t>(213'000));
}

void testYouTubeSearchResultCanBeQueued() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.searchResults.push_back({"dQw4w9WgXcQ", L"Song title", L"Test artist", L"3:45", 225'000});
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1180.0f, 272.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestQueueVideoId, std::string("dQw4w9WgXcQ"));
    EXPECT_EQ(state.requestQueueVideoTitle, std::wstring(L"Song title"));
    EXPECT_EQ(state.requestQueueVideoArtist, std::wstring(L"Test artist"));
    EXPECT_EQ(state.requestQueueVideoDurationMs, static_cast<int64_t>(225'000));
    EXPECT(!state.searchFocused);
}

void testLibraryRecentSortToggle() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    state.libraryHistory.push_back({L"Lemon", L"B Artist", L"Album"});
    state.libraryHistory.push_back({L"Apple", L"Z Artist", L"Album"});
    state.libraryHistory.push_back({L"Cherry", L"A Artist", L"Album"});
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Recent);
    EXPECT(ot::ui::libraryHistoryOrder(state) == std::vector<std::size_t>({2, 1, 0}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Track);
    EXPECT(state.requestLibraryPreferencesChange);
    EXPECT(ot::ui::libraryHistoryOrder(state) == std::vector<std::size_t>({1, 2, 0}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Artist);
    EXPECT(ot::ui::libraryHistoryOrder(state) == std::vector<std::size_t>({2, 0, 1}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Recent);
}

void testLibraryAnalyticsImportControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    state.lastfmImportedCount = 5;
    state.listenBrainzImportedCount = 7;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 340.0f, 250.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestImportLastfmHistory);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 490.0f, 250.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestClearLastfmHistory);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 650.0f, 250.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestImportListenBrainzHistory);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 840.0f, 250.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestClearListenBrainzHistory);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 400.0f, 294.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.listenBrainzUsernameFocused);
    for (wchar_t ch : std::wstring_view(L"testuser"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                           ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.listenBrainzUsername, std::wstring(L"testuser"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.listenBrainzUsernameFocused);
    EXPECT(state.requestImportListenBrainzUsername);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1160.0f, 250.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestOpenYearReview);
}

void testYearReviewSlideNavigationAndExports() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::YearReview;
    state.yearReviewYear = 2026;
    for (int i = 0; i < 10; ++i)
        state.yearReviewSlides.push_back({L"SLIDE", L"Headline", L"Details"});
    state.yearReviewTracks.push_back({"spotify:track:0123456789012345678901", L"", L"Track", L"Artist", L"Album", 180'000});

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 993.0f, 664.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.yearReviewSlide, 1);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(state.yearReviewSlide, 0);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1097.0f, 664.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestYearReviewLocalExport);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1202.0f, 664.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestYearReviewSpotifyExport);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 341.0f, 664.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Library);
}

void testArtistPageNavigationAndQueueAction() {
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.searchFilter = ot::ui::SearchFilterMode::YouTubeArtists;
    search.searchResults.push_back({.title = L"Artist", .artistId = "UC-artist", .kind = "artist",
                                    .browseId = "UC-artist"});
    EXPECT(ot::ui::handleInput(search,
        {ot::ui::ShellInputKind::PointerUp, 1190.0f, 270.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(search.requestOpenArtistId, std::string("UC-artist"));
    EXPECT(search.route == ot::ui::Route::Artist);
    EXPECT(search.artistBackRoute == ot::ui::Route::Search);

    ot::ui::ShellState artist;
    artist.route = ot::ui::Route::Artist;
    artist.artistBackRoute = ot::ui::Route::Library;
    artist.artistTopTracks.push_back({"yt:video", "video", L"Track", L"Album", 180'000});
    EXPECT(ot::ui::handleInput(artist,
        {ot::ui::ShellInputKind::PointerUp, 1150.0f, 80.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(artist.requestArtistQueueTopTracks);
    EXPECT(ot::ui::handleInput(artist,
        {ot::ui::ShellInputKind::PointerUp, 300.0f, 80.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(artist.route == ot::ui::Route::Library);

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    library.libraryTab = ot::ui::LibraryTab::Artists;
    library.libraryHistory.push_back({.track = L"Everything in Its Right Place", .artist = L"Radiohead"});
    EXPECT(ot::ui::handleInput(library,
        {ot::ui::ShellInputKind::PointerUp, 500.0f, 340.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(library.route == ot::ui::Route::Artist);
    EXPECT_EQ(library.requestOpenArtistName, std::wstring(L"Radiohead"));
    EXPECT(library.artistBackRoute == ot::ui::Route::Library);

    ot::ui::ShellState nowPlaying;
    nowPlaying.route = ot::ui::Route::NowPlaying;
    nowPlaying.playbackActive = true;
    nowPlaying.nowPlayingArtist = L"Radiohead";
    nowPlaying.nowPlayingTitle = L"Everything in Its Right Place";
    EXPECT(ot::ui::handleInput(nowPlaying,
        {ot::ui::ShellInputKind::PointerUp, 500.0f, 188.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(nowPlaying.route == ot::ui::Route::Artist);
    EXPECT_EQ(nowPlaying.requestOpenArtistName, std::wstring(L"Radiohead"));
    EXPECT(nowPlaying.artistBackRoute == ot::ui::Route::NowPlaying);

    ot::ui::ShellState similar;
    similar.route = ot::ui::Route::Artist;
    similar.artistId = "UC-current";
    similar.artistBackRoute = ot::ui::Route::Search;
    similar.artistSimilar.push_back(L"Air");
    EXPECT(ot::ui::handleInput(similar,
        {ot::ui::ShellInputKind::PointerUp, 850.0f, 569.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(similar.requestOpenArtistName, std::wstring(L"Air"));
    EXPECT(similar.artistBackRoute == ot::ui::Route::Search);
}

void testProfileRouteLoadsAndOpensPlaylist() {
    ot::ui::ShellState nav;
    nav.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(nav,
        {ot::ui::ShellInputKind::PointerUp, 1170.0f, 145.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(nav.route == ot::ui::Route::Profile);
    EXPECT(nav.requestLoadProfile);

    ot::ui::ShellState profile;
    profile.route = ot::ui::Route::Profile;
    profile.profilePlaylists.push_back({"spotify:playlist:test", L"Public playlist", L"Me", L"", 12});
    EXPECT(ot::ui::handleInput(profile,
        {ot::ui::ShellInputKind::PointerUp, 600.0f, 310.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(profile.requestOpenProfilePlaylistId, std::string("spotify:playlist:test"));
}

void testTrackCreditsRouteFromNowPlaying() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.nowPlayingTitle = L"Fixture Song";
    state.nowPlayingArtist = L"Fixture Artist";
    state.nowPlayingAlbum = L"Fixture Album";
    state.currentTrackId = "local:fixture";
    EXPECT(ot::ui::handleInput(state,
        {ot::ui::ShellInputKind::PointerUp, 800.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::TrackInfo);
    EXPECT(state.requestOpenTrackInfo);
    EXPECT(state.trackInfoLoading);
    EXPECT_EQ(state.trackInfoBackRoute, ot::ui::Route::NowPlaying);
    EXPECT_EQ(state.trackInfoTitle, std::wstring(L"Fixture Song"));
    EXPECT(ot::ui::handleInput(state,
        {ot::ui::ShellInputKind::PointerUp, 300.0f, 72.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::NowPlaying);
}

void testSmartListsAndStationMixInputs() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("smart-lists", &recognized) == ot::ui::Route::SmartLists && recognized);
    EXPECT(ot::ui::routeFromName("station-mix", &recognized) == ot::ui::Route::StationMix && recognized);
    EXPECT(ot::ui::routeFromName("Artist", &recognized) == ot::ui::Route::Artist && recognized);
    EXPECT(ot::ui::routeFromName("Liked", &recognized) == ot::ui::Route::LikedSongs && recognized);
    EXPECT(ot::ui::routeFromName("Playlist", &recognized) == ot::ui::Route::Playlists && recognized);
    EXPECT(ot::ui::routeFromName("Radio", &recognized) == ot::ui::Route::StationMix && recognized);
    EXPECT(ot::ui::routeFromName("Stats", &recognized) == ot::ui::Route::YearReview && recognized);
    EXPECT(ot::ui::routeFromName("Blend", &recognized) == ot::ui::Route::Social && recognized);

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    EXPECT(ot::ui::handleInput(library,
        {ot::ui::ShellInputKind::PointerUp, 1170.0f, 280.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(library.route == ot::ui::Route::SmartLists);

    ot::ui::ShellState rules;
    rules.route = ot::ui::Route::SmartLists;
    rules.smartRuleLists.push_back(ot::core::makeDefault("repeat", "Repeated tracks"));
    rules.smartListSelectedIndex = 0;
    EXPECT(ot::ui::handleInput(rules,
        {ot::ui::ShellInputKind::PointerUp, 400.0f, 130.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(rules.requestSmartListAdd);
    EXPECT(ot::ui::handleInput(rules,
        {ot::ui::ShellInputKind::PointerUp, 1090.0f, 130.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(rules.requestSmartListToggleGroup);
    EXPECT(rules.smartListAnyGroup);
    EXPECT(ot::ui::handleInput(rules,
        {ot::ui::ShellInputKind::PointerUp, 1000.0f, 185.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(rules.smartListValueFocused);
    for (wchar_t ch : std::wstring_view(L"3"))
        EXPECT(ot::ui::handleInput(rules, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                           ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(rules, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(rules.requestSmartListAddRule);

    ot::ui::ShellState station;
    station.route = ot::ui::Route::StationMix;
    EXPECT(ot::ui::handleInput(station,
        {ot::ui::ShellInputKind::PointerUp, 400.0f, 162.0f, 0, ot::ui::ShellKey::Other}));
    for (wchar_t ch : std::wstring_view(L"Radiohead"))
        EXPECT(ot::ui::handleInput(station, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                             ot::ui::ShellKey::Other}));
    EXPECT_EQ(station.stationMixArtist, std::wstring(L"Radiohead"));
    EXPECT(ot::ui::handleInput(station,
        {ot::ui::ShellInputKind::PointerUp, 390.0f, 230.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(station.stationMixDiscovery > 0);
    EXPECT(ot::ui::handleInput(station,
        {ot::ui::ShellInputKind::PointerUp, 1170.0f, 210.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(station.requestStationMixGenerate);
}

void testServicePlaylistImportInput() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Playlists;
    EXPECT(ot::ui::handleInput(state,
        {ot::ui::ShellInputKind::PointerUp, 500.0f, 188.0f, 0, ot::ui::ShellKey::Other}));
    for (wchar_t ch : std::wstring_view(L"https://music.youtube.com/playlist?list=PLfixture"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                           ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.playlistImportUrl, std::wstring(L"https://music.youtube.com/playlist?list=PLfixture"));
    EXPECT(ot::ui::handleInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestImportPlaylistLink);
    EXPECT(!state.playlistImportUrlFocused);
}

void testLibraryPreferencesPersistInKnownMaps() {
    nlohmann::json views = {{"playlists", "grid"}, {"history", "list"}, {"native-history", "grid"}};
    nlohmann::json sorts = {{"playlists", "az"}, {"history", "recent"}, {"native-history", "artist-az"}};
    const auto loaded = ot::ui::loadLibraryPreferences(views, sorts);
    EXPECT(loaded.view == ot::ui::LibraryViewMode::Grid);
    EXPECT(loaded.sort == ot::ui::LibrarySortMode::Artist);

    ot::ui::storeLibraryPreferences(views, sorts,
        {ot::ui::LibrarySortMode::Track, ot::ui::LibraryViewMode::List});
    EXPECT_EQ(views["playlists"].get<std::string>(), std::string("grid"));
    EXPECT_EQ(views["history"].get<std::string>(), std::string("list"));
    EXPECT_EQ(views["native-history"].get<std::string>(), std::string("list"));
    EXPECT_EQ(sorts["playlists"].get<std::string>(), std::string("az"));
    EXPECT_EQ(sorts["history"].get<std::string>(), std::string("recent"));
    EXPECT_EQ(sorts["native-history"].get<std::string>(), std::string("track-az"));
    const auto reloaded = ot::ui::loadLibraryPreferences(views, sorts);
    EXPECT(reloaded.view == ot::ui::LibraryViewMode::List);
    EXPECT(reloaded.sort == ot::ui::LibrarySortMode::Track);

    nlohmann::json malformed = "not a map";
    ot::ui::storeLibraryPreferences(malformed, malformed, {});
    EXPECT(malformed.is_object());
    EXPECT(malformed.contains("native-history"));
}

void testLibraryGridListAndDirectionalFocus() {
    ot::ui::ShellState grid;
    grid.route = ot::ui::Route::Library;
    grid.libraryViewMode = ot::ui::LibraryViewMode::Grid;
    for (int i = 0; i < 24; ++i)
        grid.libraryHistory.push_back({L"Track " + std::to_wstring(i), L"Artist", L"Album"});

    for (int i = 0; i < 24; ++i)
        EXPECT(ot::ui::handleInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(ot::ui::handleInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(grid.keyboardFocusIndex, 24);
    EXPECT(ot::ui::handleInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT_EQ(grid.keyboardFocusIndex, 27);
    EXPECT(ot::ui::handleInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(grid.keyboardFocusIndex, 26);
    EXPECT(ot::ui::handleInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
    EXPECT_EQ(grid.keyboardFocusIndex, 23);

    ot::ui::ShellState toggle;
    toggle.route = ot::ui::Route::Library;
    toggle.libraryHistory = grid.libraryHistory;
    EXPECT(toggle.libraryViewMode == ot::ui::LibraryViewMode::List);
    EXPECT(ot::ui::handleInput(toggle,
        {ot::ui::ShellInputKind::PointerUp, 682.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(toggle.libraryViewMode == ot::ui::LibraryViewMode::Grid);
    EXPECT(ot::ui::handleInput(toggle,
        {ot::ui::ShellInputKind::Wheel, 700.0f, 380.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(toggle.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset > 0.0f);
    EXPECT(ot::ui::handleInput(toggle,
        {ot::ui::ShellInputKind::PointerUp, 682.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(toggle.libraryViewMode == ot::ui::LibraryViewMode::List);
    EXPECT_EQ(toggle.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset, 0.0f);
}

void testDownloadSettingsControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT_EQ(state.downloadMp3Kbps, 320);
    EXPECT(state.sponsorBlockEnabled);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1100.0f, 217.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.downloadMp3Kbps, 256);
    EXPECT(state.requestDownloadSettingsChange);

    state.requestDownloadSettingsChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1100.0f, 309.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.sponsorBlockEnabled);
    EXPECT(state.requestDownloadSettingsChange);
}

void testDownloadsFolderSettingsControl() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.downloadsDirectory = L"C:\\Music\\OmniTune";
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1100.0f, 376.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestChooseDownloadsDirectory);
    EXPECT_EQ(state.downloadsDirectory, std::wstring(L"C:\\Music\\OmniTune"));
}

void testThemeModeCycleControl() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT_EQ(state.themeMode, 0);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 970.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.themeMode, 1);
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 970.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.themeMode, 2);
    EXPECT(state.requestThemeChange);
}

void testSpotifyLoginSettingsControl() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 670.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestSpotifyLogin);

    state.requestSpotifyLogin = false;
    state.spotifyLoginBusy = true;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 670.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.requestSpotifyLogin);
}

void testSpotifyAccountSwitchRequestsNextSavedAccount() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.activeSpotifyAccountId = "account-a";
    state.spotifyAccounts = {{"account-a", L"Account A"}, {"account-b", L"Account B"}};
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 820.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestSpotifySwitchAccountId, std::string("account-b"));
    EXPECT_EQ(state.activeSpotifyAccountId, std::string("account-a"));

    state.requestSpotifySwitchAccountId.clear();
    state.spotifySwitchBusy = true;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 820.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestSpotifySwitchAccountId.empty());
}

void testPlaybackOutputSettingsControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.audioOutputDevices.push_back({L"device-id", L"USB Headphones"});
    EXPECT_EQ(state.volumePercent, 70);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1100.0f, 442.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.outputDeviceId, std::wstring(L"device-id"));
    EXPECT_EQ(state.outputDeviceName, std::wstring(L"USB Headphones"));
    EXPECT(state.requestAudioSettingsChange);

    state.requestAudioSettingsChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 839.0f, 532.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.volumePercent, 50);
    EXPECT(state.requestAudioSettingsChange);

    state.requestAudioSettingsChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1100.0f, 618.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.exclusiveAudio);
    EXPECT(state.requestAudioSettingsChange);
}

void testProxySettingsEditorAndScrolling() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Wheel, 700.0f, 400.0f, 0, ot::ui::ShellKey::Other, false, -240}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].targetOffset > 0.0f);
    for (int frame = 0; frame < 60; ++frame) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].offset > 0.0f);

    EXPECT(ot::ui::scrollSettingsToCard(state, "proxy"));
    EXPECT_EQ(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].offset, 234.0f);

    // Click HTTP mode segment at scrolled offset 234 (content.top=42, button top=693, height=44).
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1095.0f, 523.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.proxyMode, std::string("http"));
    EXPECT(state.requestProxySettingsChange);
    state.requestProxySettingsChange = false;

    EXPECT(ot::ui::scrollSettingsToCard(state, "connections"));
    EXPECT_EQ(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].offset, 510.0f);

    // Host, numeric Port, Username, Password.
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 900.0f, 339.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.proxyHostFocused);
    for (wchar_t ch : std::wstring_view(L"proxy.example.com"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.proxyHost, std::wstring(L"proxy.example.com"));

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1160.0f, 339.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.proxyPortFocused);
    EXPECT(!state.proxyHostFocused);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'8', ot::ui::ShellKey::Other}));
    EXPECT(!ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'a', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'0', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'8', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'0', ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.proxyPort, std::wstring(L"8080"));

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 850.0f, 431.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.proxyUserFocused);
    for (wchar_t ch : std::wstring_view(L"alice"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.proxyUser, std::wstring(L"alice"));

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1050.0f, 431.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.proxyPasswordFocused);
    for (wchar_t ch : std::wstring_view(L"s3cr3t"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.proxyPassword, std::wstring(L"s3cr3t"));
    EXPECT(state.proxyInputsDirty);

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.proxyPasswordFocused);
    EXPECT(!state.proxyInputsDirty);
    EXPECT(state.requestProxySettingsChange);
    state.requestProxySettingsChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1180.0f, 524.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.proxyBypassLocal);
    EXPECT(state.requestProxySettingsChange);
    state.requestProxySettingsChange = false;

    state.proxyPasswordSaved = true;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1190.0f, 431.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestClearProxyPassword);
    EXPECT(state.proxyPassword.empty());

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1144.0f, 615.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestTestProxyConnection);

    // Switching back to Off collapses the 276 px of custom proxy rows and reduces Settings max scroll height.
    EXPECT(ot::ui::scrollSettingsToCard(state, "filters"));
    const float httpMaxOffset = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].offset;
    EXPECT(ot::ui::scrollSettingsToCard(state, "connections"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1007.0f, 247.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.proxyMode, std::string("off"));
    EXPECT(ot::ui::scrollSettingsToCard(state, "filters"));
    const float offMaxOffset = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].offset;
    EXPECT(offMaxOffset + 200.0f < httpMaxOffset);

    // Keyboard Shift+Tab wraps from the bottom of Settings (past Phone Remote, Lyrics & Video) into Content Filters/Podcasts/Proxy controls,
    // selects SOCKS5, then Shift+Tab wraps up into Host input.
    ot::ui::ShellState kb;
    kb.route = ot::ui::Route::Settings;
    for (int i = 0; i < 13; ++i)
        EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(kb.requestRefreshAiBlocklist);
    kb.requestRefreshAiBlocklist = false;
    for (int i = 0; i < 24; ++i)
        EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(kb.proxyMode, std::string("socks5"));
    EXPECT(kb.requestProxySettingsChange);
    kb.requestProxySettingsChange = false;
    for (int i = 0; i < 29; ++i)
        EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(kb.proxyHostFocused);
    EXPECT(kb.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].targetOffset > 0.0f);
    EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Character, 0, 0, L'1', ot::ui::ShellKey::Other}));
    EXPECT_EQ(kb.proxyHost, std::wstring(L"1"));
    for (int i = 0; i < 4; ++i)
        EXPECT(ot::ui::handleInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(!kb.proxyHostFocused);
    EXPECT(kb.requestProxySettingsChange);

    EXPECT_EQ(ot::ui::parseProxyPort(L"").value_or(-1), 0);
    EXPECT_EQ(ot::ui::parseProxyPort(L" 7890 ").value_or(-1), 7890);
    EXPECT(!ot::ui::parseProxyPort(L"0").has_value());
    EXPECT(!ot::ui::parseProxyPort(L"65536").has_value());
    EXPECT(!ot::ui::parseProxyPort(L"12ab").has_value());
}

void testRemainingSettingsControlsAndStats() {
    EXPECT_EQ(ot::ui::formatSavedTimeLabel(0), std::wstring(L"0.0 sec saved so far"));
    EXPECT_EQ(ot::ui::formatSavedTimeLabel(12'500), std::wstring(L"12.5 sec saved so far"));
    EXPECT_EQ(ot::ui::formatSavedTimeLabel(150'000), std::wstring(L"2.5 min saved so far"));

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.lanAdapters = {{"192.168.1.42", L"Wi-Fi \u2014 192.168.1.42 (Wi-Fi)"},
                         {"10.0.0.5", L"Ethernet \u2014 10.0.0.5 (Ethernet)"}};
    state.podcastSavedTimeMs = 150'000;
    EXPECT(!ot::ui::scrollSettingsToCard(state, "does-not-exist"));

    EXPECT(ot::ui::scrollSettingsToCard(state, "podcasts"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1136.0f, 246.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.podcastVoiceBoost);
    EXPECT(state.requestPodcastSettingsChange);
    state.requestPodcastSettingsChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1136.0f, 338.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.podcastTrimSilence);
    EXPECT(state.requestPodcastSettingsChange);
    state.requestPodcastSettingsChange = false;

    EXPECT(ot::ui::scrollSettingsToCard(state, "sync"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1136.0f, 246.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.syncOnMetered);
    EXPECT(state.requestBehaviorSettingsChange);
    state.requestBehaviorSettingsChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1136.0f, 338.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.newReleaseNotifications);
    EXPECT(state.requestBehaviorSettingsChange);
    state.requestBehaviorSettingsChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1136.0f, 430.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.genreLookup);
    EXPECT(state.requestBehaviorSettingsChange);
    state.requestBehaviorSettingsChange = false;

    EXPECT(ot::ui::scrollSettingsToCard(state, "filters"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1046.0f, 379.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.remoteAddress, std::string("192.168.1.42"));
    EXPECT(state.requestRemoteSettingsChange);
    state.requestRemoteSettingsChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1046.0f, 379.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.remoteAddress, std::string("10.0.0.5"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1046.0f, 379.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.remoteAddress.empty());

    // Disconnected saved remote IP resets cleanly back to Automatic on click.
    state.remoteAddress = "10.99.99.9";
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1046.0f, 379.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.remoteAddress.empty());

    // AI Artist filter segmented control & community blocklist Update now.
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1095.0f, 511.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.aiFilter, std::string("mark"));
    EXPECT(state.requestAiFilterChange);
    state.requestAiFilterChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1183.0f, 511.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.aiFilter, std::string("hide"));
    EXPECT(state.requestAiFilterChange);
    state.requestAiFilterChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1007.0f, 511.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.aiFilter, std::string("off"));
    EXPECT(state.requestAiFilterChange);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1144.0f, 603.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestRefreshAiBlocklist);
    state.requestRefreshAiBlocklist = false;
    state.aiBlocklistBusy = true;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1144.0f, 603.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.requestRefreshAiBlocklist);
}

void testMiniPlayerSettingsControlAndStripActions() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 520.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestMiniPlayer);

    state.requestMiniPlayer = false;
    state.keyboardFocusActive = false;
    for (int i = 0; i < 12; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(state.keyboardFocusActive);
    EXPECT_EQ(state.keyboardFocusIndex, 11);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestMiniPlayer);

    EXPECT(ot::ui::miniPlayerActionAt(283.0f, 28.0f) == ot::ui::MiniPlayerAction::TogglePlayback);
    EXPECT(ot::ui::miniPlayerActionAt(324.0f, 28.0f) == ot::ui::MiniPlayerAction::ToggleLike);
    EXPECT(ot::ui::miniPlayerActionAt(360.0f, 28.0f) == ot::ui::MiniPlayerAction::Close);
    EXPECT(ot::ui::miniPlayerActionAt(200.0f, 28.0f) == ot::ui::MiniPlayerAction::None);
    EXPECT(ot::ui::miniPlayerSize("strip").widthDip == 380);
    EXPECT(ot::ui::miniPlayerSize("square").widthDip == 288);
    EXPECT(ot::ui::miniPlayerSize("square").heightDip == 288);
    EXPECT(ot::ui::miniPlayerSize("wide").widthDip == 520);
    EXPECT(ot::ui::miniPlayerSize("wide").heightDip == 168);
    EXPECT(ot::ui::miniPlayerActionAt(144.0f, 250.0f, "square") == ot::ui::MiniPlayerAction::TogglePlayback);
    EXPECT(ot::ui::miniPlayerActionAt(264.0f, 24.0f, "square") == ot::ui::MiniPlayerAction::Close);
    EXPECT(ot::ui::miniPlayerActionAt(430.0f, 50.0f, "wide") == ot::ui::MiniPlayerAction::TogglePlayback);
    EXPECT(ot::ui::miniPlayerActionAt(480.0f, 50.0f, "wide") == ot::ui::MiniPlayerAction::ToggleLike);
    EXPECT(ot::ui::miniPlayerActionAt(500.0f, 14.0f, "wide") == ot::ui::MiniPlayerAction::Close);
    EXPECT(ot::ui::miniPlayerActionAt(250.0f, 155.0f, "wide") == ot::ui::MiniPlayerAction::Seek);

    state.volumePercent = 70;
    state.requestAudioSettingsChange = false;
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, 120));
    EXPECT_EQ(state.volumePercent, 75);
    EXPECT(state.requestAudioSettingsChange);
    EXPECT(state.miniPlayerVolumeHudVisible);
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, -240));
    EXPECT_EQ(state.volumePercent, 65);
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, 2400));
    EXPECT_EQ(state.volumePercent, 100);
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, -2400));
    EXPECT_EQ(state.volumePercent, 0);
    EXPECT(!ot::ui::adjustMiniPlayerVolume(state, 0));
}

void testMiniPlayerPlacementSnapsAndVisibility() {
    const ot::ui::MiniRect workArea{0, 0, 1920, 1080};
    const auto topLeft = ot::ui::snapMiniRect({11, 19, 391, 75}, workArea, 96);
    EXPECT_EQ(topLeft.left, 0);
    EXPECT_EQ(topLeft.top, 0);
    EXPECT_EQ(topLeft.right, 380);
    EXPECT_EQ(topLeft.bottom, 56);

    const auto bottomRight = ot::ui::snapMiniRect({1532, 1001, 1912, 1057}, workArea, 144);
    EXPECT_EQ(bottomRight.right, 1920);
    EXPECT_EQ(bottomRight.bottom, 1080);

    EXPECT(ot::ui::miniRectVisibleOnWorkArea({-300, 100, 80, 160}, workArea));
    EXPECT(!ot::ui::miniRectVisibleOnWorkArea({-370, 100, 10, 160}, workArea));

    nlohmann::json places = {{"square", nlohmann::json::array({120, 240})}};
    places = ot::ui::writeMiniPlayerPlace(places, "strip", -40, 80);
    const auto strip = ot::ui::readMiniPlayerPlace(places, "strip");
    const auto square = ot::ui::readMiniPlayerPlace(places, "square");
    EXPECT(strip.has_value());
    EXPECT(strip && strip->x == -40 && strip->y == 80);
    EXPECT(square && square->x == 120 && square->y == 240);
    EXPECT(!ot::ui::readMiniPlayerPlace(places, "wide").has_value());
    EXPECT(!ot::ui::readMiniPlayerPlace(nlohmann::json::array(), "strip").has_value());
}

void testEqualizerRouteAndControls() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("equalizer", &recognized) == ot::ui::Route::Equalizer);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::Equalizer) == "equalizer");

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Equalizer);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 164.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.eqEnabled);
    EXPECT(state.requestEqSettingsChange);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 215.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.autoEqSearchFocused);
    EXPECT(state.requestAutoEqSearch);
    state.requestAutoEqSearch = false;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'H', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'D', ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.autoEqSearchQuery, std::wstring(L"HD"));
    EXPECT(state.requestAutoEqSearch);
    state.requestAutoEqSearch = false;
    state.autoEqResults = {{"oratory/HD600", L"Sennheiser HD 600", L"oratory1990"},
                           {"crinacle/HD600", L"Sennheiser HD 600", L"crinacle"}};
    state.autoEqSearching = false;
    state.autoEqStatus.clear();
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT_EQ(state.autoEqSelection, 1);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(state.requestAutoEqProfilePath, std::string("crinacle/HD600"));
    EXPECT(state.autoEqProfileLoading);
    state.autoEqProfileLoading = false;
    state.requestAutoEqProfilePath.clear();

    state.requestEqSettingsChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 358.0f, 482.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.eqGainsDb[0], 6.0f);
    EXPECT_EQ(state.eqPreset, std::string("custom"));
    EXPECT(state.requestEqSettingsChange);
    state.requestEqSettingsChange = false;

    // Preset cycling ("custom" -> "flat" -> "bass"), Reset, and AutoEq Import / Clear controls.
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 910.0f, 165.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.eqPreset, std::string("flat"));
    EXPECT_EQ(state.eqGainsDb[0], 0.0f);
    EXPECT(state.requestEqSettingsChange);
    state.requestEqSettingsChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 910.0f, 165.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.eqPreset, std::string("bass"));
    EXPECT_EQ(state.eqGainsDb[0], 6.0f);
    state.eqPreampDb = -3.0f;
    state.requestEqSettingsChange = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1036.0f, 165.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.eqPreset, std::string("flat"));
    EXPECT_EQ(state.eqPreampDb, 0.0f);
    EXPECT_EQ(state.eqGainsDb[0], 0.0f);
    EXPECT(state.requestEqSettingsChange);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1110.0f, 218.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestImportAutoEqProfile);
    state.requestImportAutoEqProfile = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1208.0f, 218.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.requestClearAutoEqProfile);   // ignored when no profile is bound
    state.autoEqActiveProfile = L"Sennheiser HD 600";
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1208.0f, 218.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestClearAutoEqProfile);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 90.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Settings);
}

void testThemeStudioPresetsAndAccentPicker() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("theme-studio", &recognized) == ot::ui::Route::ThemeStudio);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::ThemeStudio) == "theme-studio");

    ot::ui::ShellState keyboardRoute;
    for (int i = 0; i < 8; ++i)
        EXPECT(ot::ui::handleInput(keyboardRoute,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(keyboardRoute.keyboardFocusIndex, 7);
    EXPECT(ot::ui::handleInput(keyboardRoute,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(keyboardRoute.route == ot::ui::Route::ThemeStudio);

    ot::ui::ShellState state;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 50.0f, 402.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::ThemeStudio);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 420.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.themeDark, std::string("nord"));
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerDown, 1077.0f, 258.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.themeStudioHueDragging);
    EXPECT(state.requestThemeChange);
    state.requestThemeChange = false;
    const std::string startAccent = state.fixedAccent;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerMove, 1077.0f, 380.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.fixedAccent != startAccent);
    EXPECT(state.requestThemeChange);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1077.0f, 380.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.themeStudioHueDragging);
    EXPECT_EQ(state.accentMode, 1);
    EXPECT_EQ(state.fixedAccent.size(), static_cast<size_t>(7));
    EXPECT(ot::gfx::Theme::contrastRatio(state.theme.accent, state.theme.onAccent) >= 4.5);

    state.requestThemeChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 575.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.uiFont, std::wstring(L"JetBrains Mono"));
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    EXPECT(state.grainEnabled);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 622.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.grainEnabled);
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 666.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.reduceMotion);
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    for (int i = 0; i < 21; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 20);
    EXPECT(ot::ui::handleInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.reduceMotion);
    EXPECT(state.requestThemeChange);

    for (int i = 0; i < 22; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(state.keyboardFocusIndex, 21);
    const std::string beforeArrow = state.fixedAccent;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT(state.fixedAccent != beforeArrow);
    EXPECT(state.requestThemeChange);
    EXPECT(ot::gfx::Theme::contrastRatio(state.theme.accent, state.theme.onAccent) >= 4.5);
}

void testSyncStudioRouteAndEditingFlow() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("sync-studio", &recognized) == ot::ui::Route::SyncStudio);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::SyncStudio) == "sync-studio");

    ot::ui::ShellState state;
    state.playbackActive = true;
    state.currentTrackPath = "C:\\Music\\sync-test.mp3";
    state.playbackPositionMs = 2'350;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 448.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::SyncStudio);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    for (wchar_t ch : std::wstring_view(L"First line"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1194.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(state.lyricsEditor.lines()[0].text, std::wstring(L"First line"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 346.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 354.0f, 292.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines()[0].timestampMs.value_or(-1), static_cast<int64_t>(2'350));
    EXPECT(state.lyricsDirty);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 346.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    for (int backspace = 0; backspace < 10; ++backspace)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'\b', ot::ui::ShellKey::Other}));
    for (wchar_t ch : std::wstring_view(L"Edited line"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1088.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines()[0].text, std::wstring(L"Edited line"));
    EXPECT(!state.lyricsEditor.lines()[0].timestampMs.has_value());

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 346.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 354.0f, 292.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines()[0].timestampMs.value_or(-1), static_cast<int64_t>(2'350));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    for (int backspace = 0; backspace < 11; ++backspace)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'\b', ot::ui::ShellKey::Other}));
    for (wchar_t ch : std::wstring_view(L"Second line"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1194.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines().size(), static_cast<std::size_t>(2));
    EXPECT_EQ(state.lyricsEditor.lines()[1].text, std::wstring(L"Second line"));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 400.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    for (int backspace = 0; backspace < 11; ++backspace)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'\b', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1088.0f, 240.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(state.lyricsEditor.lines()[0].text, std::wstring(L"Edited line"));

    EXPECT(state.lyricsEditor.load({{1'000, L"One"}, {std::nullopt, L"Two"}, {5'000, L"Three"}}));
    state.lyricsDirty = false;
    state.lyricsSelectedLine = 0;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 756.0f, 187.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 346.0f, 0, ot::ui::ShellKey::Other, true}));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 454.0f, 0, ot::ui::ShellKey::Other, true}));
    EXPECT(state.lyricsHasFirstAnchor && state.lyricsHasSecondAnchor);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 354.0f, 292.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.lyricsEditor.lines()[1].timestampMs.value_or(-1), static_cast<int64_t>(3'000));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Undo, false, 0, true}));
    EXPECT(!state.lyricsEditor.lines()[1].timestampMs.has_value());
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1086.0f, 187.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.lyricsEditor.step() == ot::lyrics::SyncStep::Preview);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1198.0f, 292.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestLyricsSave);
}

void testShiftEnterQueuesFirstSearchResult() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.searchFocused = true;
    state.searchResults.push_back({"dQw4w9WgXcQ", L"Song title", L"Test artist", L"3:45", 225'000});
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter, true}));
    EXPECT_EQ(state.requestQueueVideoId, std::string("dQw4w9WgXcQ"));
    EXPECT(!state.searchFocused);
}

void testDownloadsQueueControls() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("downloads", &recognized) == ot::ui::Route::Downloads);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::Downloads) == "downloads");

    ot::ui::ShellState state;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 210.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Downloads);
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.youtubeUrlFocused);
    for (wchar_t ch : std::wstring_view(L"https://youtu.be/dQw4w9WgXcQ"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestYouTubeDownload);
    EXPECT(state.youtubeUrl == L"https://youtu.be/dQw4w9WgXcQ");

    state.requestYouTubeDownload = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 950.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestYouTubeDownload);

    state.requestYouTubeDownload = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestAddDownload);

    state.requestAddDownload = false;
    state.downloads.push_back({42, L"Local track", L"Running", L"", 0.5f, true});
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1180.0f, 290.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.cancelDownloadId, static_cast<uint64_t>(42));
}

void testCompletedDownloadStartsPlayback() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    state.downloads.push_back({42, L"Local track", L"Completed", L"Saved: Local track.mp3", 1.0f, false, true,
                               L"C:\\Music\\Local track.mp3", L"Test artist", 180'000});
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1180.0f, 290.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Local track.mp3"));
    EXPECT_EQ(state.requestPlaybackTitle, std::wstring(L"Local track"));
    EXPECT_EQ(state.requestPlaybackArtist, std::wstring(L"Test artist"));
    EXPECT_EQ(state.requestPlaybackDurationMs, static_cast<int64_t>(180'000));
}

void testNowPlayingAndPlayerBarControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.playbackDurationMs = 180'000;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 320.0f, 242.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestTogglePlayback);

    state.requestTogglePlayback = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 460.0f, 242.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestStopPlayback);

    state.requestStopPlayback = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 567.0f, 242.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestToggleLike);
    EXPECT(!state.requestLikeFromPlayerBar);
    state.requestToggleLike = false;

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 756.0f, 315.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(90'000));
    EXPECT(state.seekFocused);
    EXPECT(!state.seekFocusedInPlayerBar);

    state.requestSeekMs = -1;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 756.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestTogglePlayback);

    state.requestTogglePlayback = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 756.0f, 786.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(90'000));
    EXPECT(state.seekFocused);
    EXPECT(state.seekFocusedInPlayerBar);
}

void testLikeShortcutAndSixTickHeartPop() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.playbackActive = true;
    ot::ui::ShellInput likeKey;
    likeKey.kind = ot::ui::ShellInputKind::Key;
    likeKey.key = ot::ui::ShellKey::Like;
    likeKey.controlPressed = true;
    EXPECT(ot::ui::handleInput(state, likeKey));
    EXPECT(state.requestToggleLike);
    EXPECT(state.requestLikeFromPlayerBar);

    state.requestToggleLike = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 814.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestToggleLike);
    EXPECT(state.requestLikeFromPlayerBar);

    state.heartPopTick = 6;
    state.heartPopInPlayerBar = true;
    for (int tick = 0; tick < 6; ++tick) EXPECT(ot::ui::advanceHeartPop(state));
    EXPECT_EQ(state.heartPopTick, 0);
    EXPECT(!ot::ui::advanceHeartPop(state));
    state.reduceMotion = true;
    state.heartPopTick = 6;
    EXPECT(ot::ui::advanceHeartPop(state));
    EXPECT_EQ(state.heartPopTick, 0);
    EXPECT(!ot::ui::advanceHeartPop(state));
}

void testWaveSeekBarHoverAndKeyboard() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.playbackDurationMs = 180'000;
    state.playbackChapters = {{0, L"Intro"}, {60'000, L"Verse"}, {120'000, L"Outro"}};

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerMove, 756.0f, 315.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.seekHoverActive);
    EXPECT(!state.seekHoverInPlayerBar);
    EXPECT_EQ(state.seekPreviewMs, static_cast<int64_t>(90'000));
    EXPECT_EQ(state.seekHoverChapter, std::wstring(L"Verse"));

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerMove, 756.0f, 782.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.seekHoverActive);
    EXPECT(state.seekHoverInPlayerBar);
    EXPECT_EQ(state.seekPreviewMs, static_cast<int64_t>(90'000));
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerLeave, 0, 0, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.seekHoverActive);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 756.0f, 315.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.seekFocused);
    EXPECT(!state.seekFocusedInPlayerBar);
    state.playbackPositionMs = 30'000;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(25'000));
    state.playbackPositionMs = 25'000;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(30'000));
    state.playbackPositionMs = 60'000;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::PageUp}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(30'000));
    state.playbackPositionMs = 120'000;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::PageDown}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(150'000));
    state.playbackPositionMs = 5'000;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Home}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(0));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::End}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(180'000));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.seekFocused);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 756.0f, 786.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.seekFocused);
    EXPECT(state.seekFocusedInPlayerBar);
    state.playbackPositionMs = 178'000;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(180'000));
}

void testToastHostBoundsAndExpiration() {
    ot::ui::ShellState state;
    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"", 0);
    EXPECT(state.toasts.empty());

    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"First", 0, 1'000);
    ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Second", 100, 1'300);
    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Third", 200, 1'800);
    ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"Fourth", 900, 2'500);
    EXPECT_EQ(state.toasts.size(), static_cast<size_t>(3));
    EXPECT_EQ(state.toasts[0].message, std::wstring(L"Second"));
    EXPECT_EQ(state.toasts[2].message, std::wstring(L"Fourth"));
    EXPECT(state.toasts[2].kind == ot::ui::ToastKind::Error);
    EXPECT(!ot::ui::expireToasts(state, 1'399));
    EXPECT(ot::ui::expireToasts(state, 1'400));
    EXPECT_EQ(state.toasts.size(), static_cast<size_t>(2));
    EXPECT_EQ(state.toasts[0].message, std::wstring(L"Third"));
    EXPECT(ot::ui::expireToasts(state, 2'000));
    EXPECT_EQ(state.toasts.size(), static_cast<size_t>(1));
    EXPECT_EQ(state.toasts[0].message, std::wstring(L"Fourth"));
}

void testSearchShimmerPhaseLoops() {
    EXPECT_EQ(ot::ui::searchShimmerPhase(0), 0.0f);
    EXPECT_EQ(ot::ui::searchShimmerPhase(750), 0.5f);
    EXPECT_EQ(ot::ui::searchShimmerPhase(1'500), 0.0f);
    EXPECT_EQ(ot::ui::searchShimmerPhase(2'250), 0.5f);
}

void testHomeSupportCardAndShelves() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Home;
    state.nowUnixSeconds = 1'000'000;
    EXPECT(ot::ui::isSupportCardVisible(state));

    // At 1280x800, content starts at (272, 48)..(1248, 704); 4 Jump Back In cards fit on 1 row (~y=402 bottom),
    // Support card starts at ~y=422, buttons occupy x=[944..1088] and [1100..1232], y=[448..488].
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1020.0f, 468.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestOpenGitHub);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1170.0f, 468.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestDismissSupportCard);
    EXPECT(state.supportCardHiddenAt == state.nowUnixSeconds);
    EXPECT(!ot::ui::isSupportCardVisible(state));
    state.nowUnixSeconds += 29LL * 86'400LL;
    EXPECT(!ot::ui::isSupportCardVisible(state));
    state.nowUnixSeconds += 86'400LL;
    EXPECT(ot::ui::isSupportCardVisible(state));

    // Dismiss support card and verify shelf cards preserve cloud non-local invariant.
    state.supportCardHiddenAt = state.nowUnixSeconds;
    ot::ui::HomeShelfCard cloudCard;
    cloudCard.id = "vid-shelf";
    cloudCard.browseId = "MPREb_test";
    cloudCard.kind = "album";
    cloudCard.title = L"Cloud Shelf Album";
    EXPECT(!cloudCard.isLocal());
    state.homeShelves.push_back({L"Quick Picks", {cloudCard}});
    // Below grid (~402) + 24 gap + 30 header = ~456 card top.
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 350.0f, 520.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestPlaybackPath.empty());
    EXPECT_EQ(state.requestOpenShelfCardBrowseId, std::string("MPREb_test"));
}

void testSearchCategoryPillsAiFilterAndPagination() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.query = L"daft punk";

    // Filter pills sit to right of searchBoxRect (x=272..892 -> pills start at 904, 5 pills across ~344px).
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 980.0f, 208.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.searchFilter == ot::ui::SearchFilterMode::YouTubeAlbums);
    EXPECT(state.requestSearchRefresh);
    state.requestSearchRefresh = false;

    ot::ui::SearchResultRowState albumRow;
    albumRow.kind = "album";
    albumRow.browseId = "MPREb_123";
    albumRow.title = L"Discovery";
    albumRow.artist = L"Daft Punk";
    albumRow.isAiMarked = false;
    EXPECT(!albumRow.isLocal());

    ot::ui::SearchResultRowState aiRow;
    aiRow.videoId = "aiVid1";
    aiRow.kind = "song";
    aiRow.title = L"Synthetic Track";
    aiRow.artist = L"AI Bot";
    aiRow.isAiMarked = true;
    state.searchResults = {albumRow, aiRow};
    state.searchHasMore = true;

    state.aiFilter = "mark";
    EXPECT_EQ(ot::ui::visibleSearchIndices(state).size(), static_cast<std::size_t>(2));
    state.aiFilter = "hide";
    const auto filtered = ot::ui::visibleSearchIndices(state);
    EXPECT_EQ(filtered.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(filtered[0], static_cast<std::size_t>(0));

    // Clicking "Open" button on row 0 dispatches browseId rather than local playback.
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1180.0f, 272.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestOpenSearchBrowseId, std::string("MPREb_123"));

    // Row 1 (now Load more row when AI filter hides row 1): top = 48 + 202 + 1 * 64 = 314..370.
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 600.0f, 340.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestSearchMore);
}

void testRichTrackTableColumnsSortBpmMultiSelectAndSnooze() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LikedSongs;

    ot::ui::LikedTrackRowState t1{"id-1", L"Zulu", L"Artist A", L"Album Z", L"C:\\Music\\z.mp3", 180'000};
    t1.bpm = 75.0;
    t1.camelotKey = L"8A";
    t1.musicalKey = L"Am";
    ot::ui::LikedTrackRowState t2{"id-2", L"Alpha", L"Artist B", L"Album A", L"C:\\Music\\a.mp3", 210'000};
    t2.bpm = 135.0;
    t2.camelotKey = L"5B";
    t2.musicalKey = L"C";
    ot::ui::LikedTrackRowState t3{"id-3", L"Cloud Only", L"Artist C", L"Album C", L"", 200'000};
    t3.bpm = 162.0;
    EXPECT(!t3.isLocal());
    state.likedTracks = {t1, t2, t3};

    // Cols pill cycles trackColumnsMask (x=272..344, y=128..150)
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 308.0f, 138.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestTrackColumnsChange);
    EXPECT_EQ(state.trackColumnsMask, 1u | 16u | 32u);

    // Key notation cycles camelot -> musical (x=484..586)
    state.requestTrackColumnsChange = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 535.0f, 138.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestTrackColumnsChange);
    EXPECT_EQ(state.keyNotation, std::string("musical"));

    // BPM preset filter cycles All -> Calm (75) (x=350..478)
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 414.0f, 138.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.bpmPresetFilter == ot::ui::BpmPresetFilter::Calm);
    EXPECT_EQ(ot::ui::visibleLikedTrackIndices(state).size(), static_cast<std::size_t>(1));
    EXPECT_EQ(ot::ui::visibleLikedTrackIndices(state)[0], static_cast<std::size_t>(0));
    state.bpmPresetFilter = ot::ui::BpmPresetFilter::All;

    // Sort by TITLE ascending then toggle descending
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 350.0f, 166.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.trackSortColumn == ot::ui::TrackSortColumn::Title);
    const auto sortedAsc = ot::ui::visibleLikedTrackIndices(state);
    EXPECT_EQ(state.likedTracks[sortedAsc[0]].title, std::wstring(L"Alpha"));

    // Ctrl+Click selects row 0 (id-2 "Alpha"), Shift+Click row 2 selects all 3
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 205.0f, 0, ot::ui::ShellKey::Other, false, 0, true}));
    EXPECT_EQ(state.selectedTrackIds.size(), static_cast<std::size_t>(1));
    EXPECT(state.requestPlaybackPath.empty());
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 420.0f, 336.0f, 0, ot::ui::ShellKey::Other, true, 0, false}));
    EXPECT_EQ(state.selectedTrackIds.size(), static_cast<std::size_t>(3));

    // Batch Snooze button (index 2 at x = 272 + 324 + 2*74 = 744..814, y = 138)
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 780.0f, 138.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestBatchSnooze);
    EXPECT(ot::ui::isTrackSnoozed(state, "id-1"));
    EXPECT(ot::ui::isTrackSnoozed(state, "id-2"));
}

void testLibraryTabsAndUnifiedTrackPlayback() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    state.likedTracks.push_back({"local:1", L"Local Song", L"Artist One", L"Album One", L"C:\\Music\\one.mp3", 180'000});
    state.likedTracks.push_back({"cloud:1", L"Cloud Song", L"Artist Two", L"Album Two", L"", 200'000});

    // Click Tracks tab (content.left + 80 + 10 = 362, content.top + 148 = 196)
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 375.0f, 196.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.libraryTab == ot::ui::LibraryTab::Tracks);

    // Click row 0 (Local Song at y = 56 + 274 + 20 = 350) -> starts playback
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 400.0f, 358.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\one.mp3"));

    // Switch to Albums tab -> Tracks stays safe on cloud items
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 455.0f, 196.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.libraryTab == ot::ui::LibraryTab::Albums);
}

void testQueueDrawerMultiQueueSmartOrderAndProvenance() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.queueNames = {"Queue 1", "Queue 2"};
    state.activeQueueIndex = 0;

    ot::ui::QueueDrawerRowState localRow;
    localRow.id = "local:1";
    localRow.title = L"Local Jam";
    localRow.artist = L"Artist A";
    localRow.localPath = L"C:\\Music\\jam.mp3";
    localRow.current = true;
    ot::ui::QueueDrawerRowState cloudRow;
    cloudRow.id = "yt:abc";
    cloudRow.videoId = "abc";
    cloudRow.title = L"Cloud Track";
    cloudRow.artist = L"Artist B";
    EXPECT(localRow.isLocal());
    EXPECT(!cloudRow.isLocal());
    state.queueRows = {localRow, cloudRow};

    // PlayerBar Queue toggle at w=1280 -> x in [1034..1114], y in [740..770]
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1070.0f, 755.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.queueDrawerOpen);

    // Drawer panel x=[876..1264], y=[44..704]. Queue 2 tab is at x=[978..1058], y=[96..122].
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1010.0f, 108.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestSwitchQueueIndex, 1);

    // Smart Order button at x=[892..1016], y=[130..158]
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 940.0f, 144.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestSmartOrderQueue);

    // Escape closes Queue drawer
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.queueDrawerOpen);
}

void testVideoSettingsAndNowPlayingControls() {
    ot::ui::ShellState state;
    state.windowWidth = 1120;
    state.windowHeight = 760;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.nowPlayingTitle = L"Song";

    // Clicking Video, Pop-out, and Match buttons on Now Playing sets their request flags.
    constexpr float kContentLeft = 240.0f + 32.0f;
    constexpr float kContentTop = 34.0f + 8.0f;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, kContentLeft + 60.0f, kContentTop + 334.0f}));
    EXPECT(state.requestToggleVideoMode);

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, kContentLeft + 180.0f, kContentTop + 334.0f}));
    EXPECT(state.requestToggleVideoWindow);

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, kContentLeft + 320.0f, kContentTop + 334.0f}));
    EXPECT(state.requestOpenVideoPicker);

    state.videoPickerOpen = true;
    state.videoPickerChoices.push_back({"vid12345678", L"Official MV", L"Vevo", L"3:42", true});
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.videoPickerOpen);

    // Settings exposes Video quality ceiling, Prefer official music video, and Remember video mode via keyboard focus
    // (above the 4 Lyrics settings focusables at the bottom).
    state.playbackActive = false;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::scrollSettingsToCard(state, "video"));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    // Shift+Tab from index 0 wraps past Phone Remote (3) + Lyrics (4) and the About/Updates controls.
    for (int i = 0; i < 10; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestVideoSettingsChange);
    EXPECT(state.rememberVideoMode);

    state.requestVideoSettingsChange = false;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int i = 0; i < 11; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestVideoSettingsChange);
    EXPECT(!state.videoOfficial);

    state.requestVideoSettingsChange = false;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int i = 0; i < 12; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestVideoSettingsChange);
    EXPECT_EQ(state.videoQuality, 1080);
}

void testLyricsSettingsOverlayPickerSearchAndSyncPreview() {
    // 1. Settings -> Lyrics controls (sources cycle, download embed, romanize, enable)
    ot::ui::ShellState settings;
    settings.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::scrollSettingsToCard(settings, "lyrics-settings"));
    EXPECT(ot::ui::handleInput(settings, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    // Lyrics source priority cycler sits 4 items before the bottom of Settings (before Phone Remote's 3 items).
    for (int i = 0; i < 6; ++i)
        EXPECT(ot::ui::handleInput(settings, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(settings, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(settings.requestLyricsSettingsChange);
    EXPECT(settings.lyricsSources == "betterlyrics,kugou,netease,lrclib,apple,spotify");

    // 2. Search -> Lyrics filter pill & snippet click-through
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.query = L"neon skyline";
    // 6 pills spanning 904..1248 -> pill index 5 ("Lyrics") covers ~1194..1248 at y=208.
    EXPECT(ot::ui::handleInput(
        search, {ot::ui::ShellInputKind::PointerUp, 1220.0f, 208.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(search.searchFilter == ot::ui::SearchFilterMode::Lyrics);
    EXPECT(search.requestSearchRefresh);
    ot::ui::SearchResultRowState lrcRow;
    lrcRow.kind = "lyrics";
    lrcRow.snippetSource = "genius";
    lrcRow.title = L"Neon Skyline";
    lrcRow.artist = L"Synth Artist";
    lrcRow.album = L"Neon skyline glowing";
    lrcRow.subtitleHighlights = {{0, 12}};
    search.searchResults = {lrcRow};
    search.requestSearchRefresh = false;
    EXPECT(ot::ui::handleInput(
        search, {ot::ui::ShellInputKind::PointerUp, 1180.0f, 272.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(search.searchFilter == ot::ui::SearchFilterMode::YouTubeSongs);
    EXPECT_EQ(search.query, std::wstring(L"Neon Skyline Synth Artist"));
    EXPECT(search.requestSearchRefresh);

    // 3. Ctrl+Shift+L fullscreen lyrics, [ / ] offsets, seek click, and Escape close
    ot::ui::ShellState fs;
    fs.windowWidth = 1280;
    fs.windowHeight = 760;
    fs.route = ot::ui::Route::NowPlaying;
    fs.playbackActive = true;
    fs.playbackDurationMs = 180'000;
    fs.playbackPositionMs = 2'000;
    fs.activeRichLyrics.synced = true;
    fs.activeRichLyrics.source = ot::lyrics::kSourceBetterLyrics;
    fs.activeRichLyrics.lines.push_back({1'000, 4'000, L"Line one"});
    fs.activeRichLyrics.lines.push_back({5'000, 9'000, L"Line two"});

    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Like, true, 0, true}));
    EXPECT(fs.lyricsFullscreenOpen);
    EXPECT(fs.requestToggleLyricsFullscreen);

    EXPECT(ot::ui::handleInput(fs, {ot::ui::ShellInputKind::Character, 0, 0, L'[', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(fs, {ot::ui::ShellInputKind::Character, 0, 0, L']', ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::handleInput(fs, {ot::ui::ShellInputKind::Character, 0, 0, L']', ot::ui::ShellKey::Other}));
    EXPECT_EQ(fs.requestLyricsOffsetDeltaMs, 250);

    // Click second line inside fullscreen center stack to seek.
    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 640.0f, 440.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(fs.requestSeekMs == 5'000);

    EXPECT(ot::ui::handleInput(fs, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!fs.lyricsFullscreenOpen);
    EXPECT(fs.route == ot::ui::Route::NowPlaying);

    // 4. Wrong lyrics? picker modal & Sync Studio align/fetch/preview-seek
    fs.lyricsPickerOpen = true;
    ot::lyrics::LyricsHit hit;
    hit.id = 42;
    hit.title = "Song";
    hit.artist = "Artist";
    hit.source = ot::lyrics::kSourceLrclib;
    hit.synced = true;
    fs.lyricsPickerChoices = {hit};
    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 640.0f, 246.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!fs.lyricsPickerOpen);
    EXPECT_EQ(fs.requestSelectLyricsHitIndex, 0);

    fs.route = ot::ui::Route::SyncStudio;
    EXPECT(fs.lyricsEditor.load({{1'000, L"Alpha"}, {5'000, L"Beta"}}));
    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 540.0f, 292.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(fs.requestSyncAlignClipboard);
    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 710.0f, 292.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(fs.requestSyncImportOnline);
    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 1086.0f, 187.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(fs.lyricsEditor.step() == ot::lyrics::SyncStep::Preview);
    fs.requestSeekMs = -1;
    EXPECT(ot::ui::handleInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 480.0f, 400.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(fs.requestSeekMs, int64_t{5'000});
}

void testPhoneRemoteSettingsAndQrModal() {
    ot::ui::ShellState state;
    state.windowWidth = 1280;
    state.windowHeight = 800;
    state.remotePairingUrl = L"http://192.168.1.42:48484/#p=testsecret123456";
    state.remoteUrl = L"http://192.168.1.42:48484";
    state.remotePairingSecret = L"testsecret123456";

    EXPECT(ot::ui::scrollSettingsToCard(state, "remote-server"));
    EXPECT(state.route == ot::ui::Route::Settings);

    // 3rd focus item from the bottom via Shift+Tab is Phone remote server toggle.
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int i = 0; i < 5; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.remoteEnabled);
    EXPECT(state.requestRemoteSettingsChange);
    state.requestRemoteSettingsChange = false;

    // Enter resets keyboardFocusIndex to -1; Tab then Shift+Tab twice reaches Show QR code.
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int i = 0; i < 4; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.remoteQrModalOpen);
    EXPECT(!state.remoteQrMatrix.empty());
    EXPECT(state.remoteQrMatrix.size >= 21);

    // Panel centered in 1280x800 (460x520 -> left=410, top=140, bottom=660): New code button at (480, 624).
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 624.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestRemoteRotateSecret);
    state.requestRemoteRotateSecret = false;

    // Escape closes QR modal cleanly.
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.remoteQrModalOpen);

    // Paired device row adds a Revoke button at the very end of Settings focus order.
    state.remotePairedDevices.push_back({"dev1a2b3c4d5e6f7", L"iPhone \xC2\xB7 Safari", L"Connected now", true});
    state.keyboardFocusActive = false;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    for (int i = 0; i < 3; ++i)
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(state.requestRemoteRevokeDeviceId, std::string("dev1a2b3c4d5e6f7"));
}

void testCastPodcastsAndSocialRoutes() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("podcasts", &recognized) == ot::ui::Route::Podcasts && recognized);
    EXPECT(ot::ui::routeFromName("social", &recognized) == ot::ui::Route::Social && recognized);
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::Podcasts), std::string_view("podcasts"));
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::Social), std::string_view("social"));

    ot::ui::ShellState state;
    // Click Cast pill on PlayerBar -> opens modal + requests discovery.
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 992.0f, 751.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.castPickerOpen);
    EXPECT(state.requestCastDiscover);
    state.requestCastDiscover = false;

    state.castDevices.push_back({"cast:living", L"Living Room", L"192.168.1.50", "Chromecast", 0, false});
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 550.0f, 281.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestCastConnectId, std::string("cast:living"));
    state.requestCastConnectId.clear();

    state.castConnected = true;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 453.0f, 600.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestCastTogglePause);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 607.0f, 600.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestCastVolumeDelta, 10);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 820.0f, 600.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestCastDisconnect);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.castPickerOpen);

    // Sidebar click on Podcasts row 9 -> y=494.
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 110.0f, 494.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Podcasts);

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 500.0f, 167.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.podcastQueryFocused);
    for (wchar_t ch : std::wstring_view(L"science")) {
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    }
    EXPECT_EQ(state.podcastQuery, std::wstring(L"science"));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestPodcastSearch);

    ot::ui::ShellState::PodcastShowUiState show;
    show.feedUrl = "https://feeds.example.com/sci.xml";
    show.name = L"Science Weekly";
    state.podcastShows.push_back(show);
    ot::ui::ShellState::PodcastEpisodeUiState ep;
    ep.id = "ep-1";
    ep.showId = show.feedUrl;
    ep.showName = show.name;
    ep.title = L"Black Holes";
    ep.durationMs = 1'200'000;
    ep.chapters = {{L"Intro", 0, 60'000}, {L"Event Horizon", 60'000, 300'000}};
    state.podcastEpisodes.push_back(ep);

    // Subscribe button on show 0 + Chapters toggle + jump to Chapter 2 (index 1).
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 495.0f, 235.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestPodcastToggleSubscribeUrl, show.feedUrl);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 1182.0f, 228.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.expandedChaptersEpisodeId, std::string("ep-1"));
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 700.0f, 628.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestPodcastPlayEpisodeId, std::string("ep-1"));
    EXPECT_EQ(state.requestPodcastPlayStartMs, int64_t{60'000});

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 1078.0f, 121.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestPodcastImportOpml);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 1194.0f, 121.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestPodcastExportOpml);

    // Sidebar click on Social row 10 -> y=540.
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 110.0f, 540.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Social);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 347.0f, 181.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestJamStartHost);

    state.jamActive = true;
    state.jamIsHost = true;
    state.jamMembers = {{"dev1", L"Host", true, true}, {"dev2", L"Guest", true, false}};
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 370.0f, 275.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestJamToggleGuestsControl);
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 675.0f, 377.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestJamKickMemberId, std::string("dev2"));

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 1083.0f, 183.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestBlendCreate);
    ot::ui::ShellState::BlendRecordUiState brec;
    brec.id = "blend-1";
    brec.membersLabel = L"Alice + Bob";
    brec.matchPercent = 82;
    brec.sharedCount = 2;
    for (int i = 0; i < 12; ++i) {
        brec.rows.push_back({"t" + std::to_string(i), L"Track", L"Artist", L"Album", i < 2, 180'000});
    }
    state.blendRecords.push_back(brec);
    state.selectedBlendId = "blend-1";
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::PointerUp, 1043.0f, 267.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestBlendPlayId, std::string("blend-1"));
    EXPECT(ot::ui::handleInput(state,
                               {ot::ui::ShellInputKind::Wheel, 900.0f, 380.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Social)].targetOffset > 0.0f);
}

} // namespace

int main() {
    testSidebarNavigation();
    testVideoSettingsAndNowPlayingControls();
    testLyricsSettingsOverlayPickerSearchAndSyncPreview();
    testPhoneRemoteSettingsAndQrModal();
    testCastPodcastsAndSocialRoutes();
    testLibraryLikedSongsNavigation();
    testLocalPlaylistsCollectionAndEditor();
    testPlaylistListScrollSurface();
    testHomeLikedSongsTileOpensCollection();
    testSearchKeyboardFlow();
    testCommandPaletteRouteRecentsAndFuzzyLibrary();
    testCommandPaletteFindsLikedTracks();
    testLikedSongsRowsPlayAndScroll();
    testCommandPaletteArrowNavigation();
    testCommandPaletteFocusScopeTabTrap();
    testShellKeyboardFocusAcrossRoutesAndText();
    testSearchResultArrowFocusAndVolumeKeyboardControl();
    testEqualizerKeyboardFocusGridAndGain();
    testDownloadKeyboardFocusRows();
    testKeyboardFocusScrollsSearchLibraryAndDownloads();
    testDownloadsKeyboardInputField();
    testScrollWheelSpringAndSearchHitTesting();
    testLibraryAndDownloadsScrollTargets();
    testCoverBackdropCurveIsBoundedAndAnimated();
    testCommandPaletteShiftEnterQueuesLiveVideoResult();
    testYouTubeSearchResultCanBeQueued();
    testShiftEnterQueuesFirstSearchResult();
    testLibraryRecentSortToggle();
    testLibraryAnalyticsImportControls();
    testYearReviewSlideNavigationAndExports();
    testArtistPageNavigationAndQueueAction();
    testProfileRouteLoadsAndOpensPlaylist();
    testTrackCreditsRouteFromNowPlaying();
    testSmartListsAndStationMixInputs();
    testServicePlaylistImportInput();
    testLibraryPreferencesPersistInKnownMaps();
    testLibraryGridListAndDirectionalFocus();
    testDownloadSettingsControls();
    testDownloadsFolderSettingsControl();
    testThemeModeCycleControl();
    testSpotifyLoginSettingsControl();
    testSpotifyAccountSwitchRequestsNextSavedAccount();
    testPlaybackOutputSettingsControls();
    testProxySettingsEditorAndScrolling();
    testRemainingSettingsControlsAndStats();
    testMiniPlayerSettingsControlAndStripActions();
    testMiniPlayerPlacementSnapsAndVisibility();
    testEqualizerRouteAndControls();
    testThemeStudioPresetsAndAccentPicker();
    testSyncStudioRouteAndEditingFlow();
    testDownloadsQueueControls();
    testCompletedDownloadStartsPlayback();
    testNowPlayingAndPlayerBarControls();
    testLikeShortcutAndSixTickHeartPop();
    testWaveSeekBarHoverAndKeyboard();
    testToastHostBoundsAndExpiration();
    testSearchShimmerPhaseLoops();
    testHomeSupportCardAndShelves();
    testSearchCategoryPillsAiFilterAndPagination();
    testRichTrackTableColumnsSortBpmMultiSelectAndSnooze();
    testLibraryTabsAndUnifiedTrackPlayback();
    testQueueDrawerMultiQueueSmartOrderAndProvenance();
    return ottest::report("ui_shell_test");
}
