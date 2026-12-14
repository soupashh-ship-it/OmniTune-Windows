// Application shell: frameless title bar, sidebar navigation, content area and now-playing bar. Pages are drawn by
// the shell for now; each route is a separate painter so the real page widgets can replace them one at a time.
#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"
#include "core/RuleLists.h"
#include "lyrics/LyricsLanguage.h"
#include "lyrics/LyricsLrc.h"
#include "lyrics/LyricsProvider.h"
#include "remote/RemoteState.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::ui {

enum class Route {
    Home,
    Search,
    Library,
    YearReview,
    Artist,
    TrackInfo,
    SmartLists,
    StationMix,
    LikedSongs,
    Playlists,
    Downloads,
    Settings,
    NowPlaying,
    Equalizer,
    ThemeStudio,
    SyncStudio,
    Podcasts,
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

    friend bool operator==(const DownloadRowState&, const DownloadRowState&) = default;
};

enum class SearchFilterMode { YouTubeSongs, YouTubeAlbums, YouTubeArtists, YouTubePlaylists, MusicBrainz, Lyrics };

enum class LibraryTab { History, Tracks, Albums, Artists };

enum class TrackSortColumn { None, Title, Album, Added, Year, Plays, Bpm, Key, Duration };

enum class BpmPresetFilter { All, Calm, Walk, Upbeat, Run };

struct HomeShelfCard {
    std::string id;
    std::string browseId;
    std::string kind; // "song", "video", "album", "artist", "playlist"
    std::wstring title;
    std::wstring subtitle;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;

    bool isLocal() const { return !localPath.empty(); }

    friend bool operator==(const HomeShelfCard&, const HomeShelfCard&) = default;
};

struct HomeShelfState {
    std::wstring title;
    std::vector<HomeShelfCard> items;

    friend bool operator==(const HomeShelfState&, const HomeShelfState&) = default;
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
    std::string kind = "song"; // song, video, album, artist, playlist, musicbrainz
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

enum class LibrarySortMode { Recent, Track, Artist };
enum class LibraryViewMode { List, Grid };

struct LibraryPreferences {
    LibrarySortMode sort = LibrarySortMode::Recent;
    LibraryViewMode view = LibraryViewMode::List;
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

struct ArtistTrackUiState {
    std::string id;
    std::string videoId;
    std::wstring title;
    std::wstring album;
    int64_t durationMs = 0;
};

struct ArtistReleaseUiState {
    std::wstring title;
    std::wstring year;
    std::wstring cover;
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
};

enum class CommandPaletteEntryKind { Route, LibraryTrack, Video };
enum class CommandPaletteFocus { Query, Results };

struct CommandPaletteEntry {
    CommandPaletteEntryKind kind = CommandPaletteEntryKind::Route;
    Route route = Route::Home;
    std::wstring title;
    std::wstring detail;
    std::wstring artist;
    std::string videoId;
    int64_t durationMs = 0;
};

struct PlaybackChapterState {
    int64_t startMs = 0;
    std::wstring title;
};

struct CoverBackdropPoint {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 0.0f;
    float opacity = 0.0f;
};

enum class ToastKind { Info, Success, Error };

struct ToastState {
    uint64_t id = 0;
    ToastKind kind = ToastKind::Info;
    std::wstring message;
    int64_t createdAtMs = 0;
    int64_t expiresAtMs = 0;
};

enum class ScrollSurface : std::size_t {
    Search,
    Library,
    LikedSongs,
    Playlists,
    PlaylistTracks,
    Downloads,
    Settings,
    Home,
    Queue,
    Podcasts,
    Social,
    Count
};

struct ScrollState {
    float offset = 0.0f;
    float targetOffset = 0.0f;
    float velocity = 0.0f;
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
    std::wstring commandPaletteQuery;
    std::wstring libraryHighlightTrack;
    std::wstring searchError;
    std::wstring nowPlayingTitle;
    std::wstring nowPlayingArtist;
    std::string currentTrackId;
    std::string currentTrackPath;
    bool currentTrackLiked = false;
    bool requestToggleLike = false;
    bool requestLikeFromPlayerBar = false;
    int heartPopTick = 0;
    bool heartPopInPlayerBar = false;
    std::wstring playbackError;
    std::wstring requestPlaybackPath;
    std::wstring requestPlaybackTitle;
    std::wstring requestPlaybackArtist;
    int64_t requestPlaybackDurationMs = 0;
    std::wstring youtubeUrl;
    std::wstring downloadInputError;
    std::vector<DownloadRowState> downloads;
    std::vector<SearchResultRowState> searchResults;
    std::vector<LibraryHistoryRowState> libraryHistory;
    std::vector<YearReviewSlideState> yearReviewSlides;
    std::vector<PlaylistTrackRowState> yearReviewTracks;
    std::vector<ArtistTrackUiState> artistTopTracks;
    std::vector<ArtistReleaseUiState> artistAlbums;
    std::vector<ArtistReleaseUiState> artistSingles;
    std::vector<std::wstring> artistSimilar;
    std::vector<std::wstring> artistEvents;
    std::vector<ProfilePlaylistUiState> profilePlaylists;
    std::vector<TrackCreditUiState> trackCredits;
    std::vector<GeniusFactUiState> geniusFacts;
    std::vector<ot::core::SmartRuleList> smartRuleLists;
    std::vector<ot::core::RuleTrack> smartListResults;
    std::vector<StationMixRowUiState> stationMixRecordings;
    std::vector<LikedTrackRowState> likedTracks;
    std::vector<LocalPlaylistRowState> localPlaylists;
    std::vector<CommandPaletteEntry> commandPaletteRecents;
    std::vector<PlaybackChapterState> playbackChapters;
    std::vector<ToastState> toasts;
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
    std::wstring downloadsDirectory;
    std::wstring spotifyAccountName;
    std::wstring spotifyLoginError;
    std::wstring uiFont;
    std::string themeDark = "dark";
    std::string themeLight = "light";
    std::string fixedAccent = "#E8E8EB";
    std::string activeSpotifyAccountId;
    std::string requestSpotifySwitchAccountId;
    LibrarySortMode librarySortMode = LibrarySortMode::Recent;
    LibraryViewMode libraryViewMode = LibraryViewMode::List;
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
    bool requestStationMixQueue = false;
    bool requestAnalyseNow = false;
    int smartListSelectedIndex = -1;
    int smartListRemoveRuleIndex = -1;
    bool smartListNameFocused = false;
    bool smartListValueFocused = false;
    bool stationMixArtistFocused = false;
    bool stationMixTagsFocused = false;
    bool smartListAnyGroup = false;
    std::wstring smartListNameInput;
    std::wstring smartListValueInput;
    std::string smartListField = "plays";
    std::string smartListOperator = "gt";
    std::wstring smartListStatus;
    std::wstring stationMixArtist;
    std::wstring stationMixTags;
    int stationMixDiscovery = 50;
    bool stationMixLoading = false;
    std::wstring stationMixStatus;
    int analyseNowCompleted = 0;
    int analyseNowTotal = 0;
    bool analyseNowBusy = false;
    bool analyseNowCancel = false;
    std::wstring analyseNowStatus;
    std::string requestOpenProfilePlaylistId;
    std::string requestOpenArtistId;
    std::wstring requestOpenArtistName;
    std::string artistId;
    std::wstring artistName;
    std::wstring artistBio;
    std::wstring artistCountry;
    std::wstring artistImage;
    std::wstring artistStatus;
    Route artistBackRoute = Route::Search;
    bool artistLoading = false;
    int64_t artistMonthlyListeners = 0;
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
    std::wstring trackInfoProvider;
    std::wstring trackInfoStatus;
    bool requestYearReviewPrevious = false;
    bool requestYearReviewNext = false;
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
    bool commandPaletteOpen = false;
    CommandPaletteFocus commandPaletteFocus = CommandPaletteFocus::Query;
    bool searchInProgress = false;
    bool youtubeUrlFocused = false;
    bool requestAddDownload = false;
    bool requestYouTubeDownload = false;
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
    int themeMode = 0;
    int accentMode = 0;
    bool sponsorBlockEnabled = true;
    bool requestDownloadSettingsChange = false;
    bool exclusiveAudio = false;
    bool requestAudioSettingsChange = false;
    bool requestChooseDownloadsDirectory = false;
    bool requestMiniPlayer = false;
    bool requestThemeChange = false;
    bool grainEnabled = true;
    bool reduceMotion = false;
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
    bool autoEqSearching = false;
    bool autoEqProfileLoading = false;
    bool requestAutoEqSearch = false;
    bool playbackActive = false;
    bool playbackPlaying = false;
    bool coverAccentAvailable = false;
    bool seekFocused = false;
    bool seekFocusedInPlayerBar = false;
    bool seekHoverActive = false;
    bool seekHoverInPlayerBar = false;
    float seekHoverX = 0.0f;
    std::wstring seekHoverChapter;
    bool requestTogglePlayback = false;
    bool requestStopPlayback = false;
    uint64_t cancelDownloadId = 0;
    int windowWidth = 1280;
    int windowHeight = 800;
    int commandPaletteSelection = 0;
    int autoEqSelection = 0;
    int keyboardFocusIndex = -1;
    bool keyboardFocusActive = false;
    bool scrollThumbDragging = false;
    ScrollSurface scrollDragSurface = ScrollSurface::Search;
    float scrollDragGrabOffset = 0.0f;
    uint64_t nextToastId = 1;
    uint64_t animationTimeMs = 0;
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
    std::size_t selectedPlaylistTrack = 0;
    bool playlistStoreReady = true;
    bool playlistNameFocused = false;
    bool playlistDescriptionFocused = false;
    bool playlistImportUrlFocused = false;
    bool playlistImportBusy = false;
    bool playlistUndoAvailable = false;
    bool playlistTrackPressActive = false;
    bool playlistTrackDragging = false;
    float playlistDragStartX = 0.0f;
    float playlistDragStartY = 0.0f;
    float playlistDragX = 0.0f;
    float playlistDragY = 0.0f;
    std::size_t playlistDragSource = 0;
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
    bool videoPickerOpen = false;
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
    std::vector<HomeShelfState> homeShelves;
    std::string requestOpenShelfCardId;
    std::string requestOpenShelfCardBrowseId;
    std::string requestOpenShelfCardKind;
    SearchFilterMode searchFilter = SearchFilterMode::YouTubeSongs;
    bool requestSearchRefresh = false;
    bool requestSearchMore = false;
    bool searchHasMore = false;
    bool searchLoadingMore = false;
    std::string searchContinuation;
    std::string requestOpenSearchArtistId;
    std::string requestOpenSearchBrowseId;
    LibraryTab libraryTab = LibraryTab::History;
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
    bool lyricsFullscreenOpen = false;
    int lyricsFullscreenScrollOffset = 0;
    bool lyricsPickerOpen = false;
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
    bool remoteQrModalOpen = false;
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
    bool castPickerOpen = false;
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
};

Route routeFromName(std::string_view name, bool* recognized = nullptr);
std::string_view routeName(Route route);
std::vector<std::size_t> libraryHistoryOrder(const ShellState& state);
std::vector<std::size_t> visibleSearchIndices(const ShellState& state);
std::vector<std::size_t> visibleLikedTrackIndices(const ShellState& state);
bool isTrackSnoozed(const ShellState& state, std::string_view trackId);
bool isSupportCardVisible(const ShellState& state);
std::optional<int> parseProxyPort(std::wstring_view text);
std::wstring formatSavedTimeLabel(int64_t savedMs);
bool scrollSettingsToCard(ShellState& state, std::string_view card);
bool handleInput(ShellState& state, const ShellInput& input);
void pushToast(ShellState& state, ToastKind kind, std::wstring message, int64_t nowMs, int64_t durationMs = 3'500);
bool expireToasts(ShellState& state, int64_t nowMs);
float searchShimmerPhase(uint64_t timeMs);
bool advanceHeartPop(ShellState& state);
bool scrollAnimationActive(const ShellState& state);
bool advanceScrollAnimations(ShellState& state, float deltaSeconds);
std::array<CoverBackdropPoint, 48> coverBackdropPoints(const ot::gfx::Rect& bounds, uint64_t timeMs);

void paint(ot::gfx::Renderer& renderer, const ShellState& state);
void paintMiniPlayer(ot::gfx::Renderer& renderer, const ShellState& state);
void paintVideoWindow(ot::gfx::Renderer& renderer, const ShellState& state);
MiniPlayerSize miniPlayerSize(std::string_view mode);
MiniPlayerAction miniPlayerActionAt(float x, float y, std::string_view mode = "strip");
bool adjustMiniPlayerVolume(ShellState& state, int wheelDelta);

} // namespace ot::ui
