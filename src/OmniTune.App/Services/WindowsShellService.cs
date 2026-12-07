using System;
using System.Drawing;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Forms;
using System.Windows.Interop;
using System.Windows.Media.Imaging;
using System.Windows.Shell;
using Microsoft.Win32;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Shipping;
using SkiaSharp;
using Windows.Media;
using Windows.Media.Playback;
using Windows.Storage.Streams;

namespace OmniTune.App.Services;

public sealed class WindowsShellService : IDisposable
{
    private readonly Window _window;
    private NotifyIcon? _tray;
    private ToolStripMenuItem? _miPlayPause;
    private ToolStripMenuItem? _miPrivate;
    private MediaPlayer? _smtcDummyPlayer;
    private SystemMediaTransportControls? _smtc;
    private readonly ThumbButtonInfo _btnPrev = new() { Description = "Previous" };
    private readonly ThumbButtonInfo _btnPlay = new() { Description = "Play" };
    private readonly ThumbButtonInfo _btnNext = new() { Description = "Next" };
    private BitmapSource? _iconPrev, _iconPlay, _iconPause, _iconNext;
    private Icon? _monoTrayIcon;
    private IntPtr _monoHicon;

    private string _lastNotifyTrackId = "";
    private long _lastMediaControlTick;
    private CancellationTokenSource? _notifyCts;
    private long _lastTimelineSyncTick;

    private const int WmCopyData = 0x004A;
    private const int WmHotkey = 0x0312;
    private const int HotkeyBase = 0x200;
    private const int WmActivateCustom = 0x0400 + 42;
    private static readonly IntPtr CopyDataTag = new(0x4F54554E); // "OTUN"

    private readonly Dictionary<int, string> _hotkeyActions = new();
    private readonly HashSet<string> _failedGlobalHotkeys = new(StringComparer.OrdinalIgnoreCase);
    public IReadOnlyCollection<string> FailedGlobalHotkeys => _failedGlobalHotkeys;

    public event Action? OnToggleMini;
    public event Action? OnShowMain;
    public event Action? OnQuit;
    public event Action<string>? OnForwardedArg;
    public event Action<string>? OnGlobalShortcut;

    public WindowsShellService(Window window)
    {
        _window = window;
        SetupTray();
        SetupTaskbarButtons();
        SetupSmtc();
        SetupSingleInstanceHook();
        RefreshJumpList();

        AppController.Current.Player.OnChanged += SyncState;
        AppController.Current.Player.OnTrackChanged += SyncTrack;
    }

    public static void InitializeProcessIdentity()
    {
        try
        {
            SetCurrentProcessExplicitAppUserModelID(InstallerService.AppUserModelId);
        }
        catch { }

        _ = Task.Run(() =>
        {
            try
            {
                RegisterAumidIdentity();
                RegisterUrlProtocol();
                InstallerService.EnsureStartMenuShortcut();
            }
            catch { }
        });
    }

    private static void RegisterAumidIdentity()
    {
        try
        {
            Directory.CreateDirectory(AppPaths.ShellDir);
            var pngPath = Path.Combine(AppPaths.ShellDir, "appicon.png");
            var srcPng = Path.Combine(AppPaths.AssetsDir, "logo", "omnitune-logo.png");
            if (File.Exists(srcPng) && !File.Exists(pngPath))
                File.Copy(srcPng, pngPath, overwrite: true);

            using var key = Registry.CurrentUser.CreateSubKey($@"Software\Classes\AppUserModelId\{InstallerService.AppUserModelId}", true);
            if (key != null)
            {
                key.SetValue("DisplayName", "OmniTune");
                if (File.Exists(pngPath)) key.SetValue("IconUri", pngPath);
            }
        }
        catch { }
    }

    private static void RegisterUrlProtocol()
    {
        try
        {
            var exe = Environment.ProcessPath;
            if (string.IsNullOrEmpty(exe)) return;
            using var root = Registry.CurrentUser.CreateSubKey(@"Software\Classes\omnitune", true);
            if (root == null) return;
            root.SetValue("", "URL:OmniTune Music Link");
            root.SetValue("URL Protocol", "");
            using var iconKey = root.CreateSubKey("DefaultIcon", true);
            iconKey?.SetValue("", $"\"{exe}\",0");
            using var cmdKey = root.CreateSubKey(@"shell\open\command", true);
            cmdKey?.SetValue("", $"\"{exe}\" \"%1\"");
        }
        catch { }
    }

    private void SetupTray()
    {
        RefreshTrayIcon();
        _tray = new NotifyIcon
        {
            Icon = ResolveTrayIcon(),
            Text = "OmniTune",
            Visible = true
        };
        _tray.DoubleClick += (_, _) => _window.Dispatcher.InvokeAsync(() => OnShowMain?.Invoke());
        _tray.MouseClick += (_, e) =>
        {
            if (e.Button == MouseButtons.Left) _window.Dispatcher.InvokeAsync(() => OnShowMain?.Invoke());
        };

        var menu = new ContextMenuStrip();
        _miPlayPause = new ToolStripMenuItem("Play / Pause", null, (_, _) => { NoteMediaControl(); AppController.Current.Player.TogglePause(); });
        menu.Items.Add(_miPlayPause);
        menu.Items.Add("Next", null, (_, _) => { NoteMediaControl(); AppController.Current.Player.Next(); });
        menu.Items.Add("Previous", null, (_, _) => { NoteMediaControl(); AppController.Current.Player.Previous(); });
        menu.Items.Add(new ToolStripSeparator());
        _miPrivate = new ToolStripMenuItem("Private Session", null, (_, _) =>
        {
            var next = !AppController.Current.Analytics.IsPrivateSessionActive();
            AppController.Current.Analytics.SetPrivateSession(next);
            AppController.Current.Toast(next ? "Private Session enabled" : "Private Session ended");
        });
        menu.Items.Add(_miPrivate);
        menu.Items.Add("Mini Player", null, (_, _) => _window.Dispatcher.InvokeAsync(() => OnToggleMini?.Invoke()));
        menu.Items.Add("Show OmniTune", null, (_, _) => _window.Dispatcher.InvokeAsync(() => OnShowMain?.Invoke()));
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add("Exit", null, (_, _) => _window.Dispatcher.InvokeAsync(() => OnQuit?.Invoke()));
        menu.Opening += (_, _) =>
        {
            if (_miPlayPause != null)
                _miPlayPause.Text = AppController.Current.Player.Status == PlaybackStatus.Playing ? "Pause" : "Play";
            if (_miPrivate != null)
                _miPrivate.Checked = AppController.Current.Analytics.IsPrivateSessionActive();
        };
        _tray.ContextMenuStrip = menu;
    }

    public void RefreshTrayIcon()
    {
        try
        {
            if (_tray != null) _tray.Icon = ResolveTrayIcon();
        }
        catch { }
    }

    private Icon ResolveTrayIcon()
    {
        if (AppSettings.Current.TrayIconMono)
        {
            _monoTrayIcon?.Dispose();
            _monoTrayIcon = null;
            if (_monoHicon != IntPtr.Zero) { DestroyIcon(_monoHicon); _monoHicon = IntPtr.Zero; }
            _monoTrayIcon = CreateMonoTrayIcon(SystemUsesLightTheme(), out _monoHicon);
            if (_monoTrayIcon != null) return _monoTrayIcon;
        }
        var icoPath = Path.Combine(AppPaths.AssetsDir, "app.ico");
        if (File.Exists(icoPath))
        {
            try { return new Icon(icoPath); } catch { }
        }
        return SystemIcons.Application;
    }

    private static Icon? CreateMonoTrayIcon(bool lightTaskbar, out IntPtr hIcon)
    {
        hIcon = IntPtr.Zero;
        try
        {
            using var surf = SKSurface.Create(new SKImageInfo(32, 32));
            var c = surf.Canvas;
            c.Clear(SKColors.Transparent);
            using var p = new SKPaint
            {
                Color = lightTaskbar ? new SKColor(24, 24, 28) : new SKColor(244, 244, 248),
                IsAntialias = true,
                Style = SKPaintStyle.Fill
            };
            // Minimal waveform emblem
            c.DrawRoundRect(new SKRoundRect(new SKRect(4, 11, 8, 21), 2, 2), p);
            c.DrawRoundRect(new SKRoundRect(new SKRect(10.5f, 5, 14.5f, 27), 2, 2), p);
            c.DrawRoundRect(new SKRoundRect(new SKRect(17, 8, 21, 24), 2, 2), p);
            c.DrawRoundRect(new SKRoundRect(new SKRect(23.5f, 12, 27.5f, 20), 2, 2), p);
            using var img = surf.Snapshot();
            using var data = img.Encode(SKEncodedImageFormat.Png, 100);
            using var ms = new MemoryStream(data.ToArray());
            using var bmp = new Bitmap(ms);
            hIcon = bmp.GetHicon();
            return Icon.FromHandle(hIcon);
        }
        catch { return null; }
    }

    public static bool SystemUsesLightTheme()
    {
        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            var v = k?.GetValue("SystemUsesLightTheme");
            return v is int i && i != 0;
        }
        catch { return false; }
    }

    private void SetupTaskbarButtons()
    {
        _iconPrev = RenderGlyphBitmap("prev");
        _iconPlay = RenderGlyphBitmap("play");
        _iconPause = RenderGlyphBitmap("pause");
        _iconNext = RenderGlyphBitmap("next");

        _btnPrev.ImageSource = _iconPrev;
        _btnPlay.ImageSource = _iconPlay;
        _btnNext.ImageSource = _iconNext;

        var info = new TaskbarItemInfo();
        _btnPrev.Click += (_, _) => { NoteMediaControl(); AppController.Current.Player.Previous(); };
        _btnPlay.Click += (_, _) => { NoteMediaControl(); AppController.Current.Player.TogglePause(); };
        _btnNext.Click += (_, _) => { NoteMediaControl(); AppController.Current.Player.Next(); };
        info.ThumbButtonInfos.Add(_btnPrev);
        info.ThumbButtonInfos.Add(_btnPlay);
        info.ThumbButtonInfos.Add(_btnNext);
        _window.TaskbarItemInfo = info;
    }

    private static BitmapSource RenderGlyphBitmap(string kind)
    {
        using var surf = SKSurface.Create(new SKImageInfo(32, 32));
        var c = surf.Canvas;
        c.Clear(SKColors.Transparent);
        using var p = new SKPaint { Color = SKColors.White, IsAntialias = true, Style = SKPaintStyle.Fill };
        using var path = new SKPath();
        switch (kind)
        {
            case "play":
                path.MoveTo(10, 6); path.LineTo(25, 16); path.LineTo(10, 26); path.Close();
                c.DrawPath(path, p);
                break;
            case "pause":
                c.DrawRoundRect(9, 7, 5, 18, 1.5f, 1.5f, p);
                c.DrawRoundRect(18, 7, 5, 18, 1.5f, 1.5f, p);
                break;
            case "next":
                path.MoveTo(7, 8); path.LineTo(19, 16); path.LineTo(7, 24); path.Close();
                c.DrawPath(path, p);
                c.DrawRoundRect(21, 8, 3.5f, 16, 1, 1, p);
                break;
            case "prev":
                c.DrawRoundRect(7.5f, 8, 3.5f, 16, 1, 1, p);
                path.MoveTo(25, 8); path.LineTo(13, 16); path.LineTo(25, 24); path.Close();
                c.DrawPath(path, p);
                break;
        }
        using var img = surf.Snapshot();
        using var data = img.Encode(SKEncodedImageFormat.Png, 100);
        var bi = new BitmapImage();
        bi.BeginInit();
        bi.CacheOption = BitmapCacheOption.OnLoad;
        bi.StreamSource = new MemoryStream(data.ToArray());
        bi.EndInit();
        bi.Freeze();
        return bi;
    }

    public static void RefreshJumpList()
    {
        try
        {
            var exe = Environment.ProcessPath;
            if (string.IsNullOrEmpty(exe)) return;
            var jl = new JumpList();
            jl.JumpItems.Add(new JumpTask { Title = "Play / Pause", ApplicationPath = exe, Arguments = "--command play-pause", IconResourcePath = exe, CustomCategory = "Playback" });
            jl.JumpItems.Add(new JumpTask { Title = "Next Track", ApplicationPath = exe, Arguments = "--command next", IconResourcePath = exe, CustomCategory = "Playback" });
            jl.JumpItems.Add(new JumpTask { Title = "Previous Track", ApplicationPath = exe, Arguments = "--command previous", IconResourcePath = exe, CustomCategory = "Playback" });
            jl.JumpItems.Add(new JumpTask { Title = "Mini Player", ApplicationPath = exe, Arguments = "--command mini", IconResourcePath = exe, CustomCategory = "Window" });
            JumpList.SetJumpList(System.Windows.Application.Current, jl);
            jl.Apply();
        }
        catch { }
    }

    private void SetupSmtc()
    {
        try
        {
            _smtcDummyPlayer = new MediaPlayer();
            _smtc = _smtcDummyPlayer.SystemMediaTransportControls;
            _smtc.IsEnabled = true;
            _smtc.IsPlayEnabled = true;
            _smtc.IsPauseEnabled = true;
            _smtc.IsNextEnabled = true;
            _smtc.IsPreviousEnabled = true;
            _smtc.ButtonPressed += (_, args) =>
            {
                NoteMediaControl();
                _window.Dispatcher.InvokeAsync(() =>
                {
                    switch (args.Button)
                    {
                        case SystemMediaTransportControlsButton.Play:
                        case SystemMediaTransportControlsButton.Pause: AppController.Current.Player.TogglePause(); break;
                        case SystemMediaTransportControlsButton.Next: AppController.Current.Player.Next(); break;
                        case SystemMediaTransportControlsButton.Previous: AppController.Current.Player.Previous(); break;
                        case SystemMediaTransportControlsButton.Stop: if (AppController.Current.Player.Status == PlaybackStatus.Playing) AppController.Current.Player.TogglePause(); break;
                    }
                });
            };
            _smtc.PlaybackPositionChangeRequested += (_, args) =>
            {
                _window.Dispatcher.InvokeAsync(() =>
                    AppController.Current.Player.Seek((long)args.RequestedPlaybackPosition.TotalMilliseconds));
            };
        }
        catch (Exception ex) { AppLogger.Warn("SMTC", $"Init failed: {ex.Message}"); }
    }

    private void SetupSingleInstanceHook()
    {
        _window.SourceInitialized += (_, _) =>
        {
            var hwnd = new WindowInteropHelper(_window).Handle;
            var src = HwndSource.FromHwnd(hwnd);
            src?.AddHook(WndProc);
            ShortcutsService.Normalize(AppSettings.Current.Shortcuts);
            ApplyGlobalHotkeys();
        };
    }

    public void UnregisterAllHotkeys()
    {
        var hwnd = new WindowInteropHelper(_window).Handle;
        if (hwnd != IntPtr.Zero)
        {
            foreach (var id in _hotkeyActions.Keys)
                UnregisterHotKey(hwnd, id);
        }
        _hotkeyActions.Clear();
    }

    public void ApplyGlobalHotkeys()
    {
        UnregisterAllHotkeys();
        _failedGlobalHotkeys.Clear();

        var hwnd = new WindowInteropHelper(_window).Handle;
        if (hwnd == IntPtr.Zero) return;

        int nextId = HotkeyBase;
        foreach (var action in ShortcutsService.Actions)
        {
            if (!action.SupportsGlobal) continue;
            var binding = ShortcutsService.GetBinding(AppSettings.Current.Shortcuts, action.Id, global: true);
            if (string.IsNullOrEmpty(binding)) continue;

            var combo = ShortcutsService.Parse(binding);
            if (!combo.IsValid) continue;

            uint mods = combo.Modifiers | (action.Repeats ? 0u : ShortcutsService.ModNoRepeat);
            int hkId = nextId++;
            if (RegisterHotKey(hwnd, hkId, mods, combo.Vk))
                _hotkeyActions[hkId] = action.Id;
            else
                _failedGlobalHotkeys.Add(action.Id);
        }
    }

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == WmHotkey)
        {
            int hkId = wParam.ToInt32();
            if (_hotkeyActions.TryGetValue(hkId, out var actionId))
            {
                OnGlobalShortcut?.Invoke(actionId);
                handled = true;
            }
        }
        else if (msg == WmActivateCustom)
        {
            OnShowMain?.Invoke();
            handled = true;
        }
        else if (msg == WmCopyData)
        {
            try
            {
                var cds = Marshal.PtrToStructure<CopyDataStruct>(lParam);
                if (cds.dwData == CopyDataTag && cds.cbData > 0 && cds.lpData != IntPtr.Zero)
                {
                    var text = Marshal.PtrToStringUni(cds.lpData, cds.cbData / 2) ?? "";
                    if (!string.IsNullOrWhiteSpace(text))
                    {
                        OnForwardedArg?.Invoke(text.TrimEnd('\0'));
                        handled = true;
                    }
                }
            }
            catch { }
        }
        return IntPtr.Zero;
    }

    public void ExecuteCommand(string commandName)
    {
        switch (commandName.Trim().ToLowerInvariant())
        {
            case "play-pause": AppController.Current.Player.TogglePause(); break;
            case "next": AppController.Current.Player.Next(); break;
            case "previous":
            case "prev": AppController.Current.Player.Previous(); break;
            case "mini": OnToggleMini?.Invoke(); break;
        }
    }

    public void NoteMediaControl() => _lastMediaControlTick = Environment.TickCount64;

    public void SyncState()
    {
        _window.Dispatcher.InvokeAsync(() =>
        {
            var p = AppController.Current.Player;
            bool playing = p.Status == PlaybackStatus.Playing;
            _btnPlay.ImageSource = playing ? _iconPause : _iconPlay;
            _btnPlay.Description = playing ? "Pause" : "Play";

            if (_smtc != null)
            {
                _smtc.PlaybackStatus = p.Status switch
                {
                    PlaybackStatus.Playing => MediaPlaybackStatus.Playing,
                    PlaybackStatus.Paused => MediaPlaybackStatus.Paused,
                    _ => MediaPlaybackStatus.Stopped
                };
                var q = p.ActiveQueue;
                _smtc.IsPreviousEnabled = q.Order.Count > 0;
                _smtc.IsNextEnabled = q.CurrentOrderIndex + 1 < q.Order.Count || p.Repeat != RepeatMode.Off;

                long now = Environment.TickCount64;
                if (now - _lastTimelineSyncTick >= 900 && p.CurrentTrack != null && !p.CurrentTrack.IsRadio && p.DurationMs > 0)
                {
                    _lastTimelineSyncTick = now;
                    try
                    {
                        var tp = new SystemMediaTransportControlsTimelineProperties
                        {
                            StartTime = TimeSpan.Zero,
                            MinSeekTime = TimeSpan.Zero,
                            EndTime = TimeSpan.FromMilliseconds(p.DurationMs),
                            MaxSeekTime = TimeSpan.FromMilliseconds(p.DurationMs),
                            Position = TimeSpan.FromMilliseconds(Math.Clamp(p.PositionMs, 0, p.DurationMs))
                        };
                        _smtc.UpdateTimelineProperties(tp);
                    }
                    catch { }
                }
            }

            if (_window.TaskbarItemInfo != null)
            {
                bool live = p.CurrentTrack?.IsRadio == true;
                _window.TaskbarItemInfo.ProgressState = !AppSettings.Current.TaskbarProgress || live ? TaskbarItemProgressState.None
                    : p.Status == PlaybackStatus.Error ? TaskbarItemProgressState.Error
                    : p.Status is PlaybackStatus.Resolving or PlaybackStatus.Buffering ? TaskbarItemProgressState.Indeterminate
                    : p.Status == PlaybackStatus.Paused ? TaskbarItemProgressState.Paused
                    : p.Status == PlaybackStatus.Playing ? TaskbarItemProgressState.Normal
                    : TaskbarItemProgressState.None;
                if (p.DurationMs > 0 && !live)
                    _window.TaskbarItemInfo.ProgressValue = Math.Clamp((double)p.PositionMs / p.DurationMs, 0, 1);
            }

            if (_tray != null)
            {
                var tr = p.CurrentTrack;
                var txt = tr == null ? "OmniTune" : $"OmniTune — {tr.Name} · {tr.ArtistLine}";
                _tray.Text = txt.Length > 63 ? txt[..63] : txt;
            }
        });
    }

    private void SyncTrack(Track track)
    {
        if (_smtc != null)
        {
            try
            {
                var updater = _smtc.DisplayUpdater;
                updater.Type = MediaPlaybackType.Music;
                updater.MusicProperties.Title = track.Name;
                updater.MusicProperties.Artist = track.ArtistLine;
                updater.MusicProperties.AlbumTitle = track.Album.Name;
                var img = MediaImage.Pick(track.Album.Images, 500);
                if (img != null && Uri.TryCreate(img.Url, UriKind.Absolute, out var uri))
                    updater.Thumbnail = RandomAccessStreamReference.CreateFromUri(uri);
                updater.Update();
            }
            catch { }
        }
        ScheduleSongNotification(track);
    }

    private void ScheduleSongNotification(Track track)
    {
        if (!AppSettings.Current.SongNotifications || track.IsRadio || track.IsPodcast) return;
        if (track.Id == _lastNotifyTrackId) return;
        _lastNotifyTrackId = track.Id;

        _notifyCts?.Cancel();
        _notifyCts = new CancellationTokenSource();
        var ct = _notifyCts.Token;

        _ = Task.Run(async () =>
        {
            try
            {
                await Task.Delay(1500, ct);
                if (ct.IsCancellationRequested) return;
                if (Environment.TickCount64 - _lastMediaControlTick < 3000) return;

                await _window.Dispatcher.InvokeAsync(() =>
                {
                    if (_tray == null) return;
                    if (_window.IsActive && _window.WindowState != WindowState.Minimized) return;
                    if (SHQueryUserNotificationState(out int state) == 0 && state != 5) return; // 5 = QUNS_ACCEPTS_NOTIFICATIONS
                    _tray.ShowBalloonTip(3500, track.Name, $"{track.ArtistLine}" + (string.IsNullOrEmpty(track.Album.Name) ? "" : $" · {track.Album.Name}"), ToolTipIcon.None);
                });
            }
            catch { }
        }, ct);
    }

    public static void SetStartWithWindows(bool enable)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run", writable: true);
            if (key == null) return;
            if (enable)
            {
                var exe = Environment.ProcessPath ?? "";
                key.SetValue("OmniTune", $"\"{exe}\" --autostart");
            }
            else
            {
                key.DeleteValue("OmniTune", false);
            }
        }
        catch { }
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern int SetCurrentProcessExplicitAppUserModelID(string AppID);

    [DllImport("shell32.dll")]
    private static extern int SHQueryUserNotificationState(out int pquns);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindWindow(string? lpClassName, string lpWindowName);

    [DllImport("user32.dll")]
    private static extern bool PostMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, ref CopyDataStruct lParam);

    [StructLayout(LayoutKind.Sequential)]
    private struct CopyDataStruct
    {
        public IntPtr dwData;
        public int cbData;
        public IntPtr lpData;
    }

    public static void SignalExistingInstance(string? forwardArg = null)
    {
        var hwnd = FindWindow(null, "OmniTune");
        if (hwnd == IntPtr.Zero) return;
        PostMessage(hwnd, WmActivateCustom, IntPtr.Zero, IntPtr.Zero);
        if (!string.IsNullOrWhiteSpace(forwardArg))
        {
            var ptr = Marshal.StringToHGlobalUni(forwardArg);
            try
            {
                var cds = new CopyDataStruct
                {
                    dwData = CopyDataTag,
                    cbData = (forwardArg.Length + 1) * 2,
                    lpData = ptr
                };
                SendMessage(hwnd, WmCopyData, IntPtr.Zero, ref cds);
            }
            finally { Marshal.FreeHGlobal(ptr); }
        }
    }

    [DllImport("user32.dll")]
    private static extern bool RegisterHotKey(IntPtr hWnd, int id, uint fsModifiers, uint vk);

    [DllImport("user32.dll")]
    private static extern bool UnregisterHotKey(IntPtr hWnd, int id);

    [DllImport("user32.dll")]
    private static extern bool DestroyIcon(IntPtr hIcon);

    public void Dispose()
    {
        UnregisterAllHotkeys();
        _notifyCts?.Cancel();
        _monoTrayIcon?.Dispose();
        if (_monoHicon != IntPtr.Zero) { DestroyIcon(_monoHicon); _monoHicon = IntPtr.Zero; }
        _tray?.Dispose();
        _smtcDummyPlayer?.Dispose();
    }
}
