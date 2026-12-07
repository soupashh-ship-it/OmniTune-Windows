using System;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace OmniTune.Setup;

internal static class SetupTheme
{
    public static readonly Color BgLeft = Color.FromRgb(0x05, 0x05, 0x07);
    public static readonly Color BgRight = Color.FromRgb(0x0D, 0x0D, 0x10);
    public static readonly Color BgSunken = Color.FromRgb(0x06, 0x06, 0x08);
    public static readonly Color BgElevated = Color.FromRgb(0x18, 0x18, 0x1E);

    public static readonly Color FgPrimary = Color.FromRgb(0xF4, 0xF5, 0xF7);
    public static readonly Color FgSecondary = Color.FromRgb(0xA1, 0xA3, 0xAA);
    public static readonly Color FgTertiary = Color.FromRgb(0x68, 0x6A, 0x72);

    public static readonly Color Accent = Color.FromRgb(0xE8, 0xE8, 0xEB);
    public static readonly Color AccentHover = Color.FromRgb(0xFF, 0xFF, 0xFF);
    public static readonly Color AccentPressed = Color.FromRgb(0xC8, 0xC8, 0xCE);
    public static readonly Color OnAccent = Color.FromRgb(0x08, 0x08, 0x0A);

    public static readonly Color Error = Color.FromRgb(0xFF, 0x5C, 0x5C);
    public static readonly Color Warning = Color.FromRgb(0xFF, 0xB5, 0x47);

    public static readonly Color HairSubtle = Color.FromArgb(18, 0xF4, 0xF5, 0xF7);
    public static readonly Color HairDefault = Color.FromArgb(34, 0xF4, 0xF5, 0xF7);
    public static readonly Color HairStrong = Color.FromArgb(56, 0xF4, 0xF5, 0xF7);
    public static readonly Color HairControl = Color.FromArgb(48, 0xF4, 0xF5, 0xF7);

    public static readonly Brush BrushBgLeft = Freeze(new SolidColorBrush(BgLeft));
    public static readonly Brush BrushBgRight = Freeze(new SolidColorBrush(BgRight));
    public static readonly Brush BrushBgSunken = Freeze(new SolidColorBrush(BgSunken));
    public static readonly Brush BrushFgPrimary = Freeze(new SolidColorBrush(FgPrimary));
    public static readonly Brush BrushFgSecondary = Freeze(new SolidColorBrush(FgSecondary));
    public static readonly Brush BrushFgTertiary = Freeze(new SolidColorBrush(FgTertiary));
    public static readonly Brush BrushAccent = Freeze(new SolidColorBrush(Accent));
    public static readonly Brush BrushOnAccent = Freeze(new SolidColorBrush(OnAccent));
    public static readonly Brush BrushError = Freeze(new SolidColorBrush(Error));
    public static readonly Brush BrushHairSubtle = Freeze(new SolidColorBrush(HairSubtle));
    public static readonly Brush BrushHairControl = Freeze(new SolidColorBrush(HairControl));

    public static FontFamily FontDisplay { get; } = LoadFont("BricolageGrotesque.ttf", "Bricolage Grotesque", "Segoe UI");
    public static FontFamily FontMono { get; } = LoadFont("JetBrainsMono.ttf", "JetBrains Mono", "Consolas");

    private static BitmapSource? _alphaLogo;
    public static BitmapSource LogoBitmap => _alphaLogo ??= LoadAlphaCleanedLogo();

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

                // Smoothly turn pure-black background/halo into transparent alpha without washing out bright silver
                double alphaNorm = Math.Clamp((lum - 8.0) / 42.0, 0.0, 1.0);
                // Keep subtle radial fade near outer rim so no square clip edge ever appears
                if (dist > maxR * 0.86)
                {
                    double rimFade = 1.0 - (dist - maxR * 0.86) / (maxR * 0.14);
                    alphaNorm *= Math.Clamp(rimFade, 0.0, 1.0);
                }

                byte a = (byte)Math.Round(alphaNorm * 255.0);
                // Premultiply for crisp Bgra32 / Pbgra32 WPF rendering
                double s = a / 255.0;
                // Slightly boost bright silver core toward Platinum (#E8E8EB)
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
        int dark = 1;
        _ = DwmSetWindowAttribute(hwnd, 20, ref dark, sizeof(int)); // DWMWA_USE_IMMERSIVE_DARK_MODE
        int round = 2;
        _ = DwmSetWindowAttribute(hwnd, 33, ref round, sizeof(int)); // DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);
}
