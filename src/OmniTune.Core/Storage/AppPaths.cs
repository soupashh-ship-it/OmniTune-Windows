using System;
using System.IO;

namespace OmniTune.Core.Storage;

public static class AppPaths
{
    public static string BaseDir { get; } = ResolveBaseDir();

    private static string ResolveBaseDir()
    {
        var env = Environment.GetEnvironmentVariable("OMNITUNE_DATA_DIR");
        if (!string.IsNullOrWhiteSpace(env))
            return env;

        var portable = Path.Combine(AppContext.BaseDirectory, "portable.txt");
        if (File.Exists(portable))
            return Path.Combine(AppContext.BaseDirectory, "data");

        return Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "OmniTune");
    }

    public static string AssetsDir => Path.Combine(AppContext.BaseDirectory, "assets");
    public static string SettingsFile => Path.Combine(BaseDir, "settings.json");
    public static string CacheDir => Path.Combine(BaseDir, "cache");
    public static string AudioCacheDir => Path.Combine(CacheDir, "audio");
    public static string ImageCacheDir => Path.Combine(CacheDir, "images");
    public static string YtMusicCacheDir => Path.Combine(CacheDir, "ytmusic");
    public static string LogsDir => Path.Combine(BaseDir, "logs");
    public static string CrashesDir => Path.Combine(BaseDir, "crashes");
    public static string ThemesDir => Path.Combine(BaseDir, "themes");
    public static string PlaylistsDir => Path.Combine(BaseDir, "playlists");
    public static string PodcastsDir => Path.Combine(BaseDir, "podcasts");
    public static string PodcastCacheDir => Path.Combine(CacheDir, "podcasts");
    public static string AccountsDir => Path.Combine(BaseDir, "accounts");
    public static string SyncRulesFile => Path.Combine(BaseDir, "sync.json");
    public static string RadioStateFile => Path.Combine(BaseDir, "radio.json");
    public static string PodcastsStateFile => Path.Combine(PodcastsDir, "podcasts.json");
    public static string HistoryFile => Path.Combine(BaseDir, "history.json");
    public static string LibraryFile => Path.Combine(BaseDir, "library.json");
    public static string QueuesFile => Path.Combine(BaseDir, "queues.json");
    public static string MatchesFile => Path.Combine(BaseDir, "matches.json");
    public static string SpotifyHashesFile => Path.Combine(CacheDir, "spotify_hashes.json");
    public static string LyricsCacheDir => Path.Combine(CacheDir, "lyrics");
    public static string LyricsTranslationsDir => Path.Combine(CacheDir, "lyrics-translations");
    public static string LyricsRomanizationsDir => Path.Combine(CacheDir, "lyrics-romanizations");
    public static string LyricsFilesDir => Path.Combine(BaseDir, "lyrics");
    public static string LyricsOffsetsFile => Path.Combine(BaseDir, "lyrics-offsets.json");
    public static string AltSourceHealthFile => Path.Combine(CacheDir, "altsource-health.json");
    public static string SponsorBlockCacheFile => Path.Combine(CacheDir, "sponsorblock.json");
    public static string RecentSearchesFile => Path.Combine(BaseDir, "recent_searches.json");
    public static string BlacklistFile => Path.Combine(BaseDir, "blacklist.json");
    public static string SnoozeFile => Path.Combine(BaseDir, "snooze.json");
    public static string RuleListsFile => Path.Combine(BaseDir, "rulelists.json");
    public static string HomeLayoutFile => Path.Combine(BaseDir, "homelayout.json");
    public static string BpmCacheFile => Path.Combine(BaseDir, "bpm_key_cache.json");
    public static string BpmStoreFile => Path.Combine(BaseDir, "bpm.json");
    public static string AutoEqStoreFile => Path.Combine(BaseDir, "autoeq.json");
    public static string AutoEqCacheDir => Path.Combine(CacheDir, "autoeq");
    public static string OfficialVideosCacheFile => Path.Combine(CacheDir, "officialvideos.json");
    public static string CreditsCacheDir => Path.Combine(CacheDir, "credits");
    public static string SongInfoCacheDir => Path.Combine(CacheDir, "songinfo");
    public static string ArtistEventsCacheFile => Path.Combine(CacheDir, "artist-events.json");
    public static string ArtistGenresFile => Path.Combine(CacheDir, "artist-genres.json");
    public static string PlaylistCoversDir => Path.Combine(BaseDir, "playlist-covers");
    public static string StationsFile => Path.Combine(BaseDir, "stations.json");
    public static string SmartListsFile => Path.Combine(BaseDir, "smart-lists.json");
    public static string RuleSourcesIndexFile => Path.Combine(BaseDir, "rule-sources.json");
    public static string RuleSourcesCacheDir => Path.Combine(BaseDir, "rule-sources");

    public static string? ActiveAccountId { get; set; }

    public static string AccountFile(string? accountId, string fileName)
    {
        if (string.IsNullOrWhiteSpace(accountId)) return Path.Combine(BaseDir, fileName);
        var safe = new string(accountId.Select(c => char.IsLetterOrDigit(c) || c == '_' || c == '-' ? c : '_').ToArray());
        var dir = Path.Combine(AccountsDir, safe);
        Directory.CreateDirectory(dir);
        return Path.Combine(dir, fileName);
    }

    public static string SpotifyAccountFile(string accountId) => AccountFile(accountId, "spotify.dat");
    public static string ActiveHistoryFile => AccountFile(ActiveAccountId, "history.json");
    public static string ActiveBlacklistFile => AccountFile(ActiveAccountId, "blacklist.json");
    public static string ActiveSnoozeFile => AccountFile(ActiveAccountId, "snooze.json");
    public static string ActiveHomeLayoutFile => AccountFile(ActiveAccountId, "homelayout.json");
    public static string ActiveNewReleasesFile => AccountFile(ActiveAccountId, "new-releases.json");
    public static string ActiveImportedSpotifyHistoryFile => AccountFile(ActiveAccountId, "history-imported.json");
    public static string ActiveImportedLastFmFile => AccountFile(ActiveAccountId, "history-lastfm.json");
    public static string ActiveImportedListenBrainzFile => AccountFile(ActiveAccountId, "history-listenbrainz.json");
    public static string ScrobbleSecretsFile => Path.Combine(BaseDir, "scrobble.dat");
    public static string ProxySecretsFile => Path.Combine(BaseDir, "proxy.dat");
    public static string JamFile => Path.Combine(BaseDir, "jam.json");
    public static string JamHostDatFile => Path.Combine(BaseDir, "jam-host.dat");
    public static string JamGuestDatFile => Path.Combine(BaseDir, "jam-guest.dat");
    public static string BlendsDatFile => Path.Combine(BaseDir, "blends.dat");
    public static string ImportedSpotifyHistoryFile => Path.Combine(BaseDir, "history-imported.json");
    public static string ImportedLastFmFile => Path.Combine(BaseDir, "history-lastfm.json");
    public static string ImportedListenBrainzFile => Path.Combine(BaseDir, "history-listenbrainz.json");
    public static string ShellDir => Path.Combine(BaseDir, "shell");
    public static string UpdateLeftoversFile => Path.Combine(BaseDir, "update-leftovers.txt");

    public static string DefaultDownloadsDir =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyMusic), "OmniTune");

    public static void EnsureCreated()
    {
        Directory.CreateDirectory(BaseDir);
        Directory.CreateDirectory(CacheDir);
        Directory.CreateDirectory(AudioCacheDir);
        Directory.CreateDirectory(ImageCacheDir);
        Directory.CreateDirectory(YtMusicCacheDir);
        Directory.CreateDirectory(LogsDir);
        Directory.CreateDirectory(CrashesDir);
        Directory.CreateDirectory(ThemesDir);
        Directory.CreateDirectory(PlaylistsDir);
        Directory.CreateDirectory(PodcastsDir);
        Directory.CreateDirectory(PodcastCacheDir);
        Directory.CreateDirectory(AccountsDir);
        Directory.CreateDirectory(CreditsCacheDir);
        Directory.CreateDirectory(SongInfoCacheDir);
        Directory.CreateDirectory(PlaylistCoversDir);
        Directory.CreateDirectory(RuleSourcesCacheDir);
        Directory.CreateDirectory(AutoEqCacheDir);
    }
}
