// Application shell DTOs, enums, scroll state, and retained session slot.
#pragma once

#include "ui/ScrollPhysics.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::ui {

enum class ShellOverlayId {
    CastPicker,
    RemoteQr,
    VideoPicker,
    MatchPicker,
    ImportDialog,
    TagEditor,
    LyricsPicker,
    RadioCountryMenu,
    RadioCustomDialog,
    LyricsFullscreen,
    Visualizer,
    ShortcutSheet,
    ShareCard,
    RecognizeSong,
    RenameQueueDialog,
    UninstallConfirmDialog,
    ConnectScreen,
};

namespace detail {
struct ShellRetainedSession;
}

struct RetainedSessionSlot {
    std::shared_ptr<detail::ShellRetainedSession> ptr;
    RetainedSessionSlot() = default;
    RetainedSessionSlot(const RetainedSessionSlot&) {}
    RetainedSessionSlot& operator=(const RetainedSessionSlot&) { return *this; }
    RetainedSessionSlot(RetainedSessionSlot&&) noexcept = default;
    RetainedSessionSlot& operator=(RetainedSessionSlot&&) noexcept = default;
    ~RetainedSessionSlot();
};

enum class Route {
    Home,
    Search,
    Library,
    Album,
    LocalFiles,
    Stats,
    NewReleases,
    YearReview,
    Artist,
    TrackInfo,
    SmartLists,
    StationMix,
    Radio,
    LikedSongs,
    Playlists,
    Downloads,
    Settings,
    NowPlaying,
    Equalizer,
    ThemeStudio,
    SyncStudio,
    Podcasts,
    Audiobooks,
    Social,
    Profile
};

struct DownloadRowState {
    uint64_t id = 0;
    std::wstring title;
    std::wstring status;
    std::wstring detail;
    float progress = 0.0f;
    bool canCancel = false;
    bool canPlay = false;
    std::wstring filePath;
    std::wstring artist;
    int64_t durationMs = 0;
    bool canRetry = false;
    bool paused = false;
    bool canPause = false;

    friend bool operator==(const DownloadRowState&, const DownloadRowState&) = default;
};

enum class SearchFilterMode {
    YouTubeAll, YouTubeSongs, YouTubeArtists, YouTubeAlbums, YouTubePlaylists, YouTubeVideos, Podcasts, Audiobooks, Local,
    SpotifyUsers, MusicBrainz, Lyrics
};

enum class LibraryTab { Playlists, Albums, Artists, History, Tracks };
enum class LocalFilesTab { Songs, Albums, Artists, Folders };
enum class RadioTab { Discover, Favorites, Recent };

enum class TrackSortColumn { None, Title, Album, Added, Year, Plays, Bpm, Key, Duration };

enum class BpmPresetFilter { All, Calm, Walk, Upbeat, Run };
enum class WindowAction { None, Minimize, MaximizeRestore, Close };

struct HomeShelfCard {
    std::string id;
    std::string browseId;
    std::string kind; // "song", "video", "album", "artist", "playlist"
    std::wstring title;
    std::wstring subtitle;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;
    std::wstring badge;

    bool isLocal() const { return !localPath.empty(); }

    friend bool operator==(const HomeShelfCard&, const HomeShelfCard&) = default;
};

struct HomeShelfState {
    std::wstring title;
    std::vector<HomeShelfCard> items;
    std::wstring eyebrow;

    friend bool operator==(const HomeShelfState&, const HomeShelfState&) = default;
};

struct SearchMoodUiState {
    std::wstring section;
    std::wstring title;
    std::string params;
    uint32_t color = 0;
};

struct SearchRecentUiState {
    std::string kind = "query";
    std::string id;
    std::wstring title;
    std::wstring subtitle;
    int64_t timestampUnix = 0;
};

struct NewReleaseCardState {
    std::string id;
    std::string kind = "album";
    std::wstring title;
    std::wstring subtitle;
    std::wstring coverSource;
    std::wstring searchQuery;

    friend bool operator==(const NewReleaseCardState&, const NewReleaseCardState&) = default;
};

struct LocalFileTrackState {
    std::string id;
    std::wstring path;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring albumArtist;
    std::wstring coverSource;
    int64_t durationMs = 0;
    uint64_t sizeBytes = 0;
    int64_t lastWriteTicks = 0;
    uint32_t trackNumber = 0;
    uint32_t year = 0;

    friend bool operator==(const LocalFileTrackState&, const LocalFileTrackState&) = default;
};

struct QueueDrawerRowState {
    std::string id;
    std::string videoId;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;
    double bpm = 0.0;
    bool current = false;

    bool isLocal() const { return !localPath.empty(); }

    friend bool operator==(const QueueDrawerRowState&, const QueueDrawerRowState&) = default;
};

struct SearchResultRowState {
    std::string videoId;
    std::wstring title;
    std::wstring artist;
    std::wstring duration;
    int64_t durationMs = 0;
    std::string artistId;
    std::string kind = "song"; // song, video, album, artist, playlist, podcast, musicbrainz
    std::string browseId;
    std::wstring album;
    std::wstring coverSource;
    std::wstring localPath;
    bool isAiMarked = false;
    std::string snippetSource;
    std::vector<std::pair<uint32_t, uint32_t>> subtitleHighlights;

    bool isLocal() const { return !localPath.empty(); }

    friend bool operator==(const SearchResultRowState&, const SearchResultRowState&) = default;
};

struct LibraryHistoryRowState {
    std::wstring track;
    std::wstring artist;
    std::wstring album;
    std::string id;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;
    int64_t addedAtUnix = 0;
    int releaseYear = 0;
    int playCount = 0;
    double bpm = 0.0;
    std::wstring camelotKey;
    std::wstring musicalKey;

    bool isLocal() const { return !localPath.empty(); }

    friend bool operator==(const LibraryHistoryRowState&, const LibraryHistoryRowState&) = default;
};

enum class LibrarySortMode { Recent, RecentlyAdded, Track, Artist };
enum class LibraryViewMode { List, Grid };

struct LibraryPreferences {
    LibrarySortMode sort = LibrarySortMode::Recent;
    LibraryViewMode view = LibraryViewMode::Grid;
};

LibraryPreferences loadLibraryPreferences(const nlohmann::json& viewMap, const nlohmann::json& sortMap);
void storeLibraryPreferences(nlohmann::json& viewMap, nlohmann::json& sortMap,
                             const LibraryPreferences& preferences);

struct LikedTrackRowState {
    std::string id;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring localPath;
    int64_t durationMs = 0;
    std::wstring coverSource;
    int64_t addedAtUnix = 0;
    int releaseYear = 0;
    int playCount = 0;
    double bpm = 0.0;
    std::wstring camelotKey;
    std::wstring musicalKey;

    bool isLocal() const { return !localPath.empty(); }

    friend bool operator==(const LikedTrackRowState&, const LikedTrackRowState&) = default;
};

struct PlaylistTrackRowState {
    std::string id;
    std::wstring localPath;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    int64_t durationMs = 0;
    std::wstring cover;
    bool explicitContent = false;

    friend bool operator==(const PlaylistTrackRowState&, const PlaylistTrackRowState&) = default;
};

struct LocalPlaylistRowState {
    std::string id;
    std::wstring name;
    std::wstring description;
    std::vector<PlaylistTrackRowState> tracks;
    std::wstring coverPath;
    uint32_t coverWidth = 0;
    uint32_t coverHeight = 0;

    friend bool operator==(const LocalPlaylistRowState&, const LocalPlaylistRowState&) = default;
};

struct YearReviewSlideState {
    std::wstring eyebrow;
    std::wstring headline;
    std::wstring detail;
};

struct ListeningStatsRowState {
    std::wstring title;
    std::wstring detail;
    int streams = 0;
    int64_t listenedMs = 0;
    std::string id;
    std::wstring artist;
    std::wstring album;
    std::wstring coverSource;
};

struct ListeningStatsRangeState {
    int64_t totalPlayedMs = 0;
    int streams = 0;
    int distinctTracks = 0;
    int distinctArtists = 0;
    std::array<int64_t, 7 * 24> heatmapMs{};
    std::vector<ListeningStatsRowState> topTracks;
    std::vector<ListeningStatsRowState> topArtists;
    std::vector<ListeningStatsRowState> topAlbums, topGenres;
};

struct ArtistTrackUiState {
    std::string id;
    std::string videoId;
    std::wstring title;
    std::wstring album;
    int64_t durationMs = 0, plays = 0;
    bool explicitContent = false;
    std::wstring cover;
};

struct ArtistReleaseUiState {
    std::string id;
    std::wstring title;
    std::wstring year;
    std::wstring cover;
    std::string releaseDateIso;
};

struct AlbumTrackUiState {
    std::string id;
    std::string videoId;
    std::wstring localPath;
    std::wstring title;
    std::wstring artist;
    int64_t durationMs = 0;
    int trackNumber = 0;
    bool explicitContent = false;
    std::wstring cover;
    std::wstring album;
    int discNumber = 1;
};

struct RadioStationUiState {
    std::string id;
    std::string streamUrl;
    std::string homepage;
    std::string favicon;
    std::string countryCode;
    std::string codec;
    std::wstring name;
    std::wstring country;
    std::wstring tags;
    int bitrate = 0;
    int votes = 0;
    bool isHls = false;
};

struct ProfilePlaylistUiState {
    std::string id;
    std::wstring title;
    std::wstring owner;
    std::wstring cover;
    int trackCount = 0;
};

struct TrackCreditUiState {
    std::wstring group;
    std::wstring name;
    std::wstring roles;
};

struct GeniusFactUiState {
    std::wstring title;
    std::wstring artist;
    std::wstring snippet;
};

struct StationMixRowUiState {
    std::string recordingId;
    std::string videoId;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring year;
    int64_t durationMs = 0;
    std::wstring coverUrl;
};

struct StationMixSeedUiState {
    int kind = 0; // Mirrors StationSeedKind: Artist, Track, Tag, Mood.
    std::string id;
    std::string mbid;
    std::wstring name;
    std::wstring artistName;
    std::wstring imageUrl;
};

struct SavedStationMixUiState {
    std::string id;
    std::wstring name;
    std::vector<StationMixSeedUiState> seeds;
    int discovery = 45;
    int eraFrom = 0;
    int eraTo = 0;
    int64_t createdUnix = 0;
    int64_t updatedUnix = 0;
    std::vector<std::wstring> covers;
};

struct PlaybackChapterState {
    int64_t startMs = 0;
    std::wstring title;
};

enum class ToastKind { Info, Success, Error };

enum class ScrollSurface : std::size_t {
    Search,
    Library,
    Album,
    LocalFiles,
    Stats,
    NewReleases,
    Radio,
    LikedSongs,
    Playlists,
    PlaylistTracks,
    Downloads,
    Settings,
    Equalizer,
    ThemeStudio,
    SyncStudio,
    Home,
    Queue,
    Podcasts,
    Audiobooks,
    Social,
    Profile,
    Artist,
    TrackInfo,
    SmartLists,
    StationMix,
    Count
};

struct ScrollState {
    float offset = 0.0f;
    float targetOffset = 0.0f;
    float velocity = 0.0f;
    // A history position may precede the asynchronous content that makes it reachable.
    float pendingRestore = -1.0f;
    ScrollPhysics physics;
};

struct AudioOutputDeviceState {
    std::wstring id;
    std::wstring name;
};

struct AutoEqSearchResultState {
    std::string path;
    std::wstring name;
    std::wstring source;
};

struct SpotifyAccountState {
    std::string id;
    std::wstring displayName;
};

struct LanAdapterOption {
    std::string ip;
    std::wstring label;
};

} // namespace ot::ui
