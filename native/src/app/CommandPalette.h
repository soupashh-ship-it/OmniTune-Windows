#pragma once
// Komut paleti (Ctrl+K): one modal search overlay over what OmniTune can do and open.
//
//   - commands: shortcut actions (with live key badges), routes, Settings sections, themes, and app commands;
//   - the user's library: Liked Songs, local playlists, saved albums/artists, smart lists, local/history tracks;
//   - the catalog: songs / albums / artists from the active source, searched 300 ms after the last keystroke on a
//     worker thread (cancelled by the next keystroke; catalog groups pinned last so arriving results never shift
//     what is under the cursor).
// Ranked with shortcuts::fuzzyScore (accent / case / Turkish I/ı/İ/i insensitive).
// Keyboard: Up / Down / PageUp / PageDown select, Enter opens / runs / plays, Shift+Enter plays a collection or adds
// a song to the queue, Esc (or Ctrl+K again) closes. Empty query shows recent picks (palette-recent.json, capped at
// 8) and commands. UI thread.

#include "catalog/Models.h"
#include "gfx/Renderer.h"

#include <YoutubeExplode/Common/Cancellation.hpp>

#include <functional>
#include <string>
#include <vector>

namespace ot::ui {
struct ShellState;
class Window;
} // namespace ot::ui

namespace ot::app {

struct PaletteCatalogResult {
    std::vector<catalog::Track> tracks;
    std::vector<catalog::Album> albums;
    std::vector<catalog::Artist> artists;
    std::string error;
};

using PaletteSearchFn = std::function<PaletteCatalogResult(
    const std::string& query, const YoutubeExplode::CancellationToken& ct)>;

struct CommandPaletteHost {
    ui::Window* window = nullptr;
    ui::ShellState* state = nullptr;
    std::function<void()> invalidateMainWindow;
    std::function<void(std::function<void()>)> postToUi;
    PaletteSearchFn catalogSearch;
    std::function<void(const catalog::Track& track, bool enqueue)> onTrackAction;
    std::function<void(const std::string& albumId, const std::wstring& title, bool play)> onAlbumAction;
    std::function<void(const std::string& artistId, const std::wstring& name)> onArtistAction;
    std::function<void(const std::string& playlistId, bool play)> onPlaylistAction;
    std::function<void(bool play)> onLikedAction;
    std::function<void(int mode)> onSetThemeMode;
    std::function<void(const std::string& preset, bool light)> onSelectThemePreset;
    std::function<void(const std::string& cardId)> onOpenSettingsCard;
    std::function<void()> onQuitApp;
};

void configureCommandPalette(CommandPaletteHost host);
void openCommandPalette(const std::wstring& query = {});   // `query`: seeded into the search box
void toggleCommandPalette();                               // open, or close the open one
bool commandPaletteOpen();
void shutdownCommandPalette();

// Read-only layout/state snapshot used by command_palette_test.
struct CommandPaletteSnapshot {
    bool open = false;
    bool closing = false;
    bool searching = false;
    gfx::Rect panelRect{};
    gfx::Rect queryRect{};
    gfx::Rect listRect{};
    gfx::Rect footerRect{};
    std::wstring query;
    int selectedRow = -1;
    bool filterFocused = false;
    std::vector<bool> rowIsHeader;
    std::vector<int> rowGroups;
    std::vector<std::string> rowKeys;
    std::vector<std::wstring> rowTitles;
    std::vector<std::wstring> rowSubtitles;
    std::vector<std::wstring> rowHints;
};
CommandPaletteSnapshot commandPaletteSnapshotForTests();

} // namespace ot::app
