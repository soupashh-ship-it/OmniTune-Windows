using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Analytics;
using OmniTune.Services.LocalLibrary;
using OmniTune.Services.Lyrics;
using OmniTune.Services.Spotify;

namespace OmniTune.App.Views;

public partial class MainWindow : Window
{
    private readonly DispatcherTimer _uiTick;
    private readonly WindowsShellService _winShell;
    internal WindowsShellService GetShell() => _winShell;
    private MiniPlayerWindow? _miniWindow;
    private VideoPopupWindow? _videoPopupWindow;
    private VideoViewControl? _npVideoView;
    private bool _sidebarCollapsed;
    private bool _moreNavOpen;
    private int _routeAnimGen;
    private Func<double, bool>? _routeFrameCb;
    private string _activeRightPanel = "";
    private string _activeNpTab = "lyrics";
    private int _lastScrolledLyricIndex = -1;
    private string? _lastBarCoverUrl;
    private DispatcherTimer? _paletteDebounceTimer;
    private System.Threading.CancellationTokenSource? _paletteSearchCts;
    private readonly List<PaletteEntry> _paletteEntries = [];
    private List<PaletteRecentItem> _paletteRecents = [];
    private sealed record PaletteRecentItem(string Key, string Label, string Subtitle, string Badge);
    private sealed record PaletteEntry(string Key, string Label, string Subtitle, string Badge, Action Run, Action? Enqueue = null)
    {
        public override string ToString() => string.IsNullOrEmpty(Subtitle) ? $"[{Badge}] {Label}" : $"[{Badge}] {Label} — {Subtitle}";
    }
    private DispatcherTimer? _sleepTimer;
    private enum SleepTimerMode { Off, Timed, EndOfTrack, EndOfChapter }
    private SleepTimerMode _sleepMode;
    private DateTime _sleepUntilUtc;
    private string _sleepTargetTrackId = "";
    private long _sleepChapterEndMs = -1;
    private string? _lastPreviewCoverUrl;
    private bool _isScreenshotMode;

    private readonly List<(string Label, Action Run)> _paletteCommands = [];

    private static Brush ResBrush(string key) => (Brush)Application.Current.Resources[key];
    private static FontFamily ResFont(string key) => (FontFamily)Application.Current.Resources[key];
    private static Style ResStyle(string key) => (Style)Application.Current.Resources[key];
    private static CornerRadius ResCorner(string key) => (CornerRadius)Application.Current.Resources[key];

    public MainWindow()
    {
        InitializeComponent();
        FocusScopeHelper.Install(this);

        _winShell = new WindowsShellService(this);
        _winShell.OnShowMain += ShowMainFromTray;
        _winShell.OnToggleMini += () => OnOpenMiniPlayer(this, new RoutedEventArgs());
        _winShell.OnQuit += () => { AppSettings.Current.CloseToTray = false; Close(); };
        _winShell.OnForwardedArg += HandleForwardedArg;
        _winShell.OnGlobalShortcut += id => Dispatcher.InvokeAsync(() => ExecuteShortcutAction(id));
        AppController.Current.ListenTogether.OnChanged += () => Dispatcher.InvokeAsync(() =>
        {
            if (_activeRightPanel == "jam") RebuildJamPanel();
        });
        AppController.Current.Cast.OnChanged += () => Dispatcher.InvokeAsync(() =>
        {
            if (_activeRightPanel == "cast") RebuildCastPanel();
        });

        VisualizerCtrl.AttachEngine(AppController.Current.Engine);
        PageMotion.AttachStage(PageStageGrid, CoverFlightCanvas);

        _npVideoView = new VideoViewControl(VideoViewControl.ViewStyle.Inline);
        _npVideoView.PopOutClicked += () => AppController.Current.VideoMode.OpenPopup();
        _npVideoView.MoreClicked += anchor => VideoPopupWindow.ShowVideoContextMenu(this, anchor, isPopupWindow: false);
        NpCoverHostGrid.Children.Add(_npVideoView);

        AppController.Current.VideoMode.OnStateChanged += () => Dispatcher.InvokeAsync(SyncVideoUiState);
        AppController.Current.VideoMode.OnOpenPopupRequested += () => Dispatcher.InvokeAsync(OpenOrFocusVideoPopup);
        AppController.Current.VideoMode.OnClosePopupRequested += () => Dispatcher.InvokeAsync(() => { _videoPopupWindow?.Close(); _videoPopupWindow = null; });
        AppController.Current.VideoMode.OnEnsureNowPlayingRequested += () => Dispatcher.InvokeAsync(() =>
        {
            if (NowPlayingOverlay.Visibility != Visibility.Visible)
                OnToggleNowPlaying(this, new RoutedEventArgs());
        });

        SourceInitialized += (_, _) =>
        {
            ThemeManager.ApplyWindowChromeAttributes(this, ThemeManager.Instance.CurrentPalette.IsLight, AppSettings.Current.MicaBackdrop);
            if (PresentationSource.FromVisual(this) is System.Windows.Interop.HwndSource hwndSrc)
            {
                hwndSrc.AddHook((IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled) =>
                {
                    if (msg == 0x007E /* WM_DISPLAYCHANGE */)
                        FrameClock.RefreshDisplayInfo();
                    else if (msg == 0x001A /* WM_SETTINGCHANGE */)
                    {
                        FrameClock.RefreshDisplayInfo();
                        FrameClock.RefreshWheelLines();
                    }
                    return IntPtr.Zero;
                });
            }
        };
        ThemeManager.Instance.OnThemeChanged += () => Dispatcher.InvokeAsync(() =>
        {
            GrainOverlay.Visibility = AppSettings.Current.Grain ? Visibility.Visible : Visibility.Collapsed;
            ThemeManager.ApplyWindowChromeAttributes(this, ThemeManager.Instance.CurrentPalette.IsLight, AppSettings.Current.MicaBackdrop);
            HighlightActiveNav(AppController.Current.CurrentRoute.Kind);
            SyncPlayerBar();
            SyncAccountBadge();
            SettingsPage.NotifyExternalSync();
        });

        AppController.Current.OnRouteChanged += route => Dispatcher.InvokeAsync(() =>
        {
            try { RenderRoute(route); }
            catch (Exception ex) { AppLogger.Error("UI", $"RenderRoute({route.Kind}) failed", ex); }
        });
        AppController.Current.OnToast += ShowToast;
        AppController.Current.OnLyricsUpdated += () => Dispatcher.InvokeAsync(RebuildNowPlayingRightTab);
        AppController.Current.OnPodcastExtrasUpdated += () => Dispatcher.InvokeAsync(() => { SyncPlayerBar(); RebuildNowPlayingRightTab(); });
        AppController.Current.Radio.OnLiveTitleChanged += _ => Dispatcher.InvokeAsync(() => { SyncPlayerBar(); RebuildNowPlayingRightTab(); });
        AppController.Current.Player.OnChanged += () => Dispatcher.InvokeAsync(SyncPlayerBar);
        AppController.Current.Player.OnTrackChanged += track => Dispatcher.InvokeAsync(() =>
        {
            if (_sleepMode is SleepTimerMode.EndOfTrack or SleepTimerMode.EndOfChapter &&
                !string.IsNullOrEmpty(_sleepTargetTrackId) &&
                track.Id != _sleepTargetTrackId)
            {
                bool wasChapter = _sleepMode == SleepTimerMode.EndOfChapter;
                CancelSleepTimer();
                AppController.Current.Player.Pause();
                AppController.Current.Toast(wasChapter ? "Sleep timer paused at end of chapter" : "Sleep timer paused at end of track");
            }
            SyncPlayerBar();
        });
        AppController.Current.LocalLibrary.OnChanged += () => Dispatcher.InvokeAsync(RefreshSidebarPlaylists);
        AppController.Current.SpotifySession.OnSessionChanged += () => Dispatcher.InvokeAsync(() => { SyncAccountBadge(); RefreshSidebarPlaylists(); });
        AppController.Current.SpotifySession.OnLibraryChanged += () => Dispatcher.InvokeAsync(RefreshSidebarPlaylists);

        BarSeek.OnSeekRequested += ms => AppController.Current.Player.Seek(ms);
        NpSeek.OnSeekRequested += ms => AppController.Current.Player.Seek(ms);
        VolumeKnob.SetValue(AppController.Current.Player.Volume);
        VolumeKnob.OnValueChanged += v => AppController.Current.Player.Volume = v;

        _uiTick = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
        _uiTick.Tick += (_, _) => OnUiTick();
        _uiTick.Start();

        I18n.OnLanguageChanged += () => Dispatcher.InvokeAsync(() =>
        {
            ApplyLocalization();
            SyncPlayerBar();
        });

        BuildPaletteCommands();
        ApplyLocalization();
        RefreshSidebarPlaylists();
        SyncAccountBadge();
        SyncPlayerBar();
        ApplyUiZoom();
        RestoreSidebarAndWindowState();
        RenderRoute(AppController.Current.CurrentRoute);

        if (!AppSettings.Current.FirstRunCompleted &&
            AppController.Current.SpotifySession.State == SpotifySessionState.Disconnected)
        {
            ConnectOverlay.Visibility = Visibility.Visible;
        }

        OmniTune.Services.Shipping.UpdaterService.ScheduleStartupAutoCheck(
            Environment.GetCommandLineArgs().Contains("--screenshot", StringComparer.OrdinalIgnoreCase),
            msg => Dispatcher.InvokeAsync(() => ShowToast(msg, false, null)));

        if (!Environment.GetCommandLineArgs().Contains("--screenshot", StringComparer.OrdinalIgnoreCase))
        {
            var unreportedCrash = CrashDumpService.ConsumeUnreportedCrash();
            if (!string.IsNullOrEmpty(unreportedCrash))
            {
                Dispatcher.InvokeAsync(() =>
                    ToastHost.Show(
                        $"OmniTune recovered from an unexpected crash ({unreportedCrash}).",
                        ToastKind.Warning,
                        () => { try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(AppPaths.CrashesDir) { UseShellExecute = true }); } catch { } },
                        "Open Crashes"),
                    DispatcherPriority.ApplicationIdle);
            }
        }
    }

    private int _tickCount;

    private void OnUiTick()
    {
        _tickCount++;
        var p = AppController.Current.Player;
        bool isLive = p.CurrentTrack?.IsRadio == true;
        BarSeek.IsLive = NpSeek.IsLive = isLive;
        BarSeek.BufferedFraction = NpSeek.BufferedFraction = p.BufferFraction;
        BarSeek.SponsorSegments = NpSeek.SponsorSegments = AppController.Current.CurrentSponsorSegments;
        var chs = AppController.Current.ActivePodcastChapters;
        BarSeek.Chapters = NpSeek.Chapters = chs;
        var chMarks = chs.Count > 0 ? chs.Select(c => c.StartMs).Where(ms => ms > 0).ToList() : [];
        BarSeek.ChapterMarks = NpSeek.ChapterMarks = chMarks;
        BarSeek.UpdateProgress(p.PositionMs, p.DurationMs);
        NpSeek.UpdateProgress(p.PositionMs, p.DurationMs);

        var elStr = isLive ? "LIVE" : TimeSpan.FromMilliseconds(Math.Max(0, p.PositionMs)).ToString(@"mm\:ss");
        var durStr = isLive ? "" : TimeSpan.FromMilliseconds(Math.Max(0, p.DurationMs)).ToString(@"mm\:ss");
        TxtElapsed.Text = NpElapsed.Text = elStr;
        TxtDuration.Text = NpDuration.Text = durStr;

        AppController.Current.CheckSponsorSkip();
        CheckSleepTimerProgress(p);
        SyncPreviewFloatingBadge(p);
        if (_tickCount % 10 == 0) p.CheckPrefetch();
        if (p.CurrentTrack != null)
        {
            bool playing = p.Status == PlaybackStatus.Playing;
            AppController.Current.Analytics.Progress(p.PositionMs, playing, p.DurationMs);
            AppController.Current.Scrobbler.OnProgress(p.PositionMs, playing, p.DurationMs);
        }

        if (_tickCount % 50 == 0 && p.CurrentTrack?.IsPodcast == true && p.Status == PlaybackStatus.Playing)
        {
            AppController.Current.Podcasts.UpdateProgress(p.CurrentTrack.Id, p.PositionMs, p.DurationMs);
            long savedDelta = AppController.Current.Engine.ConsumeSilenceTrimmedDeltaMs();
            if (savedDelta > 0)
                AppController.Current.Podcasts.AddSavedTimeMs(p.CurrentTrack.PodcastFeedUrl, savedDelta);
        }
        if (_tickCount % 144_000 == 0 && AppSettings.Current.NewReleaseNotifications)
            _ = AppController.Current.CheckNewReleasesNotificationAsync();

        if (_tickCount % 120 == 0 && isLive && p.Status == PlaybackStatus.Playing && !string.IsNullOrEmpty(p.CurrentTrack?.StreamUrl))
            _ = AppController.Current.Radio.ProbeIcyTitleAsync(p.CurrentTrack.StreamUrl);

        if (NowPlayingOverlay.Visibility == Visibility.Visible && _activeNpTab == "lyrics")
            HighlightActiveLyricLine(p.PositionMs);

        if (VisualizerOverlay.Visibility == Visibility.Visible)
        {
            var lyr = AppController.Current.ActiveLyrics;
            long clk = LyricsUi.CurrentLyricsClockMs(p.CurrentTrack, lyr);
            var cur = lyr?.Lines.LastOrDefault(l => l.TimeMs <= clk);
            VizLyricTxt.Text = AppSettings.Current.VisualizerLyrics ? (cur?.Text ?? "") : "";
        }
    }

    private void RenderRoute(AppRoute route)
    {
        BtnBack.IsEnabled = AppController.Current.CanGoBack;
        BtnForward.IsEnabled = AppController.Current.CanGoForward;
        HighlightActiveNav(route.Kind);

        var prevRoute = AppController.Current.PreviousRoute;
        var dir = AppController.Current.LastNavigation;
        PageMotion.RecordNavigation(prevRoute, route, dir);
        PageMotion.PrepareReverseSeek(prevRoute, route, dir);

        var nextContent = route.Kind switch
        {
            RouteKind.Home => PagesPart1.BuildHomePage(),
            RouteKind.Search => PagesPart1.BuildSearchPage(route.Id),
            RouteKind.Library => PagesPart1.BuildLibraryPage(),
            RouteKind.Liked or RouteKind.Playlist or RouteKind.Album => PagesPart1.BuildCollectionPage(route),
            RouteKind.Artist => route.Id.StartsWith("concerts:", StringComparison.OrdinalIgnoreCase)
                ? RadioAndConcertsPages.BuildArtistConcertsPage(route.Id["concerts:".Length..], route.Title)
                : PagesPart1.BuildArtistPage(route.Id, route.Title),
            RouteKind.Profile => SecondaryPages.BuildProfilePage(route.Id, route.Title),
            RouteKind.SmartLists => SecondaryPages.BuildSmartListsPage(route.Id, route.Title),
            RouteKind.LocalFiles => PagesPart2.BuildLocalFilesPage(),
            RouteKind.Downloads => PagesPart2.BuildDownloadsPage(),
            RouteKind.Radio => PagesPart2.BuildRadioPage(),
            RouteKind.Podcasts => PagesPart2.BuildPodcastsPage(),
            RouteKind.NewReleases => ExtraFeatures.BuildNewReleasesPage(),
            RouteKind.Stats => PagesPart2.BuildStatsPage(),
            RouteKind.Blend => ExtraFeatures.BuildBlendPage(),
            RouteKind.RuleLists => PagesPart2.BuildRuleListsPage(),
            RouteKind.Settings => SettingsPage.Build(),
            _ => PagesPart1.BuildHomePage()
        };

        var oldContent = PageHost.Content;
        int gen = ++_routeAnimGen;
        if (_routeFrameCb != null)
        {
            FrameClock.Unsubscribe(_routeFrameCb);
            _routeFrameCb = null;
            Motion.ReleaseGpuCache(PrevPageHost);
            Motion.ReleaseGpuCache(PageHost);
        }

        PrevPageHost.Content = null;
        PrevPageHost.Visibility = Visibility.Collapsed;

        if (oldContent == null || !Motion.ArePageTransitionsEnabled || !IsLoaded)
        {
            PageMotion.CancelActiveFlight();
            PageHost.Content = nextContent;
            PageHost.Opacity = 1.0;
            var (_, _, curTr) = Motion.EnsureTransforms(PageHost);
            curTr.X = curTr.Y = 0;
            return;
        }

        bool sharedFlight = PageMotion.TryStartSharedFlight(dir, prevRoute, route);
        double durMs = sharedFlight ? 240.0 : (dir == RouteNavDirection.Replace ? Motion.PageReplaceMs : Motion.PageSlideMs);
        double inShift = sharedFlight || dir == RouteNavDirection.Replace ? 0.0 : (dir == RouteNavDirection.Back ? -24.0 : 24.0);
        double outShift = sharedFlight || dir == RouteNavDirection.Replace ? 0.0 : (dir == RouteNavDirection.Back ? 12.0 : -12.0);
        double fadeDelay = sharedFlight ? 0.15 : (dir == RouteNavDirection.Replace ? 0.08 : 0.28);

        var (_, _, prevTr) = Motion.EnsureTransforms(PrevPageHost);
        var (_, _, nextTr) = Motion.EnsureTransforms(PageHost);

        PageHost.Content = null;
        PrevPageHost.Opacity = 1.0;
        prevTr.X = prevTr.Y = 0.0;
        PrevPageHost.Content = oldContent;
        PrevPageHost.Visibility = Visibility.Visible;

        PageHost.Opacity = 0.0;
        nextTr.X = inShift;
        nextTr.Y = dir == RouteNavDirection.Replace ? 4.0 : 0.0;
        PageHost.Content = nextContent;

        Motion.AcquireGpuCache(PrevPageHost);
        Motion.AcquireGpuCache(PageHost);

        var easeAccel = Motion.GetEasing(MotionEase.Accelerate);
        var easeDecel = Motion.GetEasing(MotionEase.Decelerate);
        var easeStd = Motion.GetEasing(MotionEase.Standard);
        double startMs = FrameClock.RealNowMs;

        _routeFrameCb = now =>
        {
            if (gen != _routeAnimGen || !IsLoaded)
            {
                Motion.ReleaseGpuCache(PrevPageHost);
                Motion.ReleaseGpuCache(PageHost);
                _routeFrameCb = null;
                return false;
            }

            double t = Math.Clamp((now - startMs) / durMs, 0.0, 1.0);

            // Outgoing layer finishes within first 40% (no muddying)
            if (PrevPageHost.Visibility == Visibility.Visible)
            {
                double outU = Math.Clamp(t / 0.40, 0.0, 1.0);
                PrevPageHost.Opacity = 1.0 - outU;
                prevTr.X = outShift * (easeAccel?.Ease(outU) ?? outU);
                if (outU >= 1.0)
                {
                    PrevPageHost.Visibility = Visibility.Collapsed;
                    PrevPageHost.Content = null;
                    prevTr.X = 0.0;
                    Motion.ReleaseGpuCache(PrevPageHost);
                }
            }

            // Incoming layer glides smoothly over whole window while fading in after fadeDelay
            double slideE = easeDecel?.Ease(t) ?? t;
            nextTr.X = inShift * (1.0 - slideE);
            nextTr.Y = dir == RouteNavDirection.Replace ? 4.0 * (1.0 - slideE) : 0.0;
            double fadeU = Math.Clamp((t - fadeDelay) / Math.Max(0.05, 1.0 - fadeDelay), 0.0, 1.0);
            PageHost.Opacity = easeStd?.Ease(fadeU) ?? fadeU;

            if (t >= 1.0)
            {
                PageHost.Opacity = 1.0;
                nextTr.X = nextTr.Y = 0.0;
                if (PrevPageHost.Visibility == Visibility.Visible)
                {
                    PrevPageHost.Visibility = Visibility.Collapsed;
                    PrevPageHost.Content = null;
                    Motion.ReleaseGpuCache(PrevPageHost);
                }
                Motion.ReleaseGpuCache(PageHost);
                _routeFrameCb = null;
                return false;
            }
            return true;
        };
        FrameClock.Subscribe(_routeFrameCb);
    }

    private void HighlightActiveNav(RouteKind kind)
    {
        void StyleNav(Button b, SvgIcon? ic, TextBlock lbl, bool active)
        {
            if (active) b.Bg("OverlaySelected");
            else b.Background = Brushes.Transparent;
            lbl.Fg(active ? "FgPrimary" : "FgSecondary");
            lbl.FontWeight = active ? FontWeights.SemiBold : FontWeights.Normal;
            ic?.Tint(active ? "AccentBase" : "FgSecondary");
        }

        StyleNav(NavHome, IconHome, LblHome, kind == RouteKind.Home);
        StyleNav(NavSearch, IconSearch, LblSearch, kind == RouteKind.Search);
        StyleNav(NavLibrary, IconLibrary, LblLibrary, kind is RouteKind.Library or RouteKind.Liked or RouteKind.Playlist or RouteKind.SmartLists);
        StyleNav(NavSettings, IconSettings, LblSettings, kind == RouteKind.Settings);

        StyleNav(NavDownloads, IconDownloads, LblDownloads, kind == RouteKind.Downloads);
        StyleNav(NavLocalFiles, IconLocal, LblLocal, kind == RouteKind.LocalFiles);
        StyleNav(NavRadio, IconRadio, LblRadio, kind == RouteKind.Radio);
        StyleNav(NavPodcasts, IconPodcasts, LblPodcasts, kind == RouteKind.Podcasts);
        StyleNav(NavNewReleases, IconReleases, LblReleases, kind == RouteKind.NewReleases);
        StyleNav(NavStats, IconStats, LblStats, kind == RouteKind.Stats);
        StyleNav(NavBlend, IconBlend, LblBlend, kind == RouteKind.Blend);
        StyleNav(NavRuleLists, IconRules, LblRules, kind == RouteKind.RuleLists);
    }

    private void SyncPlayerBar()
    {
        var p = AppController.Current.Player;
        var t = p.CurrentTrack;
        bool isPlaying = p.Status == PlaybackStatus.Playing;

        BarSeek.SetPlaying(isPlaying);
        NpSeek.SetPlaying(isPlaying);

        BarLeftCluster.Visibility = t == null ? Visibility.Hidden : Visibility.Visible;
        BarTitle.Text = t?.Name ?? "";
        var radioLive = AppController.Current.Radio.CurrentLiveTitle;
        if (string.IsNullOrEmpty(radioLive)) radioLive = p.LiveRadioTitle;
        var activeChapter = t?.IsPodcast == true
            ? AppController.Current.ActivePodcastChapters.LastOrDefault(c => c.StartMs <= p.PositionMs)
            : null;
        BarArtist.Text = t == null ? ""
            : t.IsRadio && !string.IsNullOrEmpty(radioLive) ? $"LIVE · {radioLive}"
            : activeChapter != null ? $"{t.ArtistLine} · {activeChapter.Title}"
            : t.ArtistLine;

        NpTitle.Text = t?.Name ?? I18n.Tr("Not Playing");
        NpArtist.Text = t == null ? ""
            : t.IsRadio && !string.IsNullOrEmpty(radioLive) ? $"LIVE · {radioLive}"
            : $"{t.ArtistLine}{(string.IsNullOrEmpty(t.Album.Name) ? "" : " · " + t.Album.Name)}";
        NpContextLabel.Text = string.IsNullOrEmpty(p.ActiveQueue.Context.Name)
            ? I18n.Tr("Now Playing").ToUpperInvariant()
            : $"{I18n.Tr("Now Playing").ToUpperInvariant()} · {p.ActiveQueue.Context.Name.ToUpperInvariant()}";

        var playIcon = isPlaying ? "pause" : "play";
        IconPlayPause.IconName = playIcon;
        IconNpPlayPause.IconName = playIcon;
        IconShuffle.Tint(p.Shuffle ? "AccentBase" : "FgSecondary");
        IconShuffle.ToolTip = p.IsSmartShuffle ? "Smart Shuffle (On — click to turn off)" : (p.Shuffle ? "Shuffle (On — click for Smart Shuffle)" : "Shuffle (Off)");
        IconRepeat.Tint(p.Repeat != RepeatMode.Off ? "AccentBase" : "FgSecondary");
        NpSpeedTxt.Text = $"{p.Speed:0.0}×";

        bool liked = t != null && AppController.Current.IsTrackLiked(t);
        IconBarLike.IconName = IconNpLike.IconName = liked ? "heart-filled" : "heart";
        IconBarLike.Tint(liked ? "AccentBase" : "FgSecondary");
        IconNpLike.Tint(liked ? "AccentBase" : "FgSecondary");

        var img = MediaImage.Pick(t?.Album.Images, 400);
        var url = img?.Url;
        NpCoverBackdrop.SetPlaying(isPlaying);
        NpCoverBackdrop.SetCoverUrl(url);
        if (!string.Equals(url, _lastBarCoverUrl, StringComparison.Ordinal))
        {
            _lastBarCoverUrl = url;
            ImageLoader.SetImage(BarCoverImg, url, 160, keepPreviousWhileLoading: true);
            ImageLoader.SetImage(NpCoverImg, url, 640, keepPreviousWhileLoading: true);
        }

        if (_activeRightPanel == "queue") RebuildQueuePanel();
        if (NowPlayingOverlay.Visibility == Visibility.Visible && _activeNpTab != "lyrics") RebuildNowPlayingRightTab();
        SyncPreviewFloatingBadge(p);
        SyncVideoUiState();
    }

    private void SyncPreviewFloatingBadge(PlaybackController p)
    {
        if (!p.IsPreviewing)
        {
            if (PreviewFloatingBadge.Visibility != Visibility.Collapsed)
            {
                PreviewFloatingBadge.Visibility = Visibility.Collapsed;
                _lastPreviewCoverUrl = null;
            }
            return;
        }

        PreviewFloatingBadge.Visibility = Visibility.Visible;
        var t = p.PreviewingTrack;
        TxtPreviewTitle.Text = t != null
            ? t.Name
            : (string.IsNullOrEmpty(p.PreviewContextLabel) ? "Preview" : p.PreviewContextLabel);

        if (p.PreviewLoading)
        {
            TxtPreviewSubtitle.Text = string.IsNullOrEmpty(p.PreviewContextLabel)
                ? "Loading 20s preview..."
                : $"Previewing · {p.PreviewContextLabel}";
            TxtPreviewCountdown.Text = "…";
            PreviewRingProgress.StrokeDashOffset = 0;
        }
        else
        {
            long limit = p.PreviewLimitMs;
            long remMs = Math.Clamp(limit - p.PreviewElapsedMs, 0, limit);
            int remSec = (int)Math.Ceiling(remMs / 1000.0);
            TxtPreviewCountdown.Text = $"{remSec}";
            TxtPreviewSubtitle.Text = t != null
                ? $"{t.ArtistLine} · {remSec}s left"
                : $"Preview · {remSec}s left";
            double frac = limit > 0 ? Math.Clamp((double)p.PreviewElapsedMs / limit, 0.0, 1.0) : 0.0;
            PreviewRingProgress.StrokeDashOffset = 34.56 * frac;
        }

        var coverUrl = t != null ? MediaImage.Pick(t.Album.Images, 200)?.Url : null;
        if (!string.Equals(coverUrl, _lastPreviewCoverUrl, StringComparison.Ordinal))
        {
            _lastPreviewCoverUrl = coverUrl;
            ImageLoader.SetImage(PreviewCoverImg, coverUrl, 120, keepPreviousWhileLoading: false);
        }
    }

    private void OnStopPreviewClick(object sender, RoutedEventArgs e) => AppController.Current.Player.StopPreview();

    private void SyncAccountBadge()
    {
        var sess = AppController.Current.SpotifySession;
        if (sess.State == SpotifySessionState.Connected && sess.ActiveAccount != null)
            TxtAccountLabel.Text = $"SPOTIFY · {sess.ActiveAccount.DisplayName.ToUpperInvariant()} ▾";
        else
        {
            var cat = AppSettings.Current.OpenCatalog == "musicbrainz" ? "MUSICBRAINZ" : "YOUTUBE MUSIC";
            TxtAccountLabel.Text = $"OPEN CATALOG · {cat} ▾";
        }

        bool priv = AppController.Current.Analytics.IsPrivateSessionActive();
        TxtPrivateBadge.Visibility = priv ? Visibility.Visible : Visibility.Collapsed;
        TxtPrivateBadge.Fg("AccentBase");
    }

    private void RefreshSidebarPlaylists()
    {
        SidebarPlaylistsStack.Children.Clear();

        void AddRow(string name, int count, RouteKind kind, string id, Playlist? plObj = null)
        {
            var btn = new Button { Style = ResStyle("SidebarRowButton") };
            var dp = new DockPanel();
            var cntTxt = new TextBlock
            {
                Text = count.ToString(),
                FontSize = 11,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(8, 0, 0, 0)
            }.Font("FontMono").Fg("FgTertiary");
            DockPanel.SetDock(cntTxt, Dock.Right);
            dp.Children.Add(cntTxt);
            dp.Children.Add(new TextBlock
            {
                Text = name,
                FontSize = 13,
                TextTrimming = TextTrimming.CharacterEllipsis,
                VerticalAlignment = VerticalAlignment.Center
            }.Fg("FgSecondary"));
            btn.Content = dp;
            btn.AllowDrop = true;
            btn.DragOver += (_, e) =>
            {
                if (e.Data.GetDataPresent("OmniTuneTrack"))
                {
                    e.Effects = DragDropEffects.Copy;
                    btn.Bg("AccentTint12");
                }
                else e.Effects = DragDropEffects.None;
                e.Handled = true;
            };
            btn.DragLeave += (_, _) => btn.ClearValue(Control.BackgroundProperty);
            btn.Drop += (_, e) =>
            {
                btn.ClearValue(Control.BackgroundProperty);
                if (e.Data.GetData("OmniTuneTrack") is Track tr)
                {
                    if (kind == RouteKind.Liked)
                    {
                        if (!AppController.Current.IsTrackLiked(tr)) AppController.Current.ToggleLike(tr);
                        else AppController.Current.Toast($"'{tr.Name}' already in Liked Songs");
                    }
                    else if (kind == RouteKind.Playlist && plObj != null)
                    {
                        AppController.Current.LocalLibrary.AddTracksToLocalPlaylist(plObj.Id, [tr]);
                        AppController.Current.Toast($"Added '{tr.Name}' to '{plObj.Name}'");
                    }
                }
            };
            btn.Click += (_, _) => AppController.Current.Navigate(kind, id, name);
            if (plObj != null)
            {
                var cm = new ContextMenu();
                var mPlay = new MenuItem { Header = "Play Playlist" };
                mPlay.Click += (_, _) => AppController.Current.Player.PlayContext(plObj.Tracks, 0, new PlayContext { Kind = "playlist", Id = plObj.Id, Name = plObj.Name });
                var mDel = new MenuItem { Header = "Delete Playlist" };
                mDel.Click += (_, _) => AppController.Current.LocalLibrary.DeleteLocalPlaylist(plObj.Id);
                cm.Items.Add(mPlay);
                cm.Items.Add(mDel);
                btn.ContextMenu = cm;
            }
            SidebarPlaylistsStack.Children.Add(btn);
        }

        AddRow("Liked Songs", AppController.Current.LocalLibrary.LikedTracks.Count, RouteKind.Liked, "");
        foreach (var pl in AppController.Current.LocalLibrary.LocalPlaylists)
            AddRow(pl.Name, pl.TotalTracks, RouteKind.Playlist, pl.Id, pl);

        if (AppController.Current.IsSpotifyLoggedIn && AppController.Current.SpotifySession.Library.Loaded)
        {
            var snap = AppController.Current.SpotifySession.Library;
            SidebarPlaylistsStack.Children.Add(new TextBlock
            {
                Text = "SPOTIFY LIBRARY",
                FontSize = 10,
                FontWeight = FontWeights.Bold,
                Margin = new Thickness(10, 12, 10, 4)
            }.Font("FontMono").Fg("FgTertiary"));
            AddRow("Spotify Liked Songs", snap.LikedIds.Count, RouteKind.Playlist, SpotifyApiClient.LikedSongsUri);

            var rows = SpotifyPlaylistTreeBuilder.BuildTreeRows(
                snap.Playlists,
                snap.PlaylistTree,
                fid => AppSettings.Current.ExpandedFolders.Contains(fid));

            foreach (var r in rows)
            {
                if (r.IsFolder)
                {
                    var f = snap.PlaylistTree.Folders[r.Index];
                    bool exp = AppSettings.Current.ExpandedFolders.Contains(f.Id);
                    var fBtn = new Button { Style = ResStyle("SidebarRowButton"), Padding = new Thickness(10 + r.Depth * 12, 4, 10, 4) };
                    var fDp = new DockPanel();
                    var fCnt = new TextBlock
                    {
                        Text = f.PlaylistCount.ToString(),
                        FontSize = 11,
                        VerticalAlignment = VerticalAlignment.Center
                    }.Font("FontMono").Fg("FgTertiary");
                    DockPanel.SetDock(fCnt, Dock.Right);
                    fDp.Children.Add(fCnt);
                    fDp.Children.Add(new TextBlock
                    {
                        Text = $"{(exp ? "▾" : "▸")} {f.Name}",
                        FontSize = 13,
                        FontWeight = FontWeights.SemiBold,
                        TextTrimming = TextTrimming.CharacterEllipsis,
                        VerticalAlignment = VerticalAlignment.Center
                    }.Fg("FgPrimary"));
                    fBtn.Content = fDp;
                    fBtn.Click += (_, _) =>
                    {
                        if (AppSettings.Current.ExpandedFolders.Contains(f.Id)) AppSettings.Current.ExpandedFolders.Remove(f.Id);
                        else AppSettings.Current.ExpandedFolders.Add(f.Id);
                        AppSettings.Current.MarkDirty();
                        RefreshSidebarPlaylists();
                    };
                    SidebarPlaylistsStack.Children.Add(fBtn);
                }
                else
                {
                    var sp = snap.Playlists[r.Index];
                    var sBtn = new Button { Style = ResStyle("SidebarRowButton"), Padding = new Thickness(10 + r.Depth * 12, 4, 10, 4), AllowDrop = true };
                    var sDp = new DockPanel();
                    var sCnt = new TextBlock
                    {
                        Text = sp.TotalTracks > 0 ? sp.TotalTracks.ToString() : "",
                        FontSize = 11,
                        VerticalAlignment = VerticalAlignment.Center,
                        Margin = new Thickness(8, 0, 0, 0)
                    }.Font("FontMono").Fg("FgTertiary");
                    DockPanel.SetDock(sCnt, Dock.Right);
                    sDp.Children.Add(sCnt);
                    sDp.Children.Add(new TextBlock
                    {
                        Text = sp.Name,
                        FontSize = 13,
                        TextTrimming = TextTrimming.CharacterEllipsis,
                        VerticalAlignment = VerticalAlignment.Center
                    }.Fg("FgSecondary"));
                    sBtn.Content = sDp;
                    sBtn.Click += (_, _) => AppController.Current.Navigate(RouteKind.Playlist, sp.Id, sp.Name);
                    sBtn.Drop += async (_, e) =>
                    {
                        sBtn.ClearValue(Control.BackgroundProperty);
                        if (e.Data.GetData("OmniTuneTrack") is Track tr && tr.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase))
                        {
                            bool ok = await AppController.Current.SpotifyApi.AddToPlaylistAsync(sp.Id, [tr.Id]);
                            AppController.Current.Toast(ok ? $"Added '{tr.Name}' to '{sp.Name}'" : $"Could not add to '{sp.Name}'");
                        }
                    };
                    SidebarPlaylistsStack.Children.Add(sBtn);
                }
            }
        }
    }

    private void RebuildNowPlayingRightTab()
    {
        NpLyricsStack.Children.Clear();
        NpLyricsTools.Visibility = _activeNpTab == "lyrics" ? Visibility.Visible : Visibility.Collapsed;
        TabBtnLyrics.Fg(_activeNpTab == "lyrics" ? "FgPrimary" : "FgTertiary");
        TabBtnQueue.Fg(_activeNpTab == "queue" ? "FgPrimary" : "FgTertiary");
        TabBtnAbout.Fg(_activeNpTab == "about" ? "FgPrimary" : "FgTertiary");

        if (_activeNpTab == "queue")
        {
            var p = AppController.Current.Player;
            var q = p.ActiveQueue;
            for (int oi = Math.Max(0, q.CurrentOrderIndex); oi < q.Order.Count && oi < q.CurrentOrderIndex + 30; oi++)
            {
                int idx = oi;
                var tr = q.Items[q.Order[oi]];
                bool isNow = oi == q.CurrentOrderIndex;
                var b = new Border
                {
                    Padding = new Thickness(12, 8, 12, 8),
                    Margin = new Thickness(0, 0, 0, 4),
                    Cursor = Cursors.Hand
                }.Radius("RadiusSurface");
                if (isNow) b.Bg("AccentTint12");
                else b.Background = Brushes.Transparent;
                var sp = new StackPanel();
                sp.Children.Add(new TextBlock { Text = (isNow ? "▶ " : "") + tr.Name, FontWeight = FontWeights.Bold, FontSize = 14 }.Fg(isNow ? "AccentBase" : "FgPrimary"));
                sp.Children.Add(new TextBlock { Text = tr.ArtistLine, FontSize = 12 }.Fg("FgSecondary"));
                b.Child = sp;
                b.MouseLeftButtonUp += (_, _) => p.JumpTo(idx);
                NpLyricsStack.Children.Add(b);
            }
            return;
        }

        if (_activeNpTab == "about")
        {
            var tr = AppController.Current.Player.CurrentTrack;
            var m = AppController.Current.Player.CurrentMatch;
            NpLyricsStack.Children.Add(UiFactory.MonoLabel("TRACK CREDITS & SOURCE"));
            NpLyricsStack.Children.Add(new TextBlock { Text = tr?.Name ?? "No track playing", FontSize = 24, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 8, 0, 4) });
            NpLyricsStack.Children.Add(new TextBlock { Text = $"Artist(s): {tr?.ArtistLine ?? "—"}\nAlbum: {tr?.Album.Name ?? "—"}\nSource: {m?.Title ?? tr?.VideoId ?? (tr?.IsRadio == true ? "Internet Radio" : tr?.IsPodcast == true ? "Podcast RSS" : "Local / Direct")}\nAuthor/Channel: {m?.Author ?? "—"}\nAudio Output: {AppController.Current.Engine.OutputInfo}", FontSize = 14, LineHeight = 24, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 8, 0, 12) }.Fg("FgSecondary"));

            if (tr != null && !tr.IsRadio && !tr.IsPodcast)
            {
                var infoActions = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 16) };
                var credBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = I18n.Tr("All Credits..."), Margin = new Thickness(0, 0, 8, 0) };
                credBtn.Click += (_, _) => TrackMetadataModals.ShowCreditsModal(this, tr);
                var factsBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = I18n.Tr("Song Facts & Samples...") };
                factsBtn.Click += (_, _) => TrackMetadataModals.ShowSongInfoModal(this, tr);
                infoActions.Children.Add(credBtn);
                infoActions.Children.Add(factsBtn);
                NpLyricsStack.Children.Add(infoActions);

                var creditsSummary = new TextBlock { Text = I18n.Tr("Loading credits..."), FontSize = 13, LineHeight = 22, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 0, 0, 12) }.Fg("FgSecondary");
                NpLyricsStack.Children.Add(creditsSummary);
                string tid = tr.Id;
                _ = Task.Run(async () =>
                {
                    var app = AppController.Current;
                    bool preferSp = app.IsSpotifyLoggedIn && tr.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase);
                    var cr = await app.Credits.GetCreditsAsync(tr,
                        (id, ct) => app.SpotifyApi.GetTrackCreditsAsync(id, ct),
                        (t, a, d, ct) => app.MusicBrainz.GetRecordingCreditsAsync(t, a, d, ct),
                        preferSp);
                    await Dispatcher.InvokeAsync(() =>
                    {
                        if (AppController.Current.Player.CurrentTrack?.Id != tid || _activeNpTab != "about") return;
                        if (cr == null) { creditsSummary.Text = ""; return; }
                        var lines = new List<string>();
                        if (cr.Performers.Count > 0) lines.Add($"Performers: {string.Join(", ", cr.Performers.Take(5))}");
                        if (cr.Writers.Count > 0) lines.Add($"Writers: {string.Join(", ", cr.Writers.Take(5))}");
                        if (cr.Producers.Count > 0) lines.Add($"Producers: {string.Join(", ", cr.Producers.Take(5))}");
                        creditsSummary.Text = string.Join("\n", lines);
                    });
                });
            }

            if (tr?.IsPodcast == true && AppController.Current.ActivePodcastChapters.Count > 0)
            {
                NpLyricsStack.Children.Add(UiFactory.MonoLabel($"EPISODE CHAPTERS ({AppController.Current.ActivePodcastChapters.Count})"));
                foreach (var ch in AppController.Current.ActivePodcastChapters)
                {
                    var chBtn = new Button
                    {
                        Style = ResStyle("GhostButton"),
                        HorizontalAlignment = HorizontalAlignment.Left,
                        Height = 30,
                        Margin = new Thickness(0, 4, 0, 0),
                        Content = $"{TimeSpan.FromMilliseconds(Math.Max(0, ch.StartMs)):mm\\:ss}   {ch.Title}"
                    };
                    chBtn.Click += (_, _) => AppController.Current.Player.Seek(ch.StartMs);
                    NpLyricsStack.Children.Add(chBtn);
                }
            }

            if (tr?.IsRadio == true && AppController.Current.Radio.HeardTitles.Count > 0)
            {
                NpLyricsStack.Children.Add(UiFactory.MonoLabel("RECENTLY PLAYED ON STATION"));
                foreach (var (atUnix, heardTitle) in AppController.Current.Radio.HeardTitles)
                {
                    var ts = DateTimeOffset.FromUnixTimeSeconds(atUnix).LocalDateTime.ToString("HH:mm");
                    NpLyricsStack.Children.Add(new TextBlock { Text = $"{ts}  ·  {heardTitle}", FontSize = 13, Margin = new Thickness(0, 4, 0, 2) }.Fg("FgSecondary"));
                }
            }
            return;
        }

        var trCur = AppController.Current.Player.CurrentTrack;
        var lyr = AppController.Current.ActiveLyrics;
        var trans = AppController.Current.ActiveLyricsTranslation;
        TxtLyricsOffset.Text = lyr != null ? $"{lyr.OffsetMs / 1000.0:+0.0;-0.0;0.0}s" : "0.0s";
        BtnLyricsTranslate.Fg(AppSettings.Current.LyricsTranslate ? "AccentBase" : "FgSecondary");
        BtnLyricsRomanize.Fg(AppSettings.Current.LyricsRomanize ? "AccentBase" : "FgSecondary");
        if (lyr == null)
        {
            NpLyricsStack.Children.Add(new TextBlock { Text = "No lyrics found for this track.", FontSize = 24, Margin = new Thickness(0, 48, 0, 14) }.Fg("FgTertiary"));
            if (trCur != null && !trCur.IsRadio && !trCur.IsPodcast)
            {
                var emptyRow = new StackPanel { Orientation = Orientation.Horizontal };
                var findBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Search / Wrong Lyrics?", Margin = new Thickness(0, 0, 10, 0) };
                findBtn.Click += OnLyricsPickerClick;
                var syncEmptyBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Create & Sync Lyrics..." };
                syncEmptyBtn.Click += OnLyricsTapSync;
                emptyRow.Children.Add(findBtn);
                emptyRow.Children.Add(syncEmptyBtn);
                NpLyricsStack.Children.Add(emptyRow);
            }
            return;
        }
        if (lyr.Instrumental)
        {
            NpLyricsStack.Children.Add(new TextBlock { Text = "♪ Instrumental ♪", FontSize = 32, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 60, 0, 0) }.Fg("AccentBase"));
            return;
        }
        bool isDuet = lyr.IsDuet;
        bool wordSynced = lyr.HasWordTiming;
        bool showTrans = AppSettings.Current.LyricsTranslate && trans != null && !trans.SameLanguage;
        for (int i = 0; i < lyr.Lines.Count; i++)
        {
            var line = lyr.Lines[i];
            var trLine = showTrans && i < trans!.Lines.Count ? trans.Lines[i] : null;
            NpLyricsStack.Children.Add(LyricsUi.BuildLyricLineElement(
                line,
                isDuet,
                wordSynced,
                trLine,
                28,
                centeredByDefault: false,
                () => { if (lyr.Synced) LyricsUi.SeekToLyricsTime(lyr, line.TimeMs); }));
        }
        if (!string.IsNullOrEmpty(lyr.Source))
        {
            NpLyricsStack.Children.Add(new TextBlock
            {
                Text = $"SOURCE · {LyricsWordSources.SourceLabel(lyr.Source)}{(wordSynced ? " · WORD-SYNCED" : "")}",
                FontSize = 10.5,
                Margin = new Thickness(0, 18, 0, 0)
            }.Font("FontMono").Fg("FgTertiary"));
        }
    }

    private void HighlightActiveLyricLine(long posMs)
    {
        var lyr = AppController.Current.ActiveLyrics;
        if (lyr == null || !lyr.Synced || NpLyricsStack.Children.Count == 0) return;
        long clk = LyricsUi.CurrentLyricsClockMs(AppController.Current.Player.CurrentTrack, lyr);
        LyricsUi.UpdateLyricsHighlight(NpLyricsStack, lyr, clk, 32, 26, ref _lastScrolledLyricIndex, NpLyricsScroll);
    }

    private void OpenRightPanel(string kind, string title)
    {
        bool alreadyOpen = SidePanelCol.Width.Value > 10;
        if (_activeRightPanel == kind && alreadyOpen)
        {
            OnCloseRightPanel(this, new RoutedEventArgs());
            return;
        }
        _activeRightPanel = kind;
        RightPanelTitle.Text = title;
        if (AppSettings.Current.FriendActivityOpen != (kind == "friends"))
        {
            AppSettings.Current.FriendActivityOpen = kind == "friends";
            AppSettings.Current.MarkDirty();
        }

        if (kind == "queue") RebuildQueuePanel();
        else if (kind == "jam") RebuildJamPanel();
        else if (kind == "cast") RebuildCastPanel();
        else if (kind == "friends") RebuildFriendsPanel();

        Motion.AnimateColumnWidth(SidePanelCol, 320.0, Motion.MediumMs, MotionEase.Decelerate);
        Motion.SlideFadeIn(RightPanelContent, alreadyOpen ? 0.0 : 20.0, 0.0, 1.0, Motion.MediumMs, MotionEase.Decelerate);
    }

    private void RebuildFriendsPanel()
    {
        RightPanelContent.Children.Clear();
        if (!AppController.Current.IsSpotifyLoggedIn)
        {
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = "Connect a Spotify account to view live Friend Activity.",
                TextWrapping = TextWrapping.Wrap
            }.Fg("FgSecondary"));
            return;
        }
        var statusTxt = new TextBlock { Text = "Loading Friend Activity...", Margin = new Thickness(0, 0, 0, 10) }.Fg("FgSecondary");
        RightPanelContent.Children.Add(statusTxt);
        _ = Task.Run(async () =>
        {
            var friends = await AppController.Current.SpotifyApi.GetFriendActivityAsync();
            await Dispatcher.InvokeAsync(() =>
            {
                RightPanelContent.Children.Clear();
                if (friends.Count == 0)
                {
                    RightPanelContent.Children.Add(new TextBlock
                    {
                        Text = "No friend activity visible right now.",
                        TextWrapping = TextWrapping.Wrap
                    }.Fg("FgSecondary"));
                    return;
                }
                foreach (var fa in friends)
                {
                    var card = new Border
                    {
                        Padding = new Thickness(10),
                        Margin = new Thickness(0, 0, 0, 8),
                        CornerRadius = new CornerRadius(6),
                        Cursor = Cursors.Hand
                    }.Bg("BgRaised");
                    var sp = new StackPanel();
                    sp.Children.Add(new TextBlock
                    {
                        Text = fa.UserName,
                        FontWeight = FontWeights.SemiBold,
                        FontSize = 13
                    }.Fg("FgPrimary"));
                    sp.Children.Add(new TextBlock
                    {
                        Text = $"{fa.Track.Name} · {fa.Track.ArtistLine}",
                        FontSize = 12,
                        TextTrimming = TextTrimming.CharacterEllipsis,
                        Margin = new Thickness(0, 2, 0, 0)
                    }.Fg("FgSecondary"));
                    if (!string.IsNullOrEmpty(fa.ContextName))
                    {
                        sp.Children.Add(new TextBlock
                        {
                            Text = fa.ContextName,
                            FontSize = 11,
                            TextTrimming = TextTrimming.CharacterEllipsis,
                            Margin = new Thickness(0, 2, 0, 0)
                        }.Fg("FgTertiary"));
                    }
                    card.Child = sp;
                    card.MouseLeftButtonUp += (_, _) =>
                    {
                        if (!string.IsNullOrEmpty(fa.Track.Id))
                            AppController.Current.Player.PlaySingle(fa.Track);
                    };
                    RightPanelContent.Children.Add(card);
                }
            });
        });
    }

    private void RebuildQueuePanel()
    {
        RightPanelContent.Children.Clear();
        RightPanelContent.AllowDrop = true;
        RightPanelContent.DragOver += (_, e) =>
        {
            if (e.Data.GetDataPresent("OmniTuneTrack")) { e.Effects = DragDropEffects.Copy; e.Handled = true; }
        };
        RightPanelContent.Drop += (_, e) =>
        {
            if (e.Data.GetData("OmniTuneTrack") is Track tr)
            {
                AppController.Current.Player.Enqueue([tr]);
                AppController.Current.Toast($"Queued: {tr.Name}");
                RebuildQueuePanel();
            }
        };
        var p = AppController.Current.Player;

        var qCombo = new ComboBox { Margin = new Thickness(0, 0, 0, 10) };
        for (int i = 0; i < p.Queues.Count; i++) qCombo.Items.Add($"{p.Queues[i].Name} ({p.Queues[i].Items.Count})");
        qCombo.SelectedIndex = p.ActiveQueueIndex;
        qCombo.SelectionChanged += (_, _) =>
        {
            if (qCombo.SelectedIndex >= 0 && qCombo.SelectedIndex != p.ActiveQueueIndex)
            {
                p.SwitchQueue(qCombo.SelectedIndex);
                RebuildQueuePanel();
            }
        };
        RightPanelContent.Children.Add(qCombo);

        var qActions = new WrapPanel { Margin = new Thickness(0, 0, 0, 12) };
        var newQ = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "+ Queue" };
        newQ.Click += (_, _) => { p.CreateQueue($"Queue {p.Queues.Count + 1}"); RebuildQueuePanel(); };
        var renQ = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "Rename" };
        renQ.Click += (_, _) =>
        {
            var next = PromptInput("Rename Queue", p.ActiveQueue.Name);
            if (!string.IsNullOrWhiteSpace(next)) { p.RenameQueue(p.ActiveQueueIndex, next); RebuildQueuePanel(); }
        };
        var delQ = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "Delete", IsEnabled = p.Queues.Count > 1 };
        delQ.Click += (_, _) => { p.DeleteQueue(p.ActiveQueueIndex); RebuildQueuePanel(); };
        var smartQ = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "Smart Reorder" };
        smartQ.Click += (_, _) =>
        {
            var upcoming = p.ActiveQueue.Order.Skip(Math.Max(0, p.ActiveQueue.CurrentOrderIndex + 1)).Select(idx => p.ActiveQueue.Items[idx]).ToList();
            var sorted = AnalyticsService.SmartReorderHarmonic(upcoming);
            p.ClearUpcoming();
            p.Enqueue(sorted);
            AppController.Current.Toast("Upcoming queue harmonically reordered");
        };
        var savePl = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "Save Playlist" };
        savePl.Click += (_, _) =>
        {
            var tracks = p.ActiveQueue.Order.Skip(Math.Max(0, p.ActiveQueue.CurrentOrderIndex)).Select(idx => p.ActiveQueue.Items[idx]).ToList();
            if (tracks.Count > 0)
            {
                var pl = AppController.Current.LocalLibrary.CreateLocalPlaylist($"Queue {DateTime.Now:HH:mm}", tracks);
                AppController.Current.Toast($"Saved playlist '{pl.Name}'");
            }
        };
        var clearQ = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "Clear" };
        clearQ.Click += (_, _) =>
        {
            var snap = p.CaptureOrderSnapshot();
            p.ClearUpcoming();
            ShowToast("Cleared upcoming queue", false, () => p.RestoreOrderSnapshot(snap.Order, snap.CurrentPos));
        };
        qActions.Children.Add(newQ);
        qActions.Children.Add(renQ);
        qActions.Children.Add(delQ);
        qActions.Children.Add(smartQ);
        qActions.Children.Add(savePl);
        qActions.Children.Add(clearQ);
        RightPanelContent.Children.Add(qActions);

        var q = p.ActiveQueue;
        for (int oi = Math.Max(0, q.CurrentOrderIndex); oi < q.Order.Count && oi < q.CurrentOrderIndex + 50; oi++)
        {
            int orderIndex = oi;
            var tr = q.Items[q.Order[oi]];
            bool isNow = oi == q.CurrentOrderIndex;
            var b = new Border
            {
                Padding = new Thickness(8, 6, 8, 6),
                Margin = new Thickness(0, 0, 0, 4),
                Cursor = Cursors.Hand,
                AllowDrop = !isNow
            }.Radius("RadiusSurface");
            if (isNow) b.Bg("AccentTint12");
            else b.Background = Brushes.Transparent;
            var sp = new StackPanel();
            sp.Children.Add(new TextBlock
            {
                Text = (isNow ? "▶ " : "") + tr.Name + (string.IsNullOrEmpty(tr.AddedBy) ? "" : $"  [+{tr.AddedBy.ToUpperInvariant()}]"),
                FontWeight = isNow ? FontWeights.Bold : FontWeights.SemiBold,
                FontSize = 13,
                TextTrimming = TextTrimming.CharacterEllipsis
            }.Fg(isNow ? "AccentBase" : "FgPrimary"));
            sp.Children.Add(new TextBlock { Text = tr.ArtistLine, FontSize = 11, TextTrimming = TextTrimming.CharacterEllipsis }.Fg("FgSecondary"));
            b.Child = sp;

            Point qDragStart = default;
            bool qPressed = false, qDragged = false;
            b.MouseLeftButtonDown += (_, e) => { qPressed = true; qDragged = false; qDragStart = e.GetPosition(b); };
            b.MouseMove += (_, e) =>
            {
                if (!qPressed || isNow || e.LeftButton != MouseButtonState.Pressed || qDragged) return;
                var pos = e.GetPosition(b);
                if (Math.Abs(pos.X - qDragStart.X) > 10 || Math.Abs(pos.Y - qDragStart.Y) > 10)
                {
                    qDragged = true;
                    DragDrop.DoDragDrop(b, new DataObject("OmniTuneQueueIdx", orderIndex), DragDropEffects.Move);
                }
            };
            b.MouseLeftButtonUp += (_, _) => { qPressed = false; if (!qDragged) p.JumpTo(orderIndex); };
            if (!isNow)
            {
                b.DragOver += (_, e) =>
                {
                    if (e.Data.GetDataPresent("OmniTuneQueueIdx")) { e.Effects = DragDropEffects.Move; b.Bg("OverlayHover"); e.Handled = true; }
                };
                b.DragLeave += (_, _) => b.Background = Brushes.Transparent;
                b.Drop += (_, e) =>
                {
                    b.Background = Brushes.Transparent;
                    if (e.Data.GetData("OmniTuneQueueIdx") is int srcIdx && srcIdx != orderIndex)
                    {
                        p.MoveOrder(srcIdx, orderIndex);
                        RebuildQueuePanel();
                        e.Handled = true;
                    }
                };
            }
            var qCm = UiFactory.BuildTrackContextMenu(tr);
            if (!isNow)
            {
                qCm.Items.Insert(0, new Separator());
                var mRemQ = new MenuItem { Header = I18n.Tr("Remove from Queue") };
                mRemQ.Click += (_, _) => { p.RemoveAt(orderIndex); RebuildQueuePanel(); };
                qCm.Items.Insert(0, mRemQ);
            }
            b.ContextMenu = qCm;
            RightPanelContent.Children.Add(b);
        }
    }

    private void RebuildJamPanel()
    {
        RightPanelContent.Children.Clear();
        var jam = AppController.Current.ListenTogether;
        var p = AppController.Current.Player;
        RightPanelContent.Children.Add(new TextBlock
        {
            Text = "Encrypted Listen Together (AES-256-GCM over MQTT). Friends hear the exact beat with zero server accounts.",
            FontSize = 12,
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(0, 0, 0, 14)
        }.Fg("FgSecondary"));

        if (!jam.IsActive)
        {
            var hostBtn = new Button { Style = ResStyle("PillPrimaryButton"), Content = "Start Hosting Session", Margin = new Thickness(0, 0, 0, 12) };
            hostBtn.Click += async (_, _) =>
            {
                var q = p.ActiveQueue;
                var upcoming = q.Order.Skip(Math.Max(0, q.CurrentOrderIndex + 1)).Take(50).Select(i => q.Items[i]).ToList();
                var link = await jam.StartHostSessionAsync(AppSettings.Current.JamName, p.CurrentTrack, upcoming, p.PositionMs, p.Status == PlaybackStatus.Playing);
                Clipboard.SetText(link);
                AppController.Current.Toast("Invite link copied to clipboard!");
                RebuildJamPanel();
            };
            RightPanelContent.Children.Add(hostBtn);

            var codeBox = new TextBox { Style = ResStyle("EditorialTextBox"), Height = 38, Margin = new Thickness(0, 8, 0, 8), ToolTip = "Paste invite link (omnitune://jam/...) or short code" };
            var joinBtn = new Button { Style = ResStyle("PillSecondaryButton"), Content = "Join Session by Invite Link" };
            joinBtn.Click += async (_, _) =>
            {
                if (!string.IsNullOrWhiteSpace(codeBox.Text))
                {
                    await jam.JoinSessionAsync(codeBox.Text, AppSettings.Current.JamName);
                    RebuildJamPanel();
                }
            };
            RightPanelContent.Children.Add(codeBox);
            RightPanelContent.Children.Add(joinBtn);
        }
        else
        {
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = $"ROOM {jam.RoomCode} · {(jam.IsHost ? "HOST" : "GUEST")} · {jam.ActiveBroker}",
                FontSize = 12,
                FontWeight = FontWeights.Bold,
                Margin = new Thickness(0, 0, 0, 6)
            }.Font("FontMono").Fg("AccentBase"));
            if (!jam.IsHost && !string.IsNullOrEmpty(jam.SyncStatusText))
            {
                RightPanelContent.Children.Add(new TextBlock
                {
                    Text = jam.SyncStatusText,
                    FontSize = 11.5,
                    Margin = new Thickness(0, 0, 0, 10)
                }.Fg(jam.IsSyncAligned ? "FgPrimary" : "FgSecondary"));
            }

            if (jam.IsHost)
            {
                var invRow = new WrapPanel { Margin = new Thickness(0, 4, 0, 10) };
                var copyBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 30, Content = "Copy Invite", Margin = new Thickness(0, 0, 6, 6) };
                copyBtn.Click += (_, _) => { Clipboard.SetText(jam.InviteLink); AppController.Current.Toast("Invite link copied"); };
                var rotBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 30, Content = "New Link", Margin = new Thickness(0, 0, 0, 6) };
                rotBtn.Click += async (_, _) =>
                {
                    var q = p.ActiveQueue;
                    var upcoming = q.Order.Skip(Math.Max(0, q.CurrentOrderIndex + 1)).Take(50).Select(i => q.Items[i]).ToList();
                    var link = await jam.RotateInviteAsync(p.CurrentTrack, upcoming, p.PositionMs, p.Status == PlaybackStatus.Playing);
                    Clipboard.SetText(link);
                    AppController.Current.Toast("Rotated invite link & migrated guests");
                };
                invRow.Children.Add(copyBtn);
                invRow.Children.Add(rotBtn);
                RightPanelContent.Children.Add(invRow);

                var ctrlCb = new CheckBox
                {
                    Content = "Guests can control playback",
                    IsChecked = jam.GuestsCanControl,
                    Margin = new Thickness(0, 2, 0, 12)
                }.Fg("FgPrimary");
                ctrlCb.Checked += (_, _) => jam.SetGuestsControl(true);
                ctrlCb.Unchecked += (_, _) => jam.SetGuestsControl(false);
                RightPanelContent.Children.Add(ctrlCb);
            }

            var membersSnap = jam.GetMembersSnapshot();
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = $"LISTENERS ({membersSnap.Count(m => m.Online)})",
                FontSize = 11,
                Margin = new Thickness(0, 0, 0, 6)
            }.Font("FontMono").Fg("FgTertiary"));

            foreach (var m in membersSnap)
            {
                var row = new DockPanel { Margin = new Thickness(0, 2, 0, 4) };
                if (jam.IsHost && !m.Host)
                {
                    var kick = new Button { Style = ResStyle("GhostButton"), Content = "✕", Height = 24, Width = 28 };
                    var devId = m.DeviceId;
                    kick.Click += async (_, _) => await jam.RemoveMemberAsync(devId);
                    DockPanel.SetDock(kick, Dock.Right);
                    row.Children.Add(kick);
                }
                row.Children.Add(new TextBlock
                {
                    Text = $"{(m.Online ? "●" : "○")} {m.Name}" + (m.Host ? " (Host)" : ""),
                    FontSize = 13,
                    VerticalAlignment = VerticalAlignment.Center
                }.Fg(m.Online ? "FgPrimary" : "FgTertiary"));
                RightPanelContent.Children.Add(row);
            }

            var leave = new Button { Style = ResStyle("PillSecondaryButton"), Content = jam.IsHost ? "End Session" : "Leave Session", Margin = new Thickness(0, 14, 0, 0) };
            leave.Click += (_, _) => { jam.LeaveSession(); RebuildJamPanel(); };
            RightPanelContent.Children.Add(leave);
        }
    }

    private async void RebuildCastPanel()
    {
        RightPanelContent.Children.Clear();
        var cast = AppController.Current.Cast;

        if (cast.IsConnected && cast.ActiveDevice != null)
        {
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = $"CONNECTED TO {cast.ActiveDevice.KindDisplay.ToUpperInvariant()}",
                FontSize = 11,
                Margin = new Thickness(0, 0, 0, 4)
            }.Font("FontMono").Fg("AccentBase"));
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = cast.ActiveDevice.Name,
                FontSize = 18,
                FontWeight = FontWeights.Bold,
                Margin = new Thickness(0, 0, 0, 10)
            }.Fg("FgPrimary"));

            var ctrlRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 10) };
            var ppBtn = new Button
            {
                Style = ResStyle("PillPrimaryButton"),
                Height = 32,
                Content = cast.Status.State == OmniTune.Services.Cast.CastPlayState.Playing ? "Pause Device" : "Play on Device",
                Margin = new Thickness(0, 0, 8, 0)
            };
            ppBtn.Click += async (_, _) => await cast.TogglePauseAsync();
            var hereBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "Play on This PC" };
            hereBtn.Click += async (_, _) =>
            {
                long pos = cast.Status.PositionMs;
                await cast.DisconnectAsync(stopDevicePlayback: true);
                if (AppController.Current.Player.CurrentTrack != null)
                    AppController.Current.Player.Seek(pos);
                RebuildCastPanel();
            };
            ctrlRow.Children.Add(ppBtn);
            ctrlRow.Children.Add(hereBtn);
            RightPanelContent.Children.Add(ctrlRow);

            var devVolLabel = new TextBlock { Text = $"Device Volume ({cast.Status.VolumePercent}%)", FontSize = 12 }.Fg("FgSecondary");
            RightPanelContent.Children.Add(devVolLabel);
            var volSl = new Slider { Minimum = 0, Maximum = 100, Value = cast.Status.VolumePercent, Margin = new Thickness(0, 4, 0, 14) };
            volSl.ValueChanged += async (_, e) =>
            {
                devVolLabel.Text = $"Device Volume ({(int)e.NewValue}%)";
                await cast.SetVolumeAsync((int)e.NewValue);
            };
            RightPanelContent.Children.Add(volSl);
        }
        else
        {
            RightPanelContent.Children.Add(new TextBlock { Text = "This Computer (Active)", FontWeight = FontWeights.Bold, Margin = new Thickness(0, 0, 0, 10) }.Fg("FgPrimary"));
        }

        RightPanelContent.Children.Add(new TextBlock { Text = "Scanning LAN for Chromecast, Sonos & DLNA...", FontSize = 12, Margin = new Thickness(0, 0, 0, 8) }.Fg("FgSecondary"));
        var devs = await AppController.Current.Cast.DiscoverAsync();
        await Dispatcher.InvokeAsync(() =>
        {
            if (_activeRightPanel != "cast") return;
            if (RightPanelContent.Children.Count > 0 && RightPanelContent.Children[^1] is TextBlock tb && tb.Text.StartsWith("Scanning", StringComparison.Ordinal))
                RightPanelContent.Children.Remove(tb);

            var rescanBtn = new Button { Style = ResStyle("GhostButton"), Height = 28, Content = "↻ Rescan LAN", HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(0, 0, 0, 8) };
            rescanBtn.Click += (_, _) => RebuildCastPanel();
            RightPanelContent.Children.Add(rescanBtn);

            if (devs.Count == 0)
            {
                RightPanelContent.Children.Add(new TextBlock { Text = "No Chromecast, Sonos, or DLNA renderers found.", FontSize = 12 }.Fg("FgTertiary"));
                return;
            }
            foreach (var d in devs)
            {
                var dev = d;
                var icon = dev.Look == OmniTune.Services.Cast.CastLook.Speaker ? "🔊" : dev.Look == OmniTune.Services.Cast.CastLook.Group ? "📻" : "📺";
                var btn = new Button
                {
                    Style = ResStyle("PillSecondaryButton"),
                    Content = $"{icon} {dev.Name} ({dev.KindDisplay})",
                    HorizontalContentAlignment = HorizontalAlignment.Left,
                    Margin = new Thickness(0, 0, 0, 8)
                };
                btn.Click += async (_, _) =>
                {
                    var p = AppController.Current.Player;
                    await AppController.Current.Cast.ConnectAsync(dev, p.CurrentTrack, p.PositionMs, p.Status == PlaybackStatus.Playing);
                    RebuildCastPanel();
                };
                RightPanelContent.Children.Add(btn);
            }
        });
    }

    public void HandleForwardedArg(string arg)
    {
        Dispatcher.InvokeAsync(async () =>
        {
            if (arg.StartsWith("--command ", StringComparison.OrdinalIgnoreCase))
            {
                _winShell.ExecuteCommand(arg["--command ".Length..]);
            }
            else
            {
                await AppController.Current.TryOpenLinkAsync(arg);
            }
        });
    }

    private void ShowToast(string msg, bool isError, Action? undo)
    {
        var kind = isError ? ToastKind.Error
            : (msg.Contains("fallback", StringComparison.OrdinalIgnoreCase) ||
               msg.Contains("warning", StringComparison.OrdinalIgnoreCase) ||
               msg.Contains("paused", StringComparison.OrdinalIgnoreCase)) ? ToastKind.Warning
            : (msg.StartsWith("Saved", StringComparison.Ordinal) ||
               msg.StartsWith("Added", StringComparison.Ordinal) ||
               msg.StartsWith("Downloaded", StringComparison.Ordinal) ||
               msg.StartsWith("Synced", StringComparison.Ordinal) ||
               msg.StartsWith("Imported", StringComparison.Ordinal)) ? ToastKind.Success
            : ToastKind.Info;
        ToastHost.Show(msg, kind, undo);
    }

    private void ApplyLocalization()
    {
        LblHome.Text = I18n.Tr("Home");
        LblSearch.Text = I18n.Tr("Search");
        LblLibrary.Text = I18n.Tr("Library");
        LblMoreHeader.Text = I18n.Tr("MORE").ToUpperInvariant();
        LblDownloads.Text = I18n.Tr("Downloads");
        LblLocal.Text = I18n.Tr("Local Files");
        LblRadio.Text = I18n.Tr("Radio");
        LblPodcasts.Text = I18n.Tr("Podcasts");
        LblReleases.Text = I18n.Tr("New Releases");
        LblStats.Text = I18n.Tr("Stats");
        LblBlend.Text = I18n.Tr("Blend");
        LblRules.Text = I18n.Tr("Rule Playlists");
        LblPlaylistsHeader.Text = I18n.Tr("PLAYLISTS").ToUpperInvariant();
        LblSettings.Text = I18n.Tr("Settings");
        if (_activeRightPanel == "queue") RightPanelTitle.Text = I18n.Tr("Queue");
        _paletteCommands.Clear();
        BuildPaletteCommands();
    }

    private void BuildPaletteCommands()
    {
        _paletteCommands.Add((I18n.Tr("Play") + " / " + I18n.Tr("Pause"), () => AppController.Current.Player.TogglePause()));
        _paletteCommands.Add((I18n.Tr("Next"), () => AppController.Current.Player.Next()));
        _paletteCommands.Add((I18n.Tr("Previous"), () => AppController.Current.Player.Previous()));
        _paletteCommands.Add((I18n.Tr("Home"), () => AppController.Current.Navigate(RouteKind.Home)));
        _paletteCommands.Add((I18n.Tr("Search"), () => AppController.Current.Navigate(RouteKind.Search)));
        _paletteCommands.Add((I18n.Tr("Library"), () => AppController.Current.Navigate(RouteKind.Library)));
        _paletteCommands.Add((I18n.Tr("Liked Songs"), () => AppController.Current.Navigate(RouteKind.Liked)));
        _paletteCommands.Add((I18n.Tr("Downloads"), () => AppController.Current.Navigate(RouteKind.Downloads)));
        _paletteCommands.Add((I18n.Tr("Local Files"), () => AppController.Current.Navigate(RouteKind.LocalFiles)));
        _paletteCommands.Add((I18n.Tr("Radio"), () => AppController.Current.Navigate(RouteKind.Radio)));
        _paletteCommands.Add((I18n.Tr("Podcasts"), () => AppController.Current.Navigate(RouteKind.Podcasts)));
        _paletteCommands.Add((I18n.Tr("New Releases"), () => AppController.Current.Navigate(RouteKind.NewReleases)));
        _paletteCommands.Add((I18n.Tr("Blend"), () => AppController.Current.Navigate(RouteKind.Blend)));
        _paletteCommands.Add((I18n.Tr("Stats"), () => AppController.Current.Navigate(RouteKind.Stats)));
        _paletteCommands.Add((I18n.Tr("Rule Playlists"), () => AppController.Current.Navigate(RouteKind.RuleLists)));
        _paletteCommands.Add((I18n.Tr("Settings"), () => AppController.Current.Navigate(RouteKind.Settings)));
        _paletteCommands.Add((I18n.Tr("Recognize Song"), () => ExtraFeatures.ShowRecognizeSongDialog(this)));
        _paletteCommands.Add((I18n.Tr("Video Mode"), () => OnOpenVideoMode(this, new RoutedEventArgs())));
        _paletteCommands.Add((I18n.Tr("Lyrics") + " (F11)", () => LyricsUi.ToggleLyricsFullscreen(this)));
        _paletteCommands.Add(("Wrong Lyrics? / Pick Lyrics", () => OnLyricsPickerClick(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Lyrics Synchronizer Studio", () => OnLyricsTapSync(this, new RoutedEventArgs())));
        _paletteCommands.Add((I18n.Tr("Visualizer") + " (V)", () => OnToggleVisualizer(this, new RoutedEventArgs())));
        _paletteCommands.Add((I18n.Tr("Mini Player"), () => OnOpenMiniPlayer(this, new RoutedEventArgs())));
        _paletteCommands.Add((I18n.Tr("Connect Spotify"), () => Motion.SlideFadeIn(ConnectOverlay, 0, 0, 1.0, Motion.MediumMs, MotionEase.Decelerate)));
        _paletteCommands.Add(("Friend Activity (Spotify)", () => OpenRightPanel("friends", "Friend Activity")));
        _paletteCommands.Add(("Share Lyrics Card", () => OnLyricsShareCard(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Toggle Private Session", () => OnTogglePrivateSession(this, new RoutedEventArgs())));
    }

    private void OnNavClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button b && b.Tag is string tag && Enum.TryParse<RouteKind>(tag, out var kind))
            AppController.Current.Navigate(kind);
    }

    private void OnBackClick(object sender, RoutedEventArgs e) => AppController.Current.GoBack();
    private void OnForwardClick(object sender, RoutedEventArgs e) => AppController.Current.GoForward();

    private void OnToggleSidebar(object sender, RoutedEventArgs e)
    {
        _sidebarCollapsed = !_sidebarCollapsed;
        AppSettings.Current.SidebarCollapsed = _sidebarCollapsed;
        AppSettings.Current.MarkDirty();
        ApplySidebarVisualState(animate: true);
    }

    private void SetSidebarLabelsOpacityAndVis(bool collapsed, bool animate)
    {
        TextBlock[] lbls =
        [
            LblHome, LblSearch, LblLibrary, LblSettings,
            LblDownloads, LblLocal, LblRadio, LblPodcasts,
            LblReleases, LblBlend, LblStats, LblRules
        ];
        UIElement[] blocks = [LblMoreHeader, MoreChevron, MoreDot, PlaylistsHeader, SidebarPlaylistsStack];

        if (!animate || Motion.IsReduced)
        {
            var vis = collapsed ? Visibility.Collapsed : Visibility.Visible;
            foreach (var l in lbls) { l.Visibility = vis; l.Opacity = collapsed ? 0 : 1; }
            foreach (var b in blocks) { b.Visibility = vis; b.Opacity = collapsed ? 0 : 1; }
            return;
        }

        if (collapsed)
        {
            foreach (var l in lbls) Motion.AnimateProperty(l, UIElement.OpacityProperty, 0.0, Motion.FastMs, MotionEase.Accelerate, () => { if (_sidebarCollapsed) l.Visibility = Visibility.Collapsed; });
            foreach (var b in blocks) Motion.AnimateProperty(b, UIElement.OpacityProperty, 0.0, Motion.FastMs, MotionEase.Accelerate, () => { if (_sidebarCollapsed) b.Visibility = Visibility.Collapsed; });
        }
        else
        {
            foreach (var l in lbls) { l.Visibility = Visibility.Visible; Motion.AnimateProperty(l, UIElement.OpacityProperty, 1.0, Motion.MediumMs, MotionEase.Decelerate); }
            foreach (var b in blocks) { b.Visibility = Visibility.Visible; Motion.AnimateProperty(b, UIElement.OpacityProperty, 1.0, Motion.MediumMs, MotionEase.Decelerate); }
        }
    }

    private void ApplySidebarVisualState(bool animate = false)
    {
        double targetW = _sidebarCollapsed ? 72.0 : Math.Clamp(AppSettings.Current.SidebarWidth, 200, 420);
        if (animate && !Motion.IsReduced)
            Motion.AnimateColumnWidth(SidebarCol, targetW, Motion.MediumMs, MotionEase.Standard);
        else
            SidebarCol.Width = new GridLength(targetW);

        SetSidebarLabelsOpacityAndVis(_sidebarCollapsed, animate);
    }

    private void ApplyMoreNavState(bool animate)
    {
        double rotTarget = _moreNavOpen ? 180.0 : 0.0;
        if (!animate || Motion.IsReduced)
        {
            MoreChevronRotate.BeginAnimation(RotateTransform.AngleProperty, null);
            MoreChevronRotate.Angle = rotTarget;
            MoreNavClip.BeginAnimation(FrameworkElement.HeightProperty, null);
            MoreNavStack.BeginAnimation(UIElement.OpacityProperty, null);
            MoreNavClip.Visibility = _moreNavOpen ? Visibility.Visible : Visibility.Collapsed;
            MoreNavClip.Height = _moreNavOpen ? double.NaN : 0.0;
            MoreNavStack.Opacity = _moreNavOpen ? 1.0 : 0.0;
            return;
        }

        Motion.AnimateProperty(MoreChevronRotate, RotateTransform.AngleProperty, rotTarget, 200.0, MotionEase.Standard);
        if (_moreNavOpen)
        {
            MoreNavClip.Visibility = Visibility.Visible;
            MoreNavStack.Measure(new Size(260, double.PositiveInfinity));
            double targetH = Math.Max(0, MoreNavStack.DesiredSize.Height);
            double startH = MoreNavClip.ActualHeight;
            MoreNavClip.Height = startH;
            Motion.AnimateProperty(MoreNavStack, UIElement.OpacityProperty, 1.0, 200.0, MotionEase.Decelerate);
            Motion.AnimateProperty(MoreNavClip, FrameworkElement.HeightProperty, startH, targetH, 210.0, MotionEase.Standard, () =>
            {
                if (_moreNavOpen)
                {
                    MoreNavClip.BeginAnimation(FrameworkElement.HeightProperty, null);
                    MoreNavClip.Height = double.NaN;
                }
            });
        }
        else
        {
            double startH = MoreNavClip.ActualHeight > 0.5 ? MoreNavClip.ActualHeight : MoreNavStack.ActualHeight;
            MoreNavClip.BeginAnimation(FrameworkElement.HeightProperty, null);
            MoreNavClip.Height = startH;
            Motion.AnimateProperty(MoreNavStack, UIElement.OpacityProperty, 0.0, 150.0, MotionEase.Accelerate);
            Motion.AnimateProperty(MoreNavClip, FrameworkElement.HeightProperty, startH, 0.0, 200.0, MotionEase.Standard, () =>
            {
                if (!_moreNavOpen) MoreNavClip.Visibility = Visibility.Collapsed;
            });
        }
    }

    private void RestoreSidebarAndWindowState()
    {
        _sidebarCollapsed = AppSettings.Current.SidebarCollapsed;
        ApplySidebarVisualState(animate: false);
        _moreNavOpen = AppSettings.Current.SidebarMore == 1;
        ApplyMoreNavState(animate: false);
        if (AppSettings.Current.FriendActivityOpen)
            Dispatcher.InvokeAsync(() => OpenRightPanel("friends", "Friend Activity"), DispatcherPriority.Loaded);

        var w = AppSettings.Current.Window;
        if (w.Width >= 900 && w.Height >= 600)
        {
            Width = w.Width;
            Height = w.Height;
            if (w.X >= 0 && w.Y >= 0) { Left = w.X; Top = w.Y; WindowStartupLocation = WindowStartupLocation.Manual; }
            if (w.Maximized) WindowState = WindowState.Maximized;
        }
    }

    private void OnSidebarResized(object sender, System.Windows.Controls.Primitives.DragCompletedEventArgs e)
    {
        if (SidebarCol.Width.Value < 150) { if (!_sidebarCollapsed) OnToggleSidebar(this, new RoutedEventArgs()); }
        else
        {
            _sidebarCollapsed = false;
            AppSettings.Current.SidebarCollapsed = false;
            AppSettings.Current.SidebarWidth = (float)SidebarCol.Width.Value;
            AppSettings.Current.MarkDirty();
        }
    }

    private void OnToggleMoreNav(object sender, RoutedEventArgs e)
    {
        _moreNavOpen = !_moreNavOpen;
        AppSettings.Current.SidebarMore = _moreNavOpen ? 1 : 0;
        AppSettings.Current.MarkDirty();
        ApplyMoreNavState(animate: true);
    }

    private void OnNewPlaylistMenu(object sender, RoutedEventArgs e)
    {
        var cm = new ContextMenu();
        var mNew = new MenuItem { Header = "New Local Playlist" };
        mNew.Click += (_, _) =>
        {
            var pl = AppController.Current.LocalLibrary.CreateLocalPlaylist($"Playlist #{AppController.Current.LocalLibrary.LocalPlaylists.Count + 1}");
            AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
        };
        var mRule = new MenuItem { Header = "Rule-Based Playlists" };
        mRule.Click += (_, _) => AppController.Current.Navigate(RouteKind.RuleLists);
        var mBlend = new MenuItem { Header = I18n.Tr("Create Blend Playlist") };
        mBlend.Click += (_, _) => AppController.Current.Navigate(RouteKind.Blend);
        var mImpService = new MenuItem { Header = I18n.Tr("Import from YouTube / Deezer / Apple Music / TIDAL...") };
        mImpService.Click += (_, _) => TrackMetadataModals.ShowPlaylistTransferModal(this);
        var mImp = new MenuItem { Header = I18n.Tr("Import M3U / CSV / XSPF / JSON...") };
        mImp.Click += (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "Playlists|*.m3u;*.m3u8;*.csv;*.xspf;*.json" };
            if (dlg.ShowDialog() == true)
            {
                var pl = AppController.Current.LocalLibrary.ImportPlaylistFile(dlg.FileName);
                AppController.Current.Toast($"Imported {pl.Name} ({pl.TotalTracks} tracks)");
                AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
            }
        };
        cm.Items.Add(mNew);
        cm.Items.Add(mRule);
        cm.Items.Add(mBlend);
        cm.Items.Add(new Separator());
        cm.Items.Add(mImpService);
        cm.Items.Add(mImp);
        cm.IsOpen = true;
    }

    private void OnMinimize(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;
    private void OnMaximizeRestore(object sender, RoutedEventArgs e) => WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;
    private void OnCloseWindow(object sender, RoutedEventArgs e)
    {
        if (AppSettings.Current.CloseToTray) Hide();
        else Close();
    }

    private void ShowMainFromTray() { Show(); WindowState = WindowState.Normal; Activate(); }

    private void OnTogglePrivateSession(object sender, RoutedEventArgs e)
    {
        bool next = !AppController.Current.Analytics.IsPrivateSessionActive();
        AppController.Current.Analytics.SetPrivateSession(next);
        SyncAccountBadge();
        AppController.Current.Toast(next ? "Private Session enabled (6 hours)" : "Private Session ended");
    }

    private void OnAccountChipClick(object sender, RoutedEventArgs e)
    {
        var sess = AppController.Current.SpotifySession;
        var cm = new ContextMenu();
        if (sess.Accounts.Count > 0)
        {
            foreach (var acc in sess.Accounts)
            {
                bool active = sess.ActiveAccount?.AccountId == acc.AccountId && sess.State == SpotifySessionState.Connected;
                var mi = new MenuItem { Header = (active ? "✓ " : "") + $"Spotify · {acc.DisplayName}" };
                var capturedId = acc.AccountId;
                mi.Click += async (_, _) =>
                {
                    var (ok, err) = await sess.SwitchAccountSafeAsync(capturedId);
                    if (!ok) { AppController.Current.Toast(err, isError: true); return; }
                    SyncAccountBadge();
                    AppController.Current.Navigate(RouteKind.Home);
                };
                cm.Items.Add(mi);
            }
            cm.Items.Add(new Separator());
        }
        var mSp = new MenuItem { Header = "Add / Connect Spotify Account..." };
        mSp.Click += (_, _) => OnConnectSpotifyClick(this, new RoutedEventArgs());
        var mYtm = new MenuItem { Header = "Open Catalog · YouTube Music" };
        mYtm.Click += (_, _) => OnExploreYtMusicClick(this, new RoutedEventArgs());
        var mMb = new MenuItem { Header = "Open Catalog · MusicBrainz" };
        mMb.Click += (_, _) => OnExploreMusicBrainzClick(this, new RoutedEventArgs());
        var mPriv = new MenuItem { Header = AppController.Current.Analytics.IsPrivateSessionActive() ? "✓ Private Session (Active)" : "Start Private Session (6h)" };
        mPriv.Click += (_, _) => OnTogglePrivateSession(this, new RoutedEventArgs());
        var mConn = new MenuItem { Header = "Show Welcome / Connect Screen" };
        mConn.Click += (_, _) => Motion.SlideFadeIn(ConnectOverlay, 0, 0, 1.0, Motion.MediumMs, MotionEase.Decelerate);
        cm.Items.Add(mSp);
        cm.Items.Add(new Separator());
        cm.Items.Add(mYtm);
        cm.Items.Add(mMb);
        cm.Items.Add(new Separator());
        cm.Items.Add(mPriv);
        cm.Items.Add(mConn);
        if (sess.State == SpotifySessionState.Connected)
        {
            var mLogout = new MenuItem { Header = "Log Out Active Spotify Account" };
            mLogout.Click += (_, _) => { sess.LogoutActive(); SyncAccountBadge(); };
            cm.Items.Add(mLogout);
        }
        cm.IsOpen = true;
    }

    private async void OnConnectSpotifyClick(object sender, RoutedEventArgs e)
    {
        var dlg = new SpotifyLoginWindow { Owner = this };
        if (dlg.ShowDialog() == true && !string.IsNullOrEmpty(dlg.CapturedSpDc))
        {
            bool ok = await AppController.Current.SpotifySession.ConnectWithSpDcAsync(dlg.CapturedSpDc);
            if (ok)
            {
                AppSettings.Current.FirstRunCompleted = true;
                AppSettings.Current.MarkDirty();
                Motion.SlideFadeOut(ConnectOverlay, 0, 0, 1.0, Motion.MediumMs, MotionEase.Accelerate);
                SyncAccountBadge();
                AppController.Current.Toast("Connected Spotify account!");
            }
        }
    }

    private void OnExploreYtMusicClick(object sender, RoutedEventArgs e)
    {
        AppSettings.Current.OpenCatalog = "ytmusic";
        AppSettings.Current.FirstRunCompleted = true;
        AppSettings.Current.MarkDirty();
        Motion.SlideFadeOut(ConnectOverlay, 0, 0, 1.0, Motion.MediumMs, MotionEase.Accelerate);
        SyncAccountBadge();
        AppController.Current.Navigate(RouteKind.Home);
    }

    private void OnExploreMusicBrainzClick(object sender, RoutedEventArgs e)
    {
        AppSettings.Current.OpenCatalog = "musicbrainz";
        AppSettings.Current.FirstRunCompleted = true;
        AppSettings.Current.MarkDirty();
        Motion.SlideFadeOut(ConnectOverlay, 0, 0, 1.0, Motion.MediumMs, MotionEase.Accelerate);
        SyncAccountBadge();
        AppController.Current.Navigate(RouteKind.Home);
    }

    private void OnRecognizeClick(object sender, RoutedEventArgs e) => ExtraFeatures.ShowRecognizeSongDialog(this);
    private void OnOpenVideoMode(object sender, RoutedEventArgs e) => AppController.Current.VideoMode.Toggle();
    private void OnVideoModeContextMenu(object sender, MouseButtonEventArgs e)
    {
        if (sender is FrameworkElement fe)
        {
            e.Handled = true;
            VideoPopupWindow.ShowVideoContextMenu(this, fe, isPopupWindow: false);
        }
    }

    private void SyncVideoUiState()
    {
        var vm = AppController.Current.VideoMode;
        BtnBarVideo.Visibility = vm.IsOffered ? Visibility.Visible : Visibility.Collapsed;
        BtnNpVideo.Visibility = vm.IsOffered ? Visibility.Visible : Visibility.Collapsed;
        IconBarVideo.Tint(vm.IsOn ? "AccentBase" : "FgSecondary");
        IconNpVideo.Tint(vm.IsOn ? "AccentBase" : "FgSecondary");
    }

    private void OpenOrFocusVideoPopup()
    {
        if (_videoPopupWindow != null)
        {
            if (_videoPopupWindow.WindowState == WindowState.Minimized)
                _videoPopupWindow.WindowState = WindowState.Normal;
            _videoPopupWindow.Activate();
            return;
        }
        _videoPopupWindow = new VideoPopupWindow();
        _videoPopupWindow.Closed += (_, _) => _videoPopupWindow = null;
        _videoPopupWindow.Show();
    }

    private void CancelSleepTimer()
    {
        _sleepTimer?.Stop();
        _sleepTimer = null;
        _sleepMode = SleepTimerMode.Off;
        _sleepTargetTrackId = "";
        _sleepChapterEndMs = -1;
        IconSleep.Tint("FgSecondary");
        TxtSleepCountdown.Visibility = Visibility.Collapsed;
        TxtSleepCountdown.Text = "";
    }

    private void CheckSleepTimerProgress(PlaybackController p)
    {
        if (_sleepMode == SleepTimerMode.Off) return;
        if (_sleepMode == SleepTimerMode.Timed)
        {
            var rem = _sleepUntilUtc - DateTime.UtcNow;
            if (rem <= TimeSpan.Zero)
            {
                CancelSleepTimer();
                p.Pause();
                AppController.Current.Toast("Sleep timer paused playback");
                return;
            }
            TxtSleepCountdown.Visibility = Visibility.Visible;
            TxtSleepCountdown.Text = rem.TotalHours >= 1
                ? $"{(int)rem.TotalHours}:{rem.Minutes:D2}:{rem.Seconds:D2}"
                : $"{(int)rem.TotalMinutes}:{rem.Seconds:D2}";
        }
        else if (_sleepMode == SleepTimerMode.EndOfTrack)
        {
            TxtSleepCountdown.Visibility = Visibility.Visible;
            TxtSleepCountdown.Text = "Track";
            if (p.Status == PlaybackStatus.Idle && string.IsNullOrEmpty(p.CurrentTrack?.Id))
                CancelSleepTimer();
        }
        else if (_sleepMode == SleepTimerMode.EndOfChapter)
        {
            TxtSleepCountdown.Visibility = Visibility.Visible;
            TxtSleepCountdown.Text = "Chap";
            if (_sleepChapterEndMs > 0 && p.PositionMs >= _sleepChapterEndMs - 200)
            {
                CancelSleepTimer();
                p.Pause();
                AppController.Current.Toast("Sleep timer paused at end of chapter");
            }
        }
    }

    private void OnSleepTimerClick(object sender, RoutedEventArgs e)
    {
        var cm = new ContextMenu();
        var p = AppController.Current.Player;

        if (_sleepMode != SleepTimerMode.Off)
        {
            string statusTxt = _sleepMode == SleepTimerMode.Timed
                ? $"Remaining: {TxtSleepCountdown.Text}"
                : (_sleepMode == SleepTimerMode.EndOfChapter ? "Active: End of chapter" : "Active: End of track");
            cm.Items.Add(new MenuItem { Header = statusTxt, IsEnabled = false });
            cm.Items.Add(new Separator());
        }

        foreach (int mins in new[] { 15, 30, 45, 60, 90 })
        {
            int m = mins;
            var mi = new MenuItem { Header = I18n.Plural("{} dakika", m) };
            mi.Click += (_, _) =>
            {
                CancelSleepTimer();
                _sleepMode = SleepTimerMode.Timed;
                _sleepUntilUtc = DateTime.UtcNow.AddMinutes(m);
                _sleepTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(500) };
                _sleepTimer.Tick += (_, _) => CheckSleepTimerProgress(AppController.Current.Player);
                _sleepTimer.Start();
                IconSleep.Tint("AccentBase");
                TxtSleepCountdown.Visibility = Visibility.Visible;
                TxtSleepCountdown.Text = $"{m}:00";
                AppController.Current.Toast(I18n.Plural("Uyku zamanlayıcı: {} dakika sonra durur", m));
            };
            cm.Items.Add(mi);
        }

        if (p.CurrentTrack != null)
        {
            cm.Items.Add(new Separator());
            var miEndTrack = new MenuItem { Header = I18n.Tr("End of current track") };
            miEndTrack.Click += (_, _) =>
            {
                var cur = AppController.Current.Player.CurrentTrack;
                if (cur == null) return;
                CancelSleepTimer();
                _sleepMode = SleepTimerMode.EndOfTrack;
                _sleepTargetTrackId = cur.Id;
                IconSleep.Tint("AccentBase");
                TxtSleepCountdown.Visibility = Visibility.Visible;
                TxtSleepCountdown.Text = "Track";
                AppController.Current.Toast(I18n.Tr("Uyku zamanlayıcı: bu parça bitince durur"));
            };
            cm.Items.Add(miEndTrack);

            if (p.CurrentTrack.IsPodcast)
            {
                var chapters = AppController.Current.ActivePodcastChapters;
                long pos = p.PositionMs;
                var nextChap = chapters.FirstOrDefault(c => c.StartMs > pos + 500);
                var miEndChap = new MenuItem
                {
                    Header = nextChap != null ? $"{I18n.Tr("End of chapter")} ({nextChap.Title})" : I18n.Tr("End of chapter")
                };
                miEndChap.Click += (_, _) =>
                {
                    var cur = AppController.Current.Player.CurrentTrack;
                    if (cur == null) return;
                    CancelSleepTimer();
                    _sleepTargetTrackId = cur.Id;
                    if (nextChap != null)
                    {
                        _sleepMode = SleepTimerMode.EndOfChapter;
                        _sleepChapterEndMs = nextChap.StartMs;
                        TxtSleepCountdown.Text = "Chap";
                        AppController.Current.Toast(I18n.Tr("End of chapter"));
                    }
                    else
                    {
                        _sleepMode = SleepTimerMode.EndOfTrack;
                        TxtSleepCountdown.Text = "Track";
                        AppController.Current.Toast(I18n.Tr("Uyku zamanlayıcı: bu parça bitince durur"));
                    }
                    IconSleep.Tint("AccentBase");
                    TxtSleepCountdown.Visibility = Visibility.Visible;
                };
                cm.Items.Add(miEndChap);
            }
        }

        var off = new MenuItem { Header = I18n.Tr("Turn off sleep timer"), IsEnabled = _sleepMode != SleepTimerMode.Off };
        off.Click += (_, _) => { CancelSleepTimer(); AppController.Current.Toast(I18n.Tr("Sleep timer cancelled")); };
        cm.Items.Add(new Separator());
        cm.Items.Add(off);
        cm.IsOpen = true;
    }

    private void OnPlayPauseClick(object sender, RoutedEventArgs e) => AppController.Current.Player.TogglePause();
    private void OnPrevClick(object sender, RoutedEventArgs e) => AppController.Current.Player.Previous();
    private void OnNextClick(object sender, RoutedEventArgs e) => AppController.Current.Player.Next();
    private void OnShuffleClick(object sender, RoutedEventArgs e) => AppController.Current.Player.ToggleShuffle();
    private void OnRepeatClick(object sender, RoutedEventArgs e) => AppController.Current.Player.CycleRepeat();
    private void OnBarLikeClick(object sender, RoutedEventArgs e)
    {
        var cur = AppController.Current.Player.CurrentTrack;
        if (cur != null)
        {
            AppController.Current.ToggleLike(cur);
            bool liked = AppController.Current.IsTrackLiked(cur);
            Motion.PulseHeart(IconBarLike, liked);
            Motion.PulseHeart(IconNpLike, liked);
        }
        SyncPlayerBar();
    }

    private void OnCycleSpeedClick(object sender, RoutedEventArgs e)
    {
        float[] speeds = [1.0f, 1.25f, 1.5f, 2.0f, 0.75f];
        int idx = Array.IndexOf(speeds, AppController.Current.Player.Speed);
        AppController.Current.Player.Speed = speeds[(idx + 1) % speeds.Length];
        SyncPlayerBar();
    }

    private async void OnWrongMatchClick(object sender, RoutedEventArgs e)
    {
        var cur = AppController.Current.Player.CurrentTrack;
        if (cur == null) return;
        AppController.Current.Toast($"Searching YouTube candidates for {cur.Name}...");
        var candidates = await AppController.Current.YouTube.SearchMatchesAsync(cur);

        var win = new Window
        {
            Title = $"Switch YouTube Match — {cur.Name}",
            Width = 580,
            Height = 520,
            Owner = this,
            WindowStartupLocation = WindowStartupLocation.CenterOwner
        }.Bg("BgBase").Fg("FgPrimary");

        var root = new StackPanel { Margin = new Thickness(24) };
        var curMatch = AppController.Current.Player.CurrentMatch;
        root.Children.Add(UiFactory.MonoLabel($"CURRENT SOURCE · {(curMatch?.SourceProvider ?? "YouTube").ToUpperInvariant()} · {curMatch?.VideoId ?? cur.VideoId ?? "NONE"}"));
        root.Children.Add(new TextBlock { Text = $"{cur.Name} — {cur.ArtistLine}", FontSize = 18, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 6, 0, 14), TextTrimming = TextTrimming.CharacterEllipsis }.Fg("FgPrimary"));

        var urlRow = new DockPanel { Margin = new Thickness(0, 0, 0, 14) };
        var useUrlBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 34, Content = "Use Link / ID", Margin = new Thickness(8, 0, 0, 0) };
        DockPanel.SetDock(useUrlBtn, Dock.Right);
        var urlBox = new TextBox { Style = ResStyle("EditorialTextBox"), Height = 34, ToolTip = "Paste YouTube watch URL or 11-char video ID" };
        urlRow.Children.Add(useUrlBtn);
        urlRow.Children.Add(urlBox);
        useUrlBtn.Click += (_, _) =>
        {
            var raw = urlBox.Text.Trim();
            var vid = raw.Contains("v=") ? raw.Split("v=")[1].Split('&')[0]
                : raw.Contains("youtu.be/") ? raw.Split('/').Last().Split('?')[0]
                : raw;
            if (vid.Length < 6) { AppController.Current.Toast("Enter a valid YouTube link or video ID", true); return; }
            var manual = new YouTubeMatch { VideoId = vid, Title = cur.Name, Author = "Custom Video ID", UserPinned = true, Score = 100 };
            AppController.Current.YouTube.PinMatch(cur.Id, manual);
            AppController.Current.Player.UseManualMatch(manual);
            win.Close();
        };
        root.Children.Add(urlRow);

        var list = new StackPanel();
        foreach (var cand in candidates.Take(12))
        {
            var c = cand;
            var card = new Border
            {
                Padding = new Thickness(12, 10, 12, 10),
                Margin = new Thickness(0, 0, 0, 6),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(4),
                Cursor = Cursors.Hand
            }.Bg(c.VideoId == cur.VideoId ? "AccentTint12" : "BgRaised").Border("HairSubtle");
            var dp = new DockPanel();
            var right = new TextBlock
            {
                Text = $"{UiFactory.FormatDuration(c.DurationMs)} · {c.Score:0}%",
                FontSize = 11,
                VerticalAlignment = VerticalAlignment.Center
            }.Font("FontMono").Fg("AccentBase");
            DockPanel.SetDock(right, Dock.Right);
            dp.Children.Add(right);
            var info = new StackPanel();
            info.Children.Add(new TextBlock { Text = c.Title, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis }.Fg("FgPrimary"));
            info.Children.Add(new TextBlock { Text = $"{c.Author} · {c.VideoId}", FontSize = 12, TextTrimming = TextTrimming.CharacterEllipsis }.Fg("FgSecondary"));
            dp.Children.Add(info);
            card.Child = dp;
            card.MouseLeftButtonUp += (_, _) =>
            {
                AppController.Current.YouTube.PinMatch(cur.Id, c);
                AppController.Current.Player.UseManualMatch(c);
                AppController.Current.Toast($"Pinned '{c.Title}' for this track");
                win.Close();
            };
            list.Children.Add(card);
        }
        root.Children.Add(new ScrollViewer { Height = 320, Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll());
        win.Content = root;
        win.ShowDialog();
    }

    private void OnToggleNowPlaying(object sender, RoutedEventArgs e)
    {
        if (NowPlayingOverlay.Visibility == Visibility.Visible)
        {
            FocusScopeHelper.PopModal(NowPlayingOverlay);
            Motion.SlideFadeOut(NowPlayingOverlay, 0, 28, 1.0, 170.0, MotionEase.Accelerate);
        }
        else
        {
            RebuildNowPlayingRightTab();
            Motion.SlideFadeIn(NowPlayingOverlay, 0, 36, 1.0, Motion.MediumMs, MotionEase.Decelerate);
            FocusScopeHelper.PushModal(NowPlayingOverlay);
        }
    }

    private void OnNpTabClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button b && b.Tag is string tab)
        {
            _activeNpTab = tab;
            RebuildNowPlayingRightTab();
        }
    }

    private void NudgeLyricsOffset(int deltaMs)
    {
        var lyr = AppController.Current.ActiveLyrics;
        var tr = AppController.Current.Player.CurrentTrack;
        if (lyr == null || tr == null) return;
        lyr.OffsetMs = deltaMs == 0
            ? LyricsStore.Instance.SetOffsetMs(tr.Id, 0)
            : LyricsStore.Instance.SetOffsetMs(tr.Id, lyr.OffsetMs + deltaMs);
        TxtLyricsOffset.Text = $"{lyr.OffsetMs / 1000.0:+0.0;-0.0;0.0}s";
    }

    private void OnLyricsNudgeMinus(object sender, RoutedEventArgs e) => NudgeLyricsOffset(-200);
    private void OnLyricsNudgePlus(object sender, RoutedEventArgs e) => NudgeLyricsOffset(+200);
    private void OnLyricsOffsetReset(object sender, MouseButtonEventArgs e) => NudgeLyricsOffset(0);

    private async void OnLyricsTranslateClick(object sender, RoutedEventArgs e)
    {
        AppSettings.Current.LyricsTranslate = !AppSettings.Current.LyricsTranslate;
        AppSettings.Current.MarkDirty();
        await AppController.Current.EnsureTranslationAsync();
        RebuildNowPlayingRightTab();
    }

    private void OnLyricsRomanizeClick(object sender, RoutedEventArgs e)
    {
        AppSettings.Current.LyricsRomanize = !AppSettings.Current.LyricsRomanize;
        AppSettings.Current.MarkDirty();
        _ = AppController.Current.ReloadCurrentLyricsAsync();
    }

    private void OnLyricsPickerClick(object sender, RoutedEventArgs e)
    {
        var tr = AppController.Current.Player.CurrentTrack;
        if (tr != null) LyricsUi.ShowLyricsPicker(this, tr);
    }

    private void OnLyricsFullscreenClick(object sender, RoutedEventArgs e) => LyricsUi.ToggleLyricsFullscreen(this);

    private void OnLyricsTapSync(object sender, RoutedEventArgs e)
    {
        var tr = AppController.Current.Player.CurrentTrack;
        if (tr == null) return;
        LyricsUi.ShowLyricsSync(this, tr, AppController.Current.ActiveLyrics);
    }

    private void OnLyricsShareCard(object sender, RoutedEventArgs e)
    {
        var tr = AppController.Current.Player.CurrentTrack;
        var lyr = AppController.Current.ActiveLyrics;
        if (tr == null) return;
        int activeIdx = -1;
        if (lyr != null && lyr.Synced)
        {
            long clk = LyricsUi.CurrentLyricsClockMs(tr, lyr);
            for (int i = 0; i < lyr.Lines.Count; i++)
            {
                if (lyr.Lines[i].TimeMs <= clk) activeIdx = i;
                else break;
            }
        }
        LyricsUi.ShowLyricsShareCard(this, tr, lyr, activeIdx, AppController.Current.ActiveLyricsTranslation);
    }

    private void OnToggleQueuePanel(object sender, RoutedEventArgs e) => OpenRightPanel("queue", "Queue");
    private void OnToggleJamPanel(object sender, RoutedEventArgs e) => OpenRightPanel("jam", "Listen Together");
    private void OnToggleCastPanel(object sender, RoutedEventArgs e) => OpenRightPanel("cast", "Cast to Device");
    private void OnCloseRightPanel(object sender, RoutedEventArgs e)
    {
        _activeRightPanel = "";
        if (AppSettings.Current.FriendActivityOpen)
        {
            AppSettings.Current.FriendActivityOpen = false;
            AppSettings.Current.MarkDirty();
        }
        Motion.AnimateColumnWidth(SidePanelCol, 0.0, 200.0, MotionEase.Standard);
    }

    private void OnToggleVisualizer(object sender, RoutedEventArgs e)
    {
        if (VisualizerOverlay.Visibility == Visibility.Visible)
        {
            FocusScopeHelper.PopModal(VisualizerOverlay);
            Motion.SlideFadeOut(VisualizerOverlay, 0, 0, 1.0, 170.0, MotionEase.Accelerate);
        }
        else
        {
            VisualizerCtrl.Mode = AppSettings.Current.VisualizerMode;
            Motion.SlideFadeIn(VisualizerOverlay, 0, 0, 1.0, Motion.MediumMs, MotionEase.Decelerate);
            FocusScopeHelper.PushModal(VisualizerOverlay);
        }
    }

    private void OnVisualizerModeClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button b && b.Tag is string m)
        {
            AppSettings.Current.VisualizerMode = m;
            AppSettings.Current.MarkDirty();
            VisualizerCtrl.Mode = m;
        }
    }

    internal void OpenMiniPlayerFromSettings() => OnOpenMiniPlayer(this, new RoutedEventArgs());

    private void OnOpenMiniPlayer(object sender, RoutedEventArgs e)
    {
        if (_miniWindow != null && _miniWindow.IsVisible)
        {
            ShowMainFromTray();
            _miniWindow.Close();
            _miniWindow = null;
            return;
        }
        if (_miniWindow == null)
        {
            _miniWindow = new MiniPlayerWindow();
            _miniWindow.OnExpandRequested += () => { ShowMainFromTray(); _miniWindow = null; };
            _miniWindow.OnShortcutAction = id => Dispatcher.InvokeAsync(() => ExecuteShortcutAction(id));
            _miniWindow.Closed += (_, _) => _miniWindow = null;
        }
        Hide();
        _miniWindow.Show();
    }

    private void CloseCommandPalette()
    {
        _paletteDebounceTimer?.Stop();
        _paletteSearchCts?.Cancel();
        if (CommandPaletteOverlay.Visibility != Visibility.Visible) return;
        FocusScopeHelper.PopModal(CommandPaletteOverlay);
        Motion.SlideFadeOut(PaletteCard, 0, 6, 0.98, 130.0, MotionEase.Accelerate, collapseOnComplete: false);
        Motion.SlideFadeOut(CommandPaletteOverlay, 0, 0, 1.0, 140.0, MotionEase.Accelerate);
    }

    private void OnOpenCommandPalette(object sender, RoutedEventArgs e)
    {
        try
        {
            var p = Path.Combine(AppPaths.BaseDir, "palette-recent.json");
            _paletteRecents = File.Exists(p)
                ? System.Text.Json.JsonSerializer.Deserialize<List<PaletteRecentItem>>(File.ReadAllText(p)) ?? []
                : [];
        }
        catch { _paletteRecents = []; }
        PaletteInput.Text = "";
        UpdatePaletteList("");
        Motion.SlideFadeIn(CommandPaletteOverlay, 0, 0, 1.0, Motion.NormalMs, MotionEase.Decelerate);
        Motion.SlideFadeIn(PaletteCard, 0, -10, 0.975, Motion.MediumMs, MotionEase.Decelerate);
        FocusScopeHelper.PushModal(CommandPaletteOverlay, PaletteInput);
    }

    private void OnCloseCommandPaletteBackdrop(object sender, MouseButtonEventArgs e) => CloseCommandPalette();
    private void OnStopPropagation(object sender, MouseButtonEventArgs e) => e.Handled = true;

    private void OnPaletteTextChanged(object sender, TextChangedEventArgs e)
    {
        string q = PaletteInput.Text;
        UpdatePaletteList(q);

        _paletteDebounceTimer?.Stop();
        _paletteSearchCts?.Cancel();
        if (string.IsNullOrWhiteSpace(q) || q.Trim().Length < 2) return;

        _paletteDebounceTimer ??= new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(300) };
        _paletteDebounceTimer.Tick -= OnPaletteDebounceTick;
        _paletteDebounceTimer.Tick += OnPaletteDebounceTick;
        _paletteDebounceTimer.Start();
    }

    private void OnPaletteDebounceTick(object? sender, EventArgs e)
    {
        _paletteDebounceTimer?.Stop();
        _ = AppendLiveCatalogPaletteResultsAsync(PaletteInput.Text.Trim());
    }

    private async Task AppendLiveCatalogPaletteResultsAsync(string q)
    {
        if (string.IsNullOrWhiteSpace(q)) return;
        _paletteSearchCts?.Cancel();
        _paletteSearchCts = new System.Threading.CancellationTokenSource();
        var ct = _paletteSearchCts.Token;
        var app = AppController.Current;

        var live = new List<PaletteEntry>();
        try
        {
            if (app.SpotifySession.State == SpotifySessionState.Connected)
            {
                var sp = await app.SpotifyApi.SearchAllAsync(q, 5, ct);
                foreach (var tr in sp.Tracks.Take(4))
                {
                    var captured = tr;
                    live.Add(new PaletteEntry(
                        "sp:tr:" + tr.Id, tr.Name, $"{tr.ArtistLine} · Spotify", "Song",
                        () => app.Player.PlayContext([captured], 0, new PlayContext { Kind = "search", Id = "palette", Name = "Quick Find" }),
                        () => { app.Player.Enqueue([captured]); app.Toast($"Queued: {captured.Name}"); }));
                }
                foreach (var al in sp.Albums.Take(2))
                {
                    var captured = al;
                    live.Add(new PaletteEntry("sp:al:" + al.Id, al.Name, al.ArtistLine, "Album",
                        () => app.Navigate(RouteKind.Album, captured.Id, captured.Name)));
                }
                foreach (var ar in sp.Artists.Take(2))
                {
                    var captured = ar;
                    live.Add(new PaletteEntry("sp:ar:" + ar.Id, ar.Name, "Artist", "Artist",
                        () => app.Navigate(RouteKind.Artist, captured.Id, captured.Name)));
                }
            }
            else
            {
                var (songs, albums, artists, _) = await app.YtMusic.SearchAllAsync(q, ct);
                foreach (var tr in songs.Take(4))
                {
                    var captured = tr;
                    live.Add(new PaletteEntry(
                        "yt:tr:" + tr.Id, tr.Name, $"{tr.ArtistLine} · YouTube Music", "Song",
                        () => app.Player.PlayContext([captured], 0, new PlayContext { Kind = "search", Id = "palette", Name = "Quick Find" }),
                        () => { app.Player.Enqueue([captured]); app.Toast($"Queued: {captured.Name}"); }));
                }
                foreach (var al in albums.Take(2))
                {
                    var captured = al;
                    live.Add(new PaletteEntry("yt:al:" + al.Id, al.Title, al.Subtitle, "Album",
                        () => app.Navigate(RouteKind.Album, captured.Id, captured.Title)));
                }
                foreach (var ar in artists.Take(2))
                {
                    var captured = ar;
                    live.Add(new PaletteEntry("yt:ar:" + ar.Id, ar.Title, "Artist", "Artist",
                        () => app.Navigate(RouteKind.Artist, captured.Id, captured.Title)));
                }
            }
        }
        catch { return; }

        if (ct.IsCancellationRequested || PaletteInput.Text.Trim() != q || live.Count == 0) return;

        var existingKeys = new HashSet<string>(_paletteEntries.Select(x => x.Key), StringComparer.Ordinal);
        foreach (var entry in live)
        {
            if (existingKeys.Add(entry.Key))
            {
                _paletteEntries.Add(entry);
                PaletteResults.Items.Add(entry);
            }
        }
    }

    private void UpdatePaletteList(string query)
    {
        PaletteResults.Items.Clear();
        _paletteEntries.Clear();
        var app = AppController.Current;

        var pool = new List<PaletteEntry>();
        foreach (var (lbl, run) in _paletteCommands)
            pool.Add(new PaletteEntry("cmd:" + lbl, lbl, "", "Command", run));

        foreach (var pl in app.SpotifySession.Library.Playlists.Take(25))
        {
            var captured = pl;
            pool.Add(new PaletteEntry("pl:" + pl.Id, pl.Name, $"{pl.TotalTracks} tracks", "Playlist",
                () => app.Navigate(RouteKind.Playlist, captured.Id, captured.Name)));
        }

        foreach (var sh in app.Podcasts.Subscriptions.Take(15))
        {
            var captured = sh;
            pool.Add(new PaletteEntry("pod:" + sh.Id, sh.Name, sh.Publisher, "Podcast",
                () => app.Navigate(RouteKind.Podcasts, captured.Id, captured.Name)));
        }

        foreach (var tr in app.LocalLibrary.LikedTracks.Take(80))
        {
            var captured = tr;
            pool.Add(new PaletteEntry("liked:" + tr.Id, tr.Name, tr.ArtistLine, "Liked",
                () => app.Player.PlayContext([captured], 0, new PlayContext { Kind = "liked", Id = "liked", Name = "Liked Songs" }),
                () => { app.Player.Enqueue([captured]); app.Toast($"Queued: {captured.Name}"); }));
        }

        foreach (var tr in app.LocalLibrary.LocalTracks.Take(60))
        {
            var captured = tr;
            pool.Add(new PaletteEntry("local:" + tr.Id, tr.Name, $"{tr.ArtistLine} · Local", "Local",
                () => app.Player.PlayContext([captured], 0, new PlayContext { Kind = "local", Id = "local", Name = "Local Files" }),
                () => { app.Player.Enqueue([captured]); app.Toast($"Queued: {captured.Name}"); }));
        }

        if (string.IsNullOrWhiteSpace(query))
        {
            PaletteSectionLabel.Text = _paletteRecents.Count > 0 ? "RECENT & COMMANDS" : "COMMANDS";
            var byKey = pool.ToDictionary(x => x.Key, StringComparer.Ordinal);
            var added = new HashSet<string>(StringComparer.Ordinal);
            foreach (var rec in _paletteRecents)
            {
                if (byKey.TryGetValue(rec.Key, out var found) && added.Add(found.Key))
                {
                    var recentView = found with { Badge = "Recent" };
                    _paletteEntries.Add(recentView);
                    PaletteResults.Items.Add(recentView);
                }
            }
            foreach (var item in pool.Take(24))
            {
                if (added.Add(item.Key))
                {
                    _paletteEntries.Add(item);
                    PaletteResults.Items.Add(item);
                }
            }
        }
        else
        {
            PaletteSectionLabel.Text = "MATCHES";
            string qFold = FoldPaletteText(query.Trim());
            var scored = pool
                .Select(entry => (Entry: entry, Score: Math.Max(ScorePaletteMatch(qFold, entry.Label), ScorePaletteMatch(qFold, entry.Subtitle) - 4)))
                .Where(x => x.Score > 0)
                .OrderByDescending(x => x.Score)
                .Take(20)
                .Select(x => x.Entry)
                .ToList();

            foreach (var item in scored)
            {
                _paletteEntries.Add(item);
                PaletteResults.Items.Add(item);
            }

            var searchEntry = new PaletteEntry("search:" + query, $"Search catalog for \"{query.Trim()}\"", "Spotify & YouTube Music", "Search",
                () => app.Navigate(RouteKind.Search, query.Trim(), query.Trim()));
            _paletteEntries.Add(searchEntry);
            PaletteResults.Items.Add(searchEntry);
        }

        if (PaletteResults.Items.Count > 0) PaletteResults.SelectedIndex = 0;
    }

    private static string FoldPaletteText(string s)
    {
        if (string.IsNullOrEmpty(s)) return "";
        return s.ToLowerInvariant()
            .Replace('ı', 'i').Replace('İ', 'i')
            .Replace('ş', 's').Replace('ğ', 'g')
            .Replace('ü', 'u').Replace('ö', 'o')
            .Replace('ç', 'c');
    }

    private static int ScorePaletteMatch(string queryFold, string candidate)
    {
        if (string.IsNullOrEmpty(queryFold) || string.IsNullOrEmpty(candidate)) return 0;
        string cFold = FoldPaletteText(candidate);
        if (cFold == queryFold) return 100;
        if (cFold.StartsWith(queryFold, StringComparison.Ordinal)) return 85;
        int idx = cFold.IndexOf(queryFold, StringComparison.Ordinal);
        if (idx >= 0) return idx > 0 && cFold[idx - 1] is ' ' or '-' or '/' ? 70 : 55;

        int qi = 0, streak = 0, score = 0;
        for (int ci = 0; ci < cFold.Length && qi < queryFold.Length; ci++)
        {
            if (cFold[ci] == queryFold[qi])
            {
                qi++;
                streak++;
                score += 6 + streak * 3;
            }
            else streak = 0;
        }
        return qi == queryFold.Length ? Math.Clamp(score, 10, 48) : 0;
    }

    private void OnPaletteKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            CloseCommandPalette();
            e.Handled = true;
        }
        else if (e.Key == Key.Down && PaletteResults.Items.Count > 0)
        {
            PaletteResults.SelectedIndex = Math.Min(PaletteResults.Items.Count - 1, PaletteResults.SelectedIndex + 1);
            PaletteResults.ScrollIntoView(PaletteResults.SelectedItem);
            e.Handled = true;
        }
        else if (e.Key == Key.Up && PaletteResults.Items.Count > 0)
        {
            PaletteResults.SelectedIndex = Math.Max(0, PaletteResults.SelectedIndex - 1);
            PaletteResults.ScrollIntoView(PaletteResults.SelectedItem);
            e.Handled = true;
        }
        else if (e.Key == Key.Enter)
        {
            bool enqueue = Keyboard.Modifiers.HasFlag(ModifierKeys.Shift);
            ExecuteSelectedPaletteItem(enqueue);
            e.Handled = true;
        }
    }

    private void OnPaletteExecute(object sender, MouseButtonEventArgs e) => ExecuteSelectedPaletteItem(enqueue: false);

    private void ExecuteSelectedPaletteItem(bool enqueue)
    {
        if (PaletteResults.SelectedItem is not PaletteEntry sel) return;
        CloseCommandPalette();

        if (!sel.Key.StartsWith("search:", StringComparison.Ordinal))
        {
            _paletteRecents.RemoveAll(r => r.Key == sel.Key);
            _paletteRecents.Insert(0, new PaletteRecentItem(sel.Key, sel.Label, sel.Subtitle, sel.Badge));
            if (_paletteRecents.Count > 6) _paletteRecents = _paletteRecents.Take(6).ToList();
            try
            {
                File.WriteAllText(Path.Combine(AppPaths.BaseDir, "palette-recent.json"),
                    System.Text.Json.JsonSerializer.Serialize(_paletteRecents));
            }
            catch { }
        }

        if (enqueue && sel.Enqueue != null) sel.Enqueue();
        else sel.Run();
    }

    private void OnFilesDropped(object sender, DragEventArgs e)
    {
        if (!e.Data.GetDataPresent(DataFormats.FileDrop)) return;
        var files = (string[])e.Data.GetData(DataFormats.FileDrop)!;
        var tracks = new List<Track>();
        foreach (var f in files)
        {
            if (File.Exists(f))
            {
                var t = LocalLibraryService.ReadTrackFromFile(f);
                if (t != null) tracks.Add(t);
            }
        }
        if (tracks.Count > 0)
            AppController.Current.Player.PlayContext(tracks, 0, new PlayContext { Kind = "local", Id = "drop", Name = "Dropped Files" });
    }

    public static bool TryBuildComboFromKeyEvent(KeyEventArgs e, out ShortcutCombo combo)
    {
        Key key = e.Key == Key.System ? e.SystemKey : e.Key;
        if (key == Key.ImeProcessed) key = e.ImeProcessedKey;
        int vk = KeyInterop.VirtualKeyFromKey(key);
        if (vk <= 0 || ShortcutsService.IsModifierVk((uint)vk))
        {
            combo = default;
            return false;
        }

        ModifierKeys mk = Keyboard.Modifiers;
        uint mods = 0;
        if ((mk & ModifierKeys.Control) != 0) mods |= ShortcutsService.ModControl;
        if ((mk & ModifierKeys.Alt) != 0) mods |= ShortcutsService.ModAlt;
        if ((mk & ModifierKeys.Shift) != 0) mods |= ShortcutsService.ModShift;
        if ((mk & ModifierKeys.Windows) != 0) mods |= ShortcutsService.ModWin;

        combo = new ShortcutCombo(mods, ShortcutsService.ResolveVirtualKey((uint)vk));
        return combo.IsValid;
    }

    private void OnWindowPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (SettingsPage.IsRecordingShortcut) return;

        bool inText = Keyboard.FocusedElement is TextBox or PasswordBox;

        // Preserve Escape dismissal for overlays
        if (e.Key == Key.Escape)
        {
            if (CommandPaletteOverlay.Visibility == Visibility.Visible)
            {
                CloseCommandPalette();
                e.Handled = true;
                return;
            }
            if (VisualizerOverlay.Visibility == Visibility.Visible)
            {
                FocusScopeHelper.PopModal(VisualizerOverlay);
                Motion.SlideFadeOut(VisualizerOverlay, 0, 0, 1.0, 170.0, MotionEase.Accelerate);
                e.Handled = true;
                return;
            }
            if (NowPlayingOverlay.Visibility == Visibility.Visible)
            {
                FocusScopeHelper.PopModal(NowPlayingOverlay);
                Motion.SlideFadeOut(NowPlayingOverlay, 0, 28, 1.0, 170.0, MotionEase.Accelerate);
                e.Handled = true;
                return;
            }
        }

        if (!TryBuildComboFromKeyEvent(e, out var combo)) return;

        // Preserve Ctrl+V link / search paste outside text inputs
        if (!inText && combo.Modifiers == ShortcutsService.ModControl && combo.Vk == 'V' && Clipboard.ContainsText())
        {
            var clip = Clipboard.GetText();
            _ = Dispatcher.InvokeAsync(async () =>
            {
                if (!await AppController.Current.TryOpenLinkAsync(clip))
                    AppController.Current.Navigate(RouteKind.Search, clip, clip);
            });
            e.Handled = true;
            return;
        }

        var id = ShortcutsService.ActionFor(AppSettings.Current.Shortcuts, combo, global: false, inText: inText)
              ?? (!inText ? ShortcutsService.Fallback(combo) : null);
        if (string.IsNullOrEmpty(id)) return;

        var act = ShortcutsService.Find(id);
        if (act == null) return;
        if (e.IsRepeat && !act.Repeats) { e.Handled = true; return; }

        ExecuteShortcutAction(id);
        e.Handled = true;
    }

    public void ExecuteShortcutAction(string id)
    {
        var app = AppController.Current;
        var p = app.Player;
        switch (id)
        {
            // Playback
            case "play-pause": p.TogglePause(); break;
            case "next": p.Next(); break;
            case "previous": p.Previous(); break;
            case "seek-forward": p.SeekRelative(5000); break;
            case "seek-back": p.SeekRelative(-5000); break;
            case "seek-forward-long": p.SeekRelative(10000); break;
            case "seek-back-long": p.SeekRelative(-10000); break;
            case "volume-up": p.AdjustVolume(0.05f); VolumeKnob.SetValue(p.Volume); break;
            case "volume-down": p.AdjustVolume(-0.05f); VolumeKnob.SetValue(p.Volume); break;
            case "mute": p.ToggleMute(); VolumeKnob.SetValue(p.Volume); break;
            case "like": OnBarLikeClick(this, new RoutedEventArgs()); break;
            case "shuffle": p.TogglePlainShuffle(); break;
            case "smart-shuffle": p.ToggleSmartShuffle(); break;
            case "repeat": p.CycleRepeat(); break;
            case "speed-up": p.StepSpeed(0.25f); SyncPlayerBar(); break;
            case "speed-down": p.StepSpeed(-0.25f); SyncPlayerBar(); break;
            case "speed-normal": p.ResetSpeed(); SyncPlayerBar(); break;
            case "preview":
                if (p.IsPreviewing) p.StopPreview();
                else if (p.CurrentTrack != null) _ = p.StartPreviewAsync(p.CurrentTrack);
                break;

            // Navigation
            case "command-palette": OnOpenCommandPalette(this, new RoutedEventArgs()); break;
            case "search": app.Navigate(RouteKind.Search); break;
            case "go-back": app.GoBack(); break;
            case "go-forward": app.GoForward(); break;
            case "go-home": app.Navigate(RouteKind.Home); break;
            case "go-library": app.Navigate(RouteKind.Library); break;
            case "go-liked": app.Navigate(RouteKind.Liked); break;
            case "go-downloads": app.Navigate(RouteKind.Downloads); break;
            case "go-local": app.Navigate(RouteKind.LocalFiles); break;
            case "go-radio": app.Navigate(RouteKind.Radio); break;
            case "go-stats": app.Navigate(RouteKind.Stats); break;
            case "go-new-releases": app.Navigate(RouteKind.NewReleases); break;
            case "settings": app.Navigate(RouteKind.Settings); break;
            case "import-playlist":
            {
                var dlg = new OpenFileDialog { Filter = "Playlists|*.m3u;*.m3u8;*.csv;*.xspf;*.json" };
                if (dlg.ShowDialog() == true)
                {
                    var pl = app.LocalLibrary.ImportPlaylistFile(dlg.FileName);
                    app.Toast($"Imported {pl.Name} ({pl.TotalTracks} tracks)");
                    app.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
                }
                break;
            }
            case "recognize-song": ExtraFeatures.ShowRecognizeSongDialog(this); break;

            // View
            case "now-playing": OnToggleNowPlaying(this, new RoutedEventArgs()); break;
            case "toggle-sidebar": OnToggleSidebar(this, new RoutedEventArgs()); break;
            case "sidebar-more": OnToggleMoreNav(this, new RoutedEventArgs()); break;
            case "queue": OpenRightPanel("queue", "Queue"); break;
            case "friend-activity": OpenRightPanel("friends", "Friend Activity"); break;
            case "listen-together": OpenRightPanel("jam", "Listen Together"); break;
            case "lyrics-fullscreen": LyricsUi.ToggleLyricsFullscreen(this); break;
            case "lyrics-earlier": NudgeLyricsOffset(-200); break;
            case "lyrics-later": NudgeLyricsOffset(200); break;
            case "mini-player": OnOpenMiniPlayer(this, new RoutedEventArgs()); break;
            case "show-window":
                if (Visibility != Visibility.Visible || WindowState == WindowState.Minimized || !IsActive)
                    ShowMainFromTray();
                else if (AppSettings.Current.CloseToTray)
                    Hide();
                else
                    WindowState = WindowState.Minimized;
                break;
            case "toggle-theme":
            {
                bool isLight = ThemeManager.Instance.CurrentPalette.IsLight;
                AppSettings.Current.Theme = isLight ? OmniTune.Core.ThemeMode.Dark : OmniTune.Core.ThemeMode.Light;
                AppSettings.Current.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(animateAccent: true);
                SettingsPage.NotifyExternalSync();
                break;
            }
            case "zoom-in":
                AppSettings.Current.UiZoom = Math.Clamp(AppSettings.Current.UiZoom + 10, 80, 150);
                AppSettings.Current.MarkDirty();
                ApplyUiZoom();
                SettingsPage.NotifyExternalSync();
                break;
            case "zoom-out":
                AppSettings.Current.UiZoom = Math.Clamp(AppSettings.Current.UiZoom - 10, 80, 150);
                AppSettings.Current.MarkDirty();
                ApplyUiZoom();
                SettingsPage.NotifyExternalSync();
                break;
            case "zoom-reset":
                AppSettings.Current.UiZoom = 100;
                AppSettings.Current.MarkDirty();
                ApplyUiZoom();
                SettingsPage.NotifyExternalSync();
                break;
            case "compact-lists":
                AppSettings.Current.CompactLists = !AppSettings.Current.CompactLists;
                AppSettings.Current.MarkDirty();
                app.Toast(AppSettings.Current.CompactLists ? "Compact song lists on" : "Compact song lists off");
                app.RefreshCurrentRoute();
                SettingsPage.NotifyExternalSync();
                break;
            case "mini-strip":
                if (_miniWindow != null) _miniWindow.SetMiniMode("strip");
                else { AppSettings.Current.MiniMode = "strip"; AppSettings.Current.MarkDirty(); }
                break;
            case "mini-square":
                if (_miniWindow != null) _miniWindow.SetMiniMode("square");
                else { AppSettings.Current.MiniMode = "square"; AppSettings.Current.MarkDirty(); }
                break;
            case "mini-wide":
                if (_miniWindow != null) _miniWindow.SetMiniMode("wide");
                else { AppSettings.Current.MiniMode = "wide"; AppSettings.Current.MarkDirty(); }
                break;
            case "mini-on-top":
                if (_miniWindow != null) _miniWindow.ToggleOnTop();
                else { AppSettings.Current.MiniOnTop = !AppSettings.Current.MiniOnTop; AppSettings.Current.MarkDirty(); }
                break;
            case "video-mode":
                AppController.Current.VideoMode.Toggle();
                break;
            case "video-window":
                AppController.Current.VideoMode.OpenPopup();
                break;
            case "visualizer":
                OnToggleVisualizer(this, new RoutedEventArgs());
                break;
        }
    }

    public void ApplyUiZoom()
    {
        double z = Math.Clamp(AppSettings.Current.UiZoom, 80, 150) / 100.0;
        RootGrid.LayoutTransform = Math.Abs(z - 1.0) < 0.01 ? Transform.Identity : new ScaleTransform(z, z);
    }

    public void DismissConnectForTest() => ConnectOverlay.Visibility = Visibility.Collapsed;
    public void ShowConnectForTest() => ConnectOverlay.Visibility = Visibility.Visible;
    public void NavigateForTest(RouteKind kind, string id, string title)
    {
        ConnectOverlay.Visibility = Visibility.Collapsed;
        AppController.Current.Navigate(kind, id, title);
    }

    public void ScheduleScreenshotAndExit(string outputPath)
    {
        _isScreenshotMode = true;
        var t = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(3200) };
        t.Tick += (_, _) =>
        {
            t.Stop();
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(outputPath)!);
                var rtb = new RenderTargetBitmap((int)ActualWidth, (int)ActualHeight, 96, 96, PixelFormats.Pbgra32);
                rtb.Render(RootGrid);
                var enc = new PngBitmapEncoder();
                enc.Frames.Add(BitmapFrame.Create(rtb));
                using var fs = File.Create(outputPath);
                enc.Save(fs);
            }
            catch { }
            Close();
        };
        t.Start();
    }

    private string? PromptInput(string title, string initial)
    {
        var w = new Window
        {
            Title = title,
            Width = 360,
            Height = 160,
            Owner = this,
            WindowStartupLocation = WindowStartupLocation.CenterOwner
        }.Bg("BgBase").Fg("FgPrimary");
        var sp = new StackPanel { Margin = new Thickness(18) };
        var tb = new TextBox { Style = ResStyle("EditorialTextBox"), Height = 36, Text = initial };
        var ok = new Button { Style = ResStyle("PillPrimaryButton"), Height = 32, Content = "Save", HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 14, 0, 0) };
        string? res = null;
        ok.Click += (_, _) => { res = tb.Text; w.Close(); };
        sp.Children.Add(tb);
        sp.Children.Add(ok);
        w.Content = sp;
        w.ShowDialog();
        return res;
    }

    protected override void OnClosed(EventArgs e)
    {
        if (!_isScreenshotMode)
        {
            AppSettings.Current.Window = new WindowPlacementData
            {
                X = (int)Left,
                Y = (int)Top,
                Width = (int)Width,
                Height = (int)Height,
                Maximized = WindowState == WindowState.Maximized
            };
            AppSettings.Current.SaveImmediate();
        }
        _uiTick.Stop();
        _videoPopupWindow?.Close();
        _winShell.Dispose();
        base.OnClosed(e);
    }
}
