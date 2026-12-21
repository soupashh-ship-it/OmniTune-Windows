add_library(ot_core STATIC
    AppPaths.cpp
    Audiobooks.cpp
    AutoSmartLists.cpp
    BlacklistStore.cpp
    ContentFilter.cpp
    CrashHandler.cpp
    CustomTheme.cpp
    Daylist.cpp
    DiscordRpc.cpp
    Fuzzy.cpp
    HistoryPaging.cpp
    HistoryStore.cpp
    HomeLayout.cpp
    LikedTracksStore.cpp
    LocalPlaylistStore.cpp
    PlaylistLink.cpp
    NetworkAdapters.cpp
    NetworkWatch.cpp
    PodcastChapters.cpp
    PodcastStore.cpp
    QueueStore.cpp
    RuleLists.cpp
    Http.cpp
    I18n.cpp
    Log.cpp
    MatchOverrides.cpp
    PlaylistIO.cpp
    PrivateSession.cpp
    Resources.cpp
    SafeZip.cpp
    ScrobbleImport.cpp
    Scrobbler.cpp
    Secret.cpp
    Settings.cpp
    SettingsHelpers.cpp
    SetupLogic.cpp
    ShareCard.cpp
    SingleInstance.cpp
    SmartShuffleLogic.cpp
    SnoozeStore.cpp
    Socks5Bridge.cpp
    SongRecognizer.cpp
    SponsorBlock.cpp
    SpotifyExport.cpp
    StorageSync.cpp
    TasteModel.cpp
    TrackColumns.cpp
    Util.cpp
    Wave3BHelpers.cpp
    Wave3CHelpers.cpp
    Wave3C2Helpers.cpp
    WorldMap.cpp
    YtmSync.cpp
)
target_link_libraries(ot_core PUBLIC ot_options
    PRIVATE crypt32    # DPAPI
            dbghelp    # MiniDumpWriteDump
            winhttp    # proxy-aware HTTP
            ws2_32 iphlpapi   # PublicHostGuard address checks + DNS
            shell32 ole32 bcrypt   # SHGetKnownFolderPath, SHA-256 local track IDs
            d2d1 dwrite windowscodecs   # ShareCard offscreen WIC/D2D PNG renderer
            ot_miniz)              # deflate decoder for compressed analytics exports
