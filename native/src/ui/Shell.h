// Application shell: retained route pages with shared title bar, navigation,
// now-playing bar and other shell chrome.
#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"
#include "core/RuleLists.h"
#include "lyrics/LyricsLanguage.h"
#include "lyrics/LyricsLrc.h"
#include "lyrics/LyricsProvider.h"
#include "remote/RemoteState.h"
#include "ui/ScrollPhysics.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::gfx {
class Window;
}

namespace ot::ui {

class Window;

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

struct ShellState {
    ot::gfx::Theme theme;
    Route route = Route::Home;
    std::wstring greeting = L"Good evening";
    std::wstring subtitle = L"Ready when you are.";
    std::wstring query;
    std::wstring libraryHighlightTrack;
    std::wstring searchError;
    std::wstring nowPlayingTitle;
    std::wstring nowPlayingArtist;
    std::string currentTrackId;
    std::string currentTrackPath;
    bool currentTrackLiked = false;
    bool requestToggleLike = false;
    bool requestLikeFromPlayerBar = false;
    bool heartPopInPlayerBar = false;
    std::wstring playbackError;
    struct PlayTrackRequest {
        bool active = false;
        std::string trackId;
        std::string videoId;
        std::wstring localPath;
        std::wstring title;
        std::wstring artist;
        std::wstring album;
        std::wstring coverSource;
        int64_t durationMs = 0;
    };
    PlayTrackRequest requestPlayTrack;
    std::wstring requestPlaybackPath;
    std::wstring requestPlaybackTitle;
    std::wstring requestPlaybackArtist;
    int64_t requestPlaybackDurationMs = 0;
    std::wstring youtubeUrl;
    std::wstring downloadInputError;
    std::vector<DownloadRowState> downloads;
    std::vector<SearchResultRowState> searchResults;
    std::vector<SearchMoodUiState> searchMoods;
    std::vector<SearchRecentUiState> recentSearches;
    std::vector<HomeShelfState> searchMoodShelves;
    std::wstring searchMoodTitle;
    std::string searchMoodParams;
    std::wstring searchMoodsError;
    std::wstring searchMoodError;
    std::vector<LibraryHistoryRowState> libraryHistory;
    std::vector<LocalFileTrackState> localFileTracks;
    std::vector<AlbumTrackUiState> albumTracks;
    std::string albumId;
    std::wstring albumName;
    std::wstring albumArtist;
    std::wstring albumDate;
    std::wstring albumLabel;
    std::wstring albumCover;
    std::wstring albumStatus;
    Route albumBackRoute = Route::Search;
    bool albumIsPlaylist = false;
    bool albumLoading = false;
    bool requestQueueAlbumAll = false;
    int requestQueueAlbumTrackIndex = -1;
    int requestPlayAlbumTrackIndex = -1;
    std::string requestOpenSpotifyPlaylistId;
    std::vector<RadioStationUiState> radioStations;
    std::vector<RadioStationUiState> radioFavorites;
    std::vector<RadioStationUiState> radioRecent;
    std::wstring radioSearchQuery;
    std::wstring radioSearchStatus;
    std::wstring radioActiveTag;
    std::string radioCountryCode;
    RadioTab radioTab = RadioTab::Discover;
    bool radioLoading = false;
    bool radioHasMore = false;
    bool radioSearchFocused = false;
    bool radioCustomNameFocused = false;
    bool radioCustomUrlFocused = false;
    bool requestRadioSearch = false;
    bool requestRadioLoadMore = false;
    bool requestRadioSaveCustomStation = false;
    int requestToggleRadioFavoriteIndex = -1;
    int requestPlayRadioIndex = -1;
    int radioSearchOffset = 0;
    int radioGenreFocusIndex = 0;
    std::wstring radioCustomName;
    std::wstring radioCustomUrl;
    std::vector<std::wstring> localFilesFolders;
    std::vector<std::wstring> localFilesMissingFolders;
    std::wstring localFilesFilter;
    std::wstring localFilesCurrentFolder;
    std::wstring localFilesSelectedGroup;
    std::wstring localFilesSelectedGroupArtist;
    std::wstring localFilesStatus;
    LocalFilesTab localFilesTab = LocalFilesTab::Songs;
    bool localFilesLoading = false;
    bool localFilesLoaded = false;
    uint64_t localFilesRevision = 0;
    bool localFilesFilterFocused = false;
    bool requestChooseLocalFilesFolder = false;
    bool requestRescanLocalFiles = false;
    bool requestLocalFilesPreferencesChange = false;
    std::wstring requestRemoveLocalFilesFolder;
    int localFilesScanReused = 0;
    int localFilesScanRead = 0;
    int localFilesScanFailed = 0;
    int localFilesScanCarried = 0;
    std::vector<YearReviewSlideState> yearReviewSlides;
    std::vector<PlaylistTrackRowState> yearReviewTracks;
    std::array<ListeningStatsRangeState, 4> listeningStats;
    int listeningStatsRange = 1;
    int listeningStatsHeatmapCursor = 0;
    std::vector<ArtistTrackUiState> artistTopTracks;
    std::vector<ArtistReleaseUiState> artistAlbums;
    std::vector<ArtistReleaseUiState> artistSingles, artistCompilations;
    std::vector<std::wstring> artistSimilar;
    std::vector<std::wstring> artistEvents;
    std::vector<ProfilePlaylistUiState> profilePlaylists;
    std::vector<TrackCreditUiState> trackCredits;
    std::vector<GeniusFactUiState> geniusFacts;
    std::vector<ot::core::SmartRuleList> smartRuleLists;
    std::vector<ot::core::RuleTrack> smartListResults;
    std::vector<StationMixRowUiState> stationMixRecordings;
    std::vector<StationMixSeedUiState> stationMixSearchResults;
    std::vector<SavedStationMixUiState> savedStationMixes;
    SavedStationMixUiState stationMixDraft;
    std::vector<LikedTrackRowState> likedTracks;
    std::vector<LocalPlaylistRowState> localPlaylists;
    // Increment at the point where the corresponding UI data changes, including same-size edits.
    std::uint64_t collectionDataRevision = 0;
    std::uint64_t homeShelvesRevision = 0;
    std::uint64_t homeUpcomingRevision = 0;
    std::uint64_t podcastDataRevision = 0;
    std::string openCatalog = "ytm"; // "ytm" or "mb"
    std::string requestSwitchCatalog;
    std::uint64_t socialDataRevision = 0;
    std::vector<PlaybackChapterState> playbackChapters;
    std::vector<AutoEqSearchResultState> autoEqResults;
    std::array<ScrollState, static_cast<std::size_t>(ScrollSurface::Count)> scrolls{};
    ot::gfx::Color coverAccent{};
    std::wstring nowPlayingCoverSource;
    std::vector<AudioOutputDeviceState> audioOutputDevices;
    std::vector<SpotifyAccountState> spotifyAccounts;
    std::vector<LanAdapterOption> lanAdapters;
    std::wstring outputDeviceId;
    std::wstring outputDeviceName;
    std::wstring outputDeviceFormatText;
    std::wstring autoEqSearchQuery;
    std::wstring autoEqStatus = L"Search the AutoEq headphone and IEM catalog.";
    std::wstring autoEqActiveProfile;
    std::string autoEqActiveProfilePath;
    std::wstring downloadsDirectory;
    std::wstring spotifyAccountName;
    std::wstring spotifyLoginError;
    std::wstring uiFont;
    std::string themeDark = "dark";
    std::string themeLight = "light";
    std::string fixedAccent = "#DDFF47";
    std::string activeSpotifyAccountId;
    std::string requestSpotifySwitchAccountId;
    LibrarySortMode librarySortMode = LibrarySortMode::Recent;
    LibraryViewMode libraryViewMode = LibraryViewMode::Grid;
    std::wstring libraryFilter;
    bool requestLibraryPreferencesChange = false;
    bool requestOpenYearReview = false;
    bool requestArtistQueueTopTracks = false;
    bool requestLoadProfile = false;
    bool requestOpenTrackInfo = false;
    bool requestSmartListAdd = false;
    bool requestSmartListDelete = false;
    bool requestSmartListAddRule = false;
    bool requestSmartListToggleGroup = false;
    bool requestSmartListImport = false;
    bool requestSmartListExport = false;
    bool requestSmartListSave = false;
    bool requestStationMixGenerate = false;
    bool requestStationMixSearch = false;
    bool requestStationMixQueue = false;
    bool requestSaveStationMix = false;
    bool requestDeleteStationMix = false;
    bool requestAnalyseNow = false;
    int smartListSelectedIndex = -1;
    bool smartListNameFocused = false;
    bool smartListValueFocused = false;
    bool stationMixArtistFocused = false;
    bool stationMixTagsFocused = false;
    bool stationMixNameFocused = false;
    bool stationMixEraFromFocused = false;
    bool stationMixEraToFocused = false;
    bool stationMixSearchLoading = false;
    uint64_t stationMixSearchRequestId = 0;
    uint64_t stationMixSearchScheduledAtMs = 0;
    bool stationMixDraftSeedsDirty = false;
    uint64_t stationMixSeedRevision = 0;
    bool stationMixQueueOnComplete = false;
    bool smartListAnyGroup = false;
    std::wstring smartListNameInput;
    std::wstring smartListValueInput;
    std::string smartListField = "plays";
    std::string smartListOperator = "gt";
    std::wstring smartListStatus;
    std::wstring stationMixArtist;
    std::wstring stationMixTags;
    std::wstring stationMixName;
    std::wstring stationMixEraFrom;
    std::wstring stationMixEraTo;
    int stationMixDiscovery = 50;
    int stationMixCarouselPage = 0;
    Route stationMixBackRoute = Route::Radio;
    bool stationMixLoading = false;
    std::wstring stationMixStatus;
    int analyseNowCompleted = 0;
    int analyseNowTotal = 0;
    bool analyseNowBusy = false;
    std::wstring analyseNowStatus;
    std::string requestOpenArtistId;
    std::string requestOpenAlbumId;
    std::wstring requestOpenArtistName;
    std::string artistId;
    std::wstring artistName;
    std::wstring artistBio;
    std::wstring artistCountry;
    std::wstring artistImage, artistBanner;
    std::wstring artistStatus;
    Route artistBackRoute = Route::Search;
    bool artistLoading = false;
    bool artistFollowAvailable = false, artistFollowed = false, requestArtistFollow = false;
    bool requestArtistShuffle = false;
    int64_t artistMonthlyListeners = 0;
    std::string profileId;
    std::wstring profileName;
    std::wstring profileUsername;
    std::wstring profileImage;
    std::wstring profileStatus;
    int64_t profileFollowers = -1;
    int64_t profileFollowing = -1;
    int profilePublicPlaylists = -1;
    bool profileVerified = false;
    bool profileLoading = false;
    bool trackInfoLoading = false;
    Route trackInfoBackRoute = Route::NowPlaying;
    std::wstring trackInfoTitle;
    std::wstring trackInfoArtist;
    std::wstring trackInfoAlbum;
    bool trackInfoSelected = false;
    std::wstring trackInfoCover, trackInfoPath;
    int64_t trackInfoDurationMs = 0;
    double trackInfoBpm = 0;
    std::wstring trackInfoProvider;
    std::wstring trackInfoStatus;
    bool requestYearReviewLocalExport = false;
    bool requestYearReviewSpotifyExport = false;
    int yearReviewYear = 0;
    int yearReviewSlide = 0;
    uint64_t yearReviewSlideStartedAtMs = 0;
    bool yearReviewExportBusy = false;
    std::wstring yearReviewStatus;
    bool requestImportLastfmHistory = false;
    bool requestClearLastfmHistory = false;
    bool requestImportListenBrainzHistory = false;
    bool requestClearListenBrainzHistory = false;
    bool requestImportListenBrainzUsername = false;
    bool listenBrainzUsernameFocused = false;
    bool analyticsImportBusy = false;
    int lastfmImportedCount = 0;
    int listenBrainzImportedCount = 0;
    std::wstring listenBrainzUsername;
    std::wstring analyticsImportStatus;
    bool searchFocused = false;
    bool searchSuggestionsOpen = false;
    std::size_t searchSuggestionIndex = 0;
    bool libraryFilterFocused = false;
    bool searchInProgress = false;
    bool youtubeUrlFocused = false;
    bool requestAddDownload = false;
    bool requestYouTubeDownload = false;
    uint64_t retryDownloadId = 0;
    std::string requestQueueVideoId;
    std::wstring requestQueueVideoTitle;
    std::wstring requestQueueVideoArtist;
    int64_t requestQueueVideoDurationMs = 0;
    int64_t playbackPositionMs = 0;
    int64_t playbackDurationMs = -1;
    int64_t playbackBufferedMs = 0;
    int64_t requestSeekMs = -1;
    int64_t seekPreviewMs = 0;
    int downloadMp3Kbps = 320;
    int volumePercent = 70;
    int volumeBeforeMute = 70;
    int themeMode = 0;
    int accentMode = 0;
    bool sponsorBlockEnabled = true;
    std::string sponsorBlockCategories = "music_offtopic,sponsor,selfpromo,interaction";
    struct SponsorSegmentUi {
        int64_t startMs = 0;
        int64_t endMs = 0;
        std::string category;
    };
    std::vector<SponsorSegmentUi> sponsorBlockSegments;
    bool requestDownloadSettingsChange = false;
    bool exclusiveAudio = false;
    bool normalizeVolume = true;
    int loudnessTarget = -14;
    std::string transitionMode = "smart";
    int crossfadeSec = 6;
    bool transitionActive = false;
    bool autoMixActive = false;
    float musicSpeed = 1.0f;
    float podcastSpeed = 1.0f;
    bool requestCyclePlaybackSpeed = false;
    int audioQualityTier = 0; // 0 = High, 1 = Normal, 2 = Max
    bool preloadNext = true;
    bool endlessPlayback = true;
    bool smartShuffle = false;
    bool tasteModel = true;
    std::string altSource = "off";
    bool altSoundCloud = true;
    std::string previewMode = "hold";
    bool pauseOnDeviceLoss = true;
    bool resumeOnDeviceReturn = false;
    std::string callAction = "none";
    bool compactLists = false;
    bool sleepTimerActive = false;
    bool sleepTimerEndOfTrack = false;
    std::wstring sleepTimerLabel;
    int requestSleepTimerMinutes = -999; // -999=none, 0=off, -1=end-of-track, >0=minutes
    bool requestOpenSleepTimerMenu = false;
    std::string visualizerMode = "ring"; // "bars", "ring", "wave", "aurora"
    bool visualizerLyrics = true;
    std::array<float, 64> visualizerBands{};
    std::array<float, 256> visualizerWave{};
    float visualizerBass = 0.0f;
    float visualizerMid = 0.0f;
    float visualizerTreble = 0.0f;
    bool requestVisualizerSettingsChange = false;
    bool requestToggleVisualizer = false;
    std::wstring radioStationName;
    std::wstring radioStreamTitle;
    bool requestAudioSettingsChange = false;
    bool requestChooseDownloadsDirectory = false;
    bool requestMiniPlayer = false;
    bool requestThemeChange = false;
    // Retained Settings-page query and card expansion state. Each bit maps to one stable SettingsCard.
    std::wstring settingsSearchQuery;
    uint32_t settingsExpandedCards = 0xFFFFFFFFu;
    bool startInTray = false;
    bool closeToTray = false;
    bool requestStartupSettingsChange = false;
    std::map<std::string, std::string> shortcutOverrides;
    bool grainEnabled = true;
    bool reduceMotion = false;
    bool pageTransitionsEnabled = true;
    bool edgeLightEnabled = true;
    float windowCornerRadiusDip = 8.0f;
    bool themeStudioHueDragging = false;
    bool themeStudioSvDragging = false;
    bool spotifyLoginBusy = false;
    bool requestSpotifyLogin = false;
    bool spotifySwitchBusy = false;
    bool eqEnabled = false;
    float eqPreampDb = 0.0f;
    std::array<float, 10> eqGainsDb{};
    std::string eqPreset = "flat";
    float eqAutoHeadroomDb = 0.0f;
    std::vector<float> eqResponseDb;
    std::string requestAutoEqProfilePath;
    std::vector<float> autoEqResponseDb;
    bool requestEqSettingsChange = false;
    bool requestImportAutoEqProfile = false;
    bool requestClearAutoEqProfile = false;
    bool autoEqSearchFocused = false;
    bool autoEqSuggestionsOpen = false;
    bool autoEqSearching = false;
    bool autoEqProfileLoading = false;
    bool requestAutoEqSearch = false;
    bool requestOpenAutoEqProfilePage = false;
    bool playbackActive = false;
    bool playbackPlaying = false;
    bool playbackConnecting = false;
    bool playbackIsRadio = false;
    bool radioCurrentFavorite = false;
    bool requestToggleCurrentRadioFavorite = false;
    bool coverAccentAvailable = false;
    bool seekFocused = false;
    bool seekFocusedInPlayerBar = false;
    bool seekHoverActive = false;
    bool seekHoverInPlayerBar = false;
    float seekHoverX = 0.0f;
    std::wstring seekHoverChapter;
    bool requestTogglePlayback = false;
    bool requestNextTrack = false;
    bool requestPreviousTrack = false;
    bool requestShuffleToggle = false;
    bool requestRepeatCycle = false;
    bool requestStopPlayback = false;
    uint64_t cancelDownloadId = 0;
    int windowWidth = 1280;
    int windowHeight = 800;
    WindowAction requestWindowAction = WindowAction::None;
    bool moreNavExpanded = true;
    float sidebarWidth = 240.0f;
    bool sidebarCollapsed = false;
    bool requestSidebarPreferencesChange = false;
    float sidebarScrollOffset = 0.0f;
    bool pointerInside = false;
    float pointerX = 0.0f;
    float pointerY = 0.0f;
    uint64_t pointerHoverAnimationUntilMs = 0;
    bool pointerPressActive = false;
    float pointerPressX = 0.0f;
    float pointerPressY = 0.0f;
    Route pointerPressRoute = Route::Home;
    uint64_t pointerPressReleasedAtMs = 0;
    int autoEqSelection = 0;
    bool scrollThumbDragging = false;
    bool volumeDragging = false;
    std::vector<Route> routeBackStack;
    std::vector<Route> routeForwardStack;
    bool routeNavigatingFromHistory = false;
    ScrollSurface scrollDragSurface = ScrollSurface::Search;
    float scrollDragGrabOffset = 0.0f;
    uint64_t animationTimeMs = 0;
    uint64_t routeTransitionStartedAtMs = 0;
    int routeTransitionDirection = 1;
    bool routeTransitionDirectionExplicit = false;
    bool coverFlightArmed = false;
    bool coverFlightReverse = false;
    Route coverFlightTargetRoute = Route::Album;
    ot::gfx::Rect coverFlightOriginRect{};
    float coverFlightOriginRadius = 6.0f;
    std::wstring coverFlightSource;
    uint64_t coverFlightStartedAtMs = 0;
    uint64_t coverBackdropTimeMs = 0;
    bool miniPlayerVolumeHudVisible = false;
    std::string miniPlayerMode = "strip";
    std::array<std::wstring, 2> miniPlayerLyrics{};
    bool miniPlayerHovered = false;
    ot::lyrics::LrcDocument lyricsDocument;
    ot::lyrics::SyncEditor lyricsEditor;
    std::wstring lyricsPath;
    std::wstring lyricsStatus = L"Play a local track to load its .lrc sidecar.";
    std::wstring playlistNameInput;
    std::wstring playlistDescriptionInput;
    std::wstring playlistImportUrl;
    std::wstring playlistStatus;
    std::wstring lyricsTextEntry;
    std::size_t lyricsSelectedLine = 0;
    std::size_t lyricsFirstAnchor = 0;
    std::size_t lyricsSecondAnchor = 0;
    std::size_t lyricsCurrentLine = static_cast<std::size_t>(-1);
    bool lyricsHasFirstAnchor = false;
    bool lyricsHasSecondAnchor = false;
    bool lyricsDirty = false;
    bool lyricsTextFocused = false;
    bool requestLyricsSave = false;
    std::string selectedPlaylistId;
    std::size_t selectedPlaylistIndex = 0;
    std::size_t selectedPlaylistTrack = 0;
    bool playlistStoreReady = true;
    bool playlistNameFocused = false;
    bool playlistDescriptionFocused = false;
    bool playlistImportUrlFocused = false;
    bool playlistImportBusy = false;
    bool playlistUndoAvailable = false;
    std::size_t playlistReorderSource = 0;
    std::size_t playlistReorderTarget = 0;
    bool requestCreatePlaylist = false;
    bool requestSavePlaylistDetails = false;
    bool requestDeletePlaylist = false;
    bool requestAddCurrentTrackToPlaylist = false;
    bool requestRemovePlaylistTrack = false;
    bool requestMovePlaylistTrackUp = false;
    bool requestMovePlaylistTrackDown = false;
    bool requestReorderPlaylistTrack = false;
    bool requestUndoPlaylistEdit = false;
    bool requestChoosePlaylistCover = false;
    bool requestRemovePlaylistCover = false;
    bool requestImportPlaylistLink = false;
    std::string proxyMode = "system";
    std::wstring proxyHost;
    std::wstring proxyPort;
    std::wstring proxyUser;
    std::wstring proxyPassword;
    bool proxyBypassLocal = false;
    bool proxyPasswordSaved = false;
    bool proxyHostFocused = false;
    bool proxyPortFocused = false;
    bool proxyUserFocused = false;
    bool proxyPasswordFocused = false;
    bool proxyInputsDirty = false;
    bool proxyTestBusy = false;
    bool proxyTestOk = false;
    std::wstring proxyError;
    std::wstring proxyTestStatus;
    bool requestProxySettingsChange = false;
    bool requestClearProxyPassword = false;
    bool requestTestProxyConnection = false;
    std::string remoteAddress;
    bool requestRemoteSettingsChange = false;
    bool podcastVoiceBoost = false;
    bool podcastTrimSilence = false;
    int64_t podcastSavedTimeMs = 0;
    bool requestPodcastSettingsChange = false;
    bool syncOnMetered = false;
    bool newReleaseNotifications = false;
    bool genreLookup = true;
    bool requestBehaviorSettingsChange = false;
    std::string aiFilter = "off";
    bool aiBlocklistBusy = false;
    std::wstring aiBlocklistStatus;
    bool requestAiFilterChange = false;
    bool requestRefreshAiBlocklist = false;
    std::wstring nowPlayingAlbum;
    int64_t supportCardHiddenAt = 0;
    int64_t nowUnixSeconds = 0;
    bool requestOpenGitHub = false;
    bool requestDismissSupportCard = false;
    bool updateCheckEnabled = true;
    bool updateBusy = false;
    bool updateAvailable = false;
    bool updateDownloading = false;
    int updateProgressPercent = -1;
    std::wstring updateVersion;
    std::wstring updateNotes;
    std::wstring updateStatus = L"Check GitHub Releases for a newer version.";
    bool requestUpdateCheck = false;
    bool requestUpdateDownload = false;
    bool requestUpdateCancel = false;
    bool requestUpdateSkip = false;
    bool requestUpdateCheckSettingChange = false;

    int videoQuality = 720;
    bool videoOfficial = true;
    bool rememberVideoMode = false;
    bool videoModeActive = false;
    bool videoWindowOpen = false;
    bool videoOnTop = false;
    bool videoUsingOfficial = false;
    bool videoSoftwareFallback = false;
    bool videoLoading = false;
    std::wstring videoStatusText;
    ID2D1Bitmap1* videoBitmap = nullptr;
    ot::gfx::Rect videoBitmapSrc{};

    struct OfficialVideoChoice {
        std::string videoId;
        std::wstring title;
        std::wstring channel;
        std::wstring duration;
        bool officialHint = false;
    };
    bool videoPickerSearching = false;
    std::vector<OfficialVideoChoice> videoPickerChoices;
    std::string videoPickerCurrentId;
    std::wstring videoPickerError;
    bool requestToggleVideoMode = false;
    bool requestToggleVideoWindow = false;
    bool requestOpenVideoPicker = false;
    bool requestUseOriginalVideo = false;
    bool requestRejectOfficialVideo = false;
    std::string requestSelectOfficialVideoId;
    bool requestVideoSettingsChange = false;
    bool homeShelvesLoading = false;
    std::wstring homeShelvesError;
    std::vector<HomeShelfState> homeShelves;
    std::vector<HomeShelfCard> homeUpcomingReleases;
    bool podcastChartsAutoLoaded = false;
    bool newReleasesLoading = false;
    bool newReleasesLoaded = false;
    std::wstring newReleasesStatus;
    std::vector<NewReleaseCardState> newReleases;
    std::string requestOpenShelfCardId;
    std::string requestOpenShelfCardBrowseId;
    std::string requestOpenShelfCardKind;
    SearchFilterMode searchFilter = SearchFilterMode::YouTubeAll;
    bool requestSearchRefresh = false;
    bool requestSearchMore = false;
    bool searchHasMore = false;
    bool searchLoadingMore = false;
    bool searchMoodsLoading = false;
    bool searchMoodsLoaded = false;
    bool searchMoodPageActive = false;
    bool searchMoodLoading = false;
    bool requestLoadSearchMoods = false;
    bool requestOpenSearchMood = false;
    bool requestSaveRecentSearches = false;
    std::string requestSearchMoodParams;
    std::wstring requestSearchMoodTitle;
    std::string searchContinuation;
    std::string requestOpenSearchArtistId;
    std::string requestOpenSearchBrowseId;
    std::string requestOpenSearchBrowseKind;
    LibraryTab libraryTab = LibraryTab::Playlists;
    uint32_t trackColumnsMask = 1 | 2 | 8; // Album | Added | Plays (TrackColumn::Default)
    TrackSortColumn trackSortColumn = TrackSortColumn::None;
    bool trackSortAscending = true;
    BpmPresetFilter bpmPresetFilter = BpmPresetFilter::All;
    std::string keyNotation = "camelot";
    std::vector<std::string> selectedTrackIds;
    std::string selectionAnchorTrackId;
    std::vector<std::string> snoozedTrackIds;
    bool requestTrackColumnsChange = false;
    std::vector<std::string> requestBatchTrackIds;
    bool requestBatchPlayNext = false;
    bool requestBatchQueue = false;
    bool requestBatchSnooze = false;
    bool requestBatchUnsnooze = false;
    bool queueDrawerOpen = false;
    bool queueHistoryView = false;
    int queueDragSource = -1;
    float queueDragStartY = 0, queueDragY = 0;
    bool queueDragging = false;
    bool queueShuffle = false;
    std::string queueRepeat = "Off";
    std::vector<std::string> queueNames;
    int activeQueueIndex = 0;
    std::vector<QueueDrawerRowState> queueRows;
    int requestSwitchQueueIndex = -1;
    bool requestCreateQueue = false;
    bool requestSmartOrderQueue = false;
    bool requestClearQueue = false;
    int requestPlayQueueIndex = -1;
    int requestRemoveQueueIndex = -1;
    int requestMoveQueueFrom = -1;
    int requestMoveQueueTo = -1;

    // Rich lyrics display, Settings, Fullscreen overlay, and Wrong-lyrics picker state.
    bool lyricsEnabled = true;
    bool lyricsRomanize = false;
    bool lyricsInDownloads = true;
    std::string lyricsSources = "betterlyrics,apple,lrclib,spotify,kugou,-netease";
    ot::lyrics::RichLyrics activeRichLyrics;
    std::string lyricsTrackKey;
    bool lyricsLoading = false;
    bool lyricsNoneChosen = false;
    ot::lyrics::RomanizeScript lyricsDetectedScript = ot::lyrics::RomanizeScript::None;
    int lyricsOffsetMs = 0;
    int lyricsFullscreenScrollOffset = 0;
    bool lyricsPickerSearching = false;
    std::wstring lyricsPickerError;
    std::vector<ot::lyrics::LyricsHit> lyricsPickerChoices;
    bool requestToggleLyricsFullscreen = false;
    int requestLyricsOffsetDeltaMs = 0;
    bool requestLyricsResetOffset = false;
    bool requestToggleLyricsRomanize = false;
    bool requestOpenLyricsPicker = false;
    int requestSelectLyricsHitIndex = -1;
    bool requestLyricsSetNone = false;
    bool requestLyricsAuto = false;
    bool requestSyncImportOnline = false;
    bool requestSyncAlignClipboard = false;
    bool requestLyricsSettingsChange = false;

    struct RemotePairedDeviceState {
        std::string id;
        std::wstring name;
        std::wstring seenText;
        bool connected = false;
        friend bool operator==(const RemotePairedDeviceState&, const RemotePairedDeviceState&) = default;
    };
    bool remoteEnabled = false;
    int remotePort = 48484;
    int remoteActivePort = 0;
    bool remoteRunning = false;
    std::wstring remoteUrl;
    std::wstring remotePairingUrl;
    std::wstring remotePairingSecret;
    std::wstring remoteError;
    ot::remote::QrMatrix remoteQrMatrix;
    std::vector<RemotePairedDeviceState> remotePairedDevices;
    bool requestRemoteRotateSecret = false;
    std::string requestRemoteRevokeDeviceId;

    // ---- Cast (Chromecast / DLNA / Sonos) UI ----
    struct CastDeviceUiState {
        std::string id;
        std::wstring name;
        std::wstring address;
        std::string kind;
        int look = 0;   // 0=Tv, 1=Speaker, 2=Group
        bool active = false;
        friend bool operator==(const CastDeviceUiState&, const CastDeviceUiState&) = default;
    };
    bool castDiscovering = false;
    bool castConnected = false;
    std::string castActiveDeviceId;
    std::wstring castActiveDeviceName;
    std::wstring castActiveKind;
    std::wstring castStateText;
    bool castPlaying = false;
    int64_t castPositionMs = 0;
    int64_t castDurationMs = 0;
    int castVolumePercent = 70;
    std::vector<CastDeviceUiState> castDevices;
    bool requestCastDiscover = false;
    std::string requestCastConnectId;
    bool requestCastTogglePause = false;
    bool requestCastDisconnect = false;
    int requestCastVolumeDelta = 0;
    int64_t requestCastSeekMs = -1;

    // ---- Podcasts UI ----
    struct PodcastChapterUiState {
        std::wstring title;
        int64_t startMs = 0;
        int64_t endMs = 0;
        friend bool operator==(const PodcastChapterUiState&, const PodcastChapterUiState&) = default;
    };
    struct PodcastEpisodeUiState {
        std::string id;
        std::string showId;
        std::wstring showName;
        std::wstring title;
        std::wstring dateLabel;
        std::wstring durationLabel;
        int64_t durationMs = 0;
        int64_t progressMs = 0;
        bool completed = false;
        bool downloaded = false;
        std::wstring audioUrl;
        std::wstring localPath;
        std::wstring chaptersUrl;
        std::vector<PodcastChapterUiState> chapters;
        friend bool operator==(const PodcastEpisodeUiState&, const PodcastEpisodeUiState&) = default;
    };
    struct PodcastShowUiState {
        std::string feedUrl;
        std::wstring name;
        std::wstring publisher;
        std::wstring description;
        std::wstring imageUrl;
        bool subscribed = false;
        int64_t savedTimeMs = 0;
        std::vector<PodcastEpisodeUiState> episodes;
        friend bool operator==(const PodcastShowUiState&, const PodcastShowUiState&) = default;
    };
    int podcastTab = 0;   // 0=Subscriptions/Recent, 1=Discover, 2=Downloaded
    std::wstring podcastQuery;
    bool podcastQueryFocused = false;
    bool podcastLoading = false;
    std::wstring podcastStatus;
    std::string selectedPodcastFeedUrl;
    bool podcastMeteredConnection = false;
    std::vector<PodcastShowUiState> podcastShows;
    std::vector<PodcastShowUiState> podcastDiscoverShows;
    std::vector<PodcastEpisodeUiState> podcastEpisodes;
    std::string expandedChaptersEpisodeId;
    bool requestPodcastSearch = false;
    bool requestPodcastCharts = false;
    std::string requestPodcastOpenFeedUrl;
    std::string requestPodcastToggleSubscribeUrl;
    std::string requestPodcastPlayEpisodeId;
    int64_t requestPodcastPlayStartMs = 0;
    std::string requestPodcastDownloadEpisodeId;
    std::string requestPodcastDeleteDownloadEpisodeId;
    std::string requestPodcastTogglePlayedEpisodeId;
    std::string requestPodcastLoadChaptersEpisodeId;
    bool requestPodcastImportOpml = false;
    bool requestPodcastExportOpml = false;

    // ---- Social (Listen Together & Taste Blend) UI ----
    struct JamMemberUiState {
        std::string deviceId;
        std::wstring name;
        bool online = true;
        bool host = false;
        friend bool operator==(const JamMemberUiState&, const JamMemberUiState&) = default;
    };
    struct BlendMixTrackUiState {
        std::string id;
        std::wstring title;
        std::wstring artist;
        std::wstring subtitle;
        bool shared = false;
        int64_t durationMs = 0;
        friend bool operator==(const BlendMixTrackUiState&, const BlendMixTrackUiState&) = default;
    };
    struct BlendRecordUiState {
        std::string id;
        std::wstring link;
        std::wstring membersLabel;
        int matchPercent = -1;
        int sharedCount = 0;
        std::vector<BlendMixTrackUiState> rows;
        friend bool operator==(const BlendRecordUiState&, const BlendRecordUiState&) = default;
    };
    std::wstring jamInviteInput;
    bool jamInviteFocused = false;
    bool jamActive = false;
    bool jamIsHost = false;
    bool jamConnected = false;
    std::wstring jamRoomCode;
    std::wstring jamInviteLink;
    std::wstring jamBroker;
    std::wstring jamSyncStatus;
    bool jamGuestsCanControl = true;
    std::vector<JamMemberUiState> jamMembers;
    bool requestJamStartHost = false;
    bool requestJamJoin = false;
    bool requestJamLeave = false;
    bool requestJamCopyInvite = false;
    bool requestJamRotateInvite = false;
    bool requestJamToggleGuestsControl = false;
    std::string requestJamKickMemberId;

    std::wstring blendInviteInput;
    bool blendInviteFocused = false;
    bool blendBusy = false;
    std::vector<BlendRecordUiState> blendRecords;
    std::string selectedBlendId;
    bool requestBlendCreate = false;
    bool requestBlendJoin = false;
    std::string requestBlendRefreshId;
    std::string requestBlendLeaveId;
    std::string requestBlendPlayId;

    bool requestOpenMatchPicker = false;
    bool requestMatchPickerSearch = false;
    bool requestMatchPickerClearPin = false;
    struct MatchPickerChoice {
        std::string videoId;
        std::wstring title;
        std::wstring channel;
        std::wstring duration;
        double score = 0.0;
        bool pinned = false;
    };
    std::string matchPickerTrackId;
    std::wstring matchPickerTrackTitle;
    std::wstring matchPickerTrackArtist;
    std::wstring matchPickerTrackAlbum;
    int64_t matchPickerTrackDurationMs = 0;
    std::string matchPickerCurrentVideoId;
    std::wstring matchPickerQuery;
    bool matchPickerQueryFocused = false;
    bool matchPickerSearching = false;
    std::wstring matchPickerError;
    std::vector<MatchPickerChoice> matchPickerChoices;
    std::string requestMatchPickerSelectVideoId;
    std::wstring requestMatchPickerSelectTitle;
    std::wstring requestMatchPickerSelectChannel;

    // Wave 1B: Import/Export dialog & actions (D3-09, D3-10, D3-12, D3-13)
    bool requestImportSpotifyZip = false;
    bool requestImportSpotifyHistory = false;
    bool requestImportPlaylistFile = false;
    bool requestExportPlaylist = false;
    std::string requestExportSource; // "playlist" | "liked" | "album" | "queue"
    std::wstring importDialogTitle;
    std::wstring importDialogSummary;
    std::wstring importDialogDetail;
    double importDialogProgress = 0.0;
    bool importDialogBusy = false;
    bool importDialogError = false;
    bool requestImportDialogCancel = false;
    bool requestDownloadAlbumAll = false;
    bool requestDownloadPlaylistAll = false;
    bool requestDownloadLikedAll = false;
    bool requestDownloadTrack = false;
    bool requestRemoveDownload = false;
    bool requestRevealDownload = false;
    std::string requestDownloadTrackId;
    std::string requestDownloadVideoId;
    std::wstring requestDownloadTitle;
    std::wstring requestDownloadArtist;
    std::wstring requestDownloadAlbum;
    int64_t requestDownloadDurationMs = 0;
    std::wstring requestDownloadLocalPath;

    // Wave 1B: Internal Drag & Drop state (D3-15)
    bool trackDragActive = false;
    std::wstring trackDragLabel;
    float trackDragX = 0.0f;
    float trackDragY = 0.0f;
    std::vector<PlaylistTrackRowState> trackDragRows;
    std::string trackDragHoverTargetId; // playlist id, "liked", or "queue"
    bool requestDropTracksOnTarget = false;
    std::string requestDropTargetId;

    // Wave 1B: Track Context Menu dispatch requests (D10-01)
    std::string requestMenuAddPlaylistId;
    bool requestMenuCreatePlaylistAndAdd = false;
    PlaylistTrackRowState requestMenuTrack;
    std::vector<PlaylistTrackRowState> requestMenuTracks;
    bool requestMenuPlayNext = false;
    bool requestMenuAddToQueue = false;
    bool requestMenuToggleLike = false;
    bool requestMenuGoToArtist = false;
    bool requestMenuGoToAlbum = false;
    bool requestMenuStartRadio = false;
    bool requestMenuOpenMatchPicker = false;
    bool requestMenuCopyLink = false;
    bool requestMenuExportTrack = false;

    // Wave 1C: LibriVox Audiobooks Suite (D7-11, D1-07, D2-13)
    enum class AudiobooksTab { Discover, Search, YourBooks };
    struct AudiobookCardUi {
        std::string id;
        std::wstring title;
        std::wstring author;
        std::wstring language;
        std::wstring coverUrl;
        int64_t totalMs = 0;
        double progress = 0.0;
        bool saved = false;
    };
    struct AudiobookChapterUi {
        int number = 0;
        std::wstring title;
        std::string url;
        int64_t durationMs = 0;
        std::wstring readers;
        bool played = false;
        bool current = false;
    };
    AudiobooksTab audiobooksTab = AudiobooksTab::Discover;
    std::string audiobooksGenre = "All";
    std::wstring audiobooksSearchQuery;
    bool audiobooksLoading = false;
    bool audiobooksLoaded = false;
    std::wstring audiobooksStatus;
    std::vector<AudiobookCardUi> audiobookDiscover;
    std::vector<AudiobookCardUi> audiobookSearchResults;
    std::vector<AudiobookCardUi> audiobookSaved;
    std::string selectedAudiobookId;
    std::wstring audiobookDetailTitle;
    std::wstring audiobookDetailAuthor;
    std::wstring audiobookDetailReaders;
    std::wstring audiobookDetailLanguage;
    std::wstring audiobookDetailYear;
    std::wstring audiobookDetailDescription;
    std::wstring audiobookDetailCover;
    int64_t audiobookDetailTotalMs = 0;
    int audiobookDetailResumeChapter = 0;
    int64_t audiobookDetailResumeMs = 0;
    bool audiobookDetailSaved = false;
    bool audiobookDetailLoading = false;
    std::vector<AudiobookChapterUi> audiobookDetailChapters;
    bool playbackIsAudiobook = false;
    std::string activeAudiobookId;
    int activeAudiobookChapter = 0;
    bool requestAudiobooksBrowse = false;
    bool requestAudiobooksSearch = false;
    std::string requestOpenAudiobookId;
    int requestPlayAudiobookChapter = -1;
    bool requestToggleSaveAudiobook = false;
    int requestDownloadAudiobookChapter = -1;
    bool requestDownloadAudiobookAll = false;

    // Wave 1C: In-App Audio Tag & Cover Art Editor (D7-27)
    struct TagEditorState {
        std::vector<std::wstring> filePaths;
        bool batch = false;
        std::string formatLabel;
        std::wstring title;
        std::wstring artist;
        std::wstring album;
        std::wstring albumArtist;
        std::wstring track;
        std::wstring disc;
        std::wstring year;
        std::wstring genre;
        std::wstring comment;
        std::wstring coverPreviewPath;
        bool coverChanged = false;
        bool coverRemoved = false;
        std::vector<uint8_t> coverBytes;
        std::string coverMime;
        std::wstring status;
        bool busy = false;
        bool error = false;
    };
    TagEditorState tagEditor;
    bool requestOpenTagEditor = false;
    std::vector<std::wstring> requestTagEditorPaths;
    bool requestTagEditorPickCover = false;
    bool requestTagEditorRemoveCover = false;
    bool requestTagEditorSave = false;

    // Wave 2A: Shell chrome, Private Session, Audio Codec Badge, Crossfeed, Preview & Context Menus
    bool privateSessionActive = false;
    std::wstring privateSessionLabel;
    bool requestTogglePrivateSession = false;
    std::wstring audioBadgeText;
    std::string audioSourceLabel;
    int audioBitrateKbps = 0;
    std::string crossfeedPreset = "off";
    bool requestTogglePreview = false;
    bool previewActive = false;
    std::string previewTrackId;
    std::wstring trackSwapPrevTitle;
    std::wstring trackSwapPrevCover;
    uint64_t trackSwapStartMs = 0;
    std::string lastDisplayedTrackKey;
    std::vector<std::pair<std::string, std::wstring>> sidebarSmartLists;
    std::string activePlaylistContextId;
    bool requestSidebarPlaylistMenuAction = false;
    std::string requestSidebarPlaylistAction;
    std::string requestSidebarPlaylistId;
    bool requestQueueMoveToTop = false;
    int requestQueueMoveToTopIndex = -1;
    bool requestCardMenuAction = false;
    std::string requestCardAction;
    std::string requestCardId;
    std::string requestCardKind;
    std::wstring requestCardTitle;
    std::wstring requestCardSubtitle;
    std::wstring requestCardCover;
    std::wstring requestCardLocalPath;
    int64_t requestCardDurationMs = 0;
    bool requestMenuPreview = false;
    // QA automation flags to open live menus for lossless screenshot verification
    bool qaOpenCatalogMenu = false;
    bool qaOpenSidebarPlusMenu = false;
    bool qaOpenCardMenu = false;
    bool qaOpenQueueMenu = false;
    bool qaOpenSidebarPlaylistMenu = false;

    // Wave 2B: Discovery, Home Pins/Customize, Daylist, Autocomplete, TasteModel, Blacklist,
    //          SmartLists, Smart Reorder Preview/Undo, Smart Shuffle/Enhance, Artist/Album completeness.
    struct HomePinUi {
        std::string kind;
        std::string id;
        std::wstring title;
        std::wstring subtitle;
        std::wstring cover;
    };
    std::vector<HomePinUi> homePins;
    std::vector<std::string> homeShelfOrder{"pins", "coming-soon", "recent", "discover", "playlists", "daylist"};
    std::vector<std::string> homeHiddenShelves;
    bool homeCustomizeOpen = false;
    bool requestTogglePin = false;
    HomePinUi requestPinTarget;
    bool requestHomeLayoutSave = false;

    std::wstring daylistTitle;
    std::wstring daylistSubtitle;
    std::vector<PlaylistTrackRowState> daylistTracks;
    bool requestPlayDaylist = false;
    bool requestSaveDaylistPlaylist = false;

    std::vector<std::wstring> searchAutocompleteItems;
    int searchAutocompleteIndex = -1;
    bool requestMenuWhyPicked = false;
    bool requestMenuBlockTrack = false;
    bool requestMenuBlockArtist = false;
    bool requestMenuSnoozeTrack = false;
    std::vector<std::pair<std::string, std::wstring>> blacklistTracks;
    std::vector<std::pair<std::string, std::wstring>> blacklistArtists;
    bool requestRemoveBlacklistTrack = false;
    std::string requestRemoveBlacklistId;
    std::wstring requestRemoveBlacklistName;
    bool requestRemoveBlacklistArtist = false;
    bool smartShuffleActive = false;
    std::vector<std::string> enhancedPlaylistIds;
    bool requestToggleEnhancePlaylist = false;
    bool requestRemovePlaylistDuplicates = false;
    bool smartReorderPreviewOpen = false;
    std::wstring smartReorderSummary;
    std::vector<std::wstring> smartReorderBefore;
    std::vector<std::wstring> smartReorderAfter;
    std::vector<std::size_t> smartReorderProposedOrder;
    std::vector<PlaylistTrackRowState> smartReorderUndoBackup;
    std::string smartReorderUndoPlaylistId;
    bool requestOpenSmartReorder = false;
    bool requestApplySmartReorder = false;
    bool requestUndoSmartReorder = false;

    std::vector<ArtistReleaseUiState> artistAppearsOn;
    std::vector<ArtistReleaseUiState> artistUpcomingReleases;
    bool artistAppearsOnLoaded = false;
    bool artistDiscographySortAlpha = false;
    bool artistDiscographyViewAll = false;
    bool requestArtistAppearsOn = false;
    bool requestArtistStartRadio = false;
    bool requestArtistBlock = false;
    bool requestArtistShare = false;

    std::vector<std::string> savedAlbumIds;
    bool albumSaved = false;
    bool requestToggleSaveAlbum = false;
    bool requestAddAlbumToPlaylist = false;
    std::vector<PlaylistTrackRowState> urlImportPreviewTracks;

    // Wave 2C: Lyrics Translation, About the Song, Share/Lyrics Cards, Shazam Recognition,
    //          Podcast Chapters/Transcripts/SpeechDsp, Download Pause/Storage/Auto-Sync, World Map.
    bool lyricsTranslateEnabled = false;
    std::vector<std::wstring> lyricsTranslatedLines;
    std::wstring lyricsTranslateStatus;
    bool requestTranslateLyrics = false;

    bool songFactsLoading = false;
    std::wstring songFactsDescription;
    std::wstring songFactsMeta;
    std::vector<std::pair<std::wstring, std::wstring>> songFactsRelations;
    bool requestLoadSongFacts = false;

    int shareCardRatio = 0;  // 0=Square, 1=Story, 2=Wide
    int shareCardStyle = 0;  // 0=Gradient, 1=Blurred, 2=Dark, 3=Light
    bool shareCardCentered = false;
    std::size_t shareCardLyricStart = 0;
    std::size_t shareCardLyricCount = 3;
    std::wstring shareCardStatus;
    bool requestCopyShareCard = false;
    bool requestSaveShareCard = false;
    bool requestOpenShareCard = false;

    bool recognizeListening = false;
    bool recognizeUseMic = false;
    std::wstring recognizeStatus;
    std::wstring recognizeMatchTitle;
    std::wstring recognizeMatchArtist;
    std::wstring recognizeMatchAlbum;
    std::vector<std::pair<std::wstring, std::wstring>> recognizeHistory;
    bool requestStartRecognize = false;
    bool requestPlayRecognizedTrack = false;

    int64_t requestPodcastSkipDeltaMs = 0;
    int requestPodcastChapterDelta = 0;
    bool podcastShowSilenceTrim = false;
    bool podcastShowVoiceBoost = false;
    bool requestPodcastShowSpeechSave = false;
    std::vector<std::pair<int64_t, std::wstring>> podcastTranscriptCues;
    uint64_t pauseResumeDownloadId = 0;
    bool downloadsAllPaused = false;
    bool requestTogglePauseAllDownloads = false;
    struct StorageCategoryUi {
        std::string id;
        std::wstring label;
        std::wstring sizeText;
        uint64_t fileCount = 0;
    };
    std::vector<StorageCategoryUi> storageCategories;
    std::wstring storageTotalText;
    std::string requestClearStorageCategoryId;
    bool requestRefreshStorageUsage = false;
    bool autoSyncLikedSongs = false;
    uint64_t autoSyncStorageCapMb = 2048;
    bool requestAutoSyncSettingsChange = false;

    struct WorldMapCountryUi {
        std::string code;
        std::wstring name;
        int playCount = 0;
        float latDeg = 0.0f;
        float lonDeg = 0.0f;
        std::wstring topArtists;
    };
    std::vector<WorldMapCountryUi> worldMapCountries;
    std::string selectedWorldMapCountryCode;
    bool requestOpenWorldMapCountry = false;

    bool requestMenuShareLyricsCard = false;
    bool requestMenuTranslateLyrics = false;

    // Wave 2D: Social/Cast/Remote, Scrobbling/YTM/Discord, Custom Theme, i18n, Shortcuts, Partial P1 Closers.
    bool lastfmEnabled = false;
    std::wstring lastfmUser;
    std::wstring lastfmApiKeyInput;
    bool listenBrainzEnabled = false;
    std::wstring listenBrainzTokenInput;
    std::wstring scrobbleStatus;
    int scrobbleQueuedCount = 0;
    bool requestVerifyListenBrainz = false;
    bool requestScrobbleSettingsChange = false;

    bool ytmHistoryEnabled = false;
    bool ytmSyncEnabled = false;
    std::wstring ytmCookieInput;
    std::wstring ytmSyncStatus;
    std::wstring ytmPreviewSummary;
    bool requestYtmPreviewSync = false;
    bool requestYtmApplySync = false;
    bool requestYtmSettingsChange = false;

    bool youtubeMaxCookieEnabled = false;
    std::wstring maxCheckStatus;
    bool requestRunMaxCheck = false;

    bool discordEnabled = false;
    std::wstring discordAppIdInput;
    std::wstring discordStatus;
    bool requestDiscordSettingsChange = false;

    bool customThemeActive = false;
    std::wstring customThemeName = L"Custom Dark";
    std::wstring customThemeBg = L"#0F0D0B";
    std::wstring customThemeSurface = L"#161311";
    std::wstring customThemeAccent = L"#DDFF47";
    std::wstring customThemeText = L"#F3EDE4";
    std::wstring customThemeMuted = L"#A69E93";
    double customThemeContrastRatio = 17.5;
    bool customThemeContrastPasses = true;
    std::wstring customThemeStatus;
    bool requestSaveCustomTheme = false;
    bool requestExportCustomTheme = false;
    bool requestImportCustomTheme = false;

    std::string languageCode; // "" = System, "en", "tr", ..., "zh"
    bool languageRestartRequired = false;
    bool requestLanguageChange = false;

    std::string shortcutRebindActionId = "play-pause";
    bool shortcutRebindGlobal = false;
    bool shortcutRebindCapturing = false;
    std::wstring shortcutRebindStatus;
    bool requestShortcutRebindCycle = false;
    bool requestShortcutToggleGlobal = false;
    bool requestShortcutResetAll = false;

    std::string jamMediaKind = "music";
    float jamPlaybackSpeed = 1.0f;
    std::wstring jamMatchOverrideVideoId;
    bool requestJamGuestMatchOverride = false;

    bool blendPrivacyPreviewOpen = false;
    std::wstring blendPrivacyPreviewNote;
    std::vector<std::wstring> blendPrivacyTopTracks;
    std::vector<std::wstring> blendPrivacyTopArtists;
    bool requestBlendPreviewPrivacy = false;
    bool requestBlendConfirmConsent = false;

    std::wstring castGaplessNextTitle;
    std::wstring remotePairingCode;
    bool remoteWebPlayerEnabled = false;
    bool requestToggleRemoteWebPlayer = false;

    // Wave 3A: D9 Settings, i18n, Theme Studio & System Parity (18 items)
    std::string requestSettingsDeepLinkCard; // D9-01: e.g. "settings:storage"
    std::wstring jamName;                    // D9-09: Listen Together display name
    bool requestJamSettingsChange = false;
    std::string lyricsTranslateTo;           // D9-12: "" = off, or ISO code ("en".."zh")
    std::wstring accentSnapshotHex;
    bool accentDirty = false;
    bool requestAccentApply = false;
    bool requestAccentCancel = false;
    std::vector<std::wstring> savedCustomThemeNames; // D9-13: user themes in gallery
    int cornerRadiusPx = 2;                  // D9-16: 0..16 px + live DWM window corners
    std::wstring fontSearchQuery;            // D9-17: UI font picker filter
    bool seekWaveEnabled = true;             // D9-18: Wavy seek bar toggle
    int uiZoomPercent = 100;                 // D9-18: 80..150%
    bool micaBackdropEnabled = false;        // D9-18: Mica backdrop toggle
    bool trayIconMono = false;               // D9-19: Monochrome tray icon
    bool taskbarProgressEnabled = true;      // D9-19: Taskbar progress bar
    bool songNotificationsEnabled = false;   // D9-19: Song change toast notifications
    bool startWithWindows = false;           // D9-19: Windows startup registry toggle
    bool syncPaused = false;                 // D9-20: Pause background download sync
    bool syncRemoveDropped = false;          // D9-20: Remove dropped tracks on sync
    int syncCapGb = 0;                       // D9-20: Download sync cap in GB (0 = unlimited)
    bool bpmAnalysisEnabled = true;          // D9-21: Background BPM analysis toggle
    int bpmAnalyzedCount = 0;
    bool requestBpmSettingsChange = false;
    std::wstring storageSummaryText;         // D9-22: Storage & Cache card
    std::wstring imageCacheSizeText;
    std::wstring catalogCacheSizeText;
    std::wstring audioCacheSizeText;
    std::wstring crashReportsSummaryText;
    int audioCacheMb = 1024;
    bool requestClearImageCache = false;
    bool requestClearCatalogCache = false;
    bool requestClearAudioCache = false;
    bool requestOpenCrashReportsFolder = false;
    bool requestStorageSettingsChange = false;
    std::wstring remotePortInput = L"48484"; // D9-23: Phone Remote TCP port input
    std::wstring remotePortError;
    bool skipExplicitEnabled = false;        // D9-24: Skip explicit tracks
    std::wstring aiUserCorrectionsSummary;
    int mbKnownArtistsCount = 0;
    std::wstring blocklistSnoozeSummary;
    bool requestClearSnoozeAndBlacklist = false;
    std::wstring appVersionText = L"OmniTune v0.3.0 · Native Win32/Direct2D"; // D9-25
    float updateDownloadProgress = 0.0f;
    std::wstring lastUpdateCheckText = L"Never checked";
    bool requestOpenReleaseNotes = false;
    bool requestOpenUninstallDialog = false;

    // Wave 3B: D1 Global Shell, D2 Preview/Snooze/AI, D3 Library Sort/Filter, D4 Artist & Album Parity
    float systemCaptionWidthDip = 120.0f;    // D1-01: DWM/Windhawk caption width
    std::vector<float> routeBackScrolls;     // D1-02: per-entry scroll offset restore
    std::vector<float> routeForwardScrolls;
    bool connectWelcomeOpen = false;         // D1-04: First-run Open-Catalog Connect screen
    bool connectWelcomeDismissed = false;
    int legacySpotifyCleanedFiles = 0;
    float sidebarWidthAnim = 240.0f;         // D1-09: Animated rail morph (72..420)
    bool sidebarDropZoneActive = false;      // D1-09: Drag-onto-sidebar drop zone highlight
    bool requestHoldPreviewCard = false;     // D2-17: Press-and-hold 20s preview
    std::string requestHoldPreviewId;
    std::wstring requestHoldPreviewTitle;
    std::wstring requestHoldPreviewArtist;
    bool artistVerified = false;             // D4-02: Verified seal, followers, AI/blocked badges
    int64_t artistFollowers = 0;
    bool artistIsAi = false;
    bool artistIsBlocked = false;
    bool requestPlayArtistRelease = false;   // D4-05: Hover play on Latest Release card
    std::string requestPlayArtistReleaseId;
    bool artistTopTracksExpanded = false;    // D4-08: 5 collapsed -> 10 expanded toggle
    std::vector<ArtistReleaseUiState> artistFeaturingPlaylists; // D4-11: Playlists featuring artist
    bool artistBioExpanded = false;          // D4-12: Expandable About card
    std::vector<std::wstring> artistTopCities;
    std::vector<std::wstring> artistGenres;
    std::vector<std::pair<std::wstring, std::string>> artistExternalLinks;
    bool uninstallConfirmOpen = false;

    // Wave 3C-1: D10 Micro-UX, D5 Lyrics & LRCLIB Publish, D6 Audio/DSP Parity
    bool offlineBannerActive = false;        // D10-05: Persistent offline / connectivity banner
    bool sessionExpiredBanner = false;       // D10-05: Session-expired banner
    std::wstring offlineBannerMessage;
    bool requestRetryConnection = false;
    std::wstring lyricsPickerQuery;          // D5-03: Manual lyric search inside Wrong lyrics? picker
    bool requestLyricsPickerManualSearch = false;
    bool requestLyricsPickerImportLrc = false;
    std::wstring lrclibPublishStatus;        // D5-04: LRCLIB PoW publish status
    bool requestLrclibPublish = false;
    bool audioExclusiveActive = false;       // D6-13: Live WASAPI Exclusive status readout
    uint32_t audioSampleRateHz = 48000;
    uint16_t audioBitDepth = 24;
    std::wstring audioFallbackReason;
    bool outputDeviceMenuOpen = false;
    bool eqPresetMenuOpen = false;           // D6-07: 15-preset EQ dropdown menu
    uint64_t speechDspTotalSavedMs = 0;      // D6-15: Cumulative SilenceTrimmer saved time
    bool autoEqBrowserOpen = false;          // D6-12: Dedicated AutoEq catalog browser panel
    std::string autoEqFormFactorFilter = "All"; // All | Over-ear | In-ear | Earbud
    int autoEqFilterCount = 0;
    float autoEqPreampDb = 0.0f;

    // Wave 3C-2: Final D7 & D8 parity (Radio dynamic tags, Original stream downloads, Shared queue attribution)
    std::vector<std::pair<std::string, int>> radioDynamicTags; // D7-13: Dynamic radio-browser.info tags
    std::string radioSelectedTag;
    bool downloadPreserveOriginal = true;                      // D7-21: 0.18.0 original stream preservation default
    std::vector<std::tuple<std::string, std::wstring, uint64_t>> jamQueueAttributions; // D8-03: trackId, addedBy, seq

    // Wave 4B: QueueSwitcher menu actions & ScrobbleImport live API triggers
    bool requestMoveUpcomingToNewQueue = false;
    bool requestRenameQueue = false;
    std::wstring renameQueueDraft;
    bool requestCommitRenameQueue = false;
    int requestDeleteQueueIndex = -1;
    std::wstring uninstallCommandText;
    bool requestConfirmUninstall = false;
    std::string pendingAutoPlayAlbumId;
    std::wstring scrobbleApiUsernameInput;
    bool requestImportLastfmApi = false;
    bool requestImportListenBrainzApi = false;

    RetainedSessionSlot retained;
};

enum class ShellInputKind { PointerDown, PointerUp, PointerMove, PointerLeave, Wheel, Character, Key };
enum class ShellKey { Other, Search, Like, Undo, Enter, Escape, Tab, Up, Down, Left, Right, PageUp, PageDown, Home, End };
enum class MiniPlayerAction { None, TogglePlayback, ToggleLike, Close, Seek };

struct MiniPlayerSize {
    int widthDip = 380;
    int heightDip = 56;
};

struct ShellInput {
    ShellInputKind kind = ShellInputKind::Key;
    float x = 0.0f;
    float y = 0.0f;
    wchar_t character = 0;
    ShellKey key = ShellKey::Other;
    bool shiftPressed = false;
    int wheelDelta = 0;
    bool controlPressed = false;
    UINT virtualKey = 0;          // WM_KEYDOWN / WM_SYSKEYDOWN virtual-key code
    bool altPressed = false;
    bool repeat = false;
    int mouseButton = 0;          // 0 left, 1 right, 2 middle
};

Route routeFromName(std::string_view name, bool* recognized = nullptr);
ScrollSurface pageScrollSurface(const ShellState& state, Route route);
std::string_view routeName(Route route);
std::vector<std::size_t> libraryHistoryOrder(const ShellState& state);
std::vector<std::size_t> visibleSearchIndices(const ShellState& state);
std::vector<std::size_t> visibleLikedTrackIndices(const ShellState& state);
bool isTrackSnoozed(const ShellState& state, std::string_view trackId);
bool isSupportCardVisible(const ShellState& state);
std::optional<int> parseProxyPort(std::wstring_view text);
std::wstring formatSavedTimeLabel(int64_t savedMs);
bool scrollSettingsToCard(ShellState& state, std::string_view card);
void mountShellWindow(Window& window, ShellState& state,
                      const ShellState* (*transitionSource)(void*) = nullptr, void* transitionUser = nullptr);
void syncShellWindow(Window& window, ShellState& state);
Window* shellUiWindow(ShellState& state);
bool shellOverlayOpen(const ShellState& state, ShellOverlayId overlay);
void openShellOverlay(ShellState& state, ShellOverlayId overlay);
void closeShellOverlay(ShellState& state, ShellOverlayId overlay);
void toggleShellOverlay(ShellState& state, ShellOverlayId overlay);
bool handleInput(ShellState& state, const ShellInput& input);
void setShellWindow(ot::gfx::Window* window);
ot::gfx::Window* shellWindow();
void releaseShellResources();
ot::gfx::Rect albumCoverRectForWindow(const ShellState& state);
std::string dropTargetAtWindowPoint(const ShellState& state, float x, float y);
void triggerHeartPop(bool liked, bool inPlayerBar);
void beginShellPageTransition(bool hasOutgoing, Route fromRoute, Route toRoute, bool isBack,
                              bool isForwardHistory, const ShellState& state,
                              std::optional<ot::gfx::Rect> outgoingSlot = std::nullopt);
void advanceScrollAnimationsForFrame(ShellState& state);
void setRetainedToastHost(Window* host);
void pushToast(ShellState& state, ToastKind kind, std::wstring message, int64_t nowMs, int64_t durationMs = 3'500);
bool scrollAnimationActive(const ShellState& state);
bool advanceScrollAnimations(ShellState& state, float deltaSeconds);

void paint(ot::gfx::Renderer& renderer, ShellState& state, const ShellState* transitionFrom = nullptr);
void paintMiniPlayer(ot::gfx::Renderer& renderer, const ShellState& state);
void paintVideoWindow(ot::gfx::Renderer& renderer, const ShellState& state);
MiniPlayerSize miniPlayerSize(std::string_view mode);
MiniPlayerAction miniPlayerActionAt(float x, float y, std::string_view mode = "strip",
                                      float width = 288.0f, float height = 288.0f);
bool adjustMiniPlayerVolume(ShellState& state, int wheelDelta);

// Wave 2A: Reusable context-menu builders (single source of truth for UI + wave2a_test).
struct MenuItem;
struct CardMenuTarget {
    std::string id;
    std::string kind; // "song", "video", "album", "artist", "playlist"
    std::wstring title;
    std::wstring subtitle;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;
    bool playable = true;
};
std::vector<MenuItem> buildCatalogMenuItems(ShellState& state);
std::vector<MenuItem> buildSidebarPlusMenuItems(ShellState& state);
std::vector<MenuItem> buildSidebarPlaylistMenuItems(ShellState& state, std::size_t index);
std::vector<MenuItem> buildQueueItemMenuItems(ShellState& state, int index);
std::vector<MenuItem> buildCardContextMenuItems(ShellState& state, const CardMenuTarget& target);
std::vector<MenuItem> buildQualityMenuItems(ShellState& state);
void openCardContextMenu(ShellState& state, float x, float y, const CardMenuTarget& target);
void openHomeCustomizeMenu(ShellState& state);
ot::gfx::Rect playerBarCodecRect(const ShellState& state);

} // namespace ot::ui
