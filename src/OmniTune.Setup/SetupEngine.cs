using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Text.Json;
using System.Threading;
using Microsoft.Win32;

namespace OmniTune.Setup;

public enum SetupAction { Install, Update, Repair, Downgrade, Uninstall }

public enum SetupStep { Verify, Close, Unpack, Copy, Register, Remove, Done }

public sealed class ExistingInstall
{
    public bool Installed { get; set; }
    public bool ExeMissing { get; set; }
    public string Dir { get; set; } = SetupEngine.DefaultFolder;
    public string ExePath { get; set; } = "";
    public string Version { get; set; } = "";
    public bool StartMenu { get; set; }
    public bool Desktop { get; set; }
    public bool Autostart { get; set; }
    public List<Process> Running { get; set; } = [];
}

public sealed class SetupPlan
{
    public SetupAction Action { get; set; } = SetupAction.Install;
    public string Dir { get; set; } = SetupEngine.DefaultFolder;
    public bool StartMenu { get; set; } = true;
    public bool Desktop { get; set; } = true;
    public bool Autostart { get; set; }
    public bool RemoveData { get; set; }
}

public sealed class SetupResult
{
    public bool Ok { get; set; }
    public string ExePath { get; set; } = "";
    public string Error { get; set; } = "";
    public bool StillRunning { get; set; }
    public bool DataKept { get; set; }
}

public static class SetupEngine
{
    public const string AppUserModelId = "OmniTune.Desktop";
    public const string UninstallSubKey = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\OmniTune";
    public const string RunSubKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
    public const string MutexName = "OmniTune.SingleInstance.Mutex";

    public static string DefaultFolder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "OmniTune");

    public static string UserDataDir =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OmniTune");

    public static string StartMenuShortcut =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
            "Microsoft", "Windows", "Start Menu", "Programs", "OmniTune.lnk");

    public static string DesktopShortcut =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "OmniTune.lnk");

    public static string NormalizeFolderChoice(string picked)
    {
        var p = Path.GetFullPath(picked).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        var leaf = Path.GetFileName(p);
        if (!string.Equals(leaf, "OmniTune", StringComparison.OrdinalIgnoreCase))
            p = Path.Combine(p, "OmniTune");
        return p;
    }

    public static bool IsFolderWritable(string dir)
    {
        try
        {
            var probeBase = NearestExistingParent(dir);
            if (string.IsNullOrEmpty(probeBase)) return false;
            var probe = Path.Combine(probeBase, $".omnitune-setup-{Environment.ProcessId}.tmp");
            using (File.Create(probe, 1, FileOptions.DeleteOnClose)) { }
            return true;
        }
        catch { return false; }
    }

    public static long GetFreeBytes(string dir)
    {
        try
        {
            var probeBase = NearestExistingParent(dir);
            if (string.IsNullOrEmpty(probeBase)) return -1;
            var root = Path.GetPathRoot(probeBase);
            if (string.IsNullOrEmpty(root)) return -1;
            var di = new DriveInfo(root);
            return di.IsReady ? di.AvailableFreeSpace : -1;
        }
        catch { return -1; }
    }

    private static string NearestExistingParent(string dir)
    {
        try
        {
            var cur = Path.GetFullPath(dir);
            while (!string.IsNullOrEmpty(cur) && !Directory.Exists(cur))
            {
                var parent = Path.GetDirectoryName(cur);
                if (string.IsNullOrEmpty(parent) || parent == cur) return "";
                cur = parent;
            }
            return Directory.Exists(cur) ? cur : "";
        }
        catch { return ""; }
    }

    public static ExistingInstall Detect()
    {
        var e = new ExistingInstall { Dir = DefaultFolder };
        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(UninstallSubKey);
            if (k != null)
            {
                var loc = k.GetValue("InstallLocation") as string;
                if (!string.IsNullOrWhiteSpace(loc))
                {
                    e.Installed = true;
                    e.Dir = loc;
                }
            }
        }
        catch { }

        e.ExePath = Path.Combine(e.Dir, "OmniTune.exe");
        if (e.Installed)
        {
            e.ExeMissing = !File.Exists(e.ExePath);
            if (!e.ExeMissing)
            {
                try
                {
                    var vi = FileVersionInfo.GetVersionInfo(e.ExePath);
                    e.Version = NormalizeVersion(vi.ProductVersion ?? vi.FileVersion ?? "");
                }
                catch { }
            }
            e.StartMenu = File.Exists(StartMenuShortcut);
            e.Desktop = File.Exists(DesktopShortcut);
        }

        try
        {
            using var run = Registry.CurrentUser.OpenSubKey(RunSubKey);
            e.Autostart = run?.GetValue("OmniTune") != null;
        }
        catch { }

        try
        {
            var running = new List<Process>();
            var normDir = !string.IsNullOrEmpty(e.Dir) ? Path.GetFullPath(e.Dir).TrimEnd(Path.DirectorySeparatorChar) : "";
            foreach (var proc in Process.GetProcessesByName("OmniTune"))
            {
                try
                {
                    var pPath = proc.MainModule?.FileName;
                    if (!string.IsNullOrEmpty(pPath) && !string.IsNullOrEmpty(normDir) &&
                        !pPath.StartsWith(normDir + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) &&
                        !PathsEqual(pPath, e.ExePath))
                    {
                        // Leave unrelated portable instances untouched!
                        proc.Dispose();
                        continue;
                    }
                    running.Add(proc);
                }
                catch { running.Add(proc); }
            }
            e.Running = running;
        }
        catch { }

        return e;
    }

    public static SetupAction ActionFor(ExistingInstall e, string setupVersion)
    {
        if (!e.Installed) return SetupAction.Install;
        if (e.ExeMissing || string.IsNullOrEmpty(e.Version)) return SetupAction.Repair;
        int cmp = CompareVersions(e.Version, setupVersion);
        return cmp < 0 ? SetupAction.Update : cmp == 0 ? SetupAction.Repair : SetupAction.Downgrade;
    }

    public static string NormalizeVersion(string tag)
    {
        var s = (tag ?? "").Trim().TrimStart('v', 'V');
        int plus = s.IndexOf('+');
        if (plus >= 0) s = s[..plus];
        var main = s.Split('-')[0];
        var parts = main.Split('.');
        if (parts.Length >= 3 && int.TryParse(parts[0], out int maj) && int.TryParse(parts[1], out int min) && int.TryParse(parts[2], out int pat))
            return $"{maj}.{min}.{pat}";
        if (parts.Length == 2 && int.TryParse(parts[0], out maj) && int.TryParse(parts[1], out min))
            return $"{maj}.{min}.0";
        return s;
    }

    public static int CompareVersions(string a, string b)
    {
        static (int, int, int) Parse(string v)
        {
            var p = NormalizeVersion(v).Split('.');
            int maj = p.Length > 0 && int.TryParse(p[0], out var x) ? x : 0;
            int min = p.Length > 1 && int.TryParse(p[1], out var y) ? y : 0;
            int pat = p.Length > 2 && int.TryParse(p[2], out var z) ? z : 0;
            return (maj, min, pat);
        }
        var pa = Parse(a);
        var pb = Parse(b);
        return pa.CompareTo(pb);
    }

    public static SetupResult Run(SetupPlan plan, string setupExePath, PayloadInfo payload, Action<SetupStep, double> progress)
    {
        var res = new SetupResult();
        string staging = Path.Combine(Path.GetTempPath(), $"OmniTuneSetup-{Environment.ProcessId}-{Environment.TickCount64}");

        try
        {
            if (plan.Action == SetupAction.Uninstall)
            {
                var now = Detect();
                if (!now.Installed)
                {
                    RemoveRegistrationAndShortcuts();
                    res.Ok = true;
                    progress(SetupStep.Done, 1.0);
                    return res;
                }

                if (now.Running.Count > 0)
                {
                    progress(SetupStep.Close, 0.05);
                    if (!CloseInstances(now.Running))
                    {
                        res.StillRunning = true;
                        throw new InvalidOperationException("Could not close running OmniTune. Please close the app and try again.");
                    }
                    WaitForMutexRelease(3000);
                }

                progress(SetupStep.Remove, 0.45);
                RemoveRegistrationAndShortcuts();
                bool removeData = plan.RemoveData;
                if (removeData && IsMutexHeld())
                {
                    removeData = false;
                    res.DataKept = true;
                }

                TryDeleteOwnFilesSafe(now.Dir);
                if (removeData) TryDeleteDirectory(UserDataDir);

                res.Ok = true;
                progress(SetupStep.Done, 1.0);
                return res;
            }

            // Install / Update / Repair / Downgrade
            progress(SetupStep.Verify, 0.02);
            var before = Detect();
            if (before.Running.Count > 0)
            {
                progress(SetupStep.Close, 0.08);
                if (!CloseInstances(before.Running))
                {
                    res.StillRunning = true;
                }
                else
                {
                    WaitForMutexRelease(4000);
                }
            }

            PayloadReader.VerifyAndUnpack(
                setupExePath,
                payload,
                staging,
                f => progress(SetupStep.Verify, 0.02 + 0.14 * f),
                f => progress(SetupStep.Unpack, 0.16 + 0.56 * f));

            string stagedExe = Path.Combine(staging, "OmniTune.exe");
            if (!File.Exists(stagedExe))
                throw new FileNotFoundException("OmniTune.exe missing inside setup package.");

            progress(SetupStep.Copy, 0.76);
            string targetDir = string.IsNullOrWhiteSpace(plan.Dir) ? DefaultFolder : plan.Dir;
            Directory.CreateDirectory(targetDir);

            // Replace executable safely even if still locked by renaming away first
            string destExe = Path.Combine(targetDir, "OmniTune.exe");
            if (File.Exists(destExe))
            {
                try { File.Delete(destExe); }
                catch
                {
                    string oldExe = Path.Combine(targetDir, $"OmniTune.old-{Environment.TickCount64}.exe");
                    File.Move(destExe, oldExe, overwrite: true);
                    ScheduleDeleteAfterExit(oldExe);
                }
            }

            CopyDirectory(staging, targetDir);

            // Clean up obsolete install dir safely (owned payload files only) if the user moved locations
            if (before.Installed && !PathsEqual(before.Dir, targetDir))
            {
                TryDeleteOwnFilesSafe(before.Dir);
            }

            progress(SetupStep.Register, 0.90);
            res.ExePath = destExe;

            if (plan.StartMenu)
                CreateShortcutWithAumid(StartMenuShortcut, destExe, "OmniTune Music Player");
            else if (File.Exists(StartMenuShortcut) && ShortcutPointsAt(StartMenuShortcut, before.ExePath, destExe))
                try { File.Delete(StartMenuShortcut); } catch { }

            if (plan.Desktop)
                CreateShortcutWithAumid(DesktopShortcut, destExe, "OmniTune Music Player");
            else if (File.Exists(DesktopShortcut) && ShortcutPointsAt(DesktopShortcut, before.ExePath, destExe))
                try { File.Delete(DesktopShortcut); } catch { }

            SetAutostart(plan.Autostart, destExe);
            WriteUninstallRegistration(destExe, payload.Version);

            res.Ok = true;
            progress(SetupStep.Done, 1.0);
            return res;
        }
        catch (Exception ex)
        {
            res.Ok = false;
            res.Error = ex.Message;
            return res;
        }
        finally
        {
            try { if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true); } catch { }
        }
    }

    public static void LaunchApp(string exePath, string args = "")
    {
        if (string.IsNullOrEmpty(exePath) || !File.Exists(exePath)) return;
        Process.Start(new ProcessStartInfo(exePath, args)
        {
            UseShellExecute = true,
            WorkingDirectory = Path.GetDirectoryName(exePath) ?? ""
        });
    }

    [DllImport("user32.dll")]
    private static extern bool PostMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

    private static bool CloseInstances(List<Process> procs)
    {
        bool allGone = true;
        foreach (var p in procs)
        {
            try
            {
                if (p.HasExited) continue;
                if (p.MainWindowHandle != IntPtr.Zero)
                    PostMessage(p.MainWindowHandle, 0x0012 /* WM_QUIT */, IntPtr.Zero, IntPtr.Zero);
                p.CloseMainWindow();
                if (!p.WaitForExit(3000))
                {
                    p.Kill(entireProcessTree: true);
                    if (!p.WaitForExit(2500)) allGone = false;
                }
            }
            catch { allGone = false; }
            finally { p.Dispose(); }
        }
        return allGone;
    }

    private static bool IsOwnFile(string rootDir, string fullPath)
    {
        var rel = Path.GetRelativePath(rootDir, fullPath).Replace('/', '\\');
        if (rel.StartsWith("assets\\", StringComparison.OrdinalIgnoreCase)) return true;
        var name = Path.GetFileName(rel);
        if (name.Equals("OmniTune.exe", StringComparison.OrdinalIgnoreCase) ||
            name.StartsWith("OmniTune.old-", StringComparison.OrdinalIgnoreCase) ||
            name.Equals("OmniTuneSetup.exe", StringComparison.OrdinalIgnoreCase))
            return true;
        var ext = Path.GetExtension(name);
        return ext.Equals(".dll", StringComparison.OrdinalIgnoreCase) ||
               ext.Equals(".pdb", StringComparison.OrdinalIgnoreCase) ||
               ext.Equals(".json", StringComparison.OrdinalIgnoreCase);
    }

    private static void TryDeleteOwnFilesSafe(string dir)
    {
        if (!Directory.Exists(dir)) return;
        try
        {
            foreach (var f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories))
            {
                if (!IsOwnFile(dir, f)) continue;
                try { File.Delete(f); }
                catch { ScheduleDeleteAfterExit(f); }
            }
            foreach (var sub in Directory.GetDirectories(dir, "*", SearchOption.AllDirectories)
                         .OrderByDescending(s => s.Length))
            {
                try
                {
                    if (!Directory.EnumerateFileSystemEntries(sub).Any())
                        Directory.Delete(sub, false);
                }
                catch { }
            }
            if (!Directory.EnumerateFileSystemEntries(dir).Any())
                Directory.Delete(dir, false);
        }
        catch { }
    }

    private static bool ShortcutPointsAt(string lnkPath, params string[] expectedExePaths)
    {
        try
        {
            if (!File.Exists(lnkPath)) return false;
            var link = (IShellLinkW)new CShellLink();
            ((IPersistFile)link).Load(lnkPath, 0);
            var sb = new StringBuilder(1024);
            link.GetPath(sb, sb.Capacity, IntPtr.Zero, 0);
            var target = sb.ToString();
            if (string.IsNullOrWhiteSpace(target)) return false;
            foreach (var exp in expectedExePaths)
            {
                if (!string.IsNullOrWhiteSpace(exp) && PathsEqual(target, exp)) return true;
            }
            return false;
        }
        catch { return false; }
    }

    private static bool IsMutexHeld()
    {
        try
        {
            if (Mutex.TryOpenExisting(MutexName, out var m)) { m.Dispose(); return true; }
            return false;
        }
        catch { return false; }
    }

    private static void WaitForMutexRelease(int ms)
    {
        var sw = Stopwatch.StartNew();
        while (sw.ElapsedMilliseconds < ms && IsMutexHeld()) Thread.Sleep(100);
    }

    private static bool PathsEqual(string a, string b) =>
        string.Equals(
            Path.GetFullPath(a).TrimEnd(Path.DirectorySeparatorChar),
            Path.GetFullPath(b).TrimEnd(Path.DirectorySeparatorChar),
            StringComparison.OrdinalIgnoreCase);

    private static void CopyDirectory(string src, string dst)
    {
        Directory.CreateDirectory(dst);
        foreach (var file in Directory.GetFiles(src))
        {
            string name = Path.GetFileName(file);
            if (name.Equals("README.txt", StringComparison.OrdinalIgnoreCase)) continue;
            File.Copy(file, Path.Combine(dst, name), overwrite: true);
        }
        foreach (var dir in Directory.GetDirectories(src))
            CopyDirectory(dir, Path.Combine(dst, Path.GetFileName(dir)));
    }

    private static void TryDeleteDirectory(string dir)
    {
        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch
        {
            ScheduleDeleteAfterExit(dir);
        }
    }

    private static void ScheduleDeleteAfterExit(string path)
    {
        try
        {
            var psi = new ProcessStartInfo("cmd.exe")
            {
                CreateNoWindow = true,
                UseShellExecute = false
            };
            psi.Environment["OT_DEL"] = path;
            bool isDir = Directory.Exists(path);
            // Retry loop (60x) so locked handles release cleanly after process exit
            psi.Arguments = isDir
                ? "/v:on /c for /l %i in (1,1,60) do (if not exist \"!OT_DEL!\" exit /b 0 & rmdir \"!OT_DEL!\" >nul 2>&1 & if not exist \"!OT_DEL!\" exit /b 0 & ping -n 1 -w 150 127.0.0.1 >nul)"
                : "/v:on /c for /l %i in (1,1,60) do (if not exist \"!OT_DEL!\" exit /b 0 & del /f /q \"!OT_DEL!\" >nul 2>&1 & if not exist \"!OT_DEL!\" exit /b 0 & ping -n 1 -w 150 127.0.0.1 >nul)";
            Process.Start(psi);
        }
        catch { }
    }

    private static void RemoveRegistrationAndShortcuts()
    {
        var cur = Detect();
        try { Registry.CurrentUser.DeleteSubKeyTree(UninstallSubKey, false); } catch { }
        try { if (File.Exists(StartMenuShortcut) && (string.IsNullOrEmpty(cur.ExePath) || ShortcutPointsAt(StartMenuShortcut, cur.ExePath))) File.Delete(StartMenuShortcut); } catch { }
        try { if (File.Exists(DesktopShortcut) && (string.IsNullOrEmpty(cur.ExePath) || ShortcutPointsAt(DesktopShortcut, cur.ExePath))) File.Delete(DesktopShortcut); } catch { }
        try
        {
            using var run = Registry.CurrentUser.OpenSubKey(RunSubKey, writable: true);
            run?.DeleteValue("OmniTune", false);
        }
        catch { }
    }

    private static void SetAutostart(bool enabled, string exePath)
    {
        try
        {
            using var run = Registry.CurrentUser.CreateSubKey(RunSubKey, writable: true);
            if (run == null) return;
            if (enabled) run.SetValue("OmniTune", $"\"{exePath}\" --autostart");
            else run.DeleteValue("OmniTune", false);
        }
        catch { }
    }

    private static void WriteUninstallRegistration(string exePath, string version)
    {
        try
        {
            using var key = Registry.CurrentUser.CreateSubKey(UninstallSubKey, writable: true);
            if (key == null) return;
            string dir = Path.GetDirectoryName(exePath)!;
            long sizeKb = Directory.Exists(dir)
                ? new DirectoryInfo(dir).EnumerateFiles("*", SearchOption.AllDirectories).Sum(f => f.Length) / 1024
                : 32768;

            key.SetValue("DisplayName", "OmniTune");
            key.SetValue("DisplayVersion", version);
            key.SetValue("Publisher", "OmniTune");
            key.SetValue("DisplayIcon", $"{exePath},0");
            key.SetValue("InstallLocation", dir);
            key.SetValue("UninstallString", $"\"{exePath}\" --uninstall");
            key.SetValue("QuietUninstallString", $"\"{exePath}\" --uninstall --quiet");
            key.SetValue("EstimatedSize", (int)Math.Clamp(sizeKb, 1024, int.MaxValue), RegistryValueKind.DWord);
            key.SetValue("NoModify", 1, RegistryValueKind.DWord);
            key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        }
        catch { }
    }

    private static void CreateShortcutWithAumid(string shortcutPath, string exePath, string description)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(shortcutPath)!);
        var link = (IShellLinkW)new CShellLink();
        link.SetPath(exePath);
        link.SetWorkingDirectory(Path.GetDirectoryName(exePath) ?? "");
        link.SetDescription(description);
        link.SetIconLocation(exePath, 0);

        if (link is IPropertyStore store)
        {
            var pk = new PropertyKey(new Guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3"), 5);
            var pv = PropVariant.FromString(AppUserModelId);
            store.SetValue(ref pk, ref pv);
            store.Commit();
            pv.Clear();
        }
        ((IPersistFile)link).Save(shortcutPath, true);
    }

    [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
    private class CShellLink { }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
    private interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszFile, int cchMaxPath, IntPtr pfd, uint fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszName, int cchMaxName);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszDir, int cchMaxPath);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszArgs, int cchMaxPath);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out short pwHotkey);
        void SetHotkey(short wHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszIconPath, int cchIconPath, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, uint dwReserved);
        void Resolve(IntPtr hwnd, uint fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct PropertyKey(Guid fmtid, uint pid)
    {
        public Guid fmtid = fmtid;
        public uint pid = pid;
    }

    [StructLayout(LayoutKind.Explicit)]
    private struct PropVariant
    {
        [FieldOffset(0)] public ushort vt;
        [FieldOffset(8)] public IntPtr ptr;
        public static PropVariant FromString(string s) => new() { vt = 31, ptr = Marshal.StringToCoTaskMemUni(s) };
        public void Clear() { if (vt == 31 && ptr != IntPtr.Zero) { Marshal.FreeCoTaskMem(ptr); ptr = IntPtr.Zero; } }
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99")]
    private interface IPropertyStore
    {
        uint GetCount(out uint cProps);
        uint GetAt(uint iProp, out PropertyKey pkey);
        uint GetValue(ref PropertyKey key, out PropVariant pv);
        uint SetValue(ref PropertyKey key, ref PropVariant pv);
        uint Commit();
    }
}
