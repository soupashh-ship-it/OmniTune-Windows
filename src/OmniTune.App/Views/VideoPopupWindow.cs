using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shell;
using System.Windows.Threading;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Services.YouTube;

namespace OmniTune.App.Views;

/// <summary>
/// Custom borderless pop-out Video Mode window matching ShadeTube's VideoWindow:
/// drag canvas to move, double-click or F for fullscreen, Esc to exit fullscreen, Ctrl+W to close,
/// and auto-hiding overlay controls after 2500ms mouse idle while playing.
/// </summary>
public sealed class VideoPopupWindow : Window
{
    private readonly VideoViewControl _videoView;
    private readonly Image _fallbackArt;
    private readonly Border _topOverlay;
    private readonly Border _bottomOverlay;
    private readonly TextBlock _titleTxt;
    private readonly TextBlock _artistTxt;
    private readonly SvgIcon _playIcon;
    private readonly SvgIcon _pinIcon;
    private readonly SvgIcon _fullIcon;
    private readonly DispatcherTimer _idleTimer;

    private bool _fullscreen;
    private WindowState _prevWindowState = WindowState.Normal;
    private Rect _restoreBounds = new(120, 120, 640, 360);

    public VideoPopupWindow()
    {
        Title = "OmniTune Video";
        MinWidth = 320;
        MinHeight = 180;
        Background = Brushes.Black;
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.CanResize;
        Topmost = AppSettings.Current.VideoOnTop;
        ShowInTaskbar = true;

        WindowChrome.SetWindowChrome(this, new WindowChrome
        {
            CaptionHeight = 0,
            ResizeBorderThickness = new Thickness(6),
            GlassFrameThickness = new Thickness(0),
            CornerRadius = new CornerRadius(0)
        });

        var s = AppSettings.Current;
        Width = Math.Clamp(s.VideoW, 320, 3840);
        Height = Math.Clamp(s.VideoH, 180, 2160);
        if (s.VideoX >= 0 && s.VideoY >= 0)
        {
            WindowStartupLocation = WindowStartupLocation.Manual;
            Left = s.VideoX;
            Top = s.VideoY;
        }
        else
        {
            WindowStartupLocation = WindowStartupLocation.CenterScreen;
        }

        var root = new Grid { Background = Brushes.Black };

        _fallbackArt = new Image { Stretch = Stretch.Uniform, Opacity = 0.55 };
        root.Children.Add(_fallbackArt);

        _videoView = new VideoViewControl(VideoViewControl.ViewStyle.Window);
        root.Children.Add(_videoView);

        // Top overlay bar (Track info + Pin/More/Fullscreen/Close)
        _titleTxt = new TextBlock { FontSize = 13, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary");
        _artistTxt = new TextBlock { FontSize = 11, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgSecondary");
        var leftMeta = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        leftMeta.Children.Add(_titleTxt);
        leftMeta.Children.Add(_artistTxt);

        _pinIcon = new SvgIcon { IconName = "pin", IconSize = 14, Width = 14, Height = 14 }.Tint(Topmost ? "AccentBase" : "FgPrimary");
        var btnPin = new Button { Width = 30, Height = 30, Padding = new Thickness(0), Margin = new Thickness(0, 0, 4, 0), Content = _pinIcon, ToolTip = I18n.Tr("Pin on top") };
        btnPin.SetResourceReference(StyleProperty, "GhostButton");
        btnPin.Click += (_, _) =>
        {
            Topmost = !Topmost;
            AppSettings.Current.VideoOnTop = Topmost;
            AppSettings.Current.MarkDirty();
            _pinIcon.Tint(Topmost ? "AccentBase" : "FgPrimary");
        };

        var btnMore = new Button { Width = 30, Height = 30, Padding = new Thickness(0), Margin = new Thickness(0, 0, 4, 0), Content = new SvgIcon { IconName = "more", IconSize = 15, Width = 15, Height = 15 }.Tint("FgPrimary"), ToolTip = I18n.Tr("Video options") };
        btnMore.SetResourceReference(StyleProperty, "GhostButton");
        btnMore.Click += (_, _) => ShowVideoContextMenu(this, btnMore);

        _fullIcon = new SvgIcon { IconName = "maximize", IconSize = 14, Width = 14, Height = 14 }.Tint("FgPrimary");
        var btnFull = new Button { Width = 30, Height = 30, Padding = new Thickness(0), Margin = new Thickness(0, 0, 4, 0), Content = _fullIcon, ToolTip = I18n.Tr("Fullscreen (F)") };
        btnFull.SetResourceReference(StyleProperty, "GhostButton");
        btnFull.Click += (_, _) => ToggleFullscreen();

        var btnClose = new Button { Width = 30, Height = 30, Padding = new Thickness(0), Content = new SvgIcon { IconName = "close", IconSize = 14, Width = 14, Height = 14 }.Tint("FgPrimary"), ToolTip = I18n.Tr("Close (Ctrl+W)") };
        btnClose.SetResourceReference(StyleProperty, "GhostButton");
        btnClose.Click += (_, _) => Close();

        var topRight = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        topRight.Children.Add(btnPin);
        topRight.Children.Add(btnMore);
        topRight.Children.Add(btnFull);
        topRight.Children.Add(btnClose);

        var topDock = new DockPanel();
        DockPanel.SetDock(topRight, Dock.Right);
        topDock.Children.Add(topRight);
        topDock.Children.Add(leftMeta);

        _topOverlay = new Border
        {
            VerticalAlignment = VerticalAlignment.Top,
            Padding = new Thickness(14, 10, 12, 16),
            Background = new LinearGradientBrush(Color.FromArgb(200, 0, 0, 0), Color.FromArgb(0, 0, 0, 0), new Point(0, 0), new Point(0, 1)),
            Child = topDock
        };
        root.Children.Add(_topOverlay);

        // Bottom playback overlay
        var btnPrev = new Button { Width = 34, Height = 34, Padding = new Thickness(0), Content = new SvgIcon { IconName = "prev", IconSize = 16, Width = 16, Height = 16 }.Tint("FgPrimary") };
        btnPrev.SetResourceReference(StyleProperty, "GhostButton");
        btnPrev.Click += (_, _) => AppController.Current.Player.Previous();

        _playIcon = new SvgIcon { IconName = "play", IconSize = 16, Width = 16, Height = 16 }.Tint("FgPrimary");
        var btnPlay = new Button { Width = 42, Height = 42, Margin = new Thickness(8, 0, 8, 0), Content = _playIcon };
        btnPlay.SetResourceReference(StyleProperty, "OutlinePlayCircle");
        btnPlay.Click += (_, _) => AppController.Current.Player.TogglePause();

        var btnNext = new Button { Width = 34, Height = 34, Padding = new Thickness(0), Content = new SvgIcon { IconName = "next", IconSize = 16, Width = 16, Height = 16 }.Tint("FgPrimary") };
        btnNext.SetResourceReference(StyleProperty, "GhostButton");
        btnNext.Click += (_, _) => AppController.Current.Player.Next();

        var controlsRow = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center };
        controlsRow.Children.Add(btnPrev);
        controlsRow.Children.Add(btnPlay);
        controlsRow.Children.Add(btnNext);

        _bottomOverlay = new Border
        {
            VerticalAlignment = VerticalAlignment.Bottom,
            Padding = new Thickness(16, 18, 16, 14),
            Background = new LinearGradientBrush(Color.FromArgb(0, 0, 0, 0), Color.FromArgb(200, 0, 0, 0), new Point(0, 0), new Point(0, 1)),
            Child = controlsRow
        };
        root.Children.Add(_bottomOverlay);

        Content = root;

        _idleTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(2500) };
        _idleTimer.Tick += (_, _) =>
        {
            _idleTimer.Stop();
            if (AppController.Current.Player.Status == PlaybackStatus.Playing && !IsMouseOverControls())
                SetOverlayVisible(false);
        };

        root.MouseMove += (_, _) => RevealControls();
        root.MouseLeftButtonDown += (_, e) =>
        {
            RevealControls();
            if (e.ClickCount == 2)
            {
                e.Handled = true;
                ToggleFullscreen();
            }
            else if (!_fullscreen && e.LeftButton == MouseButtonState.Pressed && !IsMouseOverControls())
            {
                try { DragMove(); } catch { }
            }
        };
        root.MouseRightButtonUp += (_, e) => { e.Handled = true; ShowVideoContextMenu(this, root); };

        PreviewKeyDown += OnKeyDown;
        Loaded += (_, _) => { RefreshTrackMetadata(); RevealControls(); ThemeManager.ApplyWindowChromeAttributes(this, false, false); };
        Closed += (_, _) =>
        {
            _idleTimer.Stop();
            AppController.Current.Player.OnTrackChanged -= OnTrackChanged;
            AppController.Current.Player.OnChanged -= OnPlaybackChanged;
            var st = AppSettings.Current;
            if (!_fullscreen && WindowState == WindowState.Normal)
            {
                st.VideoX = (int)Left;
                st.VideoY = (int)Top;
                st.VideoW = (int)Width;
                st.VideoH = (int)Height;
                st.MarkDirty();
            }
        };

        AppController.Current.Player.OnTrackChanged += OnTrackChanged;
        AppController.Current.Player.OnChanged += OnPlaybackChanged;
    }

    private void OnTrackChanged(OmniTune.Core.Models.Track _) => Dispatcher.BeginInvoke(RefreshTrackMetadata);
    private void OnPlaybackChanged() => Dispatcher.BeginInvoke(RefreshPlayIcon);

    private void RefreshTrackMetadata()
    {
        var cur = AppController.Current.Player.CurrentTrack;
        _titleTxt.Text = cur?.Name ?? "Video Mode";
        _artistTxt.Text = cur?.ArtistLine ?? "";
        _playIcon.IconName = AppController.Current.Player.Status == PlaybackStatus.Playing ? "pause" : "play";
        if (cur != null)
            ImageLoader.SetImage(_fallbackArt, cur.Album.Images, 600);
    }

    private void RefreshPlayIcon() =>
        _playIcon.IconName = AppController.Current.Player.Status == PlaybackStatus.Playing ? "pause" : "play";

    private bool IsMouseOverControls() => _topOverlay.IsMouseOver || _bottomOverlay.IsMouseOver;

    private void RevealControls()
    {
        Cursor = Cursors.Arrow;
        SetOverlayVisible(true);
        _idleTimer.Stop();
        _idleTimer.Start();
    }

    private void SetOverlayVisible(bool show)
    {
        Motion.AnimateOpacity(_topOverlay, show ? 1.0 : 0.0, 180.0, MotionEase.Decelerate);
        Motion.AnimateOpacity(_bottomOverlay, show ? 1.0 : 0.0, 180.0, MotionEase.Decelerate);
        _topOverlay.IsHitTestVisible = show;
        _bottomOverlay.IsHitTestVisible = show;
        if (!show && _fullscreen)
            Cursor = Cursors.None;
    }

    private void ToggleFullscreen()
    {
        _fullscreen = !_fullscreen;
        if (_fullscreen)
        {
            _restoreBounds = new Rect(Left, Top, Width, Height);
            _prevWindowState = WindowState;
            WindowState = WindowState.Maximized;
            _fullIcon.IconName = "minimize";
        }
        else
        {
            WindowState = _prevWindowState == WindowState.Maximized ? WindowState.Normal : _prevWindowState;
            Left = _restoreBounds.Left;
            Top = _restoreBounds.Top;
            Width = _restoreBounds.Width;
            Height = _restoreBounds.Height;
            _fullIcon.IconName = "maximize";
        }
        RevealControls();
    }

    private void OnKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.F) { ToggleFullscreen(); e.Handled = true; }
        else if (e.Key == Key.Escape && _fullscreen) { ToggleFullscreen(); e.Handled = true; }
        else if (e.Key == Key.Space) { AppController.Current.Player.TogglePause(); RevealControls(); e.Handled = true; }
        else if (e.Key == Key.W && Keyboard.Modifiers == ModifierKeys.Control) { Close(); e.Handled = true; }
        else if (e.Key == Key.Left) { AppController.Current.Player.Seek(Math.Max(0, AppController.Current.Player.PositionMs - 5000)); e.Handled = true; }
        else if (e.Key == Key.Right) { AppController.Current.Player.Seek(AppController.Current.Player.PositionMs + 5000); e.Handled = true; }
    }

    public static void ShowVideoContextMenu(Window? owner, FrameworkElement target, bool isPopupWindow = false)
    {
        var vm = AppController.Current.VideoMode;
        var cm = new ContextMenu();

        if (!isPopupWindow)
        {
            var openItem = new MenuItem { Header = I18n.Tr("Open Video Window") };
            openItem.Click += (_, _) => vm.OpenPopup();
            cm.Items.Add(openItem);
        }

        var officialToggle = new MenuItem
        {
            Header = I18n.Tr("Official music video"),
            IsCheckable = true,
            IsChecked = AppSettings.Current.VideoOfficial
        };
        officialToggle.Click += (_, _) =>
        {
            AppSettings.Current.VideoOfficial = !AppSettings.Current.VideoOfficial;
            AppSettings.Current.MarkDirty();
            vm.OnSettingsChanged(syncNow: true);
        };
        cm.Items.Add(officialToggle);

        var wrongItem = new MenuItem { Header = I18n.Tr("Wrong video?...") };
        wrongItem.Click += (_, _) => OfficialVideoPickerDialog.ShowDialog(owner ?? Application.Current.MainWindow);
        cm.Items.Add(wrongItem);

        var rejectItem = new MenuItem { Header = I18n.Tr("Don't show this video") };
        rejectItem.IsEnabled = !string.IsNullOrEmpty(vm.ActiveVideoId);
        rejectItem.Click += (_, _) => vm.RejectCurrentVideo();
        cm.Items.Add(rejectItem);

        var offSongItem = new MenuItem { Header = I18n.Tr("Turn off video for this song") };
        offSongItem.Click += (_, _) => vm.TurnOffVideoForCurrentTrack();
        cm.Items.Add(offSongItem);

        cm.Items.Add(new Separator());
        var turnOff = new MenuItem { Header = I18n.Tr("Turn off Video Mode") };
        turnOff.Click += (_, _) => vm.SetOn(false);
        cm.Items.Add(turnOff);

        cm.PlacementTarget = target;
        cm.IsOpen = true;
    }
}

public static class OfficialVideoPickerDialog
{
    public static void ShowDialog(Window? owner)
    {
        var cur = AppController.Current.Player.CurrentTrack;
        if (cur == null) return;

        var win = new Window
        {
            Title = I18n.Tr("Choose Official Video"),
            Width = 540,
            Height = 460,
            Owner = owner,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new DockPanel { Margin = new Thickness(20) };
        var header = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
        header.Children.Add(UiFactory.MonoLabel("OFFICIAL MUSIC VIDEO"));
        header.Children.Add(new TextBlock
        {
            Text = $"{cur.Name} — {cur.ArtistLine}",
            FontSize = 15,
            FontWeight = FontWeights.SemiBold,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgPrimary"));
        DockPanel.SetDock(header, Dock.Top);
        root.Children.Add(header);

        var footer = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
        var offBtn = new Button { Content = I18n.Tr("Turn off video for this song"), Margin = new Thickness(0, 0, 8, 0) };
        offBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        offBtn.Click += (_, _) => { AppController.Current.VideoMode.TurnOffVideoForCurrentTrack(); win.Close(); };
        var closeBtn = new Button { Content = I18n.Tr("Close") };
        closeBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        closeBtn.Click += (_, _) => win.Close();
        footer.Children.Add(offBtn);
        footer.Children.Add(closeBtn);
        DockPanel.SetDock(footer, Dock.Bottom);
        root.Children.Add(footer);

        var list = new StackPanel();
        list.Children.Add(new TextBlock { Text = I18n.Tr("Searching music videos...") }.Fg("FgSecondary"));
        var sv = new ScrollViewer { Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        root.Children.Add(sv);
        win.Content = root;

        _ = System.Threading.Tasks.Task.Run(async () =>
        {
            var candidates = await AppController.Current.VideoMode.LoadCandidatesAsync(CancellationToken.None);
            await win.Dispatcher.InvokeAsync(() =>
            {
                list.Children.Clear();
                if (candidates.Count == 0)
                {
                    list.Children.Add(new TextBlock { Text = I18n.Tr("No music video candidates found.") }.Fg("FgSecondary"));
                    return;
                }
                foreach (var c in candidates)
                {
                    var row = new Border
                    {
                        Padding = new Thickness(10),
                        Margin = new Thickness(0, 0, 0, 8),
                        BorderThickness = new Thickness(1),
                        Cursor = Cursors.Hand
                    }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface");

                    var rowGrid = new Grid();
                    rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(108) });
                    rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                    rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                    var thumb = new Border { Width = 96, Height = 54, ClipToBounds = true }.Bg("BgSunken").Radius("RadiusArt");
                    thumb.Child = UiFactory.LoadArt([new OmniTune.Core.Models.MediaImage { Url = c.ThumbnailUrl, Width = 320, Height = 180 }], 180);
                    Grid.SetColumn(thumb, 0);
                    rowGrid.Children.Add(thumb);

                    var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                    info.Children.Add(new TextBlock { Text = c.Title, FontSize = 13, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
                    info.Children.Add(new TextBlock { Text = $"{c.Channel} · {UiFactory.FormatDuration(c.DurationSec * 1000)}{(c.IsOmv ? " · OMV" : "")}", FontSize = 11 }.Font("FontMono").Fg("FgSecondary"));
                    Grid.SetColumn(info, 1);
                    rowGrid.Children.Add(info);

                    var useBtn = new Button { Content = I18n.Tr("Select"), Height = 28 };
                    useBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
                    useBtn.Click += async (_, _) =>
                    {
                        useBtn.IsEnabled = false;
                        await AppController.Current.VideoMode.SelectManualCandidateAsync(c);
                        win.Close();
                    };
                    Grid.SetColumn(useBtn, 2);
                    rowGrid.Children.Add(useBtn);

                    row.Child = rowGrid;
                    list.Children.Add(row);
                }
            });
        });

        win.ShowDialog();
    }
}
