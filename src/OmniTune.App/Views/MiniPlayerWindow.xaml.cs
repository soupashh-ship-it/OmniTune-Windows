using System;
using System.Linq;
using System.Windows;
using System.Windows.Input;
using System.Windows.Threading;
using OmniTune.App.Services;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.App.Views;

public partial class MiniPlayerWindow : Window
{
    private readonly DispatcherTimer _tick;
    private string? _lastCoverUrl;
    public event Action? OnExpandRequested;
    public Action<string>? OnShortcutAction { get; set; }

    public MiniPlayerWindow()
    {
        InitializeComponent();
        ApplyModeGeometry();
        Topmost = AppSettings.Current.MiniOnTop;

        SeekBar.OnSeekRequested += ms => AppController.Current.Player.Seek(ms);
        AppController.Current.Player.OnChanged += Sync;
        AppController.Current.Player.OnTrackChanged += _ => Sync();

        _tick = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
        _tick.Tick += (_, _) =>
        {
            var p = AppController.Current.Player;
            SeekBar.UpdateProgress(p.PositionMs, p.DurationMs);
            UpdateLiveLyric(p.PositionMs);
        };
        _tick.Start();
        Sync();
    }

    public void SetMiniMode(string mode)
    {
        AppSettings.Current.MiniMode = mode;
        AppSettings.Current.MarkDirty();
        ApplyModeGeometry();
    }

    public void ToggleOnTop()
    {
        AppSettings.Current.MiniOnTop = !AppSettings.Current.MiniOnTop;
        AppSettings.Current.MarkDirty();
        Topmost = AppSettings.Current.MiniOnTop;
    }

    private void OnMiniPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (!MainWindow.TryBuildComboFromKeyEvent(e, out var combo)) return;
        var id = ShortcutsService.ActionFor(AppSettings.Current.Shortcuts, combo, global: false, inText: false);
        if (string.IsNullOrEmpty(id)) return;
        var act = ShortcutsService.Find(id);
        if (act == null || !act.WorksInMini) return;
        if (e.IsRepeat && !act.Repeats) { e.Handled = true; return; }
        OnShortcutAction?.Invoke(id);
        e.Handled = true;
    }

    private void ApplyModeGeometry()
    {
        switch (AppSettings.Current.MiniMode)
        {
            case "strip":
                Width = 360; Height = 120;
                LyricTxt.Visibility = Visibility.Collapsed;
                break;
            case "square":
                Width = 280; Height = 280;
                LyricTxt.Visibility = Visibility.Collapsed;
                break;
            default: // wide
                Width = 440; Height = 152;
                LyricTxt.Visibility = Visibility.Visible;
                break;
        }
    }

    private void Sync()
    {
        Dispatcher.InvokeAsync(() =>
        {
            var p = AppController.Current.Player;
            var t = p.CurrentTrack;
            TitleTxt.Text = t?.Name ?? "OmniTune";
            ArtistTxt.Text = t?.ArtistLine ?? "Ready to play";
            PlayIcon.IconName = p.Status == PlaybackStatus.Playing ? "pause" : "play";
            SeekBar.SetPlaying(p.Status == PlaybackStatus.Playing);

            var img = MediaImage.Pick(t?.Album.Images, 250);
            var url = img?.Url;
            if (!string.Equals(url, _lastCoverUrl, StringComparison.Ordinal))
            {
                _lastCoverUrl = url;
                ImageLoader.SetImage(CoverImg, url, 240, keepPreviousWhileLoading: true);
            }
        });
    }

    private void UpdateLiveLyric(long posMs)
    {
        if (LyricTxt.Visibility != Visibility.Visible) return;
        var lyr = AppController.Current.ActiveLyrics;
        if (lyr == null || !lyr.Synced) { LyricTxt.Text = ""; return; }
        var cur = lyr.Lines.LastOrDefault(l => l.TimeMs <= posMs + lyr.OffsetMs);
        LyricTxt.Text = cur?.Text ?? "";
    }

    private void OnDragWindow(object sender, MouseButtonEventArgs e)
    {
        if (e.LeftButton == MouseButtonState.Pressed) DragMove();
    }

    private void OnPrev(object sender, RoutedEventArgs e) => AppController.Current.Player.Previous();
    private void OnPlayPause(object sender, RoutedEventArgs e) => AppController.Current.Player.TogglePause();
    private void OnNext(object sender, RoutedEventArgs e) => AppController.Current.Player.Next();

    private void OnCycleMode(object sender, RoutedEventArgs e)
    {
        AppSettings.Current.MiniMode = AppSettings.Current.MiniMode switch
        {
            "strip" => "square",
            "square" => "wide",
            _ => "strip"
        };
        AppSettings.Current.MarkDirty();
        ApplyModeGeometry();
    }

    private void OnExpand(object sender, RoutedEventArgs e)
    {
        OnExpandRequested?.Invoke();
        Close();
    }

    protected override void OnClosed(EventArgs e)
    {
        _tick.Stop();
        base.OnClosed(e);
    }
}
