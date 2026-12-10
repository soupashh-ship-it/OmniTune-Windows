using System;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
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
using Windows.Data.Xml.Dom;
using Windows.Media;
using Windows.Media.Playback;
using Windows.Storage.Streams;
using Windows.UI.Notifications;

namespace OmniTune.App.Services;

public sealed class WindowsShellService : IDisposable
{
    private readonly Window _window;
    private IntPtr _hwnd;
    private bool _trayAdded;
    private ContextMenuStrip? _trayMenu;
    private ToolStripMenuItem? _miPlayPause;
    private ToolStripMenuItem? _miPrivate;
    private MediaPlayer? _smtcDummyPlayer;
    private SystemMediaTransportControls? _smtc;
    private readonly ThumbButtonInfo _btnPrev = new() { Description = "Previous" };
    private readonly ThumbButtonInfo _btnPlay = new() { Description = "Play" };
    private readonly ThumbButtonInfo _btnNext = new() { Description = "Next" };
    private BitmapSource? _iconPrev, _iconPlay, _iconPause, _iconNext;
    private Icon? _activeTrayIcon;
    private Icon? _monoTrayIcon;
    private IntPtr _monoHicon;

    private string _currentTip = "OmniTune";
    private string _lastNotifyTrackId = "";
    private long _lastMediaControlTick;
    private int _toastCoverSlot;
    private CancellationTokenSource? _notifyCts;
    private CancellationTokenSource? _smtcCoverCts;
    private long _lastTimelineSyncTick;

    private uint _wmTaskbarCreated;
    private uint _wmTaskbarButtonCreated;
    private const uint TrayIconUid = 1;
    private const int WmTrayCallback = 0x0400 + 43;
    private const int WmCopyData = 0x004A;
    private const int WmHotkey = 0x0312;
    private const int WmSettingChange = 0x001A;
    private const int WmDpiChanged = 0x02E0;
    private const int HotkeyBase = 0x200;
    private const int WmActivateCustom = 0x0400 + 42;
    private static readonly IntPtr CopyDataTag = new(0x4F54554E); // "OTUN"

    private readonly System.Collections.Generic.Dictionary<int, string> _hotkeyActions = new();
    private readonly System.Collections.Generic.HashSet<string> _failedGlobalHotkeys = new(StringComparer.OrdinalIgnoreCase);
    public System.Collections.Generic.IReadOnlyCollection<string> FailedGlobalHotkeys => _failedGlobalHotkeys;

    private static bool IsSandbox =>
        !string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("OMNITUNE_DATA_DIR"));

    public event Action? OnToggleMini;
    public event Action? OnShowMain;
    public event Action? OnQuit;
    public event Action<string>? OnForwardedArg;
    public event Action<string>? OnGlobalShortcut;

    public WindowsShellService(Window window)
    {
        _window = window;
        SetupTrayMenu();
        SetupTaskbarButtons();
        SetupSmtc();
        SetupWindowHooks();
        if (!IsSandbox) RefreshJumpList();

        AppController.Current.Player.OnChanged += SyncState;
        AppController.Current.Player.OnTrackChanged += SyncTrack;
    }

    public static void InitializeProcessIdentity()
    {
        try { SetCurrentProcessExplicitAppUserModelID(InstallerService.AppUserModelId); } catch { }
        if (IsSandbox) return;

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

    private void SetupTrayMenu()
    {
        _trayMenu = new ContextMenuStrip { Renderer = new ThemedMenuRenderer() };
        _miPlayPause = new ToolStripMenuItem("Play / Pause", null, (_, _) => { NoteMediaControl(); AppController.Current.Player.TogglePause(); });
        _trayMenu.Items.Add(_miPlayPause);
        _trayMenu.Items.Add("Next", null, (_, _) => { NoteMediaControl(); AppController.Current.Player.Next(); });
        _trayMenu.Items.Add("Previous", null, (_, _) => { NoteMediaControl(); AppController.Current.Player.Previous(); });
        _trayMenu.Items.Add(new ToolStripSeparator());
        _miPrivate = new ToolStripMenuItem("Private Session", null, (_, _) =>
        {
            var next = !AppController.Current.Analytics.IsPrivateSessionActive();
            AppController.Current.Analytics.SetPrivateSession(next);
            AppController.Current.Toast(next ? "Private Session enabled" : "Private Session ended");
        });
        _trayMenu.Items.Add(_miPrivate);
        _trayMenu.Items.Add("Mini Player", null, (_, _) => _window.Dispatcher.InvokeAsync(() => OnToggleMini?.Invoke()));
        _trayMenu.Items.Add("Show OmniTune", null, (_, _) => _window.Dispatcher.InvokeAsync(() => OnShowMain?.Invoke()));
        _trayMenu.Items.Add(new ToolStripSeparator());
        _trayMenu.Items.Add("Exit", null, (_, _) => _window.Dispatcher.InvokeAsync(() => OnQuit?.Invoke()));
        _trayMenu.Opening += (_, _) =>
        {
            _trayMenu.Renderer = new ThemedMenuRenderer();
            if (_miPlayPause != null)
                _miPlayPause.Text = AppController.Current.Player.Status == PlaybackStatus.Playing ? "Pause" : "Play";
            if (_miPrivate != null)
                _miPrivate.Checked = AppController.Current.Analytics.IsPrivateSessionActive();
        };
    }

    private void AddOrUpdateTrayIcon(bool forceAdd)
    {
        if (_hwnd == IntPtr.Zero) return;
        var ico = ResolveTrayIcon();
        _activeTrayIcon = ico;

        var nid = new NOTIFYICONDATAW
        {
            cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
            hWnd = _hwnd,
            uID = TrayIconUid,
            uFlags = 0x01 /* NIF_MESSAGE */ | 0x02 /* NIF_ICON */ | 0x04 /* NIF_TIP */ | 0x80 /* NIF_SHOWTIP */,
            uCallbackMessage = (uint)WmTrayCallback,
            hIcon = ico.Handle,
            szTip = TruncateTip(_currentTip),
            uTimeoutOrVersion = 4 /* NOTIFYICON_VERSION_4 */
        };

        if (forceAdd || !_trayAdded)
        {
            _trayAdded = Shell_NotifyIconW(0x00 /* NIM_ADD */, ref nid);
            if (_trayAdded)
                Shell_NotifyIconW(0x04 /* NIM_SETVERSION */, ref nid);
        }
        else
        {
            if (!Shell_NotifyIconW(0x01 /* NIM_MODIFY */, ref nid))
            {
                _trayAdded = Shell_NotifyIconW(0x00 /* NIM_ADD */, ref nid);
                if (_trayAdded) Shell_NotifyIconW(0x04, ref nid);
            }
        }
    }

    private void RemoveTrayIcon()
    {
        if (!_trayAdded || _hwnd == IntPtr.Zero) return;
        var nid = new NOTIFYICONDATAW
        {
            cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
            hWnd = _hwnd,
            uID = TrayIconUid
        };
        Shell_NotifyIconW(0x02 /* NIM_DELETE */, ref nid);
        _trayAdded = false;
    }

    private static string TruncateTip(string s)
    {
        if (string.IsNullOrEmpty(s)) return "OmniTune";
        return s.Length > 127 ? s[..126] + "\u2026" : s;
    }

    public void RefreshTrayIcon()
    {
        try { AddOrUpdateTrayIcon(forceAdd: false); } catch { }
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
        RefreshThumbBarIcons();

        var info = new TaskbarItemInfo();
        _btnPrev.Click += (_, _) => { NoteMediaControl(); AppController.Current.Player.Previous(); };
        _btnPlay.Click += (_, _) => { NoteMediaControl(); AppController.Current.Player.TogglePause(); };
        _btnNext.Click += (_, _) => { NoteMediaControl(); AppController.Current.Player.Next(); };
        info.ThumbButtonInfos.Add(_btnPrev);
        info.ThumbButtonInfos.Add(_btnPlay);
        info.ThumbButtonInfos.Add(_btnNext);
        _window.TaskbarItemInfo = info;
    }

    private void RefreshThumbBarIcons()
    {
        bool lightTaskbar = SystemUsesLightTheme();
        _iconPrev = RenderGlyphBitmap("prev", lightTaskbar);
        _iconPlay = RenderGlyphBitmap("play", lightTaskbar);
        _iconPause = RenderGlyphBitmap("pause", lightTaskbar);
        _iconNext = RenderGlyphBitmap("next", lightTaskbar);

        _btnPrev.ImageSource = _iconPrev;
        _btnNext.ImageSource = _iconNext;
        bool playing = AppController.Current.Player.Status == PlaybackStatus.Playing;
        _btnPlay.ImageSource = playing ? _iconPause : _iconPlay;
    }

    private static BitmapSource RenderGlyphBitmap(string kind, bool darkInk)
    {
        using var surf = SKSurface.Create(new SKImageInfo(32, 32));
        var c = surf.Canvas;
        c.Clear(SKColors.Transparent);
        DrawGlyph(c, kind, darkInk ? new SKColor(28, 28, 34) : SKColors.White);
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

    private static void DrawGlyph(SKCanvas c, string kind, SKColor col)
    {
        using var p = new SKPaint { Color = col, IsAntialias = true, Style = SKPaintStyle.Fill };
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
            case "mini":
                p.Style = SKPaintStyle.Stroke;
                p.StrokeWidth = 2.2f;
                c.DrawRoundRect(5, 7, 22, 18, 2.5f, 2.5f, p);
                p.Style = SKPaintStyle.Fill;
                c.DrawRoundRect(15, 15, 9, 7, 1.5f, 1.5f, p);
                break;
        }
    }

    private static string EnsureThemedJumpIcon(string kind, bool lightTheme)
    {
        try
        {
            var dir = Path.Combine(AppPaths.ShellDir, "icons");
            Directory.CreateDirectory(dir);
            var icoPath = Path.Combine(dir, $"{kind}-{(lightTheme ? "light" : "dark")}.ico");
            if (File.Exists(icoPath)) return icoPath;

            using var surf = SKSurface.Create(new SKImageInfo(32, 32));
            surf.Canvas.Clear(SKColors.Transparent);
            DrawGlyph(surf.Canvas, kind, lightTheme ? new SKColor(28, 28, 34) : SKColors.White);
            using var img = surf.Snapshot();
            using var pngData = img.Encode(SKEncodedImageFormat.Png, 100);
            byte[] png = pngData.ToArray();

            using var fs = new FileStream(icoPath, FileMode.Create, FileAccess.Write, FileShare.Read);
            using var bw = new BinaryWriter(fs);
            // ICO header wrapping PNG (Vista+)
            bw.Write((ushort)0); bw.Write((ushort)1); bw.Write((ushort)1);
            bw.Write((byte)32); bw.Write((byte)32); bw.Write((byte)0); bw.Write((byte)0);
            bw.Write((ushort)1); bw.Write((ushort)32);
            bw.Write(png.Length);
            bw.Write(22);
            bw.Write(png);
            return icoPath;
        }
        catch { return Environment.ProcessPath ?? ""; }
    }

    public static void RefreshJumpList()
    {
        if (IsSandbox) return;
        try
        {
            var exe = Environment.ProcessPath;
            if (string.IsNullOrEmpty(exe)) return;
            bool light = SystemUsesLightTheme();
            var jl = new JumpList();
            jl.JumpItems.Add(new JumpTask { Title = "Play / Pause", ApplicationPath = exe, Arguments = "--command play-pause", IconResourcePath = EnsureThemedJumpIcon("play", light), CustomCategory = "Playback" });
            jl.JumpItems.Add(new JumpTask { Title = "Next Track", ApplicationPath = exe, Arguments = "--command next", IconResourcePath = EnsureThemedJumpIcon("next", light), CustomCategory = "Playback" });
            jl.JumpItems.Add(new JumpTask { Title = "Previous Track", ApplicationPath = exe, Arguments = "--command previous", IconResourcePath = EnsureThemedJumpIcon("prev", light), CustomCategory = "Playback" });
            jl.JumpItems.Add(new JumpTask { Title = "Mini Player", ApplicationPath = exe, Arguments = "--command mini", IconResourcePath = EnsureThemedJumpIcon("mini", light), CustomCategory = "Window" });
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

    private void SetupWindowHooks()
    {
        _wmTaskbarCreated = RegisterWindowMessage("TaskbarCreated");
        _wmTaskbarButtonCreated = RegisterWindowMessage("TaskbarButtonCreated");

        _window.SourceInitialized += (_, _) =>
        {
            _hwnd = new WindowInteropHelper(_window).Handle;
            var src = HwndSource.FromHwnd(_hwnd);
            src?.AddHook(WndProc);

            // Allow explorer/secondary instances past UIPI filters
            if (_wmTaskbarCreated != 0) ChangeWindowMessageFilterEx(_hwnd, _wmTaskbarCreated, 1, IntPtr.Zero);
            if (_wmTaskbarButtonCreated != 0) ChangeWindowMessageFilterEx(_hwnd, _wmTaskbarButtonCreated, 1, IntPtr.Zero);
            ChangeWindowMessageFilterEx(_hwnd, (uint)WmCopyData, 1, IntPtr.Zero);
            ChangeWindowMessageFilterEx(_hwnd, (uint)WmActivateCustom, 1, IntPtr.Zero);

            AddOrUpdateTrayIcon(forceAdd: true);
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
        else if (msg == WmTrayCallback)
        {
            int ev = unchecked((int)(lParam.ToInt64() & 0xFFFF));
            if (ev is 0x0202 /* WM_LBUTTONUP */ or 0x0203 /* WM_LBUTTONDBLCLK */ or 0x0400 /* NIN_SELECT */)
            {
                _window.Dispatcher.InvokeAsync(() => OnShowMain?.Invoke());
                handled = true;
            }
            else if (ev is 0x0205 /* WM_RBUTTONUP */ or 0x007B /* WM_CONTEXTMENU */)
            {
                _window.Dispatcher.InvokeAsync(() =>
                {
                    if (_hwnd != IntPtr.Zero) SetForegroundWindow(_hwnd);
                    _trayMenu?.Show(System.Windows.Forms.Cursor.Position);
                });
                handled = true;
            }
        }
        else if ((_wmTaskbarCreated != 0 && msg == (int)_wmTaskbarCreated) ||
                 (_wmTaskbarButtonCreated != 0 && msg == (int)_wmTaskbarButtonCreated))
        {
            AddOrUpdateTrayIcon(forceAdd: true);
            RefreshThumbBarIcons();
        }
        else if (msg == WmSettingChange || msg == WmDpiChanged)
        {
            var area = lParam != IntPtr.Zero ? (Marshal.PtrToStringUni(lParam) ?? "") : "";
            if (msg == WmDpiChanged || string.IsNullOrEmpty(area) ||
                area.Equals("ImmersiveColorSet", StringComparison.OrdinalIgnoreCase))
            {
                _window.Dispatcher.InvokeAsync(() =>
                {
                    RefreshTrayIcon();
                    RefreshThumbBarIcons();
                    RefreshJumpList();
                });
            }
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

            var tr = p.CurrentTrack;
            _currentTip = tr == null ? "OmniTune" : $"OmniTune — {tr.Name} · {tr.ArtistLine}";
            if (_hwnd != IntPtr.Zero) AddOrUpdateTrayIcon(forceAdd: false);
        });
    }

    private void SyncTrack(Track track)
    {
        if (_smtc != null)
        {
            _smtcCoverCts?.Cancel();
            _smtcCoverCts = new CancellationTokenSource();
            var ct = _smtcCoverCts.Token;
            var img = MediaImage.Pick(track.Album.Images, 500);
            _ = UpdateSmtcAsync(track, img?.Url, ct);
        }
        ScheduleSongNotification(track);
    }

    private async Task UpdateSmtcAsync(Track track, string? coverUrl, CancellationToken ct)
    {
        if (_smtc == null) return;
        try
        {
            var updater = _smtc.DisplayUpdater;
            updater.Type = MediaPlaybackType.Music;
            updater.MusicProperties.Title = track.Name;
            updater.MusicProperties.Artist = track.ArtistLine;
            updater.MusicProperties.AlbumTitle = track.Album.Name;

            if (!string.IsNullOrEmpty(coverUrl))
            {
                // Route HTTP(S) cover fetches through HttpHelper.Client so user proxy configuration applies to SMTC
                if (File.Exists(coverUrl) || coverUrl.StartsWith("http", StringComparison.OrdinalIgnoreCase))
                {
                    byte[] bytes = File.Exists(coverUrl)
                        ? await File.ReadAllBytesAsync(coverUrl, ct)
                        : await HttpHelper.Client.GetByteArrayAsync(coverUrl, ct);
                    if (ct.IsCancellationRequested) return;
                    if (bytes.Length > 0)
                    {
                        var stream = new InMemoryRandomAccessStream();
                        var writer = new DataWriter(stream.GetOutputStreamAt(0));
                        writer.WriteBytes(bytes);
                        await writer.StoreAsync();
                        writer.DetachStream();
                        updater.Thumbnail = RandomAccessStreamReference.CreateFromStream(stream);
                    }
                }
                else if (Uri.TryCreate(coverUrl, UriKind.Absolute, out var uri))
                {
                    updater.Thumbnail = RandomAccessStreamReference.CreateFromUri(uri);
                }
            }
            updater.Update();
        }
        catch { }
    }

    private bool IsMainWindowMostlyVisible()
    {
        if (_hwnd == IntPtr.Zero || !_window.IsVisible || _window.WindowState == WindowState.Minimized) return false;
        if (!GetWindowRect(_hwnd, out var selfRect)) return false;
        long selfArea = (long)(selfRect.right - selfRect.left) * (selfRect.bottom - selfRect.top);
        if (selfArea <= 0) return false;

        long coveredArea = 0;
        var cur = GetWindow(_hwnd, 3 /* GW_HWNDPREV */);
        while (cur != IntPtr.Zero)
        {
            if (IsWindowVisible(cur) && !IsCloakedDwm(cur) && GetWindowRect(cur, out var r))
            {
                int ix1 = Math.Max(selfRect.left, r.left);
                int iy1 = Math.Max(selfRect.top, r.top);
                int ix2 = Math.Min(selfRect.right, r.right);
                int iy2 = Math.Min(selfRect.bottom, r.bottom);
                if (ix2 > ix1 && iy2 > iy1)
                {
                    coveredArea += (long)(ix2 - ix1) * (iy2 - iy1);
                    if (coveredArea >= selfArea * 0.90) return false; // 90%+ occluded
                }
            }
            cur = GetWindow(cur, 3);
        }
        return true;
    }

    private static bool IsCloakedDwm(IntPtr hwnd)
    {
        int cloaked = 0;
        return DwmGetWindowAttribute(hwnd, 14 /* DWMWA_CLOAKED */, ref cloaked, sizeof(int)) == 0 && cloaked != 0;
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

                bool show = await _window.Dispatcher.InvokeAsync(() =>
                {
                    if ((_window.IsActive && _window.WindowState != WindowState.Minimized) || IsMainWindowMostlyVisible())
                        return false;
                    if (SHQueryUserNotificationState(out int state) == 0 && state != 5)
                        return false;
                    return true;
                });
                if (!show || ct.IsCancellationRequested) return;

                var coverPath = await PrepareToastCoverPngAsync(MediaImage.Pick(track.Album.Images, 256)?.Url, ct);
                if (ct.IsCancellationRequested) return;

                if (!TryShowWinRtRichToast(track, coverPath))
                {
                    // Fallback balloon if WinRT toast channel unavailable
                    ShowWin32Balloon(track.Name, $"{track.ArtistLine}" + (string.IsNullOrEmpty(track.Album.Name) ? "" : $" · {track.Album.Name}"));
                }
            }
            catch { }
        }, ct);
    }

    private async Task<string?> PrepareToastCoverPngAsync(string? url, CancellationToken ct)
    {
        if (string.IsNullOrWhiteSpace(url)) return null;
        try
        {
            byte[] raw = File.Exists(url)
                ? await File.ReadAllBytesAsync(url, ct)
                : await HttpHelper.Client.GetByteArrayAsync(url, ct);
            if (raw.Length == 0 || ct.IsCancellationRequested) return null;

            using var bmp = SKBitmap.Decode(raw);
            if (bmp == null) return null;
            using var resized = bmp.Resize(new SKImageInfo(256, 256), new SKSamplingOptions(SKCubicResampler.CatmullRom));
            if (resized == null) return null;
            using var img = SKImage.FromBitmap(resized);
            using var encoded = img.Encode(SKEncodedImageFormat.Png, 95);

            Directory.CreateDirectory(AppPaths.ShellDir);
            int slot = Interlocked.Increment(ref _toastCoverSlot) & 1;
            var path = Path.Combine(AppPaths.ShellDir, $"now-playing-{slot}.png");
            await File.WriteAllBytesAsync(path, encoded.ToArray(), ct);
            return path;
        }
        catch { return null; }
    }

    private bool TryShowWinRtRichToast(Track track, string? coverPngPath)
    {
        try
        {
            ToastNotificationManager.History.Remove("track", "now-playing", InstallerService.AppUserModelId);
            string title = SecurityElement.Escape(track.Name) ?? "";
            string artist = SecurityElement.Escape(track.ArtistLine) ?? "";
            string album = SecurityElement.Escape(track.Album.Name ?? "") ?? "";
            string sub = string.IsNullOrEmpty(album) ? artist : $"{artist} · {album}";
            string imgNode = !string.IsNullOrEmpty(coverPngPath) && File.Exists(coverPngPath)
                ? $"<image placement=\"appLogoOverride\" hint-crop=\"circle\" src=\"{SecurityElement.Escape(new Uri(coverPngPath).AbsoluteUri)}\"/>"
                : "";

            var xml = new XmlDocument();
            xml.LoadXml(
                $"<toast duration=\"short\">" +
                $"  <visual><binding template=\"ToastGeneric\">" +
                $"    <text>{title}</text><text>{sub}</text>{imgNode}" +
                $"  </binding></visual>" +
                $"  <actions>" +
                $"    <action content=\"Next\" arguments=\"action=next\" activationType=\"foreground\"/>" +
                $"    <action content=\"Like\" arguments=\"action=like\" activationType=\"foreground\"/>" +
                $"  </actions>" +
                $"  <audio silent=\"true\"/>" +
                $"</toast>");

            var toast = new ToastNotification(xml)
            {
                Group = "now-playing",
                Tag = "track",
                ExpirationTime = DateTimeOffset.UtcNow.AddSeconds(7)
            };
            toast.Activated += (_, args) =>
            {
                if (args is ToastActivatedEventArgs ta)
                {
                    _window.Dispatcher.InvokeAsync(() =>
                    {
                        if (ta.Arguments == "action=next") { NoteMediaControl(); AppController.Current.Player.Next(); }
                        else if (ta.Arguments == "action=like") AppController.Current.ToggleLike(track);
                        else OnShowMain?.Invoke();
                    });
                }
            };
            ToastNotificationManager.CreateToastNotifier(InstallerService.AppUserModelId).Show(toast);
            return true;
        }
        catch { return false; }
    }

    private void ShowWin32Balloon(string title, string body)
    {
        if (!_trayAdded || _hwnd == IntPtr.Zero) return;
        var nid = new NOTIFYICONDATAW
        {
            cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
            hWnd = _hwnd,
            uID = TrayIconUid,
            uFlags = 0x10 /* NIF_INFO */,
            szInfoTitle = title.Length > 63 ? title[..63] : title,
            szInfo = body.Length > 255 ? body[..255] : body,
            dwInfoFlags = 0x04 /* NIIF_USER */ | 0x10 /* NIIF_NOSOUND */
        };
        Shell_NotifyIconW(0x01 /* NIM_MODIFY */, ref nid);
    }

    public static void SetStartWithWindows(bool enable)
    {
        if (IsSandbox) return;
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

    private sealed class ThemedMenuRenderer : ToolStripProfessionalRenderer
    {
        private static readonly bool Light = SystemUsesLightTheme();
        public ThemedMenuRenderer() : base(new ThemedColorTable(Light)) { }
        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            e.TextColor = Light ? System.Drawing.Color.FromArgb(24, 24, 28) : System.Drawing.Color.FromArgb(244, 244, 248);
            base.OnRenderItemText(e);
        }
    }

    private sealed class ThemedColorTable(bool light) : ProfessionalColorTable
    {
        private readonly System.Drawing.Color _bg = light ? System.Drawing.Color.FromArgb(246, 246, 250) : System.Drawing.Color.FromArgb(24, 24, 29);
        private readonly System.Drawing.Color _hi = light ? System.Drawing.Color.FromArgb(228, 228, 236) : System.Drawing.Color.FromArgb(46, 46, 56);
        private readonly System.Drawing.Color _bd = light ? System.Drawing.Color.FromArgb(210, 210, 220) : System.Drawing.Color.FromArgb(52, 52, 62);
        public override System.Drawing.Color ToolStripDropDownBackground => _bg;
        public override System.Drawing.Color ImageMarginGradientBegin => _bg;
        public override System.Drawing.Color ImageMarginGradientMiddle => _bg;
        public override System.Drawing.Color ImageMarginGradientEnd => _bg;
        public override System.Drawing.Color MenuItemSelected => _hi;
        public override System.Drawing.Color MenuItemSelectedGradientBegin => _hi;
        public override System.Drawing.Color MenuItemSelectedGradientEnd => _hi;
        public override System.Drawing.Color MenuItemBorder => _bd;
        public override System.Drawing.Color MenuBorder => _bd;
        public override System.Drawing.Color SeparatorDark => _bd;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NOTIFYICONDATAW
    {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public uint uFlags;
        public uint uCallbackMessage;
        public IntPtr hIcon;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string szTip;
        public uint dwState;
        public uint dwStateMask;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string szInfo;
        public uint uTimeoutOrVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)] public string szInfoTitle;
        public uint dwInfoFlags;
        public Guid guidItem;
        public IntPtr hBalloonIcon;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct RECT { public int left, top, right, bottom; }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern bool Shell_NotifyIconW(uint dwMessage, ref NOTIFYICONDATAW lpData);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern int SetCurrentProcessExplicitAppUserModelID(string AppID);

    [DllImport("shell32.dll")]
    private static extern int SHQueryUserNotificationState(out int pquns);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern uint RegisterWindowMessage(string lpString);

    [DllImport("user32.dll")]
    private static extern bool ChangeWindowMessageFilterEx(IntPtr hwnd, uint message, uint action, IntPtr pChangeFilterStruct);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern IntPtr GetWindow(IntPtr hWnd, uint uCmd);

    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("dwmapi.dll")]
    private static extern int DwmGetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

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
        _smtcCoverCts?.Cancel();
        RemoveTrayIcon();
        _trayMenu?.Dispose();
        _monoTrayIcon?.Dispose();
        if (_monoHicon != IntPtr.Zero) { DestroyIcon(_monoHicon); _monoHicon = IntPtr.Zero; }
        _smtcDummyPlayer?.Dispose();
    }
}
