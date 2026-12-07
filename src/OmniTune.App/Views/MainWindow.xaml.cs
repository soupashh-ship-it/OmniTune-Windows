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
    private bool _sidebarCollapsed;
    private bool _moreNavOpen;
    private string _activeRightPanel = "";
    private string _activeNpTab = "lyrics";
    private int _lastScrolledLyricIndex = -1;
    private Action? _pendingToastUndo;
    private DispatcherTimer? _toastTimer;
    private DispatcherTimer? _sleepTimer;

    private readonly List<(string Label, Action Run)> _paletteCommands = [];

    private static Brush ResBrush(string key) => (Brush)Application.Current.Resources[key];
    private static FontFamily ResFont(string key) => (FontFamily)Application.Current.Resources[key];
    private static Style ResStyle(string key) => (Style)Application.Current.Resources[key];
    private static CornerRadius ResCorner(string key) => (CornerRadius)Application.Current.Resources[key];

    public MainWindow()
    {
        InitializeComponent();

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

        SourceInitialized += (_, _) =>
        {
            ThemeManager.ApplyWindowChromeAttributes(this, ThemeManager.Instance.CurrentPalette.IsLight, AppSettings.Current.MicaBackdrop);
        };
        ThemeManager.Instance.OnThemeChanged += () => Dispatcher.InvokeAsync(() =>
        {
            GrainOverlay.Visibility = AppSettings.Current.Grain ? Visibility.Visible : Visibility.Collapsed;
            ThemeManager.ApplyWindowChromeAttributes(this, ThemeManager.Instance.CurrentPalette.IsLight, AppSettings.Current.MicaBackdrop);
            HighlightActiveNav(AppController.Current.CurrentRoute.Kind);
        });

        AppController.Current.OnRouteChanged += route => Dispatcher.InvokeAsync(() => RenderRoute(route));
        AppController.Current.OnToast += ShowToast;
        AppController.Current.OnLyricsUpdated += () => Dispatcher.InvokeAsync(RebuildNowPlayingRightTab);
        AppController.Current.OnPodcastExtrasUpdated += () => Dispatcher.InvokeAsync(() => { SyncPlayerBar(); RebuildNowPlayingRightTab(); });
        AppController.Current.Radio.OnLiveTitleChanged += _ => Dispatcher.InvokeAsync(() => { SyncPlayerBar(); RebuildNowPlayingRightTab(); });
        AppController.Current.Player.OnChanged += () => Dispatcher.InvokeAsync(SyncPlayerBar);
        AppController.Current.Player.OnTrackChanged += _ => Dispatcher.InvokeAsync(SyncPlayerBar);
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

        BuildPaletteCommands();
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
    }

    private int _tickCount;

    private void OnUiTick()
    {
        _tickCount++;
        var p = AppController.Current.Player;
        bool isLive = p.CurrentTrack?.IsRadio == true;
        BarSeek.IsLive = NpSeek.IsLive = isLive;
        BarSeek.SponsorSegments = NpSeek.SponsorSegments = AppController.Current.CurrentSponsorSegments;
        BarSeek.UpdateProgress(p.PositionMs, p.DurationMs);
        NpSeek.UpdateProgress(p.PositionMs, p.DurationMs);

        var elStr = isLive ? "LIVE" : TimeSpan.FromMilliseconds(Math.Max(0, p.PositionMs)).ToString(@"mm\:ss");
        var durStr = isLive ? "" : TimeSpan.FromMilliseconds(Math.Max(0, p.DurationMs)).ToString(@"mm\:ss");
        TxtElapsed.Text = NpElapsed.Text = elStr;
        TxtDuration.Text = NpDuration.Text = durStr;

        AppController.Current.CheckSponsorSkip();
        if (_tickCount % 10 == 0) p.CheckPrefetch();
        if (p.CurrentTrack != null)
        {
            bool playing = p.Status == PlaybackStatus.Playing;
            AppController.Current.Analytics.Progress(p.PositionMs, playing, p.DurationMs);
            AppController.Current.Scrobbler.OnProgress(p.PositionMs, playing, p.DurationMs);
        }

        if (_tickCount % 50 == 0 && p.CurrentTrack?.IsPodcast == true && p.Status == PlaybackStatus.Playing)
            AppController.Current.Podcasts.UpdateProgress(p.CurrentTrack.Id, p.PositionMs, p.DurationMs);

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

        PageHost.Content = route.Kind switch
        {
            RouteKind.Home => PagesPart1.BuildHomePage(),
            RouteKind.Search => PagesPart1.BuildSearchPage(route.Id),
            RouteKind.Library => PagesPart1.BuildLibraryPage(),
            RouteKind.Liked or RouteKind.Playlist or RouteKind.Album => PagesPart1.BuildCollectionPage(route),
            RouteKind.Artist => PagesPart1.BuildArtistPage(route.Id, route.Title),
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
    }

    private void HighlightActiveNav(RouteKind kind)
    {
        var activeBg = ResBrush("OverlaySelected");
        var transparent = Brushes.Transparent;
        var fgPrim = ResBrush("FgPrimary");
        var fgSec = ResBrush("FgSecondary");
        var acc = ResBrush("AccentBase");

        void StyleNav(Button b, SvgIcon? ic, TextBlock lbl, bool active)
        {
            b.Background = active ? activeBg : transparent;
            lbl.Foreground = active ? fgPrim : fgSec;
            lbl.FontWeight = active ? FontWeights.SemiBold : FontWeights.Normal;
            if (ic != null) ic.Tint = active ? acc : fgSec;
        }

        StyleNav(NavHome, IconHome, LblHome, kind == RouteKind.Home);
        StyleNav(NavSearch, IconSearch, LblSearch, kind == RouteKind.Search);
        StyleNav(NavLibrary, IconLibrary, LblLibrary, kind is RouteKind.Library or RouteKind.Liked or RouteKind.Playlist);
        StyleNav(NavSettings, IconSettings, LblSettings, kind == RouteKind.Settings);

        NavDownloads.Background = kind == RouteKind.Downloads ? activeBg : transparent;
        NavLocalFiles.Background = kind == RouteKind.LocalFiles ? activeBg : transparent;
        NavRadio.Background = kind == RouteKind.Radio ? activeBg : transparent;
        NavPodcasts.Background = kind == RouteKind.Podcasts ? activeBg : transparent;
        NavNewReleases.Background = kind == RouteKind.NewReleases ? activeBg : transparent;
        NavStats.Background = kind == RouteKind.Stats ? activeBg : transparent;
        NavBlend.Background = kind == RouteKind.Blend ? activeBg : transparent;
        NavRuleLists.Background = kind == RouteKind.RuleLists ? activeBg : transparent;
    }

    private void SyncPlayerBar()
    {
        var p = AppController.Current.Player;
        var t = p.CurrentTrack;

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

        NpTitle.Text = t?.Name ?? "Not Playing";
        NpArtist.Text = t == null ? ""
            : t.IsRadio && !string.IsNullOrEmpty(radioLive) ? $"LIVE · {radioLive}"
            : $"{t.ArtistLine}{(string.IsNullOrEmpty(t.Album.Name) ? "" : " · " + t.Album.Name)}";
        NpContextLabel.Text = string.IsNullOrEmpty(p.ActiveQueue.Context.Name)
            ? "NOW PLAYING"
            : $"NOW PLAYING · {p.ActiveQueue.Context.Name.ToUpperInvariant()}";

        var playIcon = p.Status == PlaybackStatus.Playing ? "pause" : "play";
        IconPlayPause.IconName = playIcon;
        IconNpPlayPause.IconName = playIcon;
        IconShuffle.Tint = p.Shuffle ? ResBrush("AccentBase") : ResBrush("FgSecondary");
        IconShuffle.ToolTip = p.IsSmartShuffle ? "Smart Shuffle (On — click to turn off)" : (p.Shuffle ? "Shuffle (On — click for Smart Shuffle)" : "Shuffle (Off)");
        IconRepeat.Tint = p.Repeat != RepeatMode.Off ? ResBrush("AccentBase") : ResBrush("FgSecondary");
        NpSpeedTxt.Text = $"{p.Speed:0.0}×";

        bool liked = t != null && AppController.Current.IsTrackLiked(t);
        IconBarLike.IconName = IconNpLike.IconName = liked ? "heart-filled" : "heart";
        IconBarLike.Tint = IconNpLike.Tint = liked ? ResBrush("AccentBase") : ResBrush("FgSecondary");

        var img = MediaImage.Pick(t?.Album.Images, 400);
        if (img != null && Uri.TryCreate(img.Url, UriKind.RelativeOrAbsolute, out var uri))
        {
            var bi = new BitmapImage(uri);
            BarCoverImg.Source = bi;
            NpCoverImg.Source = bi;
        }
        else
        {
            BarCoverImg.Source = null;
            NpCoverImg.Source = null;
        }

        if (_activeRightPanel == "queue") RebuildQueuePanel();
        if (NowPlayingOverlay.Visibility == Visibility.Visible && _activeNpTab != "lyrics") RebuildNowPlayingRightTab();
    }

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
        TxtPrivateBadge.Foreground = ResBrush("AccentBase");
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
                FontFamily = ResFont("FontMono"),
                FontSize = 11,
                Foreground = ResBrush("FgTertiary"),
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(8, 0, 0, 0)
            };
            DockPanel.SetDock(cntTxt, Dock.Right);
            dp.Children.Add(cntTxt);
            dp.Children.Add(new TextBlock
            {
                Text = name,
                FontSize = 13,
                Foreground = ResBrush("FgSecondary"),
                TextTrimming = TextTrimming.CharacterEllipsis,
                VerticalAlignment = VerticalAlignment.Center
            });
            btn.Content = dp;
            btn.AllowDrop = true;
            btn.DragOver += (_, e) =>
            {
                if (e.Data.GetDataPresent("OmniTuneTrack"))
                {
                    e.Effects = DragDropEffects.Copy;
                    btn.Background = ResBrush("AccentTint12");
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
                FontFamily = ResFont("FontMono"),
                FontSize = 10,
                FontWeight = FontWeights.Bold,
                Foreground = ResBrush("FgTertiary"),
                Margin = new Thickness(10, 12, 10, 4)
            });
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
                        FontFamily = ResFont("FontMono"),
                        FontSize = 11,
                        Foreground = ResBrush("FgTertiary"),
                        VerticalAlignment = VerticalAlignment.Center
                    };
                    DockPanel.SetDock(fCnt, Dock.Right);
                    fDp.Children.Add(fCnt);
                    fDp.Children.Add(new TextBlock
                    {
                        Text = $"{(exp ? "▾" : "▸")} {f.Name}",
                        FontSize = 13,
                        FontWeight = FontWeights.SemiBold,
                        Foreground = ResBrush("FgPrimary"),
                        TextTrimming = TextTrimming.CharacterEllipsis,
                        VerticalAlignment = VerticalAlignment.Center
                    });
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
                        FontFamily = ResFont("FontMono"),
                        FontSize = 11,
                        Foreground = ResBrush("FgTertiary"),
                        VerticalAlignment = VerticalAlignment.Center,
                        Margin = new Thickness(8, 0, 0, 0)
                    };
                    DockPanel.SetDock(sCnt, Dock.Right);
                    sDp.Children.Add(sCnt);
                    sDp.Children.Add(new TextBlock
                    {
                        Text = sp.Name,
                        FontSize = 13,
                        Foreground = ResBrush("FgSecondary"),
                        TextTrimming = TextTrimming.CharacterEllipsis,
                        VerticalAlignment = VerticalAlignment.Center
                    });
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
        TabBtnLyrics.Foreground = _activeNpTab == "lyrics" ? ResBrush("FgPrimary") : ResBrush("FgTertiary");
        TabBtnQueue.Foreground = _activeNpTab == "queue" ? ResBrush("FgPrimary") : ResBrush("FgTertiary");
        TabBtnAbout.Foreground = _activeNpTab == "about" ? ResBrush("FgPrimary") : ResBrush("FgTertiary");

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
                    Background = isNow ? ResBrush("AccentTint12") : Brushes.Transparent,
                    CornerRadius = new CornerRadius(4),
                    Cursor = Cursors.Hand
                };
                var sp = new StackPanel();
                sp.Children.Add(new TextBlock { Text = (isNow ? "▶ " : "") + tr.Name, FontWeight = FontWeights.Bold, FontSize = 14, Foreground = isNow ? ResBrush("AccentBase") : ResBrush("FgPrimary") });
                sp.Children.Add(new TextBlock { Text = tr.ArtistLine, FontSize = 12, Foreground = ResBrush("FgSecondary") });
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
            NpLyricsStack.Children.Add(new TextBlock { Text = $"Artist(s): {tr?.ArtistLine ?? "—"}\nAlbum: {tr?.Album.Name ?? "—"}\nSource: {m?.Title ?? tr?.VideoId ?? (tr?.IsRadio == true ? "Internet Radio" : tr?.IsPodcast == true ? "Podcast RSS" : "Local / Direct")}\nAuthor/Channel: {m?.Author ?? "—"}\nAudio Output: {AppController.Current.Engine.OutputInfo}", FontSize = 14, LineHeight = 24, Foreground = ResBrush("FgSecondary"), TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 8, 0, 16) });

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
                    NpLyricsStack.Children.Add(new TextBlock { Text = $"{ts}  ·  {heardTitle}", FontSize = 13, Foreground = ResBrush("FgSecondary"), Margin = new Thickness(0, 4, 0, 2) });
                }
            }
            return;
        }

        var trCur = AppController.Current.Player.CurrentTrack;
        var lyr = AppController.Current.ActiveLyrics;
        var trans = AppController.Current.ActiveLyricsTranslation;
        TxtLyricsOffset.Text = lyr != null ? $"{lyr.OffsetMs / 1000.0:+0.0;-0.0;0.0}s" : "0.0s";
        BtnLyricsTranslate.Foreground = AppSettings.Current.LyricsTranslate ? ResBrush("AccentBase") : ResBrush("FgSecondary");
        BtnLyricsRomanize.Foreground = AppSettings.Current.LyricsRomanize ? ResBrush("AccentBase") : ResBrush("FgSecondary");
        if (lyr == null)
        {
            NpLyricsStack.Children.Add(new TextBlock { Text = "No lyrics found for this track.", FontSize = 24, Foreground = ResBrush("FgTertiary"), Margin = new Thickness(0, 48, 0, 14) });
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
            NpLyricsStack.Children.Add(new TextBlock { Text = "♪ Instrumental ♪", FontSize = 32, FontWeight = FontWeights.Bold, Foreground = ResBrush("AccentBase"), Margin = new Thickness(0, 60, 0, 0) });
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
                FontFamily = ResFont("FontMono"),
                FontSize = 10.5,
                Foreground = ResBrush("FgTertiary"),
                Margin = new Thickness(0, 18, 0, 0)
            });
        }
    }

    private void HighlightActiveLyricLine(long posMs)
    {
        var lyr = AppController.Current.ActiveLyrics;
        if (lyr == null || !lyr.Synced || NpLyricsStack.Children.Count == 0) return;
        long clk = LyricsUi.CurrentLyricsClockMs(AppController.Current.Player.CurrentTrack, lyr);
        LyricsUi.UpdateLyricsHighlight(NpLyricsStack, lyr, clk, 34, 26, ref _lastScrolledLyricIndex);
    }

    private void OpenRightPanel(string kind, string title)
    {
        if (_activeRightPanel == kind && SidePanelCol.Width.Value > 0)
        {
            OnCloseRightPanel(this, new RoutedEventArgs());
            return;
        }
        _activeRightPanel = kind;
        RightPanelTitle.Text = title;
        SidePanelCol.Width = new GridLength(320);

        if (kind == "queue") RebuildQueuePanel();
        else if (kind == "jam") RebuildJamPanel();
        else if (kind == "cast") RebuildCastPanel();
        else if (kind == "friends") RebuildFriendsPanel();
    }

    private void RebuildFriendsPanel()
    {
        RightPanelContent.Children.Clear();
        if (!AppController.Current.IsSpotifyLoggedIn)
        {
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = "Connect a Spotify account to view live Friend Activity.",
                Foreground = ResBrush("FgSecondary"),
                TextWrapping = TextWrapping.Wrap
            });
            return;
        }
        var statusTxt = new TextBlock { Text = "Loading Friend Activity...", Foreground = ResBrush("FgSecondary"), Margin = new Thickness(0, 0, 0, 10) };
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
                        Foreground = ResBrush("FgSecondary"),
                        TextWrapping = TextWrapping.Wrap
                    });
                    return;
                }
                foreach (var fa in friends)
                {
                    var card = new Border
                    {
                        Padding = new Thickness(10),
                        Margin = new Thickness(0, 0, 0, 8),
                        Background = ResBrush("BgRaised"),
                        CornerRadius = new CornerRadius(6),
                        Cursor = Cursors.Hand
                    };
                    var sp = new StackPanel();
                    sp.Children.Add(new TextBlock
                    {
                        Text = fa.UserName,
                        FontWeight = FontWeights.SemiBold,
                        FontSize = 13,
                        Foreground = ResBrush("FgPrimary")
                    });
                    sp.Children.Add(new TextBlock
                    {
                        Text = $"{fa.Track.Name} · {fa.Track.ArtistLine}",
                        FontSize = 12,
                        Foreground = ResBrush("FgSecondary"),
                        TextTrimming = TextTrimming.CharacterEllipsis,
                        Margin = new Thickness(0, 2, 0, 0)
                    });
                    if (!string.IsNullOrEmpty(fa.ContextName))
                    {
                        sp.Children.Add(new TextBlock
                        {
                            Text = fa.ContextName,
                            FontSize = 11,
                            Foreground = ResBrush("FgTertiary"),
                            TextTrimming = TextTrimming.CharacterEllipsis,
                            Margin = new Thickness(0, 2, 0, 0)
                        });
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
                Background = isNow ? ResBrush("AccentTint12") : Brushes.Transparent,
                CornerRadius = ResCorner("RadiusSurface"),
                Cursor = Cursors.Hand
            };
            var sp = new StackPanel();
            sp.Children.Add(new TextBlock
            {
                Text = (isNow ? "▶ " : "") + tr.Name + (string.IsNullOrEmpty(tr.AddedBy) ? "" : $"  [+{tr.AddedBy.ToUpperInvariant()}]"),
                FontWeight = isNow ? FontWeights.Bold : FontWeights.SemiBold,
                FontSize = 13,
                Foreground = isNow ? ResBrush("AccentBase") : ResBrush("FgPrimary"),
                TextTrimming = TextTrimming.CharacterEllipsis
            });
            sp.Children.Add(new TextBlock { Text = tr.ArtistLine, FontSize = 11, Foreground = ResBrush("FgSecondary"), TextTrimming = TextTrimming.CharacterEllipsis });
            b.Child = sp;
            b.MouseLeftButtonUp += (_, _) => p.JumpTo(orderIndex);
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
            Foreground = ResBrush("FgSecondary"),
            Margin = new Thickness(0, 0, 0, 14)
        });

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
                FontFamily = ResFont("FontMono"),
                FontSize = 12,
                FontWeight = FontWeights.Bold,
                Foreground = ResBrush("AccentBase"),
                Margin = new Thickness(0, 0, 0, 6)
            });
            if (!jam.IsHost && !string.IsNullOrEmpty(jam.SyncStatusText))
            {
                RightPanelContent.Children.Add(new TextBlock
                {
                    Text = jam.SyncStatusText,
                    FontSize = 11.5,
                    Foreground = ResBrush(jam.IsSyncAligned ? "FgPrimary" : "FgSecondary"),
                    Margin = new Thickness(0, 0, 0, 10)
                });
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
                    Foreground = ResBrush("FgPrimary"),
                    Margin = new Thickness(0, 2, 0, 12)
                };
                ctrlCb.Checked += (_, _) => jam.SetGuestsControl(true);
                ctrlCb.Unchecked += (_, _) => jam.SetGuestsControl(false);
                RightPanelContent.Children.Add(ctrlCb);
            }

            var membersSnap = jam.GetMembersSnapshot();
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = $"LISTENERS ({membersSnap.Count(m => m.Online)})",
                FontFamily = ResFont("FontMono"),
                FontSize = 11,
                Foreground = ResBrush("FgTertiary"),
                Margin = new Thickness(0, 0, 0, 6)
            });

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
                    Foreground = ResBrush(m.Online ? "FgPrimary" : "FgTertiary"),
                    VerticalAlignment = VerticalAlignment.Center
                });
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
                FontFamily = ResFont("FontMono"),
                FontSize = 11,
                Foreground = ResBrush("AccentBase"),
                Margin = new Thickness(0, 0, 0, 4)
            });
            RightPanelContent.Children.Add(new TextBlock
            {
                Text = cast.ActiveDevice.Name,
                FontSize = 18,
                FontWeight = FontWeights.Bold,
                Margin = new Thickness(0, 0, 0, 10)
            });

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

            RightPanelContent.Children.Add(new TextBlock { Text = $"Device Volume ({cast.Status.VolumePercent}%)", FontSize = 12, Foreground = ResBrush("FgSecondary") });
            var volSl = new Slider { Minimum = 0, Maximum = 100, Value = cast.Status.VolumePercent, Margin = new Thickness(0, 4, 0, 14) };
            volSl.ValueChanged += async (_, e) => await cast.SetVolumeAsync((int)e.NewValue);
            RightPanelContent.Children.Add(volSl);
        }
        else
        {
            RightPanelContent.Children.Add(new TextBlock { Text = "This Computer (Active)", FontWeight = FontWeights.Bold, Margin = new Thickness(0, 0, 0, 10) });
        }

        RightPanelContent.Children.Add(new TextBlock { Text = "Scanning LAN for Chromecast, Sonos & DLNA...", FontSize = 12, Foreground = ResBrush("FgSecondary"), Margin = new Thickness(0, 0, 0, 8) });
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
                RightPanelContent.Children.Add(new TextBlock { Text = "No Chromecast, Sonos, or DLNA renderers found.", FontSize = 12, Foreground = ResBrush("FgTertiary") });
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
        TxtToast.Text = msg;
        ToastBorder.BorderBrush = isError ? ResBrush("StatusError") : ResBrush("HairStrong");
        _pendingToastUndo = undo;
        BtnToastUndo.Visibility = undo != null ? Visibility.Visible : Visibility.Collapsed;
        ToastBorder.Visibility = Visibility.Visible;

        _toastTimer?.Stop();
        _toastTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(4) };
        _toastTimer.Tick += (_, _) => { _toastTimer.Stop(); ToastBorder.Visibility = Visibility.Collapsed; };
        _toastTimer.Start();
    }

    private void BuildPaletteCommands()
    {
        _paletteCommands.Add(("Play / Pause", () => AppController.Current.Player.TogglePause()));
        _paletteCommands.Add(("Next track", () => AppController.Current.Player.Next()));
        _paletteCommands.Add(("Previous track", () => AppController.Current.Player.Previous()));
        _paletteCommands.Add(("Go to Home", () => AppController.Current.Navigate(RouteKind.Home)));
        _paletteCommands.Add(("Go to Search", () => AppController.Current.Navigate(RouteKind.Search)));
        _paletteCommands.Add(("Go to Library", () => AppController.Current.Navigate(RouteKind.Library)));
        _paletteCommands.Add(("Go to Liked Songs", () => AppController.Current.Navigate(RouteKind.Liked)));
        _paletteCommands.Add(("Go to Local Files", () => AppController.Current.Navigate(RouteKind.LocalFiles)));
        _paletteCommands.Add(("Go to Radio", () => AppController.Current.Navigate(RouteKind.Radio)));
        _paletteCommands.Add(("Go to Podcasts", () => AppController.Current.Navigate(RouteKind.Podcasts)));
        _paletteCommands.Add(("Go to New Releases", () => AppController.Current.Navigate(RouteKind.NewReleases)));
        _paletteCommands.Add(("Go to Blend", () => AppController.Current.Navigate(RouteKind.Blend)));
        _paletteCommands.Add(("Go to Listening Stats", () => AppController.Current.Navigate(RouteKind.Stats)));
        _paletteCommands.Add(("Go to Rule Playlists", () => AppController.Current.Navigate(RouteKind.RuleLists)));
        _paletteCommands.Add(("Go to Settings", () => AppController.Current.Navigate(RouteKind.Settings)));
        _paletteCommands.Add(("Recognize Song", () => ExtraFeatures.ShowRecognizeSongDialog(this)));
        _paletteCommands.Add(("Open Video Mode", () => OnOpenVideoMode(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Fullscreen Lyrics (F11)", () => LyricsUi.ToggleLyricsFullscreen(this)));
        _paletteCommands.Add(("Wrong Lyrics? / Pick Lyrics", () => OnLyricsPickerClick(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Lyrics Synchronizer Studio", () => OnLyricsTapSync(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Toggle Visualizer (V)", () => OnToggleVisualizer(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Open Mini Player", () => OnOpenMiniPlayer(this, new RoutedEventArgs())));
        _paletteCommands.Add(("Connect Spotify Account", () => ConnectOverlay.Visibility = Visibility.Visible));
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
        ApplySidebarVisualState();
    }

    private void ApplySidebarVisualState()
    {
        SidebarCol.Width = new GridLength(_sidebarCollapsed ? 72 : Math.Clamp(AppSettings.Current.SidebarWidth, 200, 420));
        var vis = _sidebarCollapsed ? Visibility.Collapsed : Visibility.Visible;
        LblHome.Visibility = LblSearch.Visibility = LblLibrary.Visibility = LblSettings.Visibility = vis;
        LblDownloads.Visibility = LblLocal.Visibility = LblRadio.Visibility = LblPodcasts.Visibility = LblReleases.Visibility = LblBlend.Visibility = LblStats.Visibility = LblRules.Visibility = vis;
        LblMoreHeader.Visibility = PlaylistsHeader.Visibility = SidebarPlaylistsStack.Visibility = vis;
    }

    private void RestoreSidebarAndWindowState()
    {
        _sidebarCollapsed = AppSettings.Current.SidebarCollapsed;
        ApplySidebarVisualState();
        _moreNavOpen = AppSettings.Current.SidebarMore == 1;
        MoreNavStack.Visibility = _moreNavOpen ? Visibility.Visible : Visibility.Collapsed;
        LblMoreHeader.Text = _moreNavOpen ? "MORE  ▴" : "MORE  ▾";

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
        MoreNavStack.Visibility = _moreNavOpen ? Visibility.Visible : Visibility.Collapsed;
        LblMoreHeader.Text = _moreNavOpen ? "MORE  ▴" : "MORE  ▾";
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
        var mBlend = new MenuItem { Header = "Create Blend Playlist" };
        mBlend.Click += (_, _) => AppController.Current.Navigate(RouteKind.Blend);
        var mImp = new MenuItem { Header = "Import M3U / CSV / XSPF / JSON..." };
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
                mi.Click += (_, _) => { sess.SwitchAccount(acc.AccountId); SyncAccountBadge(); AppController.Current.Navigate(RouteKind.Home); };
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
        mConn.Click += (_, _) => ConnectOverlay.Visibility = Visibility.Visible;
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
                ConnectOverlay.Visibility = Visibility.Collapsed;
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
        ConnectOverlay.Visibility = Visibility.Collapsed;
        SyncAccountBadge();
        AppController.Current.Navigate(RouteKind.Home);
    }

    private void OnExploreMusicBrainzClick(object sender, RoutedEventArgs e)
    {
        AppSettings.Current.OpenCatalog = "musicbrainz";
        AppSettings.Current.FirstRunCompleted = true;
        AppSettings.Current.MarkDirty();
        ConnectOverlay.Visibility = Visibility.Collapsed;
        SyncAccountBadge();
        AppController.Current.Navigate(RouteKind.Home);
    }

    private void OnRecognizeClick(object sender, RoutedEventArgs e) => ExtraFeatures.ShowRecognizeSongDialog(this);
    private void OnOpenVideoMode(object sender, RoutedEventArgs e)
    {
        var cur = AppController.Current.Player.CurrentTrack;
        ExtraFeatures.OpenVideoWindow(cur?.VideoId ?? "", cur?.Name ?? "Video");
    }

    private void OnSleepTimerClick(object sender, RoutedEventArgs e)
    {
        var cm = new ContextMenu();
        foreach (int mins in new[] { 15, 30, 45, 60 })
        {
            int m = mins;
            var mi = new MenuItem { Header = $"Sleep in {m} minutes" };
            mi.Click += (_, _) =>
            {
                _sleepTimer?.Stop();
                _sleepTimer = new DispatcherTimer { Interval = TimeSpan.FromMinutes(m) };
                _sleepTimer.Tick += (_, _) => { _sleepTimer.Stop(); AppController.Current.Player.TogglePause(); IconSleep.Tint = ResBrush("FgSecondary"); };
                _sleepTimer.Start();
                IconSleep.Tint = ResBrush("AccentBase");
                AppController.Current.Toast($"Sleep timer set for {m} minutes");
            };
            cm.Items.Add(mi);
        }
        var off = new MenuItem { Header = "Turn off sleep timer" };
        off.Click += (_, _) => { _sleepTimer?.Stop(); IconSleep.Tint = ResBrush("FgSecondary"); AppController.Current.Toast("Sleep timer cancelled"); };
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
        if (cur != null) AppController.Current.ToggleLike(cur);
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
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = ResBrush("BgBase"),
            Foreground = ResBrush("FgPrimary")
        };

        var root = new StackPanel { Margin = new Thickness(24) };
        var curMatch = AppController.Current.Player.CurrentMatch;
        root.Children.Add(UiFactory.MonoLabel($"CURRENT SOURCE · {(curMatch?.SourceProvider ?? "YouTube").ToUpperInvariant()} · {curMatch?.VideoId ?? cur.VideoId ?? "NONE"}"));
        root.Children.Add(new TextBlock { Text = $"{cur.Name} — {cur.ArtistLine}", FontSize = 18, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 6, 0, 14), TextTrimming = TextTrimming.CharacterEllipsis });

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
                Background = c.VideoId == cur.VideoId ? ResBrush("AccentTint12") : ResBrush("BgRaised"),
                BorderBrush = ResBrush("HairSubtle"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(4),
                Cursor = Cursors.Hand
            };
            var dp = new DockPanel();
            var right = new TextBlock
            {
                Text = $"{UiFactory.FormatDuration(c.DurationMs)} · {c.Score:0}%",
                FontFamily = ResFont("FontMono"),
                FontSize = 11,
                Foreground = ResBrush("AccentBase"),
                VerticalAlignment = VerticalAlignment.Center
            };
            DockPanel.SetDock(right, Dock.Right);
            dp.Children.Add(right);
            var info = new StackPanel();
            info.Children.Add(new TextBlock { Text = c.Title, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis });
            info.Children.Add(new TextBlock { Text = $"{c.Author} · {c.VideoId}", FontSize = 12, Foreground = ResBrush("FgSecondary"), TextTrimming = TextTrimming.CharacterEllipsis });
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
        root.Children.Add(new ScrollViewer { Height = 320, Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
        win.Content = root;
        win.ShowDialog();
    }

    private void OnToggleNowPlaying(object sender, RoutedEventArgs e)
    {
        NowPlayingOverlay.Visibility = NowPlayingOverlay.Visibility == Visibility.Visible ? Visibility.Collapsed : Visibility.Visible;
        if (NowPlayingOverlay.Visibility == Visibility.Visible) RebuildNowPlayingRightTab();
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
    private void OnCloseRightPanel(object sender, RoutedEventArgs e) { _activeRightPanel = ""; SidePanelCol.Width = new GridLength(0); }

    private void OnToggleVisualizer(object sender, RoutedEventArgs e)
    {
        VisualizerCtrl.Mode = AppSettings.Current.VisualizerMode;
        VisualizerOverlay.Visibility = VisualizerOverlay.Visibility == Visibility.Visible ? Visibility.Collapsed : Visibility.Visible;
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

    private void OnOpenCommandPalette(object sender, RoutedEventArgs e)
    {
        CommandPaletteOverlay.Visibility = Visibility.Visible;
        PaletteInput.Text = "";
        UpdatePaletteList("");
        PaletteInput.Focus();
    }

    private void OnCloseCommandPaletteBackdrop(object sender, MouseButtonEventArgs e) => CommandPaletteOverlay.Visibility = Visibility.Collapsed;
    private void OnStopPropagation(object sender, MouseButtonEventArgs e) => e.Handled = true;
    private void OnPaletteTextChanged(object sender, TextChangedEventArgs e) => UpdatePaletteList(PaletteInput.Text);

    private void UpdatePaletteList(string query)
    {
        PaletteResults.Items.Clear();
        foreach (var (lbl, _) in _paletteCommands.Where(c => string.IsNullOrWhiteSpace(query) || c.Label.Contains(query, StringComparison.OrdinalIgnoreCase)))
            PaletteResults.Items.Add(lbl);
        if (!string.IsNullOrWhiteSpace(query))
            PaletteResults.Items.Add($"Search OmniTune for \"{query}\"");
        if (PaletteResults.Items.Count > 0) PaletteResults.SelectedIndex = 0;
    }

    private void OnPaletteKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape) CommandPaletteOverlay.Visibility = Visibility.Collapsed;
        else if (e.Key == Key.Enter) ExecuteSelectedPaletteItem();
    }

    private void OnPaletteExecute(object sender, MouseButtonEventArgs e) => ExecuteSelectedPaletteItem();

    private void ExecuteSelectedPaletteItem()
    {
        if (PaletteResults.SelectedItem is not string sel) return;
        CommandPaletteOverlay.Visibility = Visibility.Collapsed;
        var match = _paletteCommands.FirstOrDefault(c => c.Label == sel);
        if (match.Run != null) match.Run();
        else AppController.Current.Navigate(RouteKind.Search, PaletteInput.Text);
    }

    private void OnToastUndoClick(object sender, RoutedEventArgs e)
    {
        _pendingToastUndo?.Invoke();
        ToastBorder.Visibility = Visibility.Collapsed;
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

        combo = new ShortcutCombo(mods, (uint)vk);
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
                CommandPaletteOverlay.Visibility = Visibility.Collapsed;
                e.Handled = true;
                return;
            }
            if (VisualizerOverlay.Visibility == Visibility.Visible)
            {
                VisualizerOverlay.Visibility = Visibility.Collapsed;
                e.Handled = true;
                return;
            }
            if (NowPlayingOverlay.Visibility == Visibility.Visible)
            {
                NowPlayingOverlay.Visibility = Visibility.Collapsed;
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
                ThemeManager.Instance.ApplyCurrentSettings(animateAccent: false);
                if (app.CurrentRoute.Kind == RouteKind.Settings)
                    app.Navigate(RouteKind.Settings);
                break;
            }
            case "zoom-in":
                AppSettings.Current.UiZoom = Math.Clamp(AppSettings.Current.UiZoom + 10, 80, 150);
                AppSettings.Current.MarkDirty();
                ApplyUiZoom();
                break;
            case "zoom-out":
                AppSettings.Current.UiZoom = Math.Clamp(AppSettings.Current.UiZoom - 10, 80, 150);
                AppSettings.Current.MarkDirty();
                ApplyUiZoom();
                break;
            case "zoom-reset":
                AppSettings.Current.UiZoom = 100;
                AppSettings.Current.MarkDirty();
                ApplyUiZoom();
                break;
            case "compact-lists":
                AppSettings.Current.CompactLists = !AppSettings.Current.CompactLists;
                AppSettings.Current.MarkDirty();
                app.Toast(AppSettings.Current.CompactLists ? "Compact song lists on" : "Compact song lists off");
                app.Navigate(app.CurrentRoute.Kind, app.CurrentRoute.Id, app.CurrentRoute.Title);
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
                AppSettings.Current.VideoMode = !AppSettings.Current.VideoMode;
                AppSettings.Current.MarkDirty();
                OnOpenVideoMode(this, new RoutedEventArgs());
                break;
            case "video-window":
                OnOpenVideoMode(this, new RoutedEventArgs());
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
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = ResBrush("BgBase"),
            Foreground = ResBrush("FgPrimary")
        };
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
        AppSettings.Current.Window = new WindowPlacementData
        {
            X = (int)Left,
            Y = (int)Top,
            Width = (int)Width,
            Height = (int)Height,
            Maximized = WindowState == WindowState.Maximized
        };
        AppSettings.Current.SaveImmediate();
        _uiTick.Stop();
        _winShell.Dispose();
        base.OnClosed(e);
    }
}
