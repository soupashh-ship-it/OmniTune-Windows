using System;
using System.Collections.Generic;
using System.Globalization;
using System.Threading;
using OmniTune.Core.Storage;

namespace OmniTune.Core;

public enum RepeatMode { Off, All, One }
public enum AudioQuality { High, Normal }
public enum AccentMode { Dynamic, Fixed, Theme }
public enum ThemeMode { Dark, Light, System }

public sealed class WindowPlacementData
{
    public int X { get; set; } = -1;
    public int Y { get; set; } = -1;
    public int Width { get; set; } = 1440;
    public int Height { get; set; } = 900;
    public bool Maximized { get; set; }
}

public sealed class AppSettings
{
    private static readonly Lazy<AppSettings> _instance = new(LoadOrCreate);
    public static AppSettings Current => _instance.Value;

    private Timer? _debounceTimer;
    private readonly object _lock = new();

    // Playback
    public float Volume { get; set; } = 0.7f;
    public bool Shuffle { get; set; }
    public RepeatMode Repeat { get; set; } = RepeatMode.Off;
    public AudioQuality Quality { get; set; } = AudioQuality.High;
    public bool NormalizeVolume { get; set; } = true;
    public int LoudnessTarget { get; set; } = -14; // -19 quiet, -14 normal, -11 loud
    public bool PreloadNext { get; set; } = true;
    public bool EqEnabled { get; set; }
    public string EqPreset { get; set; } = "flat";
    public List<float> EqGains { get; set; } = new(new float[10]);
    public float EqPreampDb { get; set; }
    public int CrossfadeSec { get; set; }
    public string Transition { get; set; } = "smart"; // crossfade | smart | automix
    public string OutputDeviceId { get; set; } = "";
    public string OutputDeviceName { get; set; } = "";
    public bool ExclusiveAudio { get; set; }
    public float MusicSpeed { get; set; } = 1.0f;
    public float PodcastSpeed { get; set; } = 1.0f;
    public bool PodcastTrimSilence { get; set; }
    public bool PodcastVoiceBoost { get; set; }
    public Dictionary<string, string> DeviceEqProfiles { get; set; } = []; // endpointId -> profileName/path

    // Appearance
    public AccentMode AccentMode { get; set; } = AccentMode.Dynamic;
    public string FixedAccent { get; set; } = "#E8E8EB";
    public ThemeMode Theme { get; set; } = ThemeMode.Dark;
    public bool Grain { get; set; } = true;
    public bool ReduceMotion { get; set; }
    public bool PageTransitions { get; set; } = true;
    public int UiZoom { get; set; } = 100; // 80, 90, 100, 110, 125, 150
    public bool CompactLists { get; set; }
    public bool MicaBackdrop { get; set; }
    public string ThemeDark { get; set; } = "dark";
    public string ThemeLight { get; set; } = "light";
    public string CornerStyle { get; set; } = "default"; // sharp | default | round
    public string UiFont { get; set; } = "";

    // Downloads & Cache
    public string DownloadsDir { get; set; } = "";
    public int DownloadMp3Kbps { get; set; } = 320;
    public bool SyncPaused { get; set; }
    public bool SyncOnMetered { get; set; }
    public bool SyncRemoveDropped { get; set; }
    public int SyncCapGb { get; set; }
    public List<string> SyncedCollectionIds { get; set; } = [];
    public int AudioCacheMb { get; set; } = 1024;

    // Lyrics
    public bool LyricsEnabled { get; set; } = true;
    public bool LyricsInDownloads { get; set; } = true;
    public bool LyricsTranslate { get; set; }
    public string LyricsTranslateTo { get; set; } = "";
    public bool LyricsRomanize { get; set; }
    public string LyricsSources { get; set; } = "betterlyrics,apple,lrclib,spotify,kugou,-netease";

    // Integrations & Discovery
    public bool ScrobbleEnabled { get; set; } = true;
    public bool DiscordEnabled { get; set; }
    public string DiscordAppId { get; set; } = "";
    public bool SponsorBlockEnabled { get; set; } = true;
    public bool EndlessPlayback { get; set; } = true;
    public bool SmartShuffle { get; set; }
    public List<string> EnhancedCollections { get; set; } = [];
    public string AltSource { get; set; } = "off"; // off | piped | invidious
    public string AltSourceInstance { get; set; } = "";
    public bool AltSoundCloud { get; set; } = true;
    public string OpenCatalog { get; set; } = "ytmusic"; // ytmusic | musicbrainz

    // Local & Library
    public List<string> LocalFolders { get; set; } = [];
    public string LocalView { get; set; } = "songs";
    public string LocalFolder { get; set; } = "";
    public List<string> ExpandedFolders { get; set; } = [];
    public Dictionary<string, string> LibraryView { get; set; } = [];
    public Dictionary<string, string> LibrarySort { get; set; } = [];
    public bool FriendActivityOpen { get; set; }
    public float SidebarWidth { get; set; } = 240f;
    public bool SidebarCollapsed { get; set; }
    public int SidebarMore { get; set; } = -1; // -1 auto, 0 folded, 1 open

    // Listen Together & Remote & Cast
    public string JamName { get; set; } = "";
    public string JamBroker { get; set; } = "";
    public bool NewReleaseNotifications { get; set; }
    public bool ArtistEvents { get; set; } = true;
    public string ConcertCities { get; set; } = "";
    public bool RemoteEnabled { get; set; }
    public int RemotePort { get; set; } = 48484;
    public string RemoteAddress { get; set; } = "";
    public string CastDevice { get; set; } = "";
    public string CastDeviceName { get; set; } = "";
    public string CastDeviceAddress { get; set; } = "";
    public string CastDeviceKind { get; set; } = "";

    // Windows & System
    public bool UpdateCheck { get; set; } = true;
    public long LastUpdateCheck { get; set; }
    public string SkippedVersion { get; set; } = "";
    public bool CloseToTray { get; set; }
    public bool StartWithWindows { get; set; }
    public bool StartInTray { get; set; }
    public bool TrayIconMono { get; set; }
    public Dictionary<string, string> Shortcuts { get; set; } = [];
    public string Language { get; set; } = "";
    public string Region { get; set; } = RegionInfo.CurrentRegion.TwoLetterISORegionName;

    // Windows & Mini Player & Video
    public WindowPlacementData Window { get; set; } = new();
    public string MiniMode { get; set; } = "wide"; // strip | square | wide
    public bool MiniOnTop { get; set; } = true;
    public Dictionary<string, int[]> MiniPlaces { get; set; } = [];
    public bool TaskbarProgress { get; set; } = true;
    public bool SongNotifications { get; set; }
    public string PreviewMode { get; set; } = "hold"; // hold | menu | off
    public int VideoQuality { get; set; } = 720;
    public bool RememberVideoMode { get; set; }
    public bool VideoMode { get; set; }
    public bool VideoOfficial { get; set; } = true;
    public bool VideoOnTop { get; set; }
    public int VideoX { get; set; } = -1;
    public int VideoY { get; set; } = -1;
    public int VideoW { get; set; } = 640;
    public int VideoH { get; set; } = 360;

    // Analysis & Columns & Filters
    public bool BpmAnalysis { get; set; } = true;
    public string KeyNotation { get; set; } = "camelot"; // camelot | musical
    public string TrackColumns { get; set; } = "";
    public string VisualizerMode { get; set; } = "ring"; // bars | ring | wave | aurora
    public bool VisualizerLyrics { get; set; } = true;
    public string ProxyMode { get; set; } = "system"; // system | off | http | socks5
    public string ProxyHost { get; set; } = "";
    public int ProxyPort { get; set; }
    public string ProxyUser { get; set; } = "";
    public bool ProxyBypassLocal { get; set; }
    public bool PauseOnDeviceLoss { get; set; } = true;
    public bool ResumeOnDeviceReturn { get; set; }
    public string CallAction { get; set; } = "none"; // none | duck | pause
    public string PrivateSessionEnds { get; set; } = "6h"; // 6h | restart
    public long PrivateSessionUntil { get; set; }
    public long SupportCardHiddenAt { get; set; }
    public string AiFilter { get; set; } = "off"; // off | mark | hide
    public bool SkipExplicit { get; set; }
    public bool GenreLookup { get; set; } = true;
    public bool FirstRunCompleted { get; set; }
    public string ActiveSpotifyAccountId { get; set; } = "";

    private static AppSettings LoadOrCreate()
    {
        AppPaths.EnsureCreated();
        var s = SafeStorage.ReadJson<AppSettings>(AppPaths.SettingsFile);
        if (s.EqGains.Count != 10)
            s.EqGains = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
        return s;
    }

    public void MarkDirty()
    {
        lock (_lock)
        {
            _debounceTimer?.Dispose();
            _debounceTimer = new Timer(_ => SaveImmediate(), null, 500, Timeout.Infinite);
        }
    }

    public void SaveImmediate()
    {
        lock (_lock)
        {
            _debounceTimer?.Dispose();
            _debounceTimer = null;
            SafeStorage.WriteJson(AppPaths.SettingsFile, this);
        }
    }
}
