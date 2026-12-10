using System;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Services.Lyrics;

namespace OmniTune.App.Views;

public partial class MiniPlayerWindow : Window
{
    private const double StripW = 380, StripH = 56;
    private const double WideW = 520, WideH = 168;
    private const double SquareMin = 168, SquareMax = 480, SquareDefault = 240;
    private const double SnapEdgeThresholdDip = 20.0;
    private const double SnapEdgeMarginDip = 12.0;

    private readonly DispatcherTimer _tick;
    private readonly DispatcherTimer _volHudTimer;
    private string? _lastArtUrl;
    private bool _applyingLayout;
    private bool _squareResizing;
    private string _resizeCorner = "SE";
    private Point _resizeStartScreen;
    private Rect _resizeStartRect;
    private double _squareSize = SquareDefault;

    public event Action? OnExpandRequested;
    public Action<string>? OnShortcutAction { get; set; }

    public MiniPlayerWindow()
    {
        InitializeComponent();

        WideSeekBar.OnSeekRequested += ms => AppController.Current.Player.Seek(ms);
        RootCard.MouseLeftButtonDown += OnRootMouseDown;
        RootCard.MouseRightButtonUp += OnRootRightClick;

        _volHudTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(1200) };
        _volHudTimer.Tick += (_, _) =>
        {
            _volHudTimer.Stop();
            Motion.SlideFadeOut(VolumeHudPill, 0, 4, 0.96, 200.0, MotionEase.Accelerate);
        };

        _tick = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
        _tick.Tick += (_, _) =>
        {
            var p = AppController.Current.Player;
            bool isLive = p.CurrentTrack?.IsRadio == true;
            WideSeekBar.IsLive = isLive;
            WideSeekBar.BufferedFraction = p.BufferFraction;
            WideSeekBar.SponsorSegments = AppController.Current.CurrentSponsorSegments;
            WideSeekBar.Chapters = AppController.Current.ActivePodcastChapters;
            WideSeekBar.ChapterMarks = AppController.Current.ActivePodcastChapters
                .Select(c => c.StartMs).Where(ms => ms > 0).ToList();
            WideSeekBar.UpdateProgress(p.PositionMs, p.DurationMs);

            UpdateCompactProgressAndTime(p, isLive);
            UpdateLyricsLines();
        };
        _tick.Start();

        AppController.Current.Player.OnChanged += () => Dispatcher.InvokeAsync(SyncUi);
        AppController.Current.Player.OnTrackChanged += _ => Dispatcher.InvokeAsync(SyncUi);
        AppController.Current.OnLyricsUpdated += () => Dispatcher.InvokeAsync(UpdateLyricsLines);
        ThemeManager.Instance.OnThemeChanged += () => Dispatcher.InvokeAsync(() =>
        {
            ThemeManager.ApplyWindowChromeAttributes(this, ThemeManager.Instance.CurrentPalette.IsLight, false);
            SyncUi();
        });

        SourceInitialized += (_, _) =>
        {
            ThemeManager.ApplyWindowChromeAttributes(this, ThemeManager.Instance.CurrentPalette.IsLight, false);
            if (PresentationSource.FromVisual(this) is HwndSource src)
                src.AddHook(WndProcHook);
        };

        GotKeyboardFocus += (_, _) => UpdateSquareOverlayOpacity();
        LostKeyboardFocus += (_, _) => UpdateSquareOverlayOpacity();
        LocationChanged += (_, _) => { if (!_applyingLayout && IsLoaded) SaveCurrentPlacement(); };
        Closing += (_, _) =>
        {
            _tick.Stop();
            _volHudTimer.Stop();
            SaveCurrentPlacement();
        };

        ApplyLayoutMode(restorePlacement: true);
        SyncUi();
    }

    internal void SetMiniMode(string mode) => ApplyMode(mode);

    internal void ToggleOnTop()
    {
        AppSettings.Current.MiniOnTop = !AppSettings.Current.MiniOnTop;
        AppSettings.Current.MarkDirty();
        Topmost = AppSettings.Current.MiniOnTop;
    }

    internal void ApplyMode(string mode)
    {
        if (mode is not ("strip" or "square" or "wide")) return;
        SaveCurrentPlacement();
        AppSettings.Current.MiniMode = mode;
        AppSettings.Current.MarkDirty();
        ApplyLayoutMode(restorePlacement: true);
        SyncUi();
    }

    internal void SyncTopmostSetting()
    {
        Topmost = AppSettings.Current.MiniOnTop;
    }

    private void ApplyLayoutMode(bool restorePlacement)
    {
        _applyingLayout = true;
        try
        {
            var mode = AppSettings.Current.MiniMode;
            if (mode is not ("strip" or "square" or "wide")) mode = "wide";
            Topmost = AppSettings.Current.MiniOnTop;

            WideLayout.Visibility = mode == "wide" ? Visibility.Visible : Visibility.Collapsed;
            StripLayout.Visibility = mode == "strip" ? Visibility.Visible : Visibility.Collapsed;
            SquareLayout.Visibility = mode == "square" ? Visibility.Visible : Visibility.Collapsed;

            if (mode == "square" && restorePlacement &&
                AppSettings.Current.MiniPlaces.TryGetValue("square", out var sqArr) &&
                sqArr.Length >= 3)
            {
                _squareSize = Math.Clamp(sqArr[2], SquareMin, SquareMax);
            }

            (Width, Height) = mode switch
            {
                "strip" => (StripW, StripH),
                "square" => (_squareSize, _squareSize),
                _ => (WideW, WideH)
            };

            if (restorePlacement && AppSettings.Current.MiniPlaces.TryGetValue(mode, out var saved) && saved.Length >= 2)
            {
                Left = saved[0];
                Top = saved[1];
            }
            else if (!AppSettings.Current.MiniPlaces.ContainsKey(mode))
            {
                var wa = SystemParameters.WorkArea;
                Left = wa.Right - Width - SnapEdgeMarginDip;
                Top = wa.Bottom - Height - SnapEdgeMarginDip;
            }

            FitToWorkArea();
            UpdateSquareOverlayOpacity();
        }
        finally
        {
            _applyingLayout = false;
        }
        SaveCurrentPlacement();
    }

    private void SaveCurrentPlacement()
    {
        var mode = AppSettings.Current.MiniMode;
        if (mode is not ("strip" or "square" or "wide")) mode = "wide";
        int x = (int)Math.Round(Left);
        int y = (int)Math.Round(Top);
        int[] vals = mode == "square"
            ? [x, y, (int)Math.Round(_squareSize)]
            : [x, y];
        AppSettings.Current.MiniPlaces[mode] = vals;
        AppSettings.Current.MarkDirty();
    }

    private void FitToWorkArea()
    {
        var wa = GetCurrentWorkArea();
        if (Width > wa.Width) Width = wa.Width;
        if (Height > wa.Height) Height = wa.Height;
        double minX = wa.Left + SnapEdgeMarginDip;
        double maxX = Math.Max(minX, wa.Right - Width - SnapEdgeMarginDip);
        double minY = wa.Top + SnapEdgeMarginDip;
        double maxY = Math.Max(minY, wa.Bottom - Height - SnapEdgeMarginDip);
        if (Left < wa.Left) Left = minX;
        else if (Left + Width > wa.Right) Left = maxX;
        if (Top < wa.Top) Top = minY;
        else if (Top + Height > wa.Bottom) Top = maxY;
    }

    private Rect GetCurrentWorkArea()
    {
        try
        {
            var helper = new WindowInteropHelper(this);
            var hMon = helper.Handle != IntPtr.Zero
                ? MonitorFromWindow(helper.Handle, 2 /* MONITOR_DEFAULTTONEAREST */)
                : IntPtr.Zero;
            if (hMon != IntPtr.Zero)
            {
                var mi = new MONITORINFO { cbSize = Marshal.SizeOf<MONITORINFO>() };
                if (GetMonitorInfo(hMon, ref mi))
                {
                    var ps = PresentationSource.FromVisual(this);
                    double sx = ps?.CompositionTarget?.TransformFromDevice.M11 ?? 1.0;
                    double sy = ps?.CompositionTarget?.TransformFromDevice.M22 ?? 1.0;
                    return new Rect(
                        mi.rcWork.left * sx,
                        mi.rcWork.top * sy,
                        (mi.rcWork.right - mi.rcWork.left) * sx,
                        (mi.rcWork.bottom - mi.rcWork.top) * sy);
                }
            }
        }
        catch { }
        return SystemParameters.WorkArea;
    }

    private IntPtr WndProcHook(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        const int WM_MOVING = 0x0216;
        if (msg == WM_MOVING && lParam != IntPtr.Zero && !_squareResizing)
        {
            try
            {
                var ps = PresentationSource.FromVisual(this);
                double toDevX = ps?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
                double toDevY = ps?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
                var hMon = MonitorFromWindow(hwnd, 2);
                var mi = new MONITORINFO { cbSize = Marshal.SizeOf<MONITORINFO>() };
                if (hMon != IntPtr.Zero && GetMonitorInfo(hMon, ref mi))
                {
                    var rc = Marshal.PtrToStructure<RECT>(lParam);
                    int w = rc.right - rc.left;
                    int h = rc.bottom - rc.top;
                    int threshX = (int)Math.Round(SnapEdgeThresholdDip * toDevX);
                    int threshY = (int)Math.Round(SnapEdgeThresholdDip * toDevY);
                    int marginX = (int)Math.Round(SnapEdgeMarginDip * toDevX);
                    int marginY = (int)Math.Round(SnapEdgeMarginDip * toDevY);

                    if (Math.Abs(rc.left - (mi.rcWork.left + marginX)) <= threshX || Math.Abs(rc.left - mi.rcWork.left) <= threshX)
                        rc.left = mi.rcWork.left + marginX;
                    else if (Math.Abs((mi.rcWork.right - marginX) - rc.right) <= threshX || Math.Abs(mi.rcWork.right - rc.right) <= threshX)
                        rc.left = mi.rcWork.right - marginX - w;

                    if (Math.Abs(rc.top - (mi.rcWork.top + marginY)) <= threshY || Math.Abs(rc.top - mi.rcWork.top) <= threshY)
                        rc.top = mi.rcWork.top + marginY;
                    else if (Math.Abs((mi.rcWork.bottom - marginY) - rc.bottom) <= threshY || Math.Abs(mi.rcWork.bottom - rc.bottom) <= threshY)
                        rc.top = mi.rcWork.bottom - marginY - h;

                    rc.right = rc.left + w;
                    rc.bottom = rc.top + h;
                    Marshal.StructureToPtr(rc, lParam, false);
                }
            }
            catch { }
        }
        return IntPtr.Zero;
    }

    private void SyncUi()
    {
        var p = AppController.Current.Player;
        var t = p.CurrentTrack;
        bool playing = p.Status == PlaybackStatus.Playing;

        WideSeekBar.SetPlaying(playing);
        string title = t?.Name ?? "Not playing";
        string artist = t == null ? "" : (t.IsRadio && !string.IsNullOrWhiteSpace(p.LiveRadioTitle) ? p.LiveRadioTitle : t.ArtistLine);

        WideTitleTxt.Text = StripTitleTxt.Text = SquareTitleTxt.Text = title;
        WideArtistTxt.Text = StripArtistTxt.Text = SquareArtistTxt.Text = artist;

        var playIcon = playing ? "pause" : "play";
        IconWidePlay.IconName = IconStripPlay.IconName = IconSquarePlay.IconName = playIcon;

        bool liked = t != null && AppController.Current.IsTrackLiked(t);
        var heartIcon = liked ? "heart-filled" : "heart";
        IconWideHeart.IconName = IconStripHeart.IconName = IconSquareHeart.IconName = heartIcon;
        IconWideHeart.Tint = IconStripHeart.Tint = liked
            ? (Brush)Application.Current.Resources["AccentBase"]
            : (Brush)Application.Current.Resources["FgSecondary"];
        IconSquareHeart.Tint = liked
            ? (Brush)Application.Current.Resources["AccentBase"]
            : Brushes.White;

        var acc = (Brush)Application.Current.Resources["AccentBase"];
        var fg3 = (Brush)Application.Current.Resources["FgTertiary"];
        IconWideShuffle.Tint = p.Shuffle ? acc : fg3;
        IconWideRepeat.Tint = p.Repeat != RepeatMode.Off ? acc : fg3;
        IconWideRepeat.IconName = p.Repeat == RepeatMode.One ? "repeat-one" : "repeat";

        string? artUrl = t?.Album.Images.OrderByDescending(i => i.Width).FirstOrDefault()?.Url;
        if (artUrl != _lastArtUrl)
        {
            _lastArtUrl = artUrl;
            _ = LoadArtAsync(artUrl);
        }

        UpdateCompactProgressAndTime(p, t?.IsRadio == true);
        UpdateLyricsLines();
    }

    private void UpdateCompactProgressAndTime(PlaybackController p, bool isLive)
    {
        if (isLive)
        {
            WideTimeTxt.Text = "LIVE";
            StripProgressFill.Width = Math.Max(0, StripLayout.ActualWidth);
            SquareProgressFill.Width = Math.Max(0, SquareLayout.ActualWidth - 28);
            return;
        }
        double frac = p.DurationMs > 0 ? Math.Clamp((double)p.PositionMs / p.DurationMs, 0.0, 1.0) : 0.0;
        WideTimeTxt.Text = $"{FmtTime(p.PositionMs)} / {FmtTime(p.DurationMs)}";
        if (StripLayout.ActualWidth > 0) StripProgressFill.Width = StripLayout.ActualWidth * frac;
        if (SquareLayout.ActualWidth > 28) SquareProgressFill.Width = (SquareLayout.ActualWidth - 28) * frac;
    }

    private static string FmtTime(long ms)
    {
        var ts = TimeSpan.FromMilliseconds(Math.Max(0, ms));
        return ts.TotalHours >= 1 ? ts.ToString(@"h\:mm\:ss") : ts.ToString(@"m\:ss");
    }

    private void UpdateLyricsLines()
    {
        var p = AppController.Current.Player;
        var lyr = AppController.Current.ActiveLyrics;
        if (lyr != null && lyr.Synced && lyr.Lines.Count > 0)
        {
            long pos = LyricsUi.CurrentLyricsClockMs(p.CurrentTrack, lyr);
            int idx = lyr.Lines.FindLastIndex(l => l.TimeMs <= pos);
            if (idx < 0)
            {
                WideLyricLine1.Text = "♪";
                WideLyricLine2.Text = lyr.Lines[0].Text;
            }
            else
            {
                WideLyricLine1.Text = lyr.Lines[idx].Text;
                WideLyricLine2.Text = idx + 1 < lyr.Lines.Count ? lyr.Lines[idx + 1].Text : "";
            }
            return;
        }

        if (p.CurrentTrack?.IsPodcast == true)
        {
            var ch = AppController.Current.ActivePodcastChapters.LastOrDefault(c => c.StartMs <= p.PositionMs);
            WideLyricLine1.Text = ch?.Title ?? "Podcast episode";
            WideLyricLine2.Text = p.Speed > 1.01f || p.Speed < 0.99f ? $"Speed {p.Speed:0.0#}x" : "";
            return;
        }

        WideLyricLine1.Text = p.Status switch
        {
            PlaybackStatus.Resolving => "Resolving audio stream…",
            PlaybackStatus.Buffering => "Buffering…",
            _ => p.CurrentTrack?.Album?.Name ?? ""
        };
        WideLyricLine2.Text = lyr != null && !lyr.Synced ? "Unsynced lyrics available" : "";
    }

    private async System.Threading.Tasks.Task LoadArtAsync(string? url)
    {
        if (string.IsNullOrEmpty(url))
        {
            WideCoverImg.Source = StripCoverImg.Source = SquareCoverImg.Source = null;
            return;
        }
        try
        {
            byte[] bytes = File.Exists(url)
                ? await File.ReadAllBytesAsync(url)
                : await HttpHelper.Client.GetByteArrayAsync(url);
            if (_lastArtUrl != url || bytes.Length == 0) return;

            var bmp = new BitmapImage();
            using (var ms = new MemoryStream(bytes))
            {
                bmp.BeginInit();
                bmp.CacheOption = BitmapCacheOption.OnLoad;
                bmp.DecodePixelWidth = 480;
                bmp.StreamSource = ms;
                bmp.EndInit();
                bmp.Freeze();
            }
            WideCoverImg.Source = StripCoverImg.Source = SquareCoverImg.Source = bmp;
        }
        catch { }
    }

    private void OnMiniMouseEnter(object sender, MouseEventArgs e) => UpdateSquareOverlayOpacity();
    private void OnMiniMouseLeave(object sender, MouseEventArgs e) => UpdateSquareOverlayOpacity();

    private void UpdateSquareOverlayOpacity()
    {
        if (SquareLayout.Visibility != Visibility.Visible) return;
        bool show = IsMouseOver || IsKeyboardFocusWithin;
        if (show)
            Motion.AnimateOpacity(SquareOverlay, 1.0, 180.0, MotionEase.Decelerate);
        else
            Motion.AnimateOpacity(SquareOverlay, 0.0, 240.0, MotionEase.Accelerate);
    }

    private void OnRootMouseDown(object sender, MouseButtonEventArgs e)
    {
        if (e.LeftButton != MouseButtonState.Pressed || _squareResizing) return;
        for (DependencyObject? cur = e.OriginalSource as DependencyObject; cur != null; cur = VisualTreeHelper.GetParent(cur))
        {
            if (cur is Button || cur is Controls.WaveSeekBar || (cur is Border b && b.Tag is string tag && tag is "NW" or "NE" or "SW" or "SE"))
                return;
        }
        try { DragMove(); } catch { }
    }

    private void OnMiniDoubleClick(object sender, MouseButtonEventArgs e)
    {
        for (DependencyObject? cur = e.OriginalSource as DependencyObject; cur != null; cur = VisualTreeHelper.GetParent(cur))
        {
            if (cur is Button || cur is Controls.WaveSeekBar) return;
        }
        OnExpand(sender, e);
    }

    private void OnMiniMouseWheel(object sender, MouseWheelEventArgs e)
    {
        float delta = e.Delta > 0 ? 0.05f : -0.05f;
        var p = AppController.Current.Player;
        p.Volume = Math.Clamp(p.Volume + delta, 0f, 1f);
        VolumeHudTxt.Text = $"Volume {Math.Round(p.Volume * 100)}%";
        Motion.SlideFadeIn(VolumeHudPill, 0, 4, 0.96, 120.0, MotionEase.Decelerate);
        _volHudTimer.Stop();
        _volHudTimer.Start();
        e.Handled = true;
    }

    private void OnRootRightClick(object sender, MouseButtonEventArgs e)
    {
        var p = AppController.Current.Player;
        var t = p.CurrentTrack;
        bool playing = p.Status == PlaybackStatus.Playing;
        bool liked = t != null && AppController.Current.IsTrackLiked(t);

        var cm = new ContextMenu();
        var itemPlay = new MenuItem { Header = playing ? "Pause" : "Play" };
        itemPlay.Click += (_, _) => p.TogglePause();
        cm.Items.Add(itemPlay);

        var itemPrev = new MenuItem { Header = "Previous track" };
        itemPrev.Click += (_, _) => p.Previous();
        cm.Items.Add(itemPrev);

        var itemNext = new MenuItem { Header = "Next track" };
        itemNext.Click += (_, _) => p.Next();
        cm.Items.Add(itemNext);

        var itemLike = new MenuItem { Header = liked ? "Remove from Liked Songs" : "Add to Liked Songs" };
        itemLike.Click += (_, _) => OnLikeClick(this, new RoutedEventArgs());
        cm.Items.Add(itemLike);

        cm.Items.Add(new Separator());
        foreach (var (mId, mLabel) in new[] { ("strip", "Mode: Strip"), ("square", "Mode: Square"), ("wide", "Mode: Wide") })
        {
            var mi = new MenuItem { Header = mLabel, IsCheckable = true, IsChecked = AppSettings.Current.MiniMode == mId };
            mi.Click += (_, _) => ApplyMode(mId);
            cm.Items.Add(mi);
        }

        var itemTop = new MenuItem { Header = "Always on top", IsCheckable = true, IsChecked = AppSettings.Current.MiniOnTop };
        itemTop.Click += (_, _) =>
        {
            AppSettings.Current.MiniOnTop = !AppSettings.Current.MiniOnTop;
            AppSettings.Current.MarkDirty();
            Topmost = AppSettings.Current.MiniOnTop;
        };
        cm.Items.Add(itemTop);

        cm.Items.Add(new Separator());
        var itemExpand = new MenuItem { Header = "Open OmniTune" };
        itemExpand.Click += (_, _) => OnExpand(this, new RoutedEventArgs());
        cm.Items.Add(itemExpand);

        var itemClose = new MenuItem { Header = "Close mini player" };
        itemClose.Click += (_, _) => Close();
        cm.Items.Add(itemClose);

        cm.IsOpen = true;
        e.Handled = true;
    }

    private void OnSquareResizeDown(object sender, MouseButtonEventArgs e)
    {
        if (sender is not FrameworkElement fe || fe.Tag is not string corner) return;
        _squareResizing = true;
        _resizeCorner = corner;
        _resizeStartScreen = PointToScreen(e.GetPosition(this));
        _resizeStartRect = new Rect(Left, Top, Width, Height);
        fe.CaptureMouse();
        e.Handled = true;
    }

    private void OnSquareResizeMove(object sender, MouseEventArgs e)
    {
        if (!_squareResizing) return;
        var cur = PointToScreen(e.GetPosition(this));
        var ps = PresentationSource.FromVisual(this);
        double sx = ps?.CompositionTarget?.TransformFromDevice.M11 ?? 1.0;
        double sy = ps?.CompositionTarget?.TransformFromDevice.M22 ?? 1.0;
        double dx = (cur.X - _resizeStartScreen.X) * sx;
        double dy = (cur.Y - _resizeStartScreen.Y) * sy;

        double delta = _resizeCorner switch
        {
            "NW" => -Math.Min(dx, dy),
            "NE" => Math.Max(dx, -dy),
            "SW" => Math.Max(-dx, dy),
            _ => Math.Max(dx, dy)
        };
        double next = Math.Clamp(_resizeStartRect.Width + delta, SquareMin, SquareMax);
        double actualDelta = next - _resizeStartRect.Width;

        _applyingLayout = true;
        try
        {
            _squareSize = next;
            Width = Height = next;
            if (_resizeCorner is "NW" or "SW") Left = _resizeStartRect.Left - actualDelta;
            if (_resizeCorner is "NW" or "NE") Top = _resizeStartRect.Top - actualDelta;
        }
        finally { _applyingLayout = false; }
    }

    private void OnSquareResizeUp(object sender, MouseButtonEventArgs e)
    {
        if (!_squareResizing) return;
        _squareResizing = false;
        if (sender is UIElement el) el.ReleaseMouseCapture();
        FitToWorkArea();
        SaveCurrentPlacement();
        e.Handled = true;
    }

    private void OnPlayPause(object s, RoutedEventArgs e) => AppController.Current.Player.TogglePause();
    private void OnPrev(object s, RoutedEventArgs e) => AppController.Current.Player.Previous();
    private void OnNext(object s, RoutedEventArgs e) => AppController.Current.Player.Next();
    private void OnShuffleClick(object s, RoutedEventArgs e) => AppController.Current.Player.ToggleShuffle();
    private void OnRepeatClick(object s, RoutedEventArgs e) => AppController.Current.Player.CycleRepeat();

    private void OnLikeClick(object s, RoutedEventArgs e)
    {
        var t = AppController.Current.Player.CurrentTrack;
        if (t == null) return;
        bool nowLiked = !AppController.Current.IsTrackLiked(t);
        AppController.Current.ToggleLike(t);
        if (WideLayout.Visibility == Visibility.Visible) Motion.PulseHeart(IconWideHeart, nowLiked);
        if (StripLayout.Visibility == Visibility.Visible) Motion.PulseHeart(IconStripHeart, nowLiked);
        if (SquareLayout.Visibility == Visibility.Visible) Motion.PulseHeart(IconSquareHeart, nowLiked);
    }

    private void OnCycleMode(object s, RoutedEventArgs e)
    {
        string next = AppSettings.Current.MiniMode switch
        {
            "strip" => "square",
            "square" => "wide",
            _ => "strip"
        };
        ApplyMode(next);
    }

    private void OnExpand(object s, RoutedEventArgs e) { OnExpandRequested?.Invoke(); Close(); }
    private void OnCloseClick(object s, RoutedEventArgs e) => Close();

    private void OnMiniKeyDown(object sender, KeyEventArgs e)
    {
        if (!MainWindow.TryBuildComboFromKeyEvent(e, out var combo)) return;
        var id = ShortcutsService.ActionFor(AppSettings.Current.Shortcuts, combo, global: false, inText: false)
              ?? ShortcutsService.Fallback(combo);
        if (string.IsNullOrEmpty(id)) return;
        var act = ShortcutsService.Find(id);
        if (act == null || !act.WorksInMini) return;
        if (e.IsRepeat && !act.Repeats) { e.Handled = true; return; }
        OnShortcutAction?.Invoke(id);
        e.Handled = true;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct RECT { public int left, top, right, bottom; }

    [StructLayout(LayoutKind.Sequential)]
    private struct MONITORINFO
    {
        public int cbSize;
        public RECT rcMonitor;
        public RECT rcWork;
        public int dwFlags;
    }

    [DllImport("user32.dll")]
    private static extern IntPtr MonitorFromWindow(IntPtr hwnd, int dwFlags);

    [DllImport("user32.dll")]
    private static extern bool GetMonitorInfo(IntPtr hMonitor, ref MONITORINFO lpmi);
}
