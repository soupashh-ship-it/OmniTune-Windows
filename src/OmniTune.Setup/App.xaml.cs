using System;
using System.IO;
using System.Windows;

namespace OmniTune.Setup;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        if (!SetupArgs.TryParse(e.Args, out var args, out var argErr))
        {
            MessageBox.Show($"Invalid setup argument: {argErr}", "OmniTune Setup", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(2);
            return;
        }

        if (args.Help)
        {
            MessageBox.Show(
                "OmniTune Setup\n\n" +
                "  /S, /SILENT       Silent install or uninstall\n" +
                "  /D=<folder>       Install folder (last argument)\n" +
                "  /DESKTOP          Create Desktop shortcut\n" +
                "  /NOSTARTMENU      Skip Start Menu shortcut\n" +
                "  /AUTOSTART        Start OmniTune with Windows\n" +
                "  /LAUNCH           Launch OmniTune after silent install\n" +
                "  /UNINSTALL        Uninstall existing OmniTune\n" +
                "  /REMOVEDATA       Also delete settings and cache on /UNINSTALL\n",
                "OmniTune Setup", MessageBoxButton.OK, MessageBoxImage.Information);
            Shutdown(0);
            return;
        }

        string exePath = Environment.ProcessPath ?? "";
        bool hasPayload = PayloadReader.TryReadInfo(exePath, out var payload, out var payloadErr);

        if (!string.IsNullOrEmpty(args.ScreenshotDir))
        {
            var demoPayload = payload ?? new PayloadInfo("0.14.5", 224_000_000, new byte[32], 0, 0);
            var w = new SetupWindow(args, demoPayload, "", isScreenshotMode: true);
            w.CaptureAllScreenshots(args.ScreenshotDir);
            Shutdown(0);
            return;
        }

        if (args.Silent)
        {
            if (!args.Uninstall && !hasPayload)
            {
                Shutdown(1);
                return;
            }
            var existing = SetupEngine.Detect();
            var info = payload ?? new PayloadInfo("0.14.5", 0, new byte[32], 0, 0);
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
            Shutdown(res.Ok ? 0 : 1);
            return;
        }

        var win = new SetupWindow(args, payload, payloadErr, isScreenshotMode: false);
        MainWindow = win;
        win.Show();
    }
}
