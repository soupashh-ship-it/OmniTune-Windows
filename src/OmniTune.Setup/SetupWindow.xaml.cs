using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using Microsoft.Win32;

namespace OmniTune.Setup;

public partial class SetupWindow : Window
{
    private enum PageKind { Welcome, Maintenance, Uninstall, Progress, Done, Error }

    private readonly SetupArgs _args;
    private readonly PayloadInfo? _payload;
    private readonly string _payloadError;
    private readonly bool _screenshotMode;

    private ExistingInstall _existing;
    private SetupAction _action;
    private string _installDir;
    private bool _dirOk;
    private long _freeBytes;
    private bool _startMenu = true;
    private bool _desktop = true;
    private bool _autostart;
    private bool _launchWhenDone = true;
    private bool _keepData = true;

    private SetupAction _jobAction;
    private bool _jobHadRunning;
    private SetupResult _result = new();
    private PageKind _currentPage;
    private bool _busy;

    public int ExitCode => _currentPage == PageKind.Done ? 0 : _currentPage == PageKind.Error ? 1 : 1602;

    private ITaskbarList3? _taskbar;
    private DispatcherTimer? _autoCloseTimer;

    // Live references to ProgressPage widgets
    private TextBlock? _pctNumText;
    private WavyProgressBar? _wavyBar;
    private readonly List<(StepBadge Badge, TextBlock Label, SetupStep From)> _stepRows = [];
    private SetupStep _activeStep = SetupStep.Verify;

    public SetupWindow(SetupArgs args, PayloadInfo? payload, string payloadError, bool isScreenshotMode)
    {
        InitializeComponent();
        _args = args;
        _payload = payload;
        _payloadError = payloadError;
        _screenshotMode = isScreenshotMode;

        ApplyTypography();
        ImgTitleLogo.Source = SetupTheme.LogoBitmap;

        string ver = payload?.Version ?? "0.2.0";
        long sizeBytes = payload?.UnpackedSize ?? 224_000_000;
        TxtVersionMeta.Text = $"VERSION {ver}";
        TxtSizeMeta.Text = $"WINDOWS · X64 · {FormatSize(sizeBytes)}";

        SourceInitialized += (_, _) =>
        {
            SetupTheme.ApplyWindowAttributes(this);
            ApplyWindowThemeColors();
            if (PresentationSource.FromVisual(this) is HwndSource hs)
            {
                hs.AddHook((IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled) =>
                {
                    if (msg == 0x001A /* WM_SETTINGCHANGE */)
                    {
                        var area = lParam != IntPtr.Zero ? (Marshal.PtrToStringUni(lParam) ?? "") : "";
                        if (string.IsNullOrEmpty(area) || area.Equals("ImmersiveColorSet", StringComparison.OrdinalIgnoreCase))
                        {
                            Dispatcher.InvokeAsync(() =>
                            {
                                SetupTheme.Refresh();
                                SetupTheme.ApplyWindowAttributes(this);
                                ApplyWindowThemeColors();
                                ShowPage(_currentPage, animate: false);
                            });
                        }
                    }
                    return IntPtr.Zero;
                });
            }
            try { _taskbar = (ITaskbarList3)new TaskbarListCoClass(); } catch { }
        };

        _existing = isScreenshotMode ? new ExistingInstall { Dir = SetupEngine.DefaultFolder } : SetupEngine.Detect();
        _action = SetupEngine.ActionFor(_existing, ver);
        _installDir = _existing.Installed
            ? _existing.Dir
            : (!string.IsNullOrEmpty(args.Dir) ? SetupEngine.NormalizeFolderChoice(args.Dir) : SetupEngine.DefaultFolder);
        _dirOk = isScreenshotMode || SetupEngine.IsFolderWritable(_installDir);
        _freeBytes = isScreenshotMode ? 128L << 30 : SetupEngine.GetFreeBytes(_installDir);

        _startMenu = _existing.Installed ? _existing.StartMenu : !args.NoStartMenu;
        _desktop = _existing.Installed ? _existing.Desktop : true;
        if (args.Desktop) _desktop = true;
        _autostart = _existing.Autostart || args.Autostart;

        if (!string.IsNullOrEmpty(payloadError) && !isScreenshotMode)
        {
            _jobAction = SetupAction.Install;
            ShowPage(PageKind.Error, animate: false);
        }
        else if (args.Uninstall && _existing.Installed && !isScreenshotMode)
        {
            ShowPage(PageKind.Uninstall, animate: false);
        }
        else
        {
            ShowPage(_existing.Installed ? PageKind.Maintenance : PageKind.Welcome, animate: false);
        }
    }

    private void ApplyWindowThemeColors()
    {
        Background = SetupTheme.BrushBgRight;
        Foreground = SetupTheme.BrushFgPrimary;
        LeftPanelBorder.Background = SetupTheme.BrushBgLeft;
        LeftPanelBorder.BorderBrush = SetupTheme.BrushHairSubtle;
        RightPanelGrid.Background = SetupTheme.BrushBgRight;
        TxtBrand.Foreground = SetupTheme.BrushFgPrimary;
        TxtSetupTag.Foreground = SetupTheme.BrushFgTertiary;
        TxtVersionMeta.Foreground = SetupTheme.BrushFgTertiary;
        TxtSizeMeta.Foreground = SetupTheme.BrushFgTertiary;
        DialCtrl.IsAnimating = !SetupTheme.ReduceMotion && (_currentPage is not PageKind.Done and not PageKind.Error);
    }

    private void ApplyTypography()
    {
        FontFamily = SetupTheme.FontDisplay;
        TxtBrand.FontFamily = SetupTheme.FontDisplay;
        TxtSetupTag.FontFamily = SetupTheme.FontMono;
        TxtVersionMeta.FontFamily = SetupTheme.FontMono;
        TxtSizeMeta.FontFamily = SetupTheme.FontMono;
    }

    private static string FormatSize(long bytes)
    {
        double mb = bytes / 1048576.0;
        return mb < 1024.0 ? $"{mb:0.0} MB" : $"{mb / 1024.0:0.0} GB";
    }

    private static string FitPath(string path, double maxChars = 40)
    {
        if (path.Length <= maxChars) return path;
        var parts = path.Split('\\');
        if (parts.Length < 3) return path;
        for (int drop = 1; drop + 1 < parts.Length; drop++)
        {
            var candidate = parts[0] + "\\…\\" + string.Join("\\", parts[(1 + drop)..]);
            if (candidate.Length <= maxChars || drop + 2 == parts.Length) return candidate;
        }
        return path;
    }

    private void OnMinimizeClick(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;

    private void OnCloseClick(object sender, RoutedEventArgs e)
    {
        if (!_busy) Close();
    }

    private void OnWindowPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (_busy) return;
        if (e.Key == Key.Escape)
        {
            if (_currentPage == PageKind.Uninstall) ShowPage(PageKind.Maintenance);
            else Close();
            e.Handled = true;
        }
    }

    private void ShowPage(PageKind kind, bool animate = true)
    {
        _currentPage = kind;
        _busy = kind == PageKind.Progress;
        BtnClose.IsEnabled = !_busy;

        UIElement view = kind switch
        {
            PageKind.Welcome or PageKind.Maintenance => BuildWelcomePage(),
            PageKind.Uninstall => BuildUninstallPage(),
            PageKind.Progress => BuildProgressPage(),
            PageKind.Done => BuildDonePage(isError: false),
            PageKind.Error => BuildDonePage(isError: true),
            _ => new Grid()
        };

        if (kind == PageKind.Progress)
        {
            DialCtrl.SetProgressMode(_jobAction == SetupAction.Uninstall);
        }
        else if (kind == PageKind.Done)
        {
            DialCtrl.SetCompleteMode(error: false, showFullDial: _jobAction != SetupAction.Uninstall);
        }
        else if (kind == PageKind.Error)
        {
            DialCtrl.SetCompleteMode(error: true, showFullDial: false);
        }
        else
        {
            DialCtrl.SetIdleMode();
        }

        if (animate && !SetupTheme.ReduceMotion)
        {
            var tt = new TranslateTransform(18, 0);
            view.RenderTransform = tt;
            view.Opacity = 0;
            PageHost.Content = view;

            var ease = new CubicEase { EasingMode = EasingMode.EaseOut };
            tt.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(18, 0, TimeSpan.FromMilliseconds(220)) { EasingFunction = ease });
            view.BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(200)) { EasingFunction = ease });
        }
        else
        {
            PageHost.Content = view;
        }
        DialCtrl.IsAnimating = !SetupTheme.ReduceMotion && (kind is not PageKind.Done and not PageKind.Error);
        if (_wavyBar != null) _wavyBar.IsAnimating = !SetupTheme.ReduceMotion;
    }

    private static TextBlock MonoEyebrow(string text, Brush? fg = null) => new()
    {
        Text = text.ToUpperInvariant(),
        FontFamily = SetupTheme.FontMono,
        FontSize = 11,
        FontWeight = FontWeights.Medium,
        Foreground = fg ?? SetupTheme.BrushAccent,
        Margin = new Thickness(0, 0, 0, 10)
    };

    private static StackPanel HeroTitle(string line1, string line2, double size = 38)
    {
        var sp = new StackPanel { Margin = new Thickness(0, 0, 0, 14) };
        sp.Children.Add(new TextBlock
        {
            Text = line1,
            FontFamily = SetupTheme.FontDisplay,
            FontSize = size,
            FontWeight = FontWeights.Bold,
            Foreground = SetupTheme.BrushFgPrimary,
            LineHeight = size * 1.12
        });
        if (!string.IsNullOrEmpty(line2))
        {
            sp.Children.Add(new TextBlock
            {
                Text = line2,
                FontFamily = SetupTheme.FontDisplay,
                FontSize = size,
                FontWeight = FontWeights.Light,
                Foreground = SetupTheme.BrushFgPrimary,
                LineHeight = size * 1.12
            });
        }
        return sp;
    }

    private static Border FolderBox(string path, bool isError, int maxChars = 42)
    {
        var bd = new Border
        {
            Height = 40,
            Background = SetupTheme.BrushBgSunken,
            BorderBrush = isError ? SetupTheme.BrushError : SetupTheme.BrushHairControl,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12, 0, 12, 0)
        };
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var icon = new System.Windows.Shapes.Path
        {
            Data = Geometry.Parse("M 1,2.5 A 1,1 0 0 1 2,1.5 L 5.8,1.5 L 7.2,3.2 L 13,3.2 A 1,1 0 0 1 14,4.2 L 14,11.5 A 1,1 0 0 1 13,12.5 L 2,12.5 A 1,1 0 0 1 1,11.5 Z"),
            Stroke = isError ? SetupTheme.BrushError : SetupTheme.BrushFgTertiary,
            StrokeThickness = 1.2,
            Width = 16,
            Height = 14,
            Stretch = Stretch.Uniform,
            Margin = new Thickness(0, 0, 10, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        Grid.SetColumn(icon, 0);
        grid.Children.Add(icon);

        var tb = new TextBlock
        {
            Text = FitPath(path, maxChars),
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 13,
            Foreground = SetupTheme.BrushFgPrimary,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        Grid.SetColumn(tb, 1);
        grid.Children.Add(tb);

        bd.Child = grid;
        return bd;
    }

    private UIElement BuildWelcomePage()
    {
        bool fresh = !_existing.Installed;
        string setupV = _payload?.Version ?? "0.2.0";
        string installedV = _existing.Version;

        var (eyebrow, h1, h2, sub) = _action switch
        {
            SetupAction.Update => (
                "UPDATE",
                "New version",
                "ready.",
                $"Installed version is {installedV}; this setup installs {setupV}. Your settings, library, and queue stay intact."),
            SetupAction.Repair => (
                "INSTALLED",
                "OmniTune is",
                "already installed.",
                _existing.ExeMissing
                    ? "Registration exists, but application files are missing. Repairing restores the files and shortcuts."
                    : $"OmniTune {setupV} is installed on this PC. Repairing writes the files and shortcuts again; your settings stay."),
            SetupAction.Downgrade => (
                "INSTALLED",
                "A newer version",
                "is installed.",
                $"Installed version is {installedV}; this setup is {setupV}. Installing replaces it with the older release."),
            _ => (
                "WELCOME",
                "Your music,",
                "one click away.",
                "An ad-free, lightweight, native Windows music player. Your Spotify library is here; audio streams from YouTube.")
        };

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var body = new StackPanel();
        body.Children.Add(MonoEyebrow(eyebrow));
        body.Children.Add(HeroTitle(h1, h2));
        body.Children.Add(new TextBlock
        {
            Text = sub,
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 13.5,
            Foreground = SetupTheme.BrushFgSecondary,
            TextWrapping = TextWrapping.Wrap,
            LineHeight = 20,
            Margin = new Thickness(0, 0, 0, 22)
        });

        body.Children.Add(new TextBlock
        {
            Text = SetupI18n.Tr("INSTALL FOLDER").ToUpperInvariant(),
            FontFamily = SetupTheme.FontMono,
            FontSize = 10.5,
            Foreground = SetupTheme.BrushFgTertiary,
            Margin = new Thickness(0, 0, 0, 8)
        });

        var folderRow = new Grid { Margin = new Thickness(0, 0, 0, 8) };
        folderRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        folderRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var fBox = FolderBox(_installDir, !_dirOk, fresh ? 30 : 44);
        Grid.SetColumn(fBox, 0);
        folderRow.Children.Add(fBox);

        if (fresh)
        {
            var btnChange = new Button
            {
                Style = (Style)Application.Current.Resources["PillSecondary"],
                Content = IconText("M 1,2.5 A 1,1 0 0 1 2,1.5 L 5.8,1.5 L 7.2,3.2 L 13,3.2 A 1,1 0 0 1 14,4.2 L 14,11.5 A 1,1 0 0 1 13,12.5 L 2,12.5 A 1,1 0 0 1 1,11.5 Z", "Change...", false),
                Margin = new Thickness(8, 0, 0, 0)
            };
            btnChange.Click += (_, _) => PickFolder();
            Grid.SetColumn(btnChange, 1);
            folderRow.Children.Add(btnChange);
        }
        body.Children.Add(folderRow);

        // Status note below folder box
        string sizeNeeded = FormatSize(_payload?.UnpackedSize ?? 224_000_000);
        string noteText = !_dirOk
            ? "This folder requires administrator rights. Pick a user-writable folder."
            : _existing.Running.Count > 0
                ? "OmniTune is currently running; it will close cleanly before updating files."
                : _freeBytes >= 0
                    ? $"{sizeNeeded} needed · {FormatSize(_freeBytes)} free · no admin rights needed"
                    : $"{sizeNeeded} needed · no admin rights needed";
        Brush noteFg = !_dirOk ? SetupTheme.BrushError : _existing.Running.Count > 0 ? SetupTheme.BrushFgSecondary : SetupTheme.BrushFgTertiary;
        body.Children.Add(new TextBlock
        {
            Text = noteText,
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 12,
            Foreground = noteFg,
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(0, 0, 0, 14)
        });

        // 4 Option toggle rows
        var rStart = new OptionToggleRow(SetupI18n.Tr("Start menu shortcut"), null, _startMenu);
        rStart.Changed += v => _startMenu = v;
        var rDesk = new OptionToggleRow(SetupI18n.Tr("Desktop shortcut"), null, _desktop);
        rDesk.Changed += v => _desktop = v;
        var rAuto = new OptionToggleRow(SetupI18n.Tr("Start with Windows"), null, _autostart);
        rAuto.Changed += v => _autostart = v;
        var rLaunch = new OptionToggleRow(SetupI18n.Tr("Open OmniTune when done"), null, _launchWhenDone, isLast: true);
        rLaunch.Changed += v => _launchWhenDone = v;

        body.Children.Add(rStart);
        body.Children.Add(rDesk);
        body.Children.Add(rAuto);
        body.Children.Add(rLaunch);

        Grid.SetRow(body, 0);
        root.Children.Add(body);

        // Footer row
        var footer = new Grid { Height = 40 };
        if (!fresh)
        {
            var btnUninstall = new Button
            {
                Style = (Style)Application.Current.Resources["DestructiveGhostBtn"],
                Content = IconText("M 3,4 L 11,4 M 5,4 L 5,2.5 L 9,2.5 L 9,4 M 4,4 L 4.6,12.5 L 9.4,12.5 L 10,4", SetupI18n.Tr("Uninstall..."), false, SetupTheme.BrushError),
                HorizontalAlignment = HorizontalAlignment.Left,
                Margin = new Thickness(-10, 0, 0, 0)
            };
            btnUninstall.Click += (_, _) => ShowPage(PageKind.Uninstall);
            footer.Children.Add(btnUninstall);
        }

        var rightBtns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        var btnCancel = new Button { Style = (Style)Application.Current.Resources["GhostBtn"], Content = SetupI18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        btnCancel.Click += (_, _) => Close();

        string goLabel = _action switch
        {
            SetupAction.Update => SetupI18n.Tr("Update"),
            SetupAction.Repair => SetupI18n.Tr("Repair"),
            SetupAction.Downgrade => SetupI18n.Tr("Install anyway"),
            _ => SetupI18n.Tr("Install")
        };
        string goIcon = _action == SetupAction.Install
            ? "M 7,1.5 L 7,9.5 M 3.5,6.5 L 7,10 L 10.5,6.5 M 2.5,12.5 L 11.5,12.5"
            : "M 12,7 A 5,5 0 1 1 10.5,3.5 M 11,1.5 L 11,4.5 L 8,4.5";

        var btnGo = new Button
        {
            Style = (Style)Application.Current.Resources[_action == SetupAction.Downgrade ? "PillSecondary" : "PillPrimary"],
            Content = IconText(goIcon, goLabel, true, _action == SetupAction.Downgrade ? SetupTheme.BrushFgPrimary : SetupTheme.BrushOnAccent),
            IsEnabled = _dirOk
        };
        btnGo.Click += (_, _) => StartJob(_action);

        rightBtns.Children.Add(btnCancel);
        rightBtns.Children.Add(btnGo);
        footer.Children.Add(rightBtns);

        Grid.SetRow(footer, 1);
        root.Children.Add(footer);
        return root;
    }

    private UIElement BuildUninstallPage()
    {
        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var body = new StackPanel();
        body.Children.Add(MonoEyebrow("UNINSTALL", SetupTheme.BrushError));
        body.Children.Add(HeroTitle("Uninstall", "OmniTune?"));
        body.Children.Add(new TextBlock
        {
            Text = "Application files, shortcuts, and the Windows Apps registration will be removed. Downloaded music tracks are kept.",
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 13.5,
            Foreground = SetupTheme.BrushFgSecondary,
            TextWrapping = TextWrapping.Wrap,
            LineHeight = 20,
            Margin = new Thickness(0, 0, 0, 22)
        });

        body.Children.Add(new TextBlock
        {
            Text = "LOCATION",
            FontFamily = SetupTheme.FontMono,
            FontSize = 10.5,
            Foreground = SetupTheme.BrushFgTertiary,
            Margin = new Thickness(0, 0, 0, 8)
        });
        body.Children.Add(FolderBox(_existing.Dir, false));

        var rKeep = new OptionToggleRow(
            SetupI18n.Tr("Keep my settings and library"),
            SetupI18n.Tr("Your Spotify session, playlists, preferences, and audio cache stay on this PC for future reinstalls."),
            _keepData,
            isLast: true);
        rKeep.Margin = new Thickness(0, 18, 0, 0);
        rKeep.Changed += v => _keepData = v;
        body.Children.Add(rKeep);

        Grid.SetRow(body, 0);
        root.Children.Add(body);

        var footer = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Height = 40 };
        var btnBack = new Button { Style = (Style)Application.Current.Resources["GhostBtn"], Content = SetupI18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        btnBack.Click += (_, _) => ShowPage(PageKind.Maintenance);

        var btnRemove = new Button
        {
            Style = (Style)Application.Current.Resources["DestructiveSolidBtn"],
            Content = IconText("M 3,4 L 11,4 M 5,4 L 5,2.5 L 9,2.5 L 9,4 M 4,4 L 4.6,12.5 L 9.4,12.5 L 10,4", SetupI18n.Tr("Uninstall"), true, null)
        };
        btnRemove.Click += (_, _) => StartJob(SetupAction.Uninstall);

        footer.Children.Add(btnBack);
        footer.Children.Add(btnRemove);
        Grid.SetRow(footer, 1);
        root.Children.Add(footer);
        return root;
    }

    private UIElement BuildProgressPage()
    {
        bool removing = _jobAction == SetupAction.Uninstall;
        string eyebrow = removing ? "UNINSTALLING" : _jobAction == SetupAction.Update ? "UPDATING" : "INSTALLING";

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var body = new StackPanel();
        body.Children.Add(MonoEyebrow(eyebrow));

        var pctRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(-3, 2, 0, 22) };
        _pctNumText = new TextBlock
        {
            Text = "0",
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 72,
            FontWeight = FontWeights.Bold,
            Foreground = SetupTheme.BrushFgPrimary,
            LineHeight = 76
        };
        pctRow.Children.Add(_pctNumText);
        pctRow.Children.Add(new TextBlock
        {
            Text = "%",
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 38,
            FontWeight = FontWeights.Light,
            Foreground = SetupTheme.BrushFgSecondary,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(4, 0, 0, 10)
        });
        body.Children.Add(pctRow);

        _wavyBar = new WavyProgressBar { Margin = new Thickness(0, 0, 0, 30) };
        body.Children.Add(_wavyBar);

        _stepRows.Clear();
        var defs = new List<(string Text, SetupStep Step)>();
        if (removing)
        {
            if (_jobHadRunning) defs.Add(("Closing running OmniTune", SetupStep.Close));
            defs.Add(("Removing files, shortcuts, and registration", SetupStep.Remove));
        }
        else
        {
            defs.Add(("Verifying the package", SetupStep.Verify));
            if (_jobHadRunning) defs.Add(("Closing running OmniTune", SetupStep.Close));
            defs.Add(("Unpacking and placing the files", SetupStep.Unpack));
            defs.Add(("Shortcuts and Windows registration", SetupStep.Register));
        }

        foreach (var (text, step) in defs)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Height = 36 };
            var badge = new StepBadge { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 12, 0) };
            var lbl = new TextBlock
            {
                Text = text,
                FontFamily = SetupTheme.FontDisplay,
                FontSize = 14,
                Foreground = SetupTheme.BrushFgTertiary,
                VerticalAlignment = VerticalAlignment.Center
            };
            row.Children.Add(badge);
            row.Children.Add(lbl);
            body.Children.Add(row);
            _stepRows.Add((badge, lbl, step));
        }

        UpdateStepVisuals(SetupStep.Verify, 0);

        Grid.SetRow(body, 0);
        root.Children.Add(body);

        var note = new TextBlock
        {
            Text = "This takes a few seconds. Keep this window open.",
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 12,
            Foreground = SetupTheme.BrushFgTertiary,
            Height = 28,
            VerticalAlignment = VerticalAlignment.Center
        };
        Grid.SetRow(note, 1);
        root.Children.Add(note);
        return root;
    }

    private UIElement BuildDonePage(bool isError)
    {
        bool removed = _jobAction == SetupAction.Uninstall;
        string ver = _payload?.Version ?? "0.2.0";

        string eyebrow, h1, h2, sub;
        if (isError)
        {
            eyebrow = SetupI18n.Tr("FAILED");
            h1 = removed ? SetupI18n.Tr("Uninstall") : SetupI18n.Tr("Installation");
            h2 = SetupI18n.Tr("could not finish.");
            sub = !string.IsNullOrEmpty(_payloadError) ? _payloadError : (!string.IsNullOrEmpty(_result.Error) ? _result.Error : SetupI18n.Tr("An unexpected error occurred."));
        }
        else if (removed)
        {
            eyebrow = SetupI18n.Tr("COMPLETE");
            h1 = SetupI18n.Tr("Uninstalled.");
            h2 = SetupI18n.Tr("See you soon.");
            sub = _result.DataKept
                ? SetupI18n.Tr("OmniTune was removed, though settings were kept because another instance was open.")
                : _keepData
                    ? SetupI18n.Tr("Your settings, Spotify session, and library remain on this PC if you decide to reinstall.")
                    : SetupI18n.Tr("Application files, settings, and cache were removed. Downloaded tracks remain untouched.");
        }
        else
        {
            eyebrow = SetupI18n.Tr("COMPLETE");
            h1 = _jobAction == SetupAction.Update ? SetupI18n.Tr("Updated.") : SetupI18n.Tr("Ready.");
            h2 = SetupI18n.Tr("Enjoy listening.");
            sub = _jobAction == SetupAction.Update
                ? $"OmniTune v{ver}."
                : $"OmniTune v{ver} ({SetupI18n.Tr("Windows Settings > Apps")}).";
        }

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var body = new StackPanel();
        body.Children.Add(MonoEyebrow(eyebrow, isError ? SetupTheme.BrushError : SetupTheme.BrushAccent));
        body.Children.Add(HeroTitle(h1, h2));
        body.Children.Add(new TextBlock
        {
            Text = sub,
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 13.5,
            Foreground = SetupTheme.BrushFgSecondary,
            TextWrapping = TextWrapping.Wrap,
            LineHeight = 20,
            Margin = new Thickness(0, 0, 0, 24)
        });

        if (!isError && !removed)
        {
            body.Children.Add(new TextBlock
            {
                Text = "INSTALL FOLDER",
                FontFamily = SetupTheme.FontMono,
                FontSize = 10.5,
                Foreground = SetupTheme.BrushFgTertiary,
                Margin = new Thickness(0, 0, 0, 8)
            });
            string dirShown = string.IsNullOrEmpty(_result.ExePath) ? _installDir : System.IO.Path.GetDirectoryName(_result.ExePath)!;
            body.Children.Add(FolderBox(dirShown, false));
        }

        Grid.SetRow(body, 0);
        root.Children.Add(body);

        bool autoLaunch = !isError && !removed && _launchWhenDone;
        var footer = new Grid { Height = 40 };
        if (autoLaunch)
        {
            footer.Children.Add(new TextBlock
            {
                Text = "Opening OmniTune...",
                FontFamily = SetupTheme.FontDisplay,
                FontSize = 13.5,
                FontWeight = FontWeights.Medium,
                Foreground = SetupTheme.BrushFgSecondary,
                VerticalAlignment = VerticalAlignment.Center
            });
        }
        else
        {
            var right = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            if (isError)
            {
                var btnClose = new Button { Style = (Style)Application.Current.Resources["GhostBtn"], Content = "Close", Margin = new Thickness(0, 0, 8, 0) };
                btnClose.Click += (_, _) => Close();
                right.Children.Add(btnClose);

                if (string.IsNullOrEmpty(_payloadError))
                {
                    var btnRetry = new Button
                    {
                        Style = (Style)Application.Current.Resources["PillPrimary"],
                        Content = IconText("M 12,7 A 5,5 0 1 1 10.5,3.5 M 11,1.5 L 11,4.5 L 8,4.5", "Try again", true, SetupTheme.BrushOnAccent)
                    };
                    btnRetry.Click += (_, _) => ShowPage(_existing.Installed ? PageKind.Maintenance : PageKind.Welcome);
                    right.Children.Add(btnRetry);
                }
            }
            else if (removed)
            {
                var btnClose = new Button { Style = (Style)Application.Current.Resources["PillPrimary"], Content = "Close" };
                btnClose.Click += (_, _) => Close();
                right.Children.Add(btnClose);
            }
            else
            {
                var btnClose = new Button { Style = (Style)Application.Current.Resources["GhostBtn"], Content = "Close", Margin = new Thickness(0, 0, 8, 0) };
                btnClose.Click += (_, _) => Close();
                var btnOpen = new Button
                {
                    Style = (Style)Application.Current.Resources["PillPrimary"],
                    Content = IconText("M 4,2.5 L 11.5,7 L 4,11.5 Z", "Open OmniTune", true, SetupTheme.BrushOnAccent)
                };
                btnOpen.Click += (_, _) =>
                {
                    if (!_screenshotMode && !string.IsNullOrEmpty(_result.ExePath))
                        SetupEngine.LaunchApp(_result.ExePath);
                    Close();
                };
                right.Children.Add(btnClose);
                right.Children.Add(btnOpen);
            }
            footer.Children.Add(right);
        }

        Grid.SetRow(footer, 1);
        root.Children.Add(footer);
        return root;
    }

    private static StackPanel IconText(string svgPath, string text, bool fillOrStroke, Brush? overrideBrush = null)
    {
        var sp = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        var path = new System.Windows.Shapes.Path
        {
            Data = Geometry.Parse(svgPath),
            Width = 14,
            Height = 14,
            Stretch = Stretch.Uniform,
            Margin = new Thickness(0, 0, 8, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        if (overrideBrush != null)
        {
            if (fillOrStroke) path.Fill = svgPath.Contains('Z') && !svgPath.Contains("A ") ? overrideBrush : Brushes.Transparent;
            if (!fillOrStroke || svgPath.Contains("A ") || !svgPath.Contains('Z'))
            {
                path.Stroke = overrideBrush;
                path.StrokeThickness = 1.4;
            }
        }
        else
        {
            path.SetBinding(Shape.StrokeProperty, new System.Windows.Data.Binding("Foreground")
            {
                RelativeSource = new System.Windows.Data.RelativeSource(System.Windows.Data.RelativeSourceMode.FindAncestor, typeof(Button), 1)
            });
            path.StrokeThickness = 1.4;
        }
        sp.Children.Add(path);
        sp.Children.Add(new TextBlock { Text = SetupI18n.Tr(text), VerticalAlignment = VerticalAlignment.Center });
        return sp;
    }

    private void PickFolder()
    {
        var dlg = new OpenFolderDialog
        {
            Title = "Choose install folder",
            InitialDirectory = Directory.Exists(_installDir) ? _installDir : SetupEngine.DefaultFolder
        };
        if (dlg.ShowDialog(this) != true) return;
        _installDir = SetupEngine.NormalizeFolderChoice(dlg.FolderName);
        _dirOk = SetupEngine.IsFolderWritable(_installDir);
        _freeBytes = SetupEngine.GetFreeBytes(_installDir);
        ShowPage(_currentPage, animate: false);
    }

    private async void StartJob(SetupAction job)
    {
        if (_busy || _screenshotMode || _payload == null) return;
        _jobAction = job;
        _existing = SetupEngine.Detect();
        _jobHadRunning = _existing.Running.Count > 0;
        _result = new SetupResult();
        _activeStep = job == SetupAction.Uninstall ? SetupStep.Close : SetupStep.Verify;

        ShowPage(PageKind.Progress);
        SetTaskbarProgress(0, error: false);

        var plan = new SetupPlan
        {
            Action = job,
            Dir = _installDir,
            StartMenu = _startMenu,
            Desktop = _desktop,
            Autostart = _autostart,
            RemoveData = !_keepData
        };

        string exePath = Environment.ProcessPath ?? "";
        var started = Stopwatch.StartNew();
        double lastProg = 0;

        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(33) };
        timer.Tick += (_, _) =>
        {
            if (_wavyBar != null && _pctNumText != null)
            {
                int pct = (int)Math.Floor(_wavyBar.CurrentShown * 100.0 + 0.001);
                _pctNumText.Text = Math.Clamp(pct, 0, 100).ToString();
            }
        };
        timer.Start();

        _result = await Task.Run(() => SetupEngine.Run(plan, exePath, _payload, (step, frac) =>
        {
            lastProg = Math.Max(lastProg, frac);
            Dispatcher.InvokeAsync(() =>
            {
                UpdateStepVisuals(step, lastProg);
                SetTaskbarProgress(lastProg, error: false);
            });
        }));

        // Let the user see 100% + smooth animation finish briefly
        if (_result.Ok)
        {
            UpdateStepVisuals(SetupStep.Done, 1.0);
            int minShowMs = 1100;
            if (started.ElapsedMilliseconds < minShowMs)
                await Task.Delay((int)(minShowMs - started.ElapsedMilliseconds));
        }
        timer.Stop();

        if (!_result.Ok)
        {
            SetTaskbarProgress(1.0, error: true);
            ShowPage(PageKind.Error);
            return;
        }

        SetTaskbarProgress(-1, error: false);
        ShowPage(PageKind.Done);

        if (_jobAction != SetupAction.Uninstall && _launchWhenDone && !string.IsNullOrEmpty(_result.ExePath))
        {
            SetupEngine.LaunchApp(_result.ExePath);
            _autoCloseTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(1800) };
            _autoCloseTimer.Tick += (_, _) =>
            {
                _autoCloseTimer.Stop();
                Close();
            };
            _autoCloseTimer.Start();
        }
    }

    private void UpdateStepVisuals(SetupStep step, double progress)
    {
        _activeStep = step;
        DialCtrl.SetProgress(progress);
        _wavyBar?.SetProgress(progress);

        if (_pctNumText != null && step == SetupStep.Done)
            _pctNumText.Text = "100";

        static int Rank(SetupStep s) => s switch
        {
            SetupStep.Verify => 0,
            SetupStep.Close => 1,
            SetupStep.Unpack or SetupStep.Copy => 2,
            SetupStep.Register => 3,
            SetupStep.Remove => 2,
            SetupStep.Done => 99,
            _ => 0
        };

        int curRank = Rank(step);
        int activeIdx = -1;
        for (int i = 0; i < _stepRows.Count; i++)
        {
            if (Rank(_stepRows[i].From) <= curRank) activeIdx = i;
        }
        if (step == SetupStep.Done) activeIdx = _stepRows.Count;

        for (int i = 0; i < _stepRows.Count; i++)
        {
            var (badge, lbl, _) = _stepRows[i];
            if (i < activeIdx)
            {
                badge.State = StepBadge.BadgeState.Done;
                lbl.FontWeight = FontWeights.SemiBold;
                lbl.Foreground = SetupTheme.BrushFgSecondary;
            }
            else if (i == activeIdx)
            {
                badge.State = StepBadge.BadgeState.Active;
                lbl.FontWeight = FontWeights.SemiBold;
                lbl.Foreground = SetupTheme.BrushFgPrimary;
            }
            else
            {
                badge.State = StepBadge.BadgeState.Pending;
                lbl.FontWeight = FontWeights.Normal;
                lbl.Foreground = SetupTheme.BrushFgTertiary;
            }
        }
    }

    private void SetTaskbarProgress(double frac, bool error)
    {
        if (_screenshotMode || _taskbar == null) return;
        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd == IntPtr.Zero) return;
        try
        {
            if (frac < 0) _taskbar.SetProgressState(hwnd, TBPFLAG.TBPF_NOPROGRESS);
            else
            {
                _taskbar.SetProgressState(hwnd, error ? TBPFLAG.TBPF_ERROR : TBPFLAG.TBPF_NORMAL);
                _taskbar.SetProgressValue(hwnd, (ulong)Math.Round(Math.Clamp(frac, 0, 1) * 1000), 1000);
            }
        }
        catch { }
    }

    public void CaptureAllScreenshots(string outputDir)
    {
        Directory.CreateDirectory(outputDir);
        Width = 800;
        Height = 620;
        ShowActivated = false;
        Left = -32000;
        Top = -32000;
        Show();

        void Snap(string fileName, Action setup)
        {
            setup();
            Dispatcher.Invoke(() => { }, DispatcherPriority.Render);
            UpdateLayout();
            var rtb = new RenderTargetBitmap(800, 620, 96, 96, PixelFormats.Pbgra32);
            rtb.Render(RootGrid);
            var enc = new PngBitmapEncoder();
            enc.Frames.Add(BitmapFrame.Create(rtb));
            using var fs = File.Create(System.IO.Path.Combine(outputDir, fileName));
            enc.Save(fs);
        }

        Snap("welcome.png", () =>
        {
            _existing = new ExistingInstall { Installed = false, Dir = SetupEngine.DefaultFolder };
            _action = SetupAction.Install;
            _installDir = SetupEngine.DefaultFolder;
            _dirOk = true;
            _autostart = false;
            ShowPage(PageKind.Welcome, animate: false);
            DialCtrl.SnapForScreenshot(0.0, 18.0, 0.0, false, false);
        });

        Snap("installing.png", () =>
        {
            _jobAction = SetupAction.Install;
            _jobHadRunning = false;
            ShowPage(PageKind.Progress, animate: false);
            DialCtrl.SnapForScreenshot(0.68, 132.0, 0.0, false, true);
            if (_wavyBar != null) { _wavyBar.IsAnimating = false; _wavyBar.SetProgress(0.68, snap: true); }
            if (_pctNumText != null) _pctNumText.Text = "68";
            foreach (var r in _stepRows) r.Badge.IsAnimating = false;
            UpdateStepVisuals(SetupStep.Unpack, 0.68);
        });

        Snap("installed.png", () =>
        {
            _existing = new ExistingInstall { Installed = true, Version = "0.2.0", Dir = SetupEngine.DefaultFolder, StartMenu = true, Desktop = true };
            _action = SetupAction.Repair;
            _installDir = SetupEngine.DefaultFolder;
            ShowPage(PageKind.Maintenance, animate: false);
            DialCtrl.SnapForScreenshot(0.0, 42.0, 0.0, false, false);
        });

        Snap("done.png", () =>
        {
            _jobAction = SetupAction.Install;
            _launchWhenDone = false;
            _result = new SetupResult { Ok = true, ExePath = System.IO.Path.Combine(SetupEngine.DefaultFolder, "OmniTune.exe") };
            ShowPage(PageKind.Done, animate: false);
            DialCtrl.SnapForScreenshot(1.0, 0.0, 1.0, false, false);
        });

        Close();
    }

    private enum TBPFLAG { TBPF_NOPROGRESS = 0, TBPF_NORMAL = 2, TBPF_ERROR = 4 }

    [ComImport, Guid("56FDF344-FD6D-11d0-958A-006097C9A090")]
    private class TaskbarListCoClass { }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("EA1AFB91-9E28-4B86-90E9-9E9F8A5EEFAF")]
    private interface ITaskbarList3
    {
        void HrInit();
        void AddTab(IntPtr hwnd);
        void DeleteTab(IntPtr hwnd);
        void ActivateTab(IntPtr hwnd);
        void SetActiveAlt(IntPtr hwnd);
        void MarkFullscreenWindow(IntPtr hwnd, [MarshalAs(UnmanagedType.Bool)] bool fFullscreen);
        void SetProgressValue(IntPtr hwnd, ulong ullCompleted, ulong ullTotal);
        void SetProgressState(IntPtr hwnd, TBPFLAG tbpFlags);
    }
}
