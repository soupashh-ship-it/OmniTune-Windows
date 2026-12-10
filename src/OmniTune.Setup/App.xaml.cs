using System;
using System.IO;
using System.Threading;
using System.Windows;

namespace OmniTune.Setup;

public partial class App : Application
{
    private const int MsiExitOk = 0;
    private const int MsiExitFailure = 1;
    private const int MsiExitInvalidParameter = 87;
    private const int MsiExitUserCancel = 1602;
    private const int MsiExitAlreadyRunning = 1618;

    private Mutex? _setupMutex;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        if (!SetupArgs.TryParse(e.Args, out var args, out var argErr))
        {
            MessageBox.Show($"Invalid setup argument: {argErr}", "OmniTune Setup", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(MsiExitInvalidParameter);
            return;
        }

        SetupI18n.Init(args.Lang);
        SetupTheme.Refresh();

        if (args.Help)
        {
            MessageBox.Show(
                "OmniTune Setup\n\n" +
                "  /S, /SILENT       Silent install or uninstall\n" +
                "  /D=<folder>       Install folder (last argument)\n" +
                "  --lang=<code>     Override setup UI language\n" +
                "  /DESKTOP          Create Desktop shortcut\n" +
                "  /NOSTARTMENU      Skip Start Menu shortcut\n" +
                "  /AUTOSTART        Start OmniTune with Windows\n" +
                "  /LAUNCH           Launch OmniTune after silent install\n" +
                "  /UNINSTALL        Uninstall existing OmniTune\n" +
                "  /REMOVEDATA       Also delete settings and cache on /UNINSTALL\n",
                "OmniTune Setup", MessageBoxButton.OK, MessageBoxImage.Information);
            Shutdown(MsiExitOk);
            return;
        }

        string exePath = Environment.ProcessPath ?? "";
        bool hasPayload = PayloadReader.TryReadInfo(exePath, out var payload, out var payloadErr);

        if (!string.IsNullOrEmpty(args.ScreenshotDir))
        {
            var demoPayload = payload ?? new PayloadInfo("0.2.0", 224_000_000, new byte[32], 0, 0);
            var w = new SetupWindow(args, demoPayload, "", isScreenshotMode: true);
            w.CaptureAllScreenshots(args.ScreenshotDir);
            Shutdown(MsiExitOk);
            return;
        }

        _setupMutex = new Mutex(true, @"Local\OmniTune.Setup", out bool isFirst);
        if (!isFirst)
        {
            if (!args.Silent)
            {
                MessageBox.Show(
                    SetupI18n.Tr("Another OmniTune Setup instance is already running."),
                    "OmniTune Setup", MessageBoxButton.OK, MessageBoxImage.Information);
            }
            Shutdown(MsiExitAlreadyRunning);
            return;
        }

        if (args.Silent)
        {
            if (!args.Uninstall && !hasPayload)
            {
                Shutdown(MsiExitFailure);
                return;
            }
            var existing = SetupEngine.Detect();
            var info = payload ?? new PayloadInfo("0.2.0", 0, new byte[32], 0, 0);
            var plan = new SetupPlan
            {
                Action = args.Uninstall ? SetupAction.Uninstall : SetupEngine.ActionFor(existing, info.Version),
                Dir = args.Uninstall ? existing.Dir : (!string.IsNullOrEmpty(args.Dir) ? SetupEngine.NormalizeFolderChoice(args.Dir) : (existing.Installed ? existing.Dir : SetupEngine.DefaultFolder)),
                StartMenu = existing.Installed ? existing.StartMenu : !args.NoStartMenu,
                Desktop = args.Desktop || (!existing.Installed),
                Autostart = args.Autostart || existing.Autostart,
                RemoveData = args.RemoveData
            };
            var res = SetupEngine.Run(plan, exePath, info, (_, _) => { });
            if (res.Ok && args.Launch && !args.Uninstall && !string.IsNullOrEmpty(res.ExePath))
                SetupEngine.LaunchApp(res.ExePath);
            Shutdown(res.Ok ? MsiExitOk : MsiExitFailure);
            return;
        }

        var win = new SetupWindow(args, payload, payloadErr, isScreenshotMode: false);
        MainWindow = win;
        win.Closed += (_, _) =>
        {
            Environment.ExitCode = win.ExitCode;
        };
        win.Show();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        try { _setupMutex?.ReleaseMutex(); } catch { }
        _setupMutex?.Dispose();
        if (MainWindow is SetupWindow sw && e.ApplicationExitCode == 0)
            e.ApplicationExitCode = sw.ExitCode;
        base.OnExit(e);
    }
}
