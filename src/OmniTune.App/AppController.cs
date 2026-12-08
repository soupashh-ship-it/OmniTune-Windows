using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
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
    public CastDiscoveryService CastDiscovery { get; }
    public CastingService Cast { get; }
    public DiscordRpcService DiscordRpc { get; }
    public ScrobblerService Scrobbler { get; }
    public AnalyticsService Analytics { get; }
    public HomeLayoutConfig HomeLayout { get; private set; }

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
        PhoneRemote = new PhoneRemoteServer(Player);
        CastDiscovery = new CastDiscoveryService();
        Cast = new CastingService(CastDiscovery, YouTube);
        DiscordRpc = new DiscordRpcService();
        Scrobbler = new ScrobblerService();
        Analytics = new AnalyticsService();
        HomeLayout = SafeStorage.ReadJson<HomeLayoutConfig>(AppPaths.HomeLayoutFile);
        RecentSearches = SafeStorage.ReadJson<List<RecentSearchEntry>>(AppPaths.RecentSearchesFile);

        Player.Resolver = new CompositeStreamResolver(YouTube, SpotifySession, SpotifyApi);
        Player.LocalDownloadLookup = id => Downloads.GetDownloadedPath(id);
        Player.PodcastSpeechLookup = tr =>
        {
            var show = Podcasts.Subscriptions.FirstOrDefault(s => s.FeedUrl == tr.PodcastFeedUrl);
            return (show?.VoiceBoostOverride ?? AppSettings.Current.PodcastVoiceBoost,
                    show?.TrimSilenceOverride ?? AppSettings.Current.PodcastTrimSilence);
        };

        Player.OnTrackChanged += HandleTrackChanged;
        Player.OnChanged += HandlePlayerStateChanged;
        Player.OnErrorToast += msg => Toast(msg, isError: true);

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
    }

    public void Navigate(RouteKind kind, string id = "", string title = "")
    {
        var route = new AppRoute(kind, id, title);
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

    public void SaveHomeLayout() => SafeStorage.WriteJson(AppPaths.HomeLayoutFile, HomeLayout);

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
    }

    private void HandlePlayerStateChanged()
    {
        bool playing = Player.Status == PlaybackStatus.Playing;
        DiscordRpc.UpdatePresence(Player.CurrentTrack, playing, Player.PositionMs);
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

    public void Dispose()
    {
        Analytics.FinishCurrentPlay();
        Analytics.FlushPendingSaves();
        AppSettings.Current.SaveImmediate();
        Cast.Dispose();
        PhoneRemote.Dispose();
        ListenTogether.Dispose();
        DiscordRpc.Dispose();
        Player.Dispose();
    }
}

internal sealed class CompositeStreamResolver(
    YouTubeStreamService yt, SpotifySessionService spSession, SpotifyApiClient spApi) : IStreamResolver
{
    public Task<(string Url, string MimeType, YouTubeMatch Match)?> ResolveAudioStreamAsync(
        Track track, AudioQuality quality, CancellationToken ct) =>
        yt.ResolveAudioStreamAsync(track, quality, ct);

    public void ForgetStream(string videoId) => yt.ForgetStream(videoId);

    public async Task<List<Track>> GetRadioRecommendationsAsync(Track seed, CancellationToken ct)
    {
        if (spSession.State == SpotifySessionState.Connected && seed.Id.StartsWith("spotify:", StringComparison.Ordinal))
        {
            var spRadio = await spApi.GetRadioTracksAsync(seed.Id, ct);
            if (spRadio.Count > 0) return spRadio;
        }
        return await yt.GetRadioRecommendationsAsync(seed, ct);
    }
}
