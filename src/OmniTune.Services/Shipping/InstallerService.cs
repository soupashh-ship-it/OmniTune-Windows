using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using Microsoft.Win32;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Shipping;

public static class InstallerService
{
    public const string AppUserModelId = "OmniTune.Desktop";
    public const string UninstallSubKey = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\OmniTune";

    public static string InstallDir =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "OmniTune");

    public static string InstalledExePath => Path.Combine(InstallDir, "OmniTune.exe");

    public static string StartMenuShortcutPath =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
            "Microsoft", "Windows", "Start Menu", "Programs", "OmniTune.lnk");

    public static string DesktopShortcutPath =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "OmniTune.lnk");

    public static bool IsInstalled()
    {
        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(UninstallSubKey);
            return k != null && File.Exists(InstalledExePath);
        }
        catch { return false; }
    }

    public static bool IsRunningInstalled() =>
        !string.IsNullOrEmpty(Environment.ProcessPath) &&
        string.Equals(Path.GetFullPath(Environment.ProcessPath), Path.GetFullPath(InstalledExePath), StringComparison.OrdinalIgnoreCase);

    /// <summary>
    /// Ensures a Start Menu shortcut carrying the OmniTune AppUserModelID exists so Windows SMTC media flyouts
    /// and toasts show the app name and icon rather than "Unknown app".
    /// </summary>
    public static void EnsureStartMenuShortcut(string? exePath = null)
    {
        if (!string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("OMNITUNE_DATA_DIR")))
            return;
        try
        {
            var exe = exePath ?? Environment.ProcessPath;
            if (string.IsNullOrEmpty(exe) || !File.Exists(exe)) return;
            CreateShortcutWithAumid(StartMenuShortcutPath, exe, "OmniTune Music Player");
        }
        catch (Exception ex) { AppLogger.Warn("Installer", $"Shortcut registration skipped: {ex.Message}"); }
    }

    public static void InstallPerUser(bool createDesktopShortcut = false)
    {
        var curExe = Environment.ProcessPath ?? throw new InvalidOperationException("Cannot determine running executable.");
        var curDir = Path.GetDirectoryName(curExe)!;
        Directory.CreateDirectory(InstallDir);

        if (!string.Equals(Path.GetFullPath(curDir), Path.GetFullPath(InstallDir), StringComparison.OrdinalIgnoreCase))
        {
            // Copy app files (framework-dependent or single-file dependencies alongside exe)
            foreach (var f in Directory.GetFiles(curDir))
            {
                var dest = Path.Combine(InstallDir, Path.GetFileName(f));
                File.Copy(f, dest, overwrite: true);
            }
            var assetsSrc = Path.Combine(curDir, "assets");
            if (Directory.Exists(assetsSrc))
                CopyDirectory(assetsSrc, Path.Combine(InstallDir, "assets"));
        }

        var installedExe = File.Exists(InstalledExePath) ? InstalledExePath : curExe;
        CreateShortcutWithAumid(StartMenuShortcutPath, installedExe, "OmniTune Music Player");
        if (createDesktopShortcut)
            CreateShortcutWithAumid(DesktopShortcutPath, installedExe, "OmniTune Music Player");

        WriteUninstallRegistration(installedExe);
    }

    public static void WriteUninstallRegistration(string exePath)
    {
        try
        {
            using var key = Registry.CurrentUser.CreateSubKey(UninstallSubKey, writable: true);
            if (key == null) return;
            long sizeKb = Directory.Exists(Path.GetDirectoryName(exePath)!)
                ? new DirectoryInfo(Path.GetDirectoryName(exePath)!).EnumerateFiles("*", SearchOption.AllDirectories).Sum(f => f.Length) / 1024
                : 32768;

            key.SetValue("DisplayName", "OmniTune");
            key.SetValue("DisplayVersion", UpdaterService.CurrentVersion);
            key.SetValue("Publisher", "OmniTune");
            key.SetValue("DisplayIcon", $"{exePath},0");
            key.SetValue("InstallLocation", Path.GetDirectoryName(exePath) ?? InstallDir);
            key.SetValue("UninstallString", $"\"{exePath}\" --uninstall");
            key.SetValue("QuietUninstallString", $"\"{exePath}\" --uninstall --quiet");
            key.SetValue("EstimatedSize", (int)Math.Clamp(sizeKb, 1024, int.MaxValue), RegistryValueKind.DWord);
            key.SetValue("NoModify", 1, RegistryValueKind.DWord);
            key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        }
        catch { }
    }

    public static void Uninstall(bool removeUserData = false)
    {
        try { Registry.CurrentUser.DeleteSubKeyTree(UninstallSubKey, false); } catch { }
        try { if (File.Exists(StartMenuShortcutPath)) File.Delete(StartMenuShortcutPath); } catch { }
        try { if (File.Exists(DesktopShortcutPath)) File.Delete(DesktopShortcutPath); } catch { }
        try
        {
            using var run = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run", writable: true);
            run?.DeleteValue("OmniTune", false);
        }
        catch { }

        var targets = new System.Collections.Generic.List<string>();
        if (Directory.Exists(InstallDir)) targets.Add(InstallDir);
        if (removeUserData && Directory.Exists(AppPaths.BaseDir)) targets.Add(AppPaths.BaseDir);

        if (targets.Count > 0)
        {
            try
            {
                var cmdArgs = new StringBuilder("/v:on /c ping -n 2 127.0.0.1 >nul");
                var psi = new ProcessStartInfo("cmd.exe")
                {
                    CreateNoWindow = true,
                    UseShellExecute = false
                };
                for (int i = 0; i < targets.Count; i++)
                {
                    var varName = $"OT_DEL_{i}";
                    psi.Environment[varName] = targets[i];
                    cmdArgs.Append($" & if defined {varName} rmdir /s /q \"!{varName}!\"");
                }
                psi.Arguments = cmdArgs.ToString();
                Process.Start(psi);
            }
            catch { }
        }
    }

    private static void CopyDirectory(string src, string dst)
    {
        Directory.CreateDirectory(dst);
        foreach (var file in Directory.GetFiles(src))
            File.Copy(file, Path.Combine(dst, Path.GetFileName(file)), overwrite: true);
        foreach (var dir in Directory.GetDirectories(src))
            CopyDirectory(dir, Path.Combine(dst, Path.GetFileName(dir)));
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
            var pk = new PropertyKey(new Guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3"), 5); // System.AppUserModel.ID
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

        public static PropVariant FromString(string s) => new() { vt = 31, ptr = Marshal.StringToCoTaskMemUni(s) }; // VT_LPWSTR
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
