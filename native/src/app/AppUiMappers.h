// Pure/stateless UI row builders, state-sync mappers, context menus, and local library scanner.
#pragma once

#include "app/AppMessages.h"
#include "audio/DownloadQueue.h"
#include "audio/PlaybackController.h"
#include "audio/YouTubeCatalogSearch.h"
#include "core/Audiobooks.h"
#include "core/ContentFilter.h"
#include "core/LikedTracksStore.h"
#include "core/LocalPlaylistStore.h"
#include "core/PlaylistIO.h"
#include "core/QueueStore.h"
#include "core/SnoozeStore.h"
#include "gfx/Renderer.h"
#include "ui/Shell.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::gfx { class Window; }
namespace ot::ui { class Window; }

namespace ot::app {

bool openSidebarPlaylistContextMenu(ot::ui::ShellState& state, ot::ui::Window& host, ot::gfx::Point point);
bool openQueueRowContextMenu(ot::ui::ShellState& state, ot::ui::Window& host, ot::gfx::Point point);
bool systemUsesLightTheme();
void pumpFor(int milliseconds, ot::gfx::Window* win = nullptr);
bool refreshDownloadRows(ot::ui::ShellState& state, ot::audio::downloads::DownloadQueue& queue);
std::string radioJsonString(const nlohmann::json& object, const char* key);
int radioJsonInteger(const nlohmann::json& object, const char* key);
void loadRadioState(const std::filesystem::path& path, ot::ui::ShellState& state);
bool saveRadioState(const std::filesystem::path& path, const ot::ui::ShellState& state);
void loadRecentSearches(const std::filesystem::path& path, ot::ui::ShellState& state);
bool saveRecentSearches(const std::filesystem::path& path, const ot::ui::ShellState& state);
void loadStationMixes(const std::filesystem::path& path, ot::ui::ShellState& state);
bool saveStationMixes(const std::filesystem::path& path, const ot::ui::ShellState& state);
std::vector<ot::ui::StationMixSeedUiState> currentStationMixSeeds(const ot::ui::ShellState& state);
int stationMixYearValue(const std::wstring& text);
void recordRecentSearch(const std::filesystem::path& path, ot::ui::ShellState& state, std::wstring title);
std::wstring firstCatalogImageUrl(const std::vector<ot::catalog::Image>& images);
std::string catalogArtistsText(const std::vector<ot::catalog::ArtistRef>& artists);
std::vector<ot::ui::SearchResultRowState> mapCatalogSearchResults(
    const ot::catalog::SearchResults& results, ot::ui::SearchFilterMode mode,
    const ot::core::ContentFilterStore* contentFilter);
std::vector<ot::ui::SearchResultRowState> searchLocalResults(const ot::ui::ShellState& state,
                                                             std::wstring_view query);
void syncQueueUi(ot::ui::ShellState& state, const ot::core::QueueStore& store);
void syncSnoozeUi(ot::ui::ShellState& state, const ot::core::SnoozeStore& snooze);
void syncAiMarkers(ot::ui::ShellState& state, const ot::core::ContentFilterStore* contentFilter);
bool refreshSearchResults(ot::ui::ShellState& state, ot::audio::YouTubeCatalogSearch& search,
                          const ot::core::ContentFilterStore* contentFilter = nullptr);
bool refreshLikedTrackRows(ot::ui::ShellState& state, const ot::core::LikedTracksStore& store,
                           const std::filesystem::path& bpmStorePath = {});
bool refreshLocalPlaylistRows(ot::ui::ShellState& state, const ot::core::LocalPlaylistStore& store);
bool refreshPlaybackState(ot::ui::ShellState& state, ot::audio::PlaybackController& playback,
                          const ot::core::LikedTracksStore& likedTracks);
nlohmann::json makePlaylistTrackJson(const ot::ui::PlaylistTrackRowState& t);
nlohmann::json makePlaylistTrackJsonFromIo(const ot::core::playlistio::TrackRow& r);
bool isAudioDropExt(std::wstring extLower);
std::wstring toLowerWide(std::wstring s);
ot::ui::ShellState::AudiobookCardUi toAudiobookCardUi(const ot::core::audiobook::Summary& s,
                                                      double progress = 0.0, bool saved = false);
void refreshAudiobookSavedUi(ot::ui::ShellState& state, const ot::core::audiobook::AudiobookStore& store);
std::vector<ot::ui::LocalFileTrackState> loadLocalFileCache(const std::filesystem::path& cachePath);
std::wstring localScanPathKey(std::filesystem::path path);
bool localPathWithin(const std::filesystem::path& path, const std::filesystem::path& root);
LocalFilesCompletion scanLocalFiles(const std::vector<std::wstring>& roots, const std::filesystem::path& cachePath);

} // namespace ot::app
