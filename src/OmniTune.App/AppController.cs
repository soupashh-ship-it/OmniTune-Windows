using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Core.Theme;
using OmniTune.Services.Analytics;
using OmniTune.Services.Cast;
using OmniTune.Services.Downloads;
using OmniTune.Services.LocalLibrary;
using OmniTune.Services.Lyrics;
using OmniTune.Services.MusicBrainz;
using OmniTune.Services.Podcasts;
using OmniTune.Services.Radio;
using OmniTune.Services.Social;
using OmniTune.Services.Spotify;
using OmniTune.Services.YouTube;

namespace OmniTune.App;

public enum RouteKind
{
    Home, Search, Library, Liked, Playlist, Album, Artist, Downloads,
    LocalFiles, Radio, Podcasts, NewReleases, Stats, SmartLists, RuleLists, Blend, Settings, Profile
}

public enum RouteNavDirection { Replace, Push, Back, Forward }

public sealed record AppRoute(RouteKind Kind, string Id = "", string Title = "");

public sealed class AppController : IDisposable
{
    public static AppController Current { get; } = new();

    public AudioEngine Engine { get; }
    public PlaybackController Player { get; }
    public YouTubeStreamService YouTube { get; }
    public YtMusicClient YtMusic { get; }
    public SpotifySessionService SpotifySession { get; }
    public SpotifyApiClient SpotifyApi { get; }
    public MusicBrainzClient MusicBrainz { get; }
    public LyricsService Lyrics { get; }
    public PodcastService Podcasts { get; }
    public RadioService Radio { get; }
    public LocalLibraryService LocalLibrary { get; }
    public DownloadService Downloads { get; }
    public DownloadSyncService DownloadSync { get; }
    public ListenTogetherService ListenTogether { get; }
    public BlendService Blends { get; }
    public PhoneRemoteServer PhoneRemote { get; }
    public ContentFilterService ContentFilter { get; } = new();
    public CastDiscoveryService CastDiscovery { get; }
    public CastingService Cast { get; }
    public DiscordRpcService DiscordRpc { get; }
    public ScrobblerService Scrobbler { get; }
    public AnalyticsService Analytics { get; }
    public CreditsService Credits { get; }
    public SongFactsService SongFacts { get; }
    public LbRadioService LbRadio { get; }
    public StationMixService StationMix { get; }
    public ArtistEventsService ArtistEvents { get; }
    public RuleListsService RuleLists { get; }
    public RuleSourcesService RuleSources { get; }
    public SmartListsService SmartLists { get; }
    public PlaylistTransferService PlaylistTransfer { get; }
    public VideoModeController VideoMode { get; }
    public HomeLayoutConfig HomeLayout { get; private set; }
    private int _stationRefilling;

    public List<SponsorSegment> CurrentSponsorSegments { get; private set; } = [];
    private readonly HashSet<int> _disarmedSponsorIndices = [];
    private double _lastSponsorCheckSec = -1;
    private readonly Dictionary<string, List<Track>> _enhanceCache = [];
    private readonly Dictionary<string, HashSet<string>> _enhanceHidden = [];
    public List<RecentSearchEntry> RecentSearches { get; private set; } = [];
    public List<LyricsData> CurrentLyricsCandidates { get; private set; } = [];
    public LyricsData? ActiveLyrics => CurrentLyricsCandidates.FirstOrDefault();
    public TranslationResult? ActiveLyricsTranslation { get; private set; }
    public List<PodcastChapter> ActivePodcastChapters { get; private set; } = [];
    public PodcastEpisode? ActivePodcastEpisode { get; private set; }
    public event Action? OnPodcastExtrasUpdated;

    private readonly List<AppRoute> _history = [new AppRoute(RouteKind.Home)];
    private int _historyIdx = 0;

    private Track? _lastTrackedPlay;
    private DateTime _trackStartedAt;

    public AppRoute CurrentRoute => _history[_historyIdx];
    public AppRoute PreviousRoute { get; private set; } = new(RouteKind.Home);
    public RouteNavDirection LastNavigation { get; private set; } = RouteNavDirection.Replace;
    public bool CanGoBack => _historyIdx > 0;
    public bool CanGoForward => _historyIdx + 1 < _history.Count;

    public event Action<AppRoute>? OnRouteChanged;
    public event Action<string, bool, Action?>? OnToast; // message, isError, optionalUndo
    public event Action? OnLyricsUpdated;

    private AppController()
    {
        I18n.Load(AppSettings.Current.Language);

        Engine = new AudioEngine();
        Player = new PlaybackController(Engine);
        YouTube = new YouTubeStreamService();
        YtMusic = new YtMusicClient();
        SpotifySession = new SpotifySessionService();
        SpotifyApi = new SpotifyApiClient(SpotifySession);
        MusicBrainz = new MusicBrainzClient();
        Lyrics = new LyricsService
        {
            SpotifyLyricsLookup = (id, ct) => SpotifySession.State == SpotifySessionState.Connected
                ? SpotifyApi.GetColorLyricsJsonAsync(id, ct)
                : Task.FromResult<string?>(null)
        };
        Podcasts = new PodcastService();
        Radio = new RadioService();
        LocalLibrary = new LocalLibraryService();
        Downloads = new DownloadService(YouTube, Lyrics);
        DownloadSync = new DownloadSyncService(Downloads);
        ListenTogether = new ListenTogetherService();
        Blends = new BlendService();
        PhoneRemote = new PhoneRemoteServer(Player, BuildRemoteBridge());
        CastDiscovery = new CastDiscoveryService();
        Cast = new CastingService(CastDiscovery, YouTube);
        DiscordRpc = new DiscordRpcService();
        Scrobbler = new ScrobblerService();
        Analytics = new AnalyticsService();
        var acctId = SpotifySession.ActiveAccount?.AccountId;
        AppPaths.ActiveAccountId = acctId ?? "";
        Player.SwitchAccount(acctId);
        Credits = new CreditsService();
        SongFacts = new SongFactsService();
        LbRadio = new LbRadioService();
        StationMix = new StationMixService(LbRadio, acctId);
        ArtistEvents = new ArtistEventsService();
        RuleLists = new RuleListsService(acctId);
        RuleSources = new RuleSourcesService(acctId);
        SmartLists = new SmartListsService(acctId);
        PlaylistTransfer = new PlaylistTransferService(YtMusic);
        VideoMode = new VideoModeController(this);
        var hlPath = System.IO.File.Exists(AppPaths.ActiveHomeLayoutFile) ? AppPaths.ActiveHomeLayoutFile : AppPaths.HomeLayoutFile;
        HomeLayout = SafeStorage.ReadJson<HomeLayoutConfig>(hlPath);
        RecentSearches = SafeStorage.ReadJson<List<RecentSearchEntry>>(AppPaths.RecentSearchesFile);

        SpotifySession.OnSessionChanged += () =>
        {
            var id = SpotifySession.ActiveAccount?.AccountId;
            if (!string.Equals(AppPaths.ActiveAccountId ?? "", id ?? "", StringComparison.Ordinal))
            {
                AppPaths.ActiveAccountId = id ?? "";
                Player.SwitchAccount(id);
                Analytics.SwitchAccount(id);
                var nextHl = System.IO.File.Exists(AppPaths.ActiveHomeLayoutFile) ? AppPaths.ActiveHomeLayoutFile : AppPaths.HomeLayoutFile;
                HomeLayout = SafeStorage.ReadJson<HomeLayoutConfig>(nextHl);
            }
            RuleLists.SwitchAccount(id);
            RuleSources.SwitchAccount(id);
            SmartLists.SwitchAccount(id);
            StationMix.SwitchAccount(id);
            if (IsSpotifyLoggedIn)
                _ = SyncRuleSourcesAsync();
        };

        ContentFilter.EnsureLoaded();
        _ = Task.Run(async () =>
        {
            await Task.Delay(4000);
            await ContentFilter.RefreshIfDueAsync();
        });

        Player.Resolver = new CompositeStreamResolver(YouTube, SpotifySession, SpotifyApi, ContentFilter);
        Player.LocalDownloadLookup = id => Downloads.GetDownloadedPath(id);
        Player.ExternalSkipCheck = tr => { ContentFilter.AnnotateTrack(tr); return ContentFilter.ShouldHideTrack(tr); };
        Player.ExternalAutoPickExclude = tr => ContentFilter.KeepOutOfAutoPicks(tr);
        Player.PodcastSpeechLookup = tr =>
        {
            var show = Podcasts.Subscriptions.FirstOrDefault(s => s.FeedUrl == tr.PodcastFeedUrl);
            return (show?.VoiceBoostOverride ?? AppSettings.Current.PodcastVoiceBoost,
                    show?.TrimSilenceOverride ?? AppSettings.Current.PodcastTrimSilence);
        };

        Player.OnTrackChanged += HandleTrackChanged;
        Player.OnChanged += HandlePlayerStateChanged;
        Player.OnErrorToast += msg => Toast(msg, isError: true);
        LocalLibrary.OnChanged += () => PhoneRemote.BroadcastStateChanged();
        ThemeManager.Instance.OnAccentChanged += () => PhoneRemote.BroadcastStateChanged();
        ThemeManager.Instance.OnThemeChanged += () => PhoneRemote.BroadcastStateChanged();

        ListenTogether.OnToast += msg => Toast(msg);
        ListenTogether.OnRemoteState += (cur, qList, posMs, playing, _) =>
        {
            Application.Current?.Dispatcher.InvokeAsync(() =>
            {
                if (cur != null)
                {
                    if (Player.CurrentTrack?.Id != cur.Id)
                    {
                        var combined = new List<Track> { cur };
                        combined.AddRange(qList);
                        Player.PlayContext(combined, 0, new PlayContext { Kind = "jam", Id = ListenTogether.RoomCode, Name = "Listen Together" });
                    }
                    long drift = Math.Abs(Player.PositionMs - posMs);
                    if (drift > 1100 && !cur.IsRadio) Player.Seek(posMs);
                    bool localPlaying = Player.Status == PlaybackStatus.Playing;
                    if (playing != localPlaying) Player.TogglePause();
                }
            });
        };
        ListenTogether.OnGuestAddRequest += (tr, guestName) =>
        {
            Application.Current?.Dispatcher.InvokeAsync(() =>
            {
                tr.AddedBy = guestName;
                Player.Enqueue([tr]);
                Toast($"{guestName} added '{tr.Name}' to queue");
            });
        };
        ListenTogether.OnGuestTransportRequest += (action, posMs) =>
        {
            Application.Current?.Dispatcher.InvokeAsync(() =>
            {
                switch (action)
                {
                    case "toggle": Player.TogglePause(); break;
                    case "next": Player.Next(); break;
                    case "prev": Player.Previous(); break;
                    case "seek": Player.Seek(posMs); break;
                }
            });
        };
        Cast.OnToast += (msg, err) => Toast(msg, err);
        Cast.OnTrackEnded += () => Application.Current?.Dispatcher.InvokeAsync(() => Player.Next());

        _ = ListenTogether.TryResumeSessionAsync();
        if (AppSettings.Current.RemoteEnabled)
            PhoneRemote.Start();

        _ = Task.Run(async () =>
        {
            await Task.Delay(25_000);
            if (AppSettings.Current.ArtistEvents)
                await RunArtistEventsScanAsync();
            if (AppSettings.Current.GenreLookup)
                await RunGenreLookupWorkerAsync();
            if (AppSettings.Current.NewReleaseNotifications)
                await CheckNewReleasesNotificationAsync();
        });
    }

    private Dictionary<string, long>? _libraryRecent;

    public void RecordLibraryOpen(string id)
    {
        if (string.IsNullOrWhiteSpace(id)) return;
        _libraryRecent ??= SafeStorage.ReadJson<Dictionary<string, long>>(System.IO.Path.Combine(AppPaths.BaseDir, "library-recent.json"));
        _libraryRecent[id] = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        SafeStorage.WriteJson(System.IO.Path.Combine(AppPaths.BaseDir, "library-recent.json"), _libraryRecent);
    }

    public long GetLibraryRecentUnix(string id)
    {
        if (string.IsNullOrWhiteSpace(id)) return 0;
        _libraryRecent ??= SafeStorage.ReadJson<Dictionary<string, long>>(System.IO.Path.Combine(AppPaths.BaseDir, "library-recent.json"));
        return _libraryRecent.TryGetValue(id, out var ts) ? ts : 0;
    }

    public async Task RunGenreLookupWorkerAsync(CancellationToken ct = default)
    {
        if (!AppSettings.Current.GenreLookup) return;
        var names = LocalLibrary.LikedTracks
            .Concat(LocalLibrary.LocalTracks)
            .Select(t => t.Artists.FirstOrDefault()?.Name ?? "")
            .Where(n => !string.IsNullOrWhiteSpace(n))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .Take(25)
            .ToList();
        foreach (var name in names)
        {
            if (ct.IsCancellationRequested || !AppSettings.Current.GenreLookup) break;
            if (!MusicBrainz.GenresStore.NeedsRefresh(name) && MusicBrainz.GenresStore.GetCached(name).Count > 0) continue;
            await MusicBrainz.LookupArtistGenresAsync(name, ct);
            await Task.Delay(1200, ct);
        }
    }

    public async Task CheckNewReleasesNotificationAsync(CancellationToken ct = default)
    {
        if (!AppSettings.Current.NewReleaseNotifications || !IsSpotifyLoggedIn) return;
        try
        {
            var albums = await SpotifyApi.GetWhatsNewReleasesAsync(20, ct);
            if (albums.Count == 0) return;
            var seenFile = AppPaths.ActiveNewReleasesFile;
            var seen = SafeStorage.ReadJson<HashSet<string>>(seenFile) ?? new HashSet<string>(StringComparer.Ordinal);
            var fresh = albums.Where(a => !string.IsNullOrEmpty(a.Id) && !seen.Contains(a.Id)).ToList();
            if (fresh.Count == 0) return;
            foreach (var a in fresh) seen.Add(a.Id);
            SafeStorage.WriteJson(seenFile, seen);

            var top = fresh[0];
            string msg = fresh.Count == 1
                ? $"New release: {top.ArtistLine} — {top.Name}"
                : $"{fresh.Count} new releases from followed artists (latest: {top.ArtistLine} — {top.Name})";
            Toast(msg);
        }
        catch { }
    }

    public void Navigate(RouteKind kind, string id = "", string title = "")
    {
        var route = new AppRoute(kind, id, title);
        if (kind is RouteKind.Playlist or RouteKind.Album or RouteKind.Artist or RouteKind.Podcasts && !string.IsNullOrEmpty(id))
            RecordLibraryOpen(id);
        if (CurrentRoute == route)
        {
            RefreshCurrentRoute();
            return;
        }
        PreviousRoute = CurrentRoute;
        if (_historyIdx + 1 < _history.Count)
            _history.RemoveRange(_historyIdx + 1, _history.Count - _historyIdx - 1);
        _history.Add(route);
        _historyIdx = _history.Count - 1;
        LastNavigation = RouteNavDirection.Push;
        OnRouteChanged?.Invoke(route);
    }

    public void RefreshCurrentRoute()
    {
        PreviousRoute = CurrentRoute;
        LastNavigation = RouteNavDirection.Replace;
        OnRouteChanged?.Invoke(CurrentRoute);
    }

    public void GoBack()
    {
        if (!CanGoBack) return;
        PreviousRoute = CurrentRoute;
        _historyIdx--;
        LastNavigation = RouteNavDirection.Back;
        OnRouteChanged?.Invoke(CurrentRoute);
    }

    public void GoForward()
    {
        if (!CanGoForward) return;
        PreviousRoute = CurrentRoute;
        _historyIdx++;
        LastNavigation = RouteNavDirection.Forward;
        OnRouteChanged?.Invoke(CurrentRoute);
    }

    public void Toast(string message, bool isError = false, Action? undoAction = null)
    {
        Application.Current?.Dispatcher.InvokeAsync(() => OnToast?.Invoke(message, isError, undoAction));
    }

    public bool IsSpotifyLoggedIn => SpotifySession.State == SpotifySessionState.Connected;

    public bool IsTrackLiked(Track t) =>
        LocalLibrary.IsLiked(t.Id) || (IsSpotifyLoggedIn && SpotifySession.Library.LikedIds.Contains(t.Id));

    public async void ToggleLike(Track t)
    {
        try
        {
            bool wasLiked = IsTrackLiked(t);
            LocalLibrary.ToggleLike(t);
            if (IsSpotifyLoggedIn && t.Id.StartsWith("spotify:track:", StringComparison.Ordinal))
            {
                SpotifySession.MarkLiked(t.Id, !wasLiked);
                await SpotifyApi.ToggleSaveTrackAsync(t.Id, !wasLiked);
            }
            Toast(!wasLiked ? I18n.Tr("Beğenilen Şarkılara eklendi") : I18n.Tr("Beğenilenlerden kaldırıldı"));
        }
        catch (Exception ex) { AppLogger.Warn("ToggleLike", ex.Message); }
    }

    public void SaveHomeLayout() => SafeStorage.WriteJson(AppPaths.ActiveHomeLayoutFile, HomeLayout);

    public bool IsPinnedToHome(string id) => HomeLayout.Pinned.Any(c => c.Id == id);

    public void TogglePinToHome(CardItem item)
    {
        var existing = HomeLayout.Pinned.FirstOrDefault(c => c.Id == item.Id);
        if (existing != null)
        {
            HomeLayout.Pinned.Remove(existing);
            Toast($"Unpinned '{item.Title}' from Home");
        }
        else
        {
            HomeLayout.Pinned.Insert(0, item);
            Toast($"Pinned '{item.Title}' to Home");
        }
        SaveHomeLayout();
        if (CurrentRoute.Kind == RouteKind.Home) OnRouteChanged?.Invoke(CurrentRoute);
    }

    public async Task<bool> TryOpenLinkAsync(string raw)
    {
        var q = raw?.Trim() ?? "";
        if (string.IsNullOrEmpty(q)) return false;

        // OmniTune Jam / Blend invite links
        if (q.StartsWith("omnitune://jam/", StringComparison.OrdinalIgnoreCase) || q.StartsWith("shadetube://jam/", StringComparison.OrdinalIgnoreCase))
        {
            await ListenTogether.JoinSessionAsync(q, AppSettings.Current.JamName);
            Toast("Joined Listen Together session");
            return true;
        }
        if (q.StartsWith("omnitune://blend/", StringComparison.OrdinalIgnoreCase) || q.StartsWith("shadetube://blend/", StringComparison.OrdinalIgnoreCase))
        {
            var pool = LocalLibrary.LikedTracks.Concat(LocalLibrary.LocalTracks);
            var myProf = BlendService.MakeProfile(Analytics.Events, pool, DateTimeOffset.UtcNow.ToUnixTimeSeconds(), BlendService.FnvKey(Environment.MachineName), ListenTogether.MyName);
            var rec = await Blends.JoinOrSyncInviteAsync(q, myProf);
            if (rec != null) { Navigate(RouteKind.Blend, rec.Id, "Blend"); return true; }
        }

        // YouTube / YouTube Music playlist URL
        if ((q.Contains("youtube.com", StringComparison.OrdinalIgnoreCase) || q.Contains("youtu.be", StringComparison.OrdinalIgnoreCase)) &&
            q.Contains("list=", StringComparison.OrdinalIgnoreCase))
        {
            var listId = q.Split("list=", StringSplitOptions.RemoveEmptyEntries).LastOrDefault()?.Split('&')[0];
            if (!string.IsNullOrEmpty(listId))
            {
                Navigate(RouteKind.Playlist, $"ytm:playlist:{listId}", "YouTube Playlist");
                return true;
            }
        }

        // YouTube / YouTube Music video URL
        if (q.Contains("youtube.com/watch?v=", StringComparison.OrdinalIgnoreCase) || q.Contains("youtu.be/", StringComparison.OrdinalIgnoreCase))
        {
            var vid = q.Contains("v=") ? q.Split("v=")[1].Split('&')[0] : q.Split('/').Last().Split('?')[0];
            if (!string.IsNullOrEmpty(vid))
            {
                Player.PlaySingle(new Track { Id = $"yt:{vid}", VideoId = vid, Name = $"YouTube ({vid})" });
                return true;
            }
        }

        // YouTube channel / browse artist
        if (q.Contains("youtube.com/channel/", StringComparison.OrdinalIgnoreCase))
        {
            var ch = q.Split("/channel/", StringSplitOptions.RemoveEmptyEntries).LastOrDefault()?.Split(['/', '?'])[0];
            if (!string.IsNullOrEmpty(ch)) { Navigate(RouteKind.Artist, ch, "Artist"); return true; }
        }
        if (q.Contains("music.youtube.com/browse/", StringComparison.OrdinalIgnoreCase))
        {
            var bid = q.Split("/browse/", StringSplitOptions.RemoveEmptyEntries).LastOrDefault()?.Split(['/', '?'])[0];
            if (!string.IsNullOrEmpty(bid))
            {
                if (bid.StartsWith("UC", StringComparison.OrdinalIgnoreCase)) Navigate(RouteKind.Artist, bid, "Artist");
                else if (bid.StartsWith("MPRE", StringComparison.OrdinalIgnoreCase) || bid.StartsWith("OLAK", StringComparison.OrdinalIgnoreCase))
                    Navigate(RouteKind.Album, bid, "Album");
                else Navigate(RouteKind.Playlist, $"ytm:playlist:{bid}", "Playlist");
                return true;
            }
        }

        // Spotify links (open.spotify.com/... or spotify:...)
        string spKind = "", spId = "";
        if (q.Contains("open.spotify.com/", StringComparison.OrdinalIgnoreCase))
        {
            var segs = q.Split("open.spotify.com/", StringSplitOptions.RemoveEmptyEntries).LastOrDefault()?.Split('?')[0].Split('/', StringSplitOptions.RemoveEmptyEntries);
            if (segs is { Length: >= 2 }) { spKind = segs[0].ToLowerInvariant(); spId = segs[1]; }
        }
        else if (q.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase))
        {
            var parts = q.Split(':');
            if (parts.Length >= 3) { spKind = parts[1].ToLowerInvariant(); spId = parts[2]; }
        }
        if (!string.IsNullOrEmpty(spKind) && !string.IsNullOrEmpty(spId))
        {
            switch (spKind)
            {
                case "playlist": Navigate(RouteKind.Playlist, $"spotify:playlist:{spId}", "Spotify Playlist"); return true;
                case "album": Navigate(RouteKind.Album, $"spotify:album:{spId}", "Spotify Album"); return true;
                case "artist": Navigate(RouteKind.Artist, $"spotify:artist:{spId}", "Spotify Artist"); return true;
                case "user": Navigate(RouteKind.Profile, $"spotify:user:{spId}", "User Profile"); return true;
                case "track":
                    if (IsSpotifyLoggedIn)
                    {
                        var spTr = await SpotifyApi.GetTrackAsync(spId);
                        if (spTr != null) { Player.PlaySingle(spTr); return true; }
                    }
                    var results = await YtMusic.SearchSongsAsync($"spotify track {spId}", 3);
                    if (results.Count > 0) Player.PlaySingle(results[0]);
                    else Navigate(RouteKind.Search, spId, "Search");
                    return true;
            }
        }

        // External Music Service links (YouTube/YTM, Deezer, Apple Music, TIDAL)
        var parsedExt = PlaylistTransferService.ParseLink(q);
        if (parsedExt != null && parsedExt.Service is ExternalMusicService.Deezer or ExternalMusicService.AppleMusic or ExternalMusicService.Tidal)
        {
            Application.Current?.Dispatcher.Invoke(() =>
                OmniTune.App.Views.TrackMetadataModals.ShowPlaylistTransferModal(Application.Current.MainWindow, parsedExt.Service, q));
            return true;
        }

        // MusicBrainz release-group link
        if (q.Contains("musicbrainz.org/release-group/", StringComparison.OrdinalIgnoreCase))
        {
            var mbid = q.Split("/release-group/", StringSplitOptions.RemoveEmptyEntries).LastOrDefault()?.Split(['/', '?'])[0];
            if (!string.IsNullOrEmpty(mbid)) { Navigate(RouteKind.Album, mbid, "MusicBrainz Album"); return true; }
        }
        return false;
    }

    private void HandleTrackChanged(Track track)
    {
        if (_lastTrackedPlay != null && _lastTrackedPlay.IsPodcast)
            Podcasts.UpdateProgress(_lastTrackedPlay.Id, Player.PositionMs, _lastTrackedPlay.DurationMs);

        Analytics.TrackStarted(track, Player.PositionMs);
        Scrobbler.OnTrackStarted(track);

        if (Cast.IsConnected)
        {
            _ = Cast.PlayTrackAsync(track, 0, autoplay: true);
        }

        _lastTrackedPlay = track;
        _trackStartedAt = DateTime.UtcNow;

        CurrentSponsorSegments = [];
        _disarmedSponsorIndices.Clear();
        _lastSponsorCheckSec = -1;
        CurrentLyricsCandidates = [];
        ActiveLyricsTranslation = null;
        ActivePodcastChapters = [];
        ActivePodcastEpisode = null;
        OnLyricsUpdated?.Invoke();
        OnPodcastExtrasUpdated?.Invoke();

        // Extract dynamic accent from album cover
        _ = Task.Run(async () =>
        {
            var img = MediaImage.Pick(track.Album.Images, 250);
            if (img != null && !string.IsNullOrEmpty(img.Url))
            {
                try
                {
                    byte[] bytes = System.IO.File.Exists(img.Url)
                        ? await System.IO.File.ReadAllBytesAsync(img.Url)
                        : await HttpHelper.Client.GetByteArrayAsync(img.Url);
                    var col = ThemeManager.ExtractAccentFromImageBytes(bytes);
                    await Application.Current.Dispatcher.InvokeAsync(() => ThemeManager.Instance.SetDynamicAlbumAccent(col));
                }
                catch { }
            }
            else
            {
                await Application.Current.Dispatcher.InvokeAsync(() => ThemeManager.Instance.SetDynamicAlbumAccent(null));
            }
        });

        // Fetch Lyrics
        if (AppSettings.Current.LyricsEnabled && !track.IsRadio && !track.IsPodcast)
        {
            _ = ReloadCurrentLyricsAsync(track);
        }

        // Podcast Extras (chapters + transcripts + resume)
        if (track.IsPodcast)
        {
            _ = Task.Run(async () =>
            {
                var ep = Podcasts.Subscriptions.SelectMany(s => s.Episodes).FirstOrDefault(e => e.Id == track.Id);
                ActivePodcastEpisode = ep;
                if (ep != null)
                {
                    if (ep.ProgressMs > 5000 && !ep.Completed)
                    {
                        await Task.Delay(700);
                        if (Player.CurrentTrack?.Id == track.Id) Player.Seek(ep.ProgressMs);
                    }
                    ActivePodcastChapters = await global::OmniTune.Services.Podcasts.PodcastExtras.LoadChaptersForEpisodeAsync(ep);
                    var tx = await global::OmniTune.Services.Podcasts.PodcastExtras.FetchTranscriptAsLyricsAsync(ep);
                    if (tx != null && Player.CurrentTrack?.Id == track.Id)
                    {
                        CurrentLyricsCandidates = [tx];
                        await Application.Current.Dispatcher.InvokeAsync(() => OnLyricsUpdated?.Invoke());
                    }
                    await Application.Current.Dispatcher.InvokeAsync(() => OnPodcastExtrasUpdated?.Invoke());
                }
            });
        }

        // Radio Live ICY probe
        if (track.IsRadio && !string.IsNullOrEmpty(track.StreamUrl))
            _ = Radio.ProbeIcyTitleAsync(track.StreamUrl);

        // Fetch SponsorBlock
        if (!string.IsNullOrEmpty(track.VideoId))
        {
            _ = Task.Run(async () =>
            {
                CurrentSponsorSegments = await YouTubeStreamService.GetSponsorSegmentsAsync(track.VideoId, track.DurationMs);
            });
        }

        if (ListenTogether.IsActive && ListenTogether.IsHost)
        {
            var q = Player.ActiveQueue;
            var upcoming = q.Order.Skip(Math.Max(0, q.CurrentOrderIndex + 1)).Take(50).Select(i => q.Items[i]).ToList();
            _ = ListenTogether.BroadcastHostStateAsync(track, upcoming, Player.PositionMs, Player.Status == PlaybackStatus.Playing);
        }

        // Endless refill when playing a Custom Station Mix
        var curCtx = Player.ActiveQueue.Context;
        if (curCtx.Kind == "station" && !string.IsNullOrEmpty(curCtx.Id))
        {
            int remaining = Player.ActiveQueue.Order.Count - 1 - Player.ActiveQueue.CurrentOrderIndex;
            if (remaining < 3 && Interlocked.Exchange(ref _stationRefilling, 1) == 0)
            {
                var station = StationMix.GetStation(curCtx.Id);
                if (station != null)
                {
                    _ = Task.Run(async () =>
                    {
                        try
                        {
                            var more = await GenerateStationBatchAsync(station, starting: false, batchSize: 20);
                            if (more.Count > 0 && Player.ActiveQueue.Context.Kind == "station" && Player.ActiveQueue.Context.Id == station.Id)
                            {
                                Application.Current?.Dispatcher.InvokeAsync(() => Player.Enqueue(more));
                            }
                        }
                        finally
                        {
                            Interlocked.Exchange(ref _stationRefilling, 0);
                        }
                    });
                }
                else
                {
                    Interlocked.Exchange(ref _stationRefilling, 0);
                }
            }
        }
    }

    private RemoteHostBridge BuildRemoteBridge() => new()
    {
        IsLiked = IsTrackLiked,
        CanLike = t => !string.IsNullOrEmpty(t.Id),
        ToggleLike = t => ToggleLike(t),
        ToggleSmartShuffle = () => Player.ToggleSmartShuffle(),
        GetShuffleMode = () => Player.IsSmartShuffle ? "smart" : Player.Shuffle ? "on" : "off",
        GetContextName = () => Player.ActiveQueue.Context.Name,
        GetCastDeviceName = () => Cast.IsConnected ? Cast.ActiveDevice?.Name : null,
        GetAccentHex = () =>
        {
            var raw = ThemeManager.Instance.CurrentAccent.Base;
            var darkBg = RgbaColor.Parse("#0F0D0B");
            var lightBg = RgbaColor.Parse("#F4EFE6");
            var dark = AccentSet.Derive(raw, false, darkBg);
            var light = AccentSet.Derive(raw, true, lightBg);
            return (dark.Base.ToHex(), dark.OnAccent.ToHex(), light.Base.ToHex(), light.OnAccent.ToHex());
        },
        GetCurrentLyricLine = () =>
        {
            var lyr = ActiveLyrics;
            if (lyr == null || !lyr.Synced || lyr.Lines.Count == 0) return null;
            long pos = Player.PositionMs - lyr.OffsetMs;
            return lyr.Lines.LastOrDefault(l => l.TimeMs <= pos)?.Text;
        },
        Translate = k => I18n.Tr(k),
        GetLibrary = () =>
        {
            var pls = new List<Playlist>();
            if (IsSpotifyLoggedIn)
            {
                pls.Add(new Playlist { Id = "liked", Name = I18n.Tr("Beğenilen Şarkılar"), TotalTracks = SpotifySession.Library.LikedIds.Count });
                pls.AddRange(SpotifySession.Library.Playlists);
            }
            else
            {
                pls.Add(new Playlist { Id = "liked", Name = I18n.Tr("Beğenilen Şarkılar"), TotalTracks = LocalLibrary.LikedTracks.Count });
                pls.AddRange(LocalLibrary.LocalPlaylists);
            }
            return new RemoteLibrarySnapshot
            {
                Playlists = pls,
                Albums = IsSpotifyLoggedIn ? SpotifySession.Library.Albums : [],
                Artists = IsSpotifyLoggedIn ? SpotifySession.Library.Artists : []
            };
        },
        SearchAsync = async (q, ct) =>
        {
            if (IsSpotifyLoggedIn)
            {
                var r = await SpotifyApi.SearchAllAsync(q, 20, ct);
                return (r.Tracks, r.Albums, r.Artists);
            }
            var (songs, albums, artists, _) = await YtMusic.SearchAllAsync(q, ct);
            return (
                songs,
                albums.Select(c => new Album
                {
                    Id = c.Id,
                    Name = c.Title,
                    Artists = string.IsNullOrEmpty(c.Subtitle) ? [] : [new ArtistRef { Name = c.Subtitle }],
                    Images = c.Images
                }).ToList(),
                artists.Select(c => new Artist
                {
                    Id = c.Id,
                    Name = c.Title,
                    Images = c.Images
                }).ToList()
            );
        },
        GetAlbumAsync = async (id, ct) =>
        {
            if (id.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
                return await SpotifyApi.GetAlbumAsync(id, ct);
            return await MusicBrainz.GetAlbumAsync(id, ct) ?? await YtMusic.GetAlbumAsync(id, ct);
        },
        GetPlaylistAsync = async (id, ct) =>
        {
            if (id == "liked")
            {
                var tracks = IsSpotifyLoggedIn ? await SpotifyApi.GetLikedSongsAsync(ct: ct) : [.. LocalLibrary.LikedTracks];
                return (new Playlist { Id = "liked", Name = I18n.Tr("Beğenilen Şarkılar"), TotalTracks = tracks.Count }, tracks, tracks.Count);
            }
            if (id.StartsWith("local:", StringComparison.OrdinalIgnoreCase))
            {
                var lp = LocalLibrary.LocalPlaylists.FirstOrDefault(p => p.Id == id);
                var tr = lp?.Tracks.ToList() ?? [];
                return (lp, tr, tr.Count);
            }
            if (id.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
            {
                var tr = await SpotifyApi.GetPlaylistTracksAsync(id, ct: ct);
                var meta = SpotifySession.Library.Playlists.FirstOrDefault(p => p.Id == id) ?? new Playlist { Id = id, Name = "Playlist", TotalTracks = tr.Count };
                return (meta, tr, tr.Count);
            }
            var ytPl = await YtMusic.GetPlaylistAsync(id, ct);
            return (ytPl, ytPl?.Tracks.ToList() ?? [], ytPl?.Tracks.Count ?? 0);
        },
        GetArtistAsync = async (id, ct) =>
        {
            if (id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
                return await SpotifyApi.GetArtistAsync(id, ct);
            return await YtMusic.GetArtistAsync(id, ct);
        },
        DispatchUiAsync = async work =>
        {
            if (Application.Current?.Dispatcher is { } d)
                await await d.InvokeAsync(work);
            else
                await work();
        },
        ShowToast = msg => Toast(msg)
    };

    private void HandlePlayerStateChanged()
    {
        bool playing = Player.Status == PlaybackStatus.Playing;
        DiscordRpc.UpdatePresence(Player.CurrentTrack, playing, Player.PositionMs);
        PhoneRemote.BroadcastStateChanged();
        if (Player.Status == PlaybackStatus.Idle)
        {
            Analytics.FinishCurrentPlay();
            Scrobbler.OnStopped();
        }
        if (ListenTogether.IsActive && ListenTogether.IsHost && Player.CurrentTrack != null)
        {
            var q = Player.ActiveQueue;
            var upcoming = q.Order.Skip(Math.Max(0, q.CurrentOrderIndex + 1)).Take(50).Select(i => q.Items[i]).ToList();
            _ = ListenTogether.BroadcastHostStateAsync(Player.CurrentTrack, upcoming, Player.PositionMs, playing);
        }
    }

    public async Task ReloadCurrentLyricsAsync(Track? trackOverride = null)
    {
        var track = trackOverride ?? Player.CurrentTrack;
        if (track == null || !AppSettings.Current.LyricsEnabled || track.IsRadio || track.IsPodcast) return;

        var lrcs = await Lyrics.FetchCandidatesAsync(track);
        if (!string.Equals(Player.CurrentTrack?.Id, track.Id, StringComparison.Ordinal)) return;

        CurrentLyricsCandidates = lrcs;
        ActiveLyricsTranslation = null;
        if (AppSettings.Current.LyricsTranslate && lrcs.Count > 0)
            await EnsureTranslationAsync();
        await Application.Current.Dispatcher.InvokeAsync(() => OnLyricsUpdated?.Invoke());
    }

    public async Task EnsureTranslationAsync()
    {
        var track = Player.CurrentTrack;
        var lyr = ActiveLyrics;
        if (track == null || lyr == null) { ActiveLyricsTranslation = null; return; }
        if (!AppSettings.Current.LyricsTranslate) return;

        var tr = await LyricsTranslator.TranslateAsync(lyr, string.IsNullOrEmpty(track.Id) ? track.Name : track.Id, LyricsTranslator.EffectiveTargetLanguage());
        if (string.Equals(Player.CurrentTrack?.Id, track.Id, StringComparison.Ordinal))
        {
            ActiveLyricsTranslation = tr;
            await Application.Current.Dispatcher.InvokeAsync(() => OnLyricsUpdated?.Invoke());
        }
    }

    public void CheckSponsorSkip()
    {
        if (!AppSettings.Current.SponsorBlockEnabled || CurrentSponsorSegments.Count == 0 || Player.Status != PlaybackStatus.Playing)
            return;
        long posMs = Player.PositionMs;
        if (posMs <= 0) return;

        double sec = posMs / 1000.0;
        bool jumpedBack = _lastSponsorCheckSec >= 0 && sec < _lastSponsorCheckSec - 0.5;
        _lastSponsorCheckSec = sec;

        for (int i = 0; i < CurrentSponsorSegments.Count; i++)
        {
            var seg = CurrentSponsorSegments[i];
            if (sec < seg.StartSec || (jumpedBack && sec >= seg.StartSec && sec <= seg.StartSec + 1.0))
                _disarmedSponsorIndices.Remove(i);

            if (!_disarmedSponsorIndices.Contains(i) && sec >= seg.StartSec && sec < seg.EndSec - 0.35)
            {
                _disarmedSponsorIndices.Add(i);
                Player.Seek((long)(seg.EndSec * 1000));
                Toast($"Skipped {seg.Category} segment");
                break;
            }
        }
    }

    public void RecordRecentSearch(RecentSearchEntry entry)
    {
        entry.TimestampUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        RecentSearches.RemoveAll(r => r.Kind == entry.Kind &&
            ((!string.IsNullOrEmpty(entry.Id) && r.Id == entry.Id) ||
             string.Equals(r.Title, entry.Title, StringComparison.OrdinalIgnoreCase)));
        RecentSearches.Insert(0, entry);
        if (RecentSearches.Count > 24) RecentSearches.RemoveRange(24, RecentSearches.Count - 24);
        SafeStorage.WriteJson(AppPaths.RecentSearchesFile, RecentSearches);
    }

    public void RemoveRecentSearch(RecentSearchEntry entry)
    {
        RecentSearches.Remove(entry);
        SafeStorage.WriteJson(AppPaths.RecentSearchesFile, RecentSearches);
    }

    public void ClearRecentSearches()
    {
        RecentSearches.Clear();
        SafeStorage.WriteJson(AppPaths.RecentSearchesFile, RecentSearches);
    }

    public bool IsEnhanced(string key) => AppSettings.Current.EnhancedCollections.Contains(key);

    public void ToggleEnhanced(string key)
    {
        if (AppSettings.Current.EnhancedCollections.Contains(key))
            AppSettings.Current.EnhancedCollections.Remove(key);
        else
            AppSettings.Current.EnhancedCollections.Add(key);
        AppSettings.Current.MarkDirty();
    }

    public void HideEnhancedTrack(string key, string trackId)
    {
        if (!_enhanceHidden.TryGetValue(key, out var set)) _enhanceHidden[key] = set = [];
        set.Add(trackId);
    }

    public async Task<List<Track>> GetEnhancedRecommendationsAsync(string key, List<Track> seedTracks)
    {
        if (seedTracks.Count == 0) return [];
        if (!_enhanceCache.TryGetValue(key, out var list) || list.Count == 0)
        {
            var collected = new List<Track>();
            if (IsSpotifyLoggedIn && (key == "liked" || key.StartsWith("spotify:playlist:", StringComparison.Ordinal)))
            {
                try
                {
                    var spItems = await SpotifyApi.GetEnhancedContextAsync(key == "liked" ? SpotifyApiClient.LikedSongsUri : key);
                    foreach (var item in spItems.Where(x => x.Recommended).Take(10))
                    {
                        var full = await SpotifyApi.GetTrackAsync(item.Uri);
                        if (full != null) { full.Uid = item.Uid; collected.Add(full); }
                    }
                }
                catch { }
            }
            if (collected.Count == 0)
            {
                var seeds = seedTracks.OrderBy(_ => Random.Shared.Next()).Take(2).ToList();
                foreach (var s in seeds)
                {
                    var r = await YouTube.GetRadioRecommendationsAsync(s, CancellationToken.None);
                    collected.AddRange(r);
                }
            }
            var existing = seedTracks.Select(t => t.Id).ToHashSet(StringComparer.Ordinal);
            list = collected
                .Where(t => !existing.Contains(t.Id) && !Player.ShouldSkip(t))
                .GroupBy(t => t.Id)
                .Select(g => g.First().Clone(recommended: true))
                .Take(12)
                .ToList();
            _enhanceCache[key] = list;
        }
        _enhanceHidden.TryGetValue(key, out var hidden);
        return list.Where(t => hidden == null || !hidden.Contains(t.Id)).ToList();
    }

    public void PlayRadioStation(RadioStation station)
    {
        Radio.RecordStationPlayed(station);
        Player.PlaySingle(station.ToTrack(), new PlayContext { Kind = "radio", Id = station.Uuid, Name = station.Name });
    }

    public bool IsCollectionSynced(string id) => DownloadSync.IsSynced(id);

    public void ToggleCollectionSync(string id, string title, IEnumerable<Track> tracks, bool deleteFilesOnDisable = false)
    {
        if (DownloadSync.IsSynced(id))
        {
            DownloadSync.DisableRule(id, deleteFilesOnDisable);
            Toast($"Offline sync turned off for '{title}'");
            return;
        }
        var kind = id == "liked" || id == SpotifyApiClient.LikedSongsUri ? SyncRuleKind.Liked
            : id.Contains("album", StringComparison.OrdinalIgnoreCase) ? SyncRuleKind.Album : SyncRuleKind.Playlist;
        var list = tracks.ToList();
        var acct = IsSpotifyLoggedIn ? (SpotifySession.ActiveAccount?.AccountId ?? "") : "";
        DownloadSync.EnableRule(id, kind, title, list.FirstOrDefault()?.Album.Images, list, acct);
        Toast($"Syncing '{title}' for offline playback");
    }

    public Task RunOfflineSyncPassAsync() => DownloadSync.RunSyncPassAsync(async rule =>
    {
        if (rule.Id == "liked") return LocalLibrary.LikedTracks.ToList();
        if (rule.Id == SpotifyApiClient.LikedSongsUri && IsSpotifyLoggedIn) return await SpotifyApi.GetLikedSongsAsync();
        if (rule.Id.StartsWith("local:", StringComparison.OrdinalIgnoreCase))
            return LocalLibrary.LocalPlaylists.FirstOrDefault(p => p.Id == rule.Id)?.Tracks.ToList();
        if (rule.Id.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
            return await SpotifyApi.GetPlaylistTracksAsync(rule.Id);
        if (rule.Id.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
            return (await SpotifyApi.GetAlbumAsync(rule.Id))?.Tracks.ToList();
        if (rule.Kind == SyncRuleKind.Album)
            return (await MusicBrainz.GetAlbumAsync(rule.Id) ?? await YtMusic.GetAlbumAsync(rule.Id))?.Tracks.ToList();
        return (await YtMusic.GetPlaylistAsync(rule.Id))?.Tracks.ToList();
    });

    private readonly Dictionary<string, Track?> _previewCardCache = new(StringComparer.OrdinalIgnoreCase);

    public async Task<Track?> ResolveCardPreviewTrackAsync(CardItem item)
    {
        if (item.Track != null) return item.Track;
        string cacheKey = $"{item.Kind}:{item.Id}";
        lock (_previewCardCache)
        {
            if (_previewCardCache.TryGetValue(cacheKey, out var cached))
                return cached;
        }

        static Track? PickTop(IEnumerable<Track> tracks, bool ranked = false)
        {
            Track? best = null;
            foreach (var t in tracks)
            {
                if (!t.Playable || string.IsNullOrWhiteSpace(t.Name) || t.IsRadio || t.IsPodcast) continue;
                if (best == null) best = t;
                if (ranked) break;
                if (t.ListenCount > best.ListenCount) best = t;
            }
            return best;
        }

        Track? found = null;
        try
        {
            switch (item.Kind)
            {
                case CardKind.Album when !string.IsNullOrEmpty(item.Id):
                {
                    Album? alb = null;
                    if (item.Id.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
                        alb = await SpotifyApi.GetAlbumAsync(item.Id);
                    alb ??= await MusicBrainz.GetAlbumAsync(item.Id) ?? await YtMusic.GetAlbumAsync(item.Id);
                    if (alb != null)
                    {
                        foreach (var t in alb.Tracks)
                        {
                            if (string.IsNullOrEmpty(t.Album.Id)) t.Album.Id = alb.Id;
                            if (string.IsNullOrEmpty(t.Album.Name)) t.Album.Name = alb.Name;
                            if (t.Album.Images.Count == 0) t.Album.Images = alb.Images;
                        }
                        found = PickTop(alb.Tracks);
                    }
                    break;
                }
                case CardKind.Artist when !string.IsNullOrEmpty(item.Id):
                {
                    if (item.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
                    {
                        var page = await SpotifyApi.GetArtistAsync(item.Id);
                        found = PickTop(page?.TopTracks ?? [], ranked: true);
                    }
                    else
                    {
                        var page = await YtMusic.GetArtistAsync(item.Id);
                        found = PickTop(page?.TopTracks ?? [], ranked: true);
                    }
                    break;
                }
                case CardKind.Playlist when !string.IsNullOrEmpty(item.Id):
                {
                    if (item.Id is "liked" || item.Id == SpotifyApiClient.LikedSongsUri)
                    {
                        var tracks = IsSpotifyLoggedIn ? await SpotifyApi.GetLikedSongsAsync() : [.. LocalLibrary.LikedTracks];
                        found = PickTop(tracks);
                    }
                    else if (item.Id.StartsWith("local:", StringComparison.OrdinalIgnoreCase))
                    {
                        found = PickTop(LocalLibrary.LocalPlaylists.FirstOrDefault(p => p.Id == item.Id)?.Tracks ?? []);
                    }
                    else if (item.Id.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase) && IsSpotifyLoggedIn)
                    {
                        found = PickTop(await SpotifyApi.GetPlaylistTracksAsync(item.Id));
                    }
                    else
                    {
                        found = PickTop((await YtMusic.GetPlaylistAsync(item.Id))?.Tracks ?? []);
                    }
                    break;
                }
            }
        }
        catch { }

        lock (_previewCardCache)
        {
            if (_previewCardCache.Count >= 64) _previewCardCache.Clear();
            _previewCardCache[cacheKey] = found;
        }
        return found;
    }

    public Task<List<SmartMix>> GetSmartMixesAsync(bool force = false, CancellationToken ct = default)
    {
        var liked = IsSpotifyLoggedIn
            ? (RuleSources.GetCachedLikedTracks() is { Count: > 0 } cached ? cached : LocalLibrary.LikedTracks)
            : LocalLibrary.LikedTracks;

        var lib = IsSpotifyLoggedIn
            ? RuleSources.GetAllCachedAlbumTracks().Concat(LocalLibrary.LocalTracks).ToList()
            : LocalLibrary.LocalTracks;

        var input = new SmartListsInput
        {
            Events = Analytics.Events.ToList(),
            LikedTracks = liked.ToList(),
            LibraryTracks = lib,
            IsExcluded = tr => Player.ShouldSkip(tr) || ContentFilter.KeepOutOfAutoPicks(tr),
            FetchSimilarAsync = async (seed, _, ctok) =>
            {
                if (IsSpotifyLoggedIn && seed.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase))
                {
                    var sp = await SpotifyApi.GetRadioTracksAsync(seed.Id, ctok);
                    if (sp.Count > 0) return sp;
                }
                return await YouTube.GetRadioRecommendationsAsync(seed, ctok);
            }
        };

        return SmartLists.GetOrBuildAsync(input, force, ct);
    }

    public List<PoolEntry> BuildRulePool()
    {
        var playlists = new List<(string PlaylistId, IEnumerable<Track> Tracks)>();
        foreach (var lp in LocalLibrary.LocalPlaylists)
            playlists.Add((lp.Id, lp.Tracks));
        if (IsSpotifyLoggedIn)
        {
            foreach (var (plId, _, trs) in RuleSources.GetAllCachedPlaylists())
                playlists.Add((plId, trs));
        }

        var liked = IsSpotifyLoggedIn
            ? (RuleSources.GetCachedLikedTracks() is { Count: > 0 } cachedLiked ? cachedLiked : LocalLibrary.LikedTracks)
            : LocalLibrary.LikedTracks;

        return RuleListsService.BuildPool(new RulePoolInput
        {
            LocalFiles = LocalLibrary.LocalTracks,
            Downloads = Downloads.Items.Where(d => d.Status == "Completed").Select(d => d.Track),
            Liked = liked,
            Playlists = playlists,
            Albums = IsSpotifyLoggedIn ? RuleSources.GetAllCachedAlbumTracks() : [],
            History = Analytics.Events,
            ArtistGenres = MusicBrainz.GenresStore.GetSnapshot()
        });
    }

    public Task SyncRuleSourcesAsync(bool force = false, CancellationToken ct = default)
    {
        if (!IsSpotifyLoggedIn) return Task.CompletedTask;
        var cb = new RuleSourcesSyncCallbacks
        {
            FetchLikedAsync = async c => await SpotifyApi.GetLikedSongsAsync(ct: c),
            FetchPlaylistsAsync = async c =>
            {
                await SpotifySession.ReloadLibraryAsync(c);
                return SpotifySession.Library.Playlists.ToList();
            },
            FetchAlbumsAsync = async c =>
            {
                await SpotifySession.ReloadLibraryAsync(c);
                return SpotifySession.Library.Albums.ToList();
            },
            FetchPlaylistTracksAsync = async (id, c) => await SpotifyApi.GetPlaylistTracksAsync(id, ct: c),
            FetchAlbumTracksAsync = async (id, c) => (await SpotifyApi.GetAlbumAsync(id, c))?.Tracks
        };
        return RuleSources.SyncMissingAsync(cb, force: force, ct: ct);
    }

    public List<Track> BuildStationFamiliarPool()
    {
        var seen = new HashSet<string>(StringComparer.Ordinal);
        var list = new List<Track>();
        void AddAll(IEnumerable<Track> src)
        {
            foreach (var t in src)
            {
                if (t == null || string.IsNullOrWhiteSpace(t.Name)) continue;
                string key = !string.IsNullOrEmpty(t.Id) ? t.Id : $"{t.ArtistLine}|{t.Name}";
                if (seen.Add(key)) list.Add(t);
            }
        }
        if (IsSpotifyLoggedIn)
            AddAll(RuleSources.GetCachedLikedTracks());
        AddAll(LocalLibrary.LikedTracks);
        AddAll(LocalLibrary.LocalTracks);
        AddAll(Analytics.Events.Select(ev => new Track
        {
            Id = ev.TrackId,
            Name = ev.TrackName,
            Artists = string.IsNullOrEmpty(ev.ArtistName) ? [] : [new ArtistRef { Id = ev.ArtistId, Name = ev.ArtistName }],
            Album = new AlbumRef
            {
                Id = ev.AlbumId,
                Name = ev.AlbumName,
                Images = string.IsNullOrEmpty(ev.CoverUrl) ? [] : [new MediaImage { Url = ev.CoverUrl }]
            },
            DurationMs = ev.DurationMs
        }).Reverse().Take(300));
        return list;
    }

    public async Task<Track?> ResolveCatalogTrackAsync(Track candidate, CancellationToken ct = default)
    {
        if (candidate == null || string.IsNullOrWhiteSpace(candidate.Name)) return null;
        if (candidate.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase) && candidate.Playable)
            return candidate;

        string q = string.IsNullOrWhiteSpace(candidate.ArtistLine) || candidate.ArtistLine == "Unknown Artist"
            ? candidate.Name
            : $"{candidate.Name} {candidate.ArtistLine}";
        try
        {
            if (IsSpotifyLoggedIn)
            {
                var sp = await SpotifyApi.SearchKindAsync(q, "songs", 0, 5, ct);
                var hit = sp.Tracks.FirstOrDefault();
                if (hit != null) return hit;
            }
            var ytm = await YtMusic.SearchSongsAsync(q, 5, ct);
            return ytm.FirstOrDefault() ?? candidate;
        }
        catch
        {
            return candidate;
        }
    }

    public Task<List<Track>> GenerateStationBatchAsync(CustomStation station, bool starting = true, int batchSize = 30, CancellationToken ct = default)
    {
        var q = Player.ActiveQueue;
        var excludeKeys = q.Items.Select(StationMixService.TrackDedupKey).ToHashSet(StringComparer.Ordinal);
        var sources = new StationMixSources
        {
            LikedTracks = LocalLibrary.LikedTracks,
            LocalTracks = LocalLibrary.LocalTracks,
            HistoryTracks = BuildStationFamiliarPool(),
            ListenBrainzUserToken = Scrobbler.Secrets.ListenBrainzToken,
            ExcludeTrackKeys = excludeKeys,
            SearchArtistMbidAsync = async (name, ctok) =>
            {
                var res = await MusicBrainz.SearchArtistsAsync(name, 1, ctok);
                return res.FirstOrDefault()?.Id;
            },
            ResolveTrackAsync = ResolveCatalogTrackAsync,
            FallbackDiscoveryAsync = async (seed, ctok) =>
            {
                string query = !string.IsNullOrWhiteSpace(seed.ArtistName) ? $"{seed.Name} {seed.ArtistName}" : seed.Name;
                if (string.IsNullOrWhiteSpace(query)) return [];
                return await YtMusic.SearchSongsAsync(query, 12, ctok);
            }
        };
        return StationMix.GenerateBatchAsync(station, sources, batchSize, starting, ct);
    }

    public Task RunArtistEventsScanAsync(bool force = false, CancellationToken ct = default)
    {
        var artists = new List<Artist>();
        if (IsSpotifyLoggedIn)
            artists.AddRange(SpotifySession.Library.Artists);

        var stats = Analytics.GetDetailedStats(365);
        foreach (var topA in stats.TopArtists.Take(20))
        {
            if (artists.All(a => !string.Equals(a.Name, topA.Name, StringComparison.OrdinalIgnoreCase)))
                artists.Add(new Artist { Id = topA.ArtistId, Name = topA.Name });
        }
        if (artists.Count == 0) return Task.CompletedTask;

        return ArtistEvents.ScanAsync(
            artists,
            resolveArtistUriAsync: async (name, ctok) =>
            {
                var found = await SpotifyApi.SearchKindAsync(name, "artists", 0, 1, ctok);
                return found.Artists.FirstOrDefault()?.Id;
            },
            fetchSpotifyArtistEventsAsync: async (uri, ctok) =>
            {
                var page = await SpotifyApi.GetArtistAsync(uri, ctok);
                var (concerts, nearby, loc) = await SpotifyApi.GetArtistConcertsAsync(uri, true, ctok);
                var combined = concerts.Concat(nearby).ToList();
                var upcoming = page?.Upcoming ?? [];
                return new ArtistEventsScanResult(combined, upcoming, loc);
            },
            fetchMbUpcomingAsync: (pool, ctok) => MusicBrainz.GetUpcomingReleaseGroupsAsync(
                pool.Select(a => a.Name).Where(n => !string.IsNullOrWhiteSpace(n)).Distinct(StringComparer.OrdinalIgnoreCase).Take(12).ToList(),
                DateTime.UtcNow.Date,
                ctok),
            force: force,
            ct: ct);
    }

    public void Dispose()
    {
        Analytics.FinishCurrentPlay();
        Analytics.FlushPendingSaves();
        AppSettings.Current.SaveImmediate();
        VideoMode.PersistExitState();
        VideoMode.Dispose();
        Cast.Dispose();
        PhoneRemote.Dispose();
        ListenTogether.Dispose();
        DiscordRpc.Dispose();
        Player.Dispose();
    }
}

internal sealed class CompositeStreamResolver(
    YouTubeStreamService yt, SpotifySessionService spSession, SpotifyApiClient spApi, ContentFilterService contentFilter) : IStreamResolver
{
    public Task<(string Url, string MimeType, YouTubeMatch Match)?> ResolveAudioStreamAsync(
        Track track, AudioQuality quality, CancellationToken ct) =>
        yt.ResolveAudioStreamAsync(track, quality, ct);

    public Task<List<(long StartMs, long EndMs)>> GetSkipSegmentsMsAsync(string videoId, long durationMs, CancellationToken ct) =>
        yt.GetSkipSegmentsMsAsync(videoId, durationMs, ct);

    public void ForgetStream(string videoId) => yt.ForgetStream(videoId);

    public async Task<List<Track>> GetRadioRecommendationsAsync(Track seed, CancellationToken ct)
    {
        List<Track> recs;
        if (spSession.State == SpotifySessionState.Connected && seed.Id.StartsWith("spotify:", StringComparison.Ordinal))
        {
            var spRadio = await spApi.GetRadioTracksAsync(seed.Id, ct);
            if (spRadio.Count > 0)
            {
                recs = spRadio;
                contentFilter.AnnotateTracks(recs);
                recs.RemoveAll(contentFilter.KeepOutOfAutoPicks);
                return recs;
            }
        }
        recs = await yt.GetRadioRecommendationsAsync(seed, ct);
        contentFilter.AnnotateTracks(recs);
        recs.RemoveAll(contentFilter.KeepOutOfAutoPicks);
        return recs;
    }
}
