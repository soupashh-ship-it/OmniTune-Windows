// Application WM_APP message IDs, timer IDs, menu commands, and async completion payloads.
#pragma once

#include "app/AsyncDispatcher.h"
#include "app/PlaylistImport.h"
#include "app/SpotifyLoginWindow.h"
#include "audio/StreamResolver.h"
#include "catalog/Credits.h"
#include "catalog/Models.h"
#include "core/Audiobooks.h"
#include "core/ContentFilter.h"
#include "core/HistoryStore.h"
#include "core/Log.h"
#include "core/PlaylistIO.h"
#include "core/QueueStore.h"
#include "core/SongRecognizer.h"
#include "core/SpotifyExport.h"
#include "core/Util.h"
#include "core/Wave3BHelpers.h"
#include "core/Wave3CHelpers.h"
#include "core/YtmSync.h"
#include "lyrics/LyricsCache.h"
#include "lyrics/LyricsProvider.h"
#include "lyrics/SongFacts.h"
#include "lyrics/Translate.h"
#include "musicbrainz/LbRadio.h"
#include "spotify/SpotifyAuth.h"
#include "ui/Shell.h"
#include "updater/Updater.h"
#include "video/OfficialVideo.h"
#include "video/VideoByteStream.h"
#include "video/VideoStreams.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ot::app {

namespace fs = std::filesystem;

inline constexpr UINT_PTR kDownloadRefreshTimer = 0xD04;
inline constexpr UINT_PTR kCoverBackdropTimer = 0xD07;
inline constexpr UINT_PTR kMiniPlayerVolumeHudTimer = 0xD09;
inline constexpr UINT_PTR kVideoRefreshTimer = 0xD0A;
inline constexpr UINT_PTR kUpdateAutoCheckTimer = 0xD0B;
inline constexpr UINT_PTR kUpdateProgressTimer = 0xD0C;
inline constexpr UINT_PTR kStationMixSearchDebounceTimer = 0xD0F;
inline constexpr UINT_PTR kCatalogSearchTimeoutTimer = 0xD10;
inline constexpr UINT_PTR kErrorAdvanceTimer = 0xD11;
inline constexpr UINT kMiniPlayerCommandMessage = WM_APP + 0x241;
inline constexpr UINT kMiniPlayerVolumeMessage = WM_APP + 0x242;
inline constexpr UINT kMiniPlayerMenuMessage = WM_APP + 0x243;
inline constexpr UINT kProxyTestFinishedMessage = WM_APP + 0x244;
inline constexpr UINT kAiBlocklistFinishedMessage = WM_APP + 0x245;
inline constexpr UINT kCoverLoadedMessage = WM_APP + 0x246;
inline constexpr UINT kHomeShelvesLoadedMessage = WM_APP + 0x247;
inline constexpr UINT kUpcomingReleasesLoadedMessage = WM_APP + 0x26E;
inline constexpr UINT kHeroCoverResolvedMessage = WM_APP + 0x26F;
inline constexpr UINT kCatalogSearchLoadedMessage = WM_APP + 0x248;
inline constexpr UINT kBrowseCollectionLoadedMessage = WM_APP + 0x249;
inline constexpr UINT kSmtcEventMessage = WM_APP + 0x24A;
inline constexpr UINT kToastActionMessage = WM_APP + 0x24B;
inline constexpr UINT kVideoResolveFinishedMessage = WM_APP + 0x24C;
inline constexpr UINT kOfficialCandidatesFinishedMessage = WM_APP + 0x24D;
inline constexpr UINT kVideoWindowCloseMessage = WM_APP + 0x24E;
inline constexpr UINT kLyricsLoadedMessage = WM_APP + 0x24F;
inline constexpr UINT kLyricsPickerLoadedMessage = WM_APP + 0x250;
inline constexpr UINT kListenBrainzFetchFinishedMessage = WM_APP + 0x251;
inline constexpr UINT kYearReviewSpotifyFinishedMessage = WM_APP + 0x252;
inline constexpr UINT kArtistPageLoadedMessage = WM_APP + 0x253;
inline constexpr UINT kProfilePageLoadedMessage = WM_APP + 0x254;
inline constexpr UINT kTrackInfoLoadedMessage = WM_APP + 0x255;
inline constexpr UINT kStationMixLoadedMessage = WM_APP + 0x256;
inline constexpr UINT kStationMixQueueLoadedMessage = WM_APP + 0x257;
inline constexpr UINT kStationMixSearchLoadedMessage = WM_APP + 0x258;
inline constexpr UINT kPlaylistImportFinishedMessage = WM_APP + 0x259;
inline constexpr UINT kUpdateCheckFinishedMessage = WM_APP + 0x25A;
inline constexpr UINT kUpdateDownloadFinishedMessage = WM_APP + 0x25B;
inline constexpr UINT kInitialLaunchRequestMessage = WM_APP + 0x25C;
inline constexpr UINT kNewReleasesLoadedMessage = WM_APP + 0x25D;
inline constexpr UINT kLocalFilesLoadedMessage = WM_APP + 0x25E;
inline constexpr UINT kAlbumPageLoadedMessage = WM_APP + 0x25F;
inline constexpr UINT kRadioPageLoadedMessage = WM_APP + 0x260;
inline constexpr UINT kSearchMoodsLoadedMessage = WM_APP + 0x261;
inline constexpr UINT kSearchMoodShelvesLoadedMessage = WM_APP + 0x262;
inline constexpr UINT kAnalyseNowProgressMessage = WM_APP + 0x263;
inline constexpr UINT kPaletteSearchLoadedMessage = WM_APP + 0x264;
inline constexpr UINT kArtistFollowFinishedMessage = WM_APP + 0x265;
inline constexpr UINT kMatchCandidatesLoadedMessage = WM_APP + 0x270;
inline constexpr UINT kWave1BImportFinishedMessage = WM_APP + 0x271;
inline constexpr UINT kWave1BDropFinishedMessage = WM_APP + 0x273;
inline constexpr UINT kAudiobooksBrowseLoadedMessage = WM_APP + 0x274;
inline constexpr UINT kAudiobooksSearchLoadedMessage = WM_APP + 0x275;
inline constexpr UINT kAudiobookDetailLoadedMessage = WM_APP + 0x276;
inline constexpr UINT kTagEditorSaveFinishedMessage = WM_APP + 0x277;
inline constexpr UINT kSearchAutocompleteLoadedMessage = WM_APP + 0x278;
inline constexpr UINT kArtistAppearsOnLoadedMessage = WM_APP + 0x279;
inline constexpr UINT kYtmSyncPreviewLoadedMessage = WM_APP + 0x27A;
inline constexpr UINT kLyricsTranslateLoadedMessage = WM_APP + 0x27B;
inline constexpr UINT kSongFactsLoadedMessage = WM_APP + 0x27C;
inline constexpr UINT kRecognizeLoadedMessage = WM_APP + 0x27D;
inline constexpr UINT kListenBrainzVerifyLoadedMessage = WM_APP + 0x27E;
inline constexpr UINT kAsyncDispatchMessage = WM_APP + 0x280;

inline constexpr WPARAM kVideoMenuAlwaysOnTop = 1;
inline constexpr WPARAM kVideoMenuClose = 2;
inline constexpr WPARAM kMiniModeStrip = 1;
inline constexpr WPARAM kMiniModeSquare = 2;
inline constexpr WPARAM kMiniModeWide = 3;
inline constexpr WPARAM kMiniToggleOnTop = 4;

struct SpotifyAuthCompletion {
    std::optional<ot::spotify::AccountInfo> account;
    std::string accessToken;
    int64_t expiresAtUnix = 0;
    std::wstring error;
};

struct UpdateCheckCompletion {
    ot::updater::CheckResult result;
    std::string error;
};

struct UpdateDownloadCompletion {
    fs::path installer;
    fs::path installDirectory;
    std::string error;
};

struct UpdateDownloadTask {
    std::atomic_bool cancelled{false};
    std::atomic<int64_t> done{0};
    std::atomic<int64_t> total{0};
};

struct ListenBrainzFetchCompletion {
    std::string body;
    std::string error;
};

struct YearReviewSpotifyCompletion {
    std::string message;
    bool ok = false;
};

inline void postSpotifyAuthCompletion(ot::spotify::AuthResult result,
                               const std::shared_ptr<ot::app::AsyncDispatcher>& dispatcher) {
    if (!dispatcher) {
        ot::core::Log::warn("SpotifyAuth", "Dropping auth completion because dispatcher is unavailable");
        return;
    }
    auto completion = std::make_unique<SpotifyAuthCompletion>();
    if (result.ok) {
        completion->account = std::move(result.account);
        completion->accessToken = std::move(result.accessToken);
        completion->expiresAtUnix = result.tokenExpiresAtUnix;
    } else {
        completion->error = ot::core::toWide(result.error);
    }
    dispatcher->postCompletion(ot::app::kSpotifyAuthFinishedMessage, std::move(completion));
}

struct ProxyTestCompletion {
    bool ok = false;
    std::wstring message;
};

struct AiBlocklistCompletion {
    ot::core::AiFetchResult result;
};

struct VideoResolveCompletion {
    uint64_t generation = 0;
    std::string trackKey;
    std::string videoId;
    bool usingOfficial = false;
    std::vector<ot::video::TimeAnchor> anchors;
    ot::video::VideoSource source;
    std::wstring statusText;
    bool ok = false;
};

struct OfficialCandidatesCompletion {
    std::string trackKey;
    std::vector<ot::video::OfficialCandidate> candidates;
};

struct LyricsFetchCompletion {
    uint64_t seq = 0;
    std::string trackKey;
    ot::lyrics::LyricsLoadResult result;
};

struct LyricsPickerCompletion {
    uint64_t seq = 0;
    std::string trackKey;
    std::vector<ot::lyrics::LyricsHit> hits;
    std::string error;
};

struct YtmSyncPreviewCompletion {
    bool ok = false;
    std::string error;
    std::vector<ot::core::YtmSyncTrack> liked;
    std::vector<ot::core::YtmSyncPlaylist> playlists;
};
struct LyricsTranslateCompletion {
    std::string cacheKey;
    std::string targetLang;
    ot::lyrics::TranslateResult result;
};
struct SongFactsCompletion {
    std::string trackKey;
    std::optional<ot::lyrics::SongFacts> facts;
    std::string error;
};
struct RecognizeCompletion {
    ot::core::RecognitionOutcome outcome;
    std::string error;
};
struct ListenBrainzVerifyCompletion {
    std::string token;
    std::optional<std::string> user;
    std::string error;
};
struct ArtistFollowCompletion {
    std::string id;
    bool follow = false;
    bool ok = false;
};
struct Wave4AsyncState {
    std::atomic<bool> shuttingDown{false};
    std::mutex mu;
    std::atomic<bool> radioTagsFetching{false};
    bool radioTagsReady = false;
    std::vector<std::pair<std::string, int>> radioTagsPending;
    bool lyricsManualSearchReady = false;
    std::vector<ot::lyrics::LyricsHit> lyricsManualSearchResults;
    std::wstring lyricsManualSearchStatus;
    std::wstring lrclibPublishToast;
    bool lrclibPublishToastError = false;
    std::vector<ot::core::HistoryEntry> scrobbleApiImportedRows;
    std::wstring scrobbleApiToast;
    bool scrobbleApiToastError = false;
    std::string scrobbleApiLastfmUser;
    std::string scrobbleApiListenBrainzUser;
};
struct AtomicBoolResetGuard {
    std::shared_ptr<std::atomic<bool>> flag;
    bool active = true;
    ~AtomicBoolResetGuard() {
        if (active && flag) flag->store(false, std::memory_order_release);
    }
};
struct SearchAutocompleteCompletion { uint64_t gen = 0; std::vector<std::wstring> items; };
struct ArtistAppearsOnCompletion { std::string artistId; std::vector<ot::ui::ArtistReleaseUiState> releases; };

struct HomeShelvesCompletion {
    std::string catalog;
    std::vector<ot::ui::HomeShelfState> shelves;
    std::string error;
};

struct UpcomingReleasesCompletion {
    std::vector<ot::ui::HomeShelfCard> items;
};

struct HeroCoverCompletion {
    std::wstring title;
    std::wstring coverUrl;
};

struct SearchMoodsCompletion {
    std::vector<ot::ui::SearchMoodUiState> moods;
    std::string error;
};

struct SearchMoodShelvesCompletion {
    std::string params;
    std::vector<ot::ui::HomeShelfState> shelves;
    std::string error;
};

struct NewReleasesCompletion {
    std::vector<ot::ui::NewReleaseCardState> cards;
    std::wstring status;
};

struct LocalFilesCompletion {
    std::vector<ot::ui::LocalFileTrackState> tracks;
    std::vector<std::wstring> missingFolders;
    std::wstring status;
    int reused = 0;
    int read = 0;
    int failed = 0;
    int carried = 0;
};

struct RadioPageCompletion {
    std::vector<ot::ui::RadioStationUiState> stations;
    bool append = false;
    bool hasMore = false;
    int offset = 0;
    int received = 0;
    std::wstring status;
};

struct CatalogSearchCompletion {
    uint64_t seq = 0;
    bool append = false;
    bool partial = false;
    bool hasMore = false;
    std::vector<ot::ui::SearchResultRowState> rows;
    std::string error;
};

struct BrowseCollectionCompletion {
    std::wstring title;
    std::vector<ot::core::QueueItem> tracks;
    std::string error;
};

struct PlaylistImportCompletion {
    ot::app::PlaylistImportResult result;
};

struct ArtistPageCompletion {
    std::string id;
    std::string resolvedId;
    ot::catalog::ArtistPage page;
    std::string error;
};

struct AlbumPageCompletion {
    std::string id;
    ot::catalog::Album album;
    std::string error;
};

struct ProfilePageCompletion {
    ot::catalog::Profile profile;
    std::vector<ot::catalog::Playlist> playlists;
    std::string error;
};

struct TrackInfoCompletion {
    ot::catalog::Credits credits;
    std::vector<ot::lyrics::GeniusMatch> genius;
    std::string creditsError;
    std::string geniusError;
};

struct StationMixCompletion {
    std::vector<ot::mb::lbradio::Recording> recordings;
    std::vector<ot::ui::StationMixRowUiState> seedTracks;
    std::string error;
};

struct StationMixSearchCompletion {
    uint64_t requestId = 0;
    std::string query;
    std::vector<ot::ui::StationMixSeedUiState> seeds;
    std::string error;
};

struct StationMixQueueCompletion {
    std::vector<ot::core::QueueItem> items;
    std::string error;
};

struct AnalyseNowProgress {
    int completed = 0;
    int total = 0;
    std::wstring title;
    double bpm = 0.0;
    bool ok = false;
    bool finished = false;
    std::wstring error;
};

struct MatchCandidatesCompletion {
    std::string trackId;
    std::string currentVideoId;
    std::vector<ot::audio::MatchCandidate> candidates;
    std::string error;
};

struct Wave1BImportCompletion {
    bool ok = false;
    bool cancelled = false;
    std::string kind; // "spotify-zip" | "spotify-history" | "playlist-file"
    std::wstring title;
    std::wstring summary;
    std::wstring detail;
    ot::core::spotify_export::Library spotifyLib;
    ot::core::playlistio::ParsedPlaylist parsedPlaylist;
    std::size_t historyAdded = 0;
};

struct Wave1BDropCompletion {
    std::vector<ot::core::QueueItem> audioItems;
    std::vector<ot::core::playlistio::ParsedPlaylist> playlists;
    std::vector<ot::core::spotify_export::Library> spotifyLibs;
    std::size_t historyAdded = 0;
    std::wstring summary;
};

struct AudiobooksListCompletion {
    std::vector<ot::core::audiobook::Summary> items;
    std::string error;
};

struct AudiobookDetailCompletion {
    std::string bookId;
    std::optional<ot::core::audiobook::Book> book;
};

struct TagEditorSaveCompletion {
    size_t succeeded = 0;
    size_t failed = 0;
    std::vector<std::wstring> editedPaths;
    std::wstring lastError;
};

} // namespace ot::app
