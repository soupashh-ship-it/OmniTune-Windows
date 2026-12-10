using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;

namespace OmniTune.Setup;

internal static class SetupTheme
{
    public static bool IsLight { get; private set; }
    public static bool ReduceMotion { get; private set; }

    public static Color BgLeft { get; private set; } = Color.FromRgb(0x05, 0x05, 0x07);
    public static Color BgRight { get; private set; } = Color.FromRgb(0x0D, 0x0D, 0x10);
    public static Color BgSunken { get; private set; } = Color.FromRgb(0x06, 0x06, 0x08);
    public static Color BgElevated { get; private set; } = Color.FromRgb(0x18, 0x18, 0x1E);

    public static Color FgPrimary { get; private set; } = Color.FromRgb(0xF4, 0xF5, 0xF7);
    public static Color FgSecondary { get; private set; } = Color.FromRgb(0xA1, 0xA3, 0xAA);
    public static Color FgTertiary { get; private set; } = Color.FromRgb(0x68, 0x6A, 0x72);

    public static Color Accent { get; private set; } = Color.FromRgb(0xE8, 0xE8, 0xEB);
    public static Color AccentHover { get; private set; } = Color.FromRgb(0xFF, 0xFF, 0xFF);
    public static Color AccentPressed { get; private set; } = Color.FromRgb(0xC8, 0xC8, 0xCE);
    public static Color OnAccent { get; private set; } = Color.FromRgb(0x08, 0x08, 0x0A);

    public static readonly Color Error = Color.FromRgb(0xFF, 0x5C, 0x5C);
    public static readonly Color Warning = Color.FromRgb(0xFF, 0xB5, 0x47);

    public static Color HairSubtle { get; private set; } = Color.FromArgb(18, 0xF4, 0xF5, 0xF7);
    public static Color HairDefault { get; private set; } = Color.FromArgb(34, 0xF4, 0xF5, 0xF7);
    public static Color HairStrong { get; private set; } = Color.FromArgb(56, 0xF4, 0xF5, 0xF7);
    public static Color HairControl { get; private set; } = Color.FromArgb(48, 0xF4, 0xF5, 0xF7);

    public static SolidColorBrush BrushBgLeft { get; } = new(BgLeft);
    public static SolidColorBrush BrushBgRight { get; } = new(BgRight);
    public static SolidColorBrush BrushBgSunken { get; } = new(BgSunken);
    public static SolidColorBrush BrushFgPrimary { get; } = new(FgPrimary);
    public static SolidColorBrush BrushFgSecondary { get; } = new(FgSecondary);
    public static SolidColorBrush BrushFgTertiary { get; } = new(FgTertiary);
    public static SolidColorBrush BrushAccent { get; } = new(Accent);
    public static SolidColorBrush BrushOnAccent { get; } = new(OnAccent);
    public static SolidColorBrush BrushError { get; } = Freeze(new SolidColorBrush(Error));
    public static SolidColorBrush BrushHairSubtle { get; } = new(HairSubtle);
    public static SolidColorBrush BrushHairControl { get; } = new(HairControl);

    public static FontFamily FontDisplay { get; } = LoadFont("BricolageGrotesque.ttf", "Bricolage Grotesque", "Segoe UI");
    public static FontFamily FontMono { get; } = LoadFont("JetBrainsMono.ttf", "JetBrains Mono", "Consolas");

    private static BitmapSource? _alphaLogo;
    public static BitmapSource LogoBitmap => _alphaLogo ??= LoadAlphaCleanedLogo();

    static SetupTheme() => Refresh();

    public static void Refresh()
    {
        bool? appPrefLight = null;
        bool userReduceMotion = false;
        try
        {
            var settingsPath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OmniTune", "settings.json");
            if (File.Exists(settingsPath))
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(settingsPath));
                if (doc.RootElement.TryGetProperty("theme", out var th))
                {
                    if (th.ValueKind == JsonValueKind.Number && th.TryGetInt32(out int ti))
                        appPrefLight = ti == 1 ? true : ti == 2 ? false : null;
                    else if (th.ValueKind == JsonValueKind.String)
                    {
                        var ts = (th.GetString() ?? "").ToLowerInvariant();
                        appPrefLight = ts == "light" ? true : ts == "dark" ? false : null;
                    }
                }
                if (doc.RootElement.TryGetProperty("reduceMotion", out var rm) && rm.ValueKind == JsonValueKind.True)
                    userReduceMotion = true;
            }
        }
        catch { }

        bool sysLight = IsWindowsLightTheme();
        IsLight = appPrefLight ?? sysLight;
        ReduceMotion = userReduceMotion || !SystemParameters.ClientAreaAnimation;

        if (IsLight)
        {
            BgLeft = Color.FromRgb(0xF1, 0xF2, 0xF5);
            BgRight = Color.FromRgb(0xFA, 0xFA, 0xFC);
            BgSunken = Color.FromRgb(0xE8, 0xE9, 0xEE);
            BgElevated = Color.FromRgb(0xFF, 0xFF, 0xFF);
            FgPrimary = Color.FromRgb(0x11, 0x12, 0x16);
            FgSecondary = Color.FromRgb(0x52, 0x54, 0x5E);
            FgTertiary = Color.FromRgb(0x78, 0x7A, 0x85);
            Accent = Color.FromRgb(0x18, 0x18, 0x1F);
            AccentHover = Color.FromRgb(0x2D, 0x2D, 0x38);
            AccentPressed = Color.FromRgb(0x0E, 0x0E, 0x12);
            OnAccent = Color.FromRgb(0xFF, 0xFF, 0xFF);
            HairSubtle = Color.FromArgb(18, 0x11, 0x12, 0x16);
            HairDefault = Color.FromArgb(34, 0x11, 0x12, 0x16);
            HairStrong = Color.FromArgb(56, 0x11, 0x12, 0x16);
            HairControl = Color.FromArgb(48, 0x11, 0x12, 0x16);
        }
        else
        {
            BgLeft = Color.FromRgb(0x05, 0x05, 0x07);
            BgRight = Color.FromRgb(0x0D, 0x0D, 0x10);
            BgSunken = Color.FromRgb(0x06, 0x06, 0x08);
            BgElevated = Color.FromRgb(0x18, 0x18, 0x1E);
            FgPrimary = Color.FromRgb(0xF4, 0xF5, 0xF7);
            FgSecondary = Color.FromRgb(0xA1, 0xA3, 0xAA);
            FgTertiary = Color.FromRgb(0x68, 0x6A, 0x72);
            Accent = Color.FromRgb(0xE8, 0xE8, 0xEB);
            AccentHover = Color.FromRgb(0xFF, 0xFF, 0xFF);
            AccentPressed = Color.FromRgb(0xC8, 0xC8, 0xCE);
            OnAccent = Color.FromRgb(0x08, 0x08, 0x0A);
            HairSubtle = Color.FromArgb(18, 0xF4, 0xF5, 0xF7);
            HairDefault = Color.FromArgb(34, 0xF4, 0xF5, 0xF7);
            HairStrong = Color.FromArgb(56, 0xF4, 0xF5, 0xF7);
            HairControl = Color.FromArgb(48, 0xF4, 0xF5, 0xF7);
        }

        BrushBgLeft.Color = BgLeft;
        BrushBgRight.Color = BgRight;
        BrushBgSunken.Color = BgSunken;
        BrushFgPrimary.Color = FgPrimary;
        BrushFgSecondary.Color = FgSecondary;
        BrushFgTertiary.Color = FgTertiary;
        BrushAccent.Color = Accent;
        BrushOnAccent.Color = OnAccent;
        BrushHairSubtle.Color = HairSubtle;
        BrushHairControl.Color = HairControl;
    }

    private static bool IsWindowsLightTheme()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            return key?.GetValue("AppsUseLightTheme") is int v && v == 1;
        }
        catch { return false; }
    }

    private static T Freeze<T>(T f) where T : Freezable
    {
        f.Freeze();
        return f;
    }

    private static FontFamily LoadFont(string fileName, string familyName, string fallback)
    {
        try
        {
            var baseUri = new Uri("pack://application:,,,/Assets/Fonts/");
            return new FontFamily(baseUri, $"./{fileName}#{familyName}");
        }
        catch
        {
            return new FontFamily(fallback);
        }
    }

    private static BitmapSource LoadAlphaCleanedLogo()
    {
        var uri = new Uri("pack://application:,,,/Assets/Logo/omnitune-logo.png");
        var src = new BitmapImage(uri);
        var formatted = new FormatConvertedBitmap(src, PixelFormats.Bgra32, null, 0);
        int w = formatted.PixelWidth;
        int h = formatted.PixelHeight;
        int stride = w * 4;
        byte[] px = new byte[h * stride];
        formatted.CopyPixels(px, stride, 0);

        double cx = (w - 1) * 0.5;
        double cy = (h - 1) * 0.5;
        double maxR = Math.Min(w, h) * 0.48;

        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                int idx = y * stride + x * 4;
                byte b = px[idx];
                byte g = px[idx + 1];
                byte r = px[idx + 2];
                int lum = Math.Max(r, Math.Max(g, b));

                double dist = Math.Sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
                if (dist > maxR || lum <= 6)
                {
                    px[idx + 3] = 0;
                    continue;
                }

                double alphaNorm = Math.Clamp((lum - 8.0) / 42.0, 0.0, 1.0);
                if (dist > maxR * 0.86)
                {
                    double rimFade = 1.0 - (dist - maxR * 0.86) / (maxR * 0.14);
                    alphaNorm *= Math.Clamp(rimFade, 0.0, 1.0);
                }

                byte a = (byte)Math.Round(alphaNorm * 255.0);
                double s = a / 255.0;
                px[idx] = (byte)Math.Clamp(Math.Round(b * s), 0, 255);
                px[idx + 1] = (byte)Math.Clamp(Math.Round(g * s), 0, 255);
                px[idx + 2] = (byte)Math.Clamp(Math.Round(r * s), 0, 255);
                px[idx + 3] = a;
            }
        }

        var wb = new WriteableBitmap(w, h, 96, 96, PixelFormats.Pbgra32, null);
        wb.WritePixels(new Int32Rect(0, 0, w, h), px, stride, 0);
        wb.Freeze();
        return wb;
    }

    public static Color LerpColor(Color a, Color b, double t)
    {
        t = Math.Clamp(t, 0, 1);
        return Color.FromArgb(
            (byte)Math.Round(a.A + (b.A - a.A) * t),
            (byte)Math.Round(a.R + (b.R - a.R) * t),
            (byte)Math.Round(a.G + (b.G - a.G) * t),
            (byte)Math.Round(a.B + (b.B - a.B) * t));
    }

    public static void ApplyWindowAttributes(Window window)
    {
        var hwnd = new WindowInteropHelper(window).Handle;
        if (hwnd == IntPtr.Zero) return;
        int dark = IsLight ? 0 : 1;
        _ = DwmSetWindowAttribute(hwnd, 20, ref dark, sizeof(int)); // DWMWA_USE_IMMERSIVE_DARK_MODE
        int round = 2;
        _ = DwmSetWindowAttribute(hwnd, 33, ref round, sizeof(int)); // DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);
}
