using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;

namespace OmniTune.Core.Storage;

public static class CrashDumpService
{
    private const int MaxDumpsToKeep = 5;
    private static bool _installed;
    private static UnhandledExceptionFilterDelegate? _prevFilter;

    private delegate int UnhandledExceptionFilterDelegate(IntPtr exceptionPointers);

    private static string UnreportedMarkerPath => Path.Combine(AppPaths.CrashesDir, "unreported.txt");

    [DllImport("kernel32.dll")]
    private static extern IntPtr SetUnhandledExceptionFilter(UnhandledExceptionFilterDelegate lpTopLevelExceptionFilter);

    [DllImport("kernel32.dll")]
    private static extern uint GetCurrentThreadId();

    [DllImport("dbghelp.dll", SetLastError = true)]
    private static extern bool MiniDumpWriteDump(
        IntPtr hProcess,
        uint processId,
        IntPtr hFile,
        int dumpType,
        IntPtr exceptionParam,
        IntPtr userStreamParam,
        IntPtr callbackParam);

    [StructLayout(LayoutKind.Sequential)]
    private struct MINIDUMP_EXCEPTION_INFORMATION
    {
        public uint ThreadId;
        public IntPtr ExceptionPointers;
        [MarshalAs(UnmanagedType.Bool)]
        public bool ClientPointers;
    }

    public static void Install()
    {
        if (_installed) return;
        _installed = true;

        try { Directory.CreateDirectory(AppPaths.CrashesDir); } catch { }

        AppDomain.CurrentDomain.UnhandledException += (_, e) =>
        {
            WriteCrashArtifact("Unhandled", e.ExceptionObject as Exception);
        };

        TaskScheduler.UnobservedTaskException += (_, e) =>
        {
            AppLogger.Error("Task", "Unobserved task exception", e.Exception);
            WriteCrashArtifact("UnobservedTask", e.Exception);
            e.SetObserved();
        };

        // Keep delegate alive for process lifetime so GC never collects native callback
        UnhandledExceptionFilterDelegate nativeFilter = ptr =>
        {
            WriteNativeDump(ptr, null);
            return 0; // EXCEPTION_CONTINUE_SEARCH
        };
        _prevFilter = nativeFilter;
        GC.KeepAlive(_prevFilter);
        SetUnhandledExceptionFilter(nativeFilter);
    }

    public static void RecordDispatcherException(Exception ex)
    {
        AppLogger.Error("UI", "Unhandled dispatcher exception", ex);
        WriteCrashArtifact("Dispatcher", ex);
    }

    public static string? ConsumeUnreportedCrash()
    {
        try
        {
            if (!File.Exists(UnreportedMarkerPath)) return null;
            var msg = File.ReadAllText(UnreportedMarkerPath).Trim();
            File.Delete(UnreportedMarkerPath);
            return string.IsNullOrWhiteSpace(msg) ? "Unexpected crash" : msg;
        }
        catch { return null; }
    }

    private static void WriteCrashArtifact(string kind, Exception? ex)
    {
        try
        {
            Directory.CreateDirectory(AppPaths.CrashesDir);
            string stamp = DateTime.Now.ToString("yyyyMMdd-HHmmss-fff");
            string txtName = $"crash-{stamp}.txt";
            string dmpName = $"crash-{stamp}.dmp";
            if (ex != null)
                File.WriteAllText(Path.Combine(AppPaths.CrashesDir, txtName), $"[{kind}] {DateTimeOffset.Now:O}\n{ex}\n");
            WriteMinidumpFile(Path.Combine(AppPaths.CrashesDir, dmpName), IntPtr.Zero);
            File.WriteAllText(UnreportedMarkerPath, $"{kind}: {ex?.GetType().Name ?? "Fatal"} ({dmpName})");
            PruneOldDumps();
        }
        catch { }
    }

    private static void WriteNativeDump(IntPtr exceptionPtrs, Exception? ex)
    {
        try
        {
            Directory.CreateDirectory(AppPaths.CrashesDir);
            string stamp = DateTime.Now.ToString("yyyyMMdd-HHmmss-fff");
            string dmpName = $"crash-native-{stamp}.dmp";
            WriteMinidumpFile(Path.Combine(AppPaths.CrashesDir, dmpName), exceptionPtrs);
            File.WriteAllText(UnreportedMarkerPath, $"Native SEH crash ({dmpName})");
            PruneOldDumps();
        }
        catch { }
    }

    private static void WriteMinidumpFile(string path, IntPtr exceptionPtrs)
    {
        using var fs = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None);
        var proc = Process.GetCurrentProcess();
        const int MiniDumpWithIndirectlyReferencedMemory = 0x00000040;
        const int MiniDumpScanMemory = 0x00000010;
        const int dumpType = MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory;

        if (exceptionPtrs != IntPtr.Zero)
        {
            var mei = new MINIDUMP_EXCEPTION_INFORMATION
            {
                ThreadId = GetCurrentThreadId(),
                ExceptionPointers = exceptionPtrs,
                ClientPointers = false
            };
            IntPtr meiPtr = Marshal.AllocHGlobal(Marshal.SizeOf<MINIDUMP_EXCEPTION_INFORMATION>());
            try
            {
                Marshal.StructureToPtr(mei, meiPtr, false);
                MiniDumpWriteDump(proc.Handle, (uint)proc.Id, fs.SafeFileHandle.DangerousGetHandle(), dumpType, meiPtr, IntPtr.Zero, IntPtr.Zero);
            }
            finally { Marshal.FreeHGlobal(meiPtr); }
        }
        else
        {
            MiniDumpWriteDump(proc.Handle, (uint)proc.Id, fs.SafeFileHandle.DangerousGetHandle(), dumpType, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        }
    }

    private static void PruneOldDumps()
    {
        try
        {
            foreach (var ext in new[] { "*.dmp", "*.txt" })
            {
                var files = new DirectoryInfo(AppPaths.CrashesDir)
                    .GetFiles(ext)
                    .Where(f => !string.Equals(f.Name, "unreported.txt", StringComparison.OrdinalIgnoreCase))
                    .OrderByDescending(f => f.LastWriteTimeUtc)
                    .Skip(MaxDumpsToKeep);
                foreach (var old in files)
                    try { old.Delete(); } catch { }
            }
        }
        catch { }
    }
}
