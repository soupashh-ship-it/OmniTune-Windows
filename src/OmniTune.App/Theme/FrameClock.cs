using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows.Media;

namespace OmniTune.App.Theme;

/// <summary>
/// Display-synchronized frame clock backed by WPF's CompositionTarget.Rendering (DWM vblank),
/// auto-detecting high-refresh monitors (60-240 Hz) and detaching immediately when idle (0% CPU).
/// </summary>
public static class FrameClock
{
    private static readonly double InvFreqMs = 1000.0 / Stopwatch.Frequency;
    private static readonly long BootTick = Stopwatch.GetTimestamp();

    // Return true from tick(nowMs) to keep receiving frames; return false to auto-unsubscribe.
    private static readonly List<Func<double, bool>> Subscribers = [];
    private static readonly List<Func<double, bool>> Scratch = [];
    private static bool _hooked;
    private static TimeSpan _lastRenderTime = TimeSpan.MinValue;

    public static int RefreshHz { get; private set; } = 60;
    public static int WheelScrollLines { get; private set; } = 3;

    static FrameClock()
    {
        RefreshDisplayInfo();
        RefreshWheelLines();
    }

    public static double RealNowMs => (Stopwatch.GetTimestamp() - BootTick) * InvFreqMs;

    public static void Subscribe(Func<double, bool> callback)
    {
        if (!Subscribers.Contains(callback))
            Subscribers.Add(callback);
        if (!_hooked)
        {
            _hooked = true;
            _lastRenderTime = TimeSpan.MinValue;
            CompositionTarget.Rendering += OnCompositionRendering;
        }
    }

    public static void Unsubscribe(Func<double, bool> callback)
    {
        Subscribers.Remove(callback);
        if (Subscribers.Count == 0 && _hooked)
        {
            _hooked = false;
            CompositionTarget.Rendering -= OnCompositionRendering;
        }
    }

    private static void OnCompositionRendering(object? sender, EventArgs e)
    {
        if (e is RenderingEventArgs rea)
        {
            if (rea.RenderingTime == _lastRenderTime)
                return;
            _lastRenderTime = rea.RenderingTime;
        }

        if (Subscribers.Count == 0)
        {
            _hooked = false;
            CompositionTarget.Rendering -= OnCompositionRendering;
            return;
        }

        double now = RealNowMs;
        Scratch.Clear();
        Scratch.AddRange(Subscribers);

        for (int i = 0; i < Scratch.Count; i++)
        {
            var cb = Scratch[i];
            bool keep = false;
            try { keep = cb(now); } catch { keep = false; }
            if (!keep)
                Subscribers.Remove(cb);
        }
        Scratch.Clear();

        if (Subscribers.Count == 0 && _hooked)
        {
            _hooked = false;
            CompositionTarget.Rendering -= OnCompositionRendering;
        }
    }

    public static void RefreshDisplayInfo()
    {
        int hz = 0;
        try
        {
            if (DwmGetCompositionTimingInfo(IntPtr.Zero, out var info) == 0 &&
                info.rateCompose.uiDenominator > 0 && info.rateCompose.uiNumerator > 0)
            {
                hz = (int)Math.Round((double)info.rateCompose.uiNumerator / info.rateCompose.uiDenominator);
            }
        }
        catch { }

        if (hz < 30)
        {
            try
            {
                var dm = new DEVMODE { dmSize = (short)Marshal.SizeOf<DEVMODE>() };
                if (EnumDisplaySettingsW(null, -1, ref dm) && dm.dmDisplayFrequency >= 30)
                    hz = dm.dmDisplayFrequency;
            }
            catch { }
        }

        RefreshHz = Math.Clamp(hz >= 50 ? hz : 60, 60, 240);
    }

    public static void RefreshWheelLines()
    {
        try
        {
            uint lines = 3;
            if (SystemParametersInfoW(0x0068 /* SPI_GETWHEELSCROLLLINES */, 0, ref lines, 0))
                WheelScrollLines = lines == uint.MaxValue ? -1 : (int)lines;
            else
                WheelScrollLines = 3;
        }
        catch
        {
            WheelScrollLines = 3;
        }
    }

    public static double ComputeWheelStep(double notchDip, double pageSize)
    {
        if (WheelScrollLines == 0) return 0.0;
        double full = pageSize > 0 ? pageSize : 1e9;
        if (WheelScrollLines < 0) return pageSize > 0 ? pageSize : notchDip;
        return Math.Min(full, notchDip * (WheelScrollLines / 3.0));
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct UNSIGNED_RATIO
    {
        public uint uiNumerator;
        public uint uiDenominator;
    }

    // Exact P/Invoke wrapper for DWM_TIMING_INFO (292 bytes on x64)
    private static int DwmGetCompositionTimingInfo(IntPtr hwnd, out (UNSIGNED_RATIO rateCompose, ulong qpcRefresh) result)
    {
        const int StructBytes = 292;
        IntPtr buf = Marshal.AllocHGlobal(StructBytes);
        try
        {
            for (int i = 0; i < StructBytes; i += 4) Marshal.WriteInt32(buf, i, 0);
            Marshal.WriteInt32(buf, 0, StructBytes); // cbSize
            int hr = DwmGetCompositionTimingInfoRaw(hwnd, buf);
            if (hr == 0)
            {
                // Offset 4: rateRefresh (8B), Offset 12: qpcRefreshPeriod (8B), Offset 20: rateCompose (8B)
                uint num = (uint)Marshal.ReadInt32(buf, 20);
                uint den = (uint)Marshal.ReadInt32(buf, 24);
                ulong qpc = (ulong)Marshal.ReadInt64(buf, 12);
                result = (new UNSIGNED_RATIO { uiNumerator = num, uiDenominator = den }, qpc);
            }
            else
            {
                result = default;
            }
            return hr;
        }
        finally
        {
            Marshal.FreeHGlobal(buf);
        }
    }

    [DllImport("dwmapi.dll", EntryPoint = "DwmGetCompositionTimingInfo")]
    private static extern int DwmGetCompositionTimingInfoRaw(IntPtr hwnd, IntPtr pTimingInfo);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool SystemParametersInfoW(uint uiAction, uint uiParam, ref uint pvParam, uint fWinIni);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool EnumDisplaySettingsW(string? lpszDeviceName, int iModeNum, ref DEVMODE lpDevMode);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct DEVMODE
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmDeviceName;
        public short dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
        public int dmFields, dmPositionX, dmPositionY, dmDisplayOrientation, dmDisplayFixedOutput;
        public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmFormName;
        public short dmLogPixels;
        public int dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
    }
}
