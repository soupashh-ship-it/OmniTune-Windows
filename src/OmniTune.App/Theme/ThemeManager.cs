using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using OmniTune.Core;
using OmniTune.Core.Storage;
using OmniTune.Core.Theme;
using SkiaSharp;

namespace OmniTune.App.Theme;

public sealed class ThemeManager
{
    public static ThemeManager Instance { get; } = new();

    public List<ThemePalette> AllThemes { get; private set; } = [];
    public ThemePalette CurrentPalette { get; private set; } = new();
    public AccentSet CurrentAccent { get; private set; } = new();
    public double CornerRadiusSurface { get; private set; } = 2.0;

    private AccentSet _animFrom = new();
    private AccentSet _animTarget = new();
    private RgbaColor? _requestedAccent;
    private ThemePalette? _previewOverride;
    private double _fadeStartMs;
    private Func<double, bool>? _fadeFrameCb;

    public FontFamily DisplayFont { get; private set; } = new("Segoe UI");
    public FontFamily MonoFont { get; private set; } = new("Consolas");

    public event Action? OnThemeChanged;
    public event Action? OnAccentChanged;

    public void Initialize()
    {
        LoadBundledFonts();
        ReloadThemes();
        ApplyCurrentSettings(animateAccent: false);
    }

    private void LoadBundledFonts()
    {
        var fontsDir = Path.Combine(AppPaths.AssetsDir, "fonts");
        if (File.Exists(Path.Combine(fontsDir, "BricolageGrotesque.ttf")))
        {
            var uri = new Uri(fontsDir + Path.DirectorySeparatorChar);
            DisplayFont = new FontFamily(uri, "./#Bricolage Grotesque");
        }
        if (File.Exists(Path.Combine(fontsDir, "JetBrainsMono.ttf")))
        {
            var uri = new Uri(fontsDir + Path.DirectorySeparatorChar);
            MonoFont = new FontFamily(uri, "./#JetBrains Mono");
        }
        Application.Current.Resources["FontDisplay"] = string.IsNullOrWhiteSpace(AppSettings.Current.UiFont)
            ? DisplayFont
            : new FontFamily(AppSettings.Current.UiFont);
        Application.Current.Resources["FontMono"] = MonoFont;
    }

    public void ReloadThemes()
    {
        AllThemes = ThemeLoader.LoadAllThemes(AppPaths.AssetsDir, AppPaths.ThemesDir);
    }

    public void StartPreview(ThemePalette preview, bool animateAccent = false)
    {
        _previewOverride = preview;
        ApplyCurrentSettings(animateAccent);
    }

    public void EndPreview(bool animateAccent = true)
    {
        if (_previewOverride == null) return;
        _previewOverride = null;
        ApplyCurrentSettings(animateAccent);
    }

    public void ApplyCurrentSettings(bool animateAccent = true)
    {
        var s = AppSettings.Current;
        if (_previewOverride != null)
        {
            CurrentPalette = _previewOverride;
        }
        else
        {
            bool useLight = s.Theme switch
            {
                OmniTune.Core.ThemeMode.Light => true,
                OmniTune.Core.ThemeMode.Dark => false,
                _ => IsWindowsLightMode()
            };

            var id = useLight ? s.ThemeLight : s.ThemeDark;
            CurrentPalette = AllThemes.FirstOrDefault(t => t.Id == id)
                ?? AllThemes.FirstOrDefault(t => t.IsLight == useLight)
                ?? AllThemes.First();
        }

        CornerRadiusSurface = s.CornerStyle switch
        {
            "sharp" => 0.0,
            "round" => 8.0,
            _ => 4.0
        };
        double radArt = s.CornerStyle switch { "sharp" => 0.0, "round" => 6.0, _ => 3.0 };
        double radBadge = s.CornerStyle switch { "sharp" => 0.0, "round" => 5.0, _ => 3.0 };
        double radTile = s.CornerStyle switch { "sharp" => 0.0, "round" => 8.0, _ => 6.0 };
        double radCard = s.CornerStyle switch { "sharp" => 0.0, "round" => 12.0, _ => 8.0 };
        double radMenu = s.CornerStyle switch { "sharp" => 0.0, "round" => 10.0, _ => 6.0 };

        Application.Current.Resources["RadiusSurface"] = new CornerRadius(CornerRadiusSurface);
        Application.Current.Resources["RadiusArt"] = new CornerRadius(radArt);
        Application.Current.Resources["RadiusBadge"] = new CornerRadius(radBadge);
        Application.Current.Resources["RadiusTile"] = new CornerRadius(radTile);
        Application.Current.Resources["RadiusCard"] = new CornerRadius(radCard);
        Application.Current.Resources["RadiusMenu"] = new CornerRadius(radMenu);
        Application.Current.Resources["FontDisplay"] = string.IsNullOrWhiteSpace(s.UiFont)
            ? DisplayFont
            : new FontFamily(s.UiFont);

        RgbaColor rawAccent = s.AccentMode switch
        {
            AccentMode.Fixed => RgbaColor.Parse(s.FixedAccent),
            AccentMode.Dynamic when _requestedAccent.HasValue => _requestedAccent.Value,
            _ => CurrentPalette.DefaultAccent
        };

        var nextAccent = AccentSet.Derive(rawAccent, CurrentPalette.IsLight, CurrentPalette.BgBase);
        SetAccentTarget(nextAccent, animateAccent && !s.ReduceMotion);
        PushPaletteResources();
        OnThemeChanged?.Invoke();
    }

    public void SetDynamicAlbumAccent(RgbaColor? extractedColor)
    {
        _requestedAccent = extractedColor;
        if (AppSettings.Current.AccentMode != AccentMode.Dynamic) return;
        var raw = extractedColor ?? CurrentPalette.DefaultAccent;
        var next = AccentSet.Derive(raw, CurrentPalette.IsLight, CurrentPalette.BgBase);
        SetAccentTarget(next, !AppSettings.Current.ReduceMotion);
    }

    public static RgbaColor? ExtractAccentFromImageBytes(byte[] bytes)
    {
        try
        {
            using var bmp = SKBitmap.Decode(bytes);
            if (bmp == null || bmp.Width == 0 || bmp.Height == 0) return null;
            using var small = bmp.Resize(new SKImageInfo(32, 32), SKSamplingOptions.Default);
            if (small == null) return null;

            var buckets = new Dictionary<int, (int Count, double SumR, double SumG, double SumB, double Sat)>();
            for (int y = 0; y < small.Height; y++)
            {
                for (int x = 0; x < small.Width; x++)
                {
                    var px = small.GetPixel(x, y);
                    var c = new RgbaColor(px.Red, px.Green, px.Blue);
                    var (_, s, l) = AccentSet.RgbToHsl(c);
                    if (l < 0.12 || l > 0.88) continue;
                    int key = ((px.Red >> 4) << 8) | ((px.Green >> 4) << 4) | (px.Blue >> 4);
                    if (!buckets.TryGetValue(key, out var b)) b = (0, 0, 0, 0, s);
                    buckets[key] = (b.Count + 1, b.SumR + px.Red, b.SumG + px.Green, b.SumB + px.Blue, Math.Max(b.Sat, s));
                }
            }
            if (buckets.Count == 0) return null;
            var best = buckets.Values.OrderByDescending(b => (b.Sat + 0.15) * b.Count).First();
            return new RgbaColor((byte)(best.SumR / best.Count), (byte)(best.SumG / best.Count), (byte)(best.SumB / best.Count));
        }
        catch { return null; }
    }

    private void SetAccentTarget(AccentSet target, bool animate)
    {
        if (_fadeFrameCb != null)
        {
            FrameClock.Unsubscribe(_fadeFrameCb);
            _fadeFrameCb = null;
        }
        if (!animate || Motion.IsReduced)
        {
            CurrentAccent = target;
            PushAccentResources();
            return;
        }
        _animFrom = CurrentAccent;
        _animTarget = target;
        _fadeStartMs = FrameClock.RealNowMs;
        _fadeFrameCb = OnFadeFrame;
        FrameClock.Subscribe(_fadeFrameCb);
    }

    private bool OnFadeFrame(double nowMs)
    {
        double t = Math.Clamp((nowMs - _fadeStartMs) / 600.0, 0.0, 1.0);
        double eased = 1.0 - Math.Pow(1.0 - t, 3.0);
        CurrentAccent = new AccentSet
        {
            Base = RgbaColor.Lerp(_animFrom.Base, _animTarget.Base, eased),
            OnAccent = RgbaColor.Lerp(_animFrom.OnAccent, _animTarget.OnAccent, eased),
            Hover = RgbaColor.Lerp(_animFrom.Hover, _animTarget.Hover, eased),
            Pressed = RgbaColor.Lerp(_animFrom.Pressed, _animTarget.Pressed, eased),
            Muted = RgbaColor.Lerp(_animFrom.Muted, _animTarget.Muted, eased),
            Subtle = RgbaColor.Lerp(_animFrom.Subtle, _animTarget.Subtle, eased),
            Glow = RgbaColor.Lerp(_animFrom.Glow, _animTarget.Glow, eased),
            Tint06 = RgbaColor.Lerp(_animFrom.Tint06, _animTarget.Tint06, eased),
            Tint12 = RgbaColor.Lerp(_animFrom.Tint12, _animTarget.Tint12, eased),
            Tint25 = RgbaColor.Lerp(_animFrom.Tint25, _animTarget.Tint25, eased),
            HeaderWash = RgbaColor.Lerp(_animFrom.HeaderWash, _animTarget.HeaderWash, eased)
        };
        PushAccentResources();
        if (t >= 1.0)
        {
            CurrentAccent = _animTarget;
            _fadeFrameCb = null;
            return false;
        }
        return true;
    }

    private void PushPaletteResources()
    {
        var r = Application.Current.Resources;
        var p = CurrentPalette;
        SetBrush(r, "BgBase", p.BgBase);
        SetBrush(r, "BgRaised", p.BgRaised);
        SetBrush(r, "BgOverlay", p.BgOverlay);
        SetBrush(r, "BgSunken", p.BgSunken);
        SetBrush(r, "BgElevated", p.BgElevated);
        SetBrush(r, "FgPrimary", p.FgPrimary);
        SetBrush(r, "FgSecondary", p.FgSecondary);
        SetBrush(r, "FgTertiary", p.FgTertiary);
        SetBrush(r, "FgDisabled", p.FgDisabled);
        SetBrush(r, "FgInverse", p.FgInverse);
        SetBrush(r, "HairSubtle", p.HairSubtle);
        SetBrush(r, "HairDefault", p.HairDefault);
        SetBrush(r, "HairStrong", p.HairStrong);
        SetBrush(r, "HairControl", p.HairControl);
        SetBrush(r, "OverlayHover", p.OverlayHover);
        SetBrush(r, "OverlayPressed", p.OverlayPressed);
        SetBrush(r, "OverlaySelected", p.OverlaySelected);
        SetBrush(r, "ScrimBrush", p.Scrim);
        SetBrush(r, "ScrimHeavyBrush", p.ScrimHeavy);
        SetBrush(r, "StatusError", p.Error);
        SetBrush(r, "StatusWarning", p.Warning);
        SetBrush(r, "StatusSuccess", p.Success);
        SetBrush(r, "StatusInfo", p.Info);
        SetBrush(r, "StatusYoutube", p.Youtube);
        SetBrush(r, "StatusSpotify", p.Spotify);
        SetBrush(r, "CaptionHover", p.CaptionHover);
        SetBrush(r, "CloseHover", p.CloseHover);
        SetBrush(r, "SkeletonBase", p.SkeletonBase);
        SetBrush(r, "SkeletonShine", p.SkeletonShine);
        PushAccentResources();
    }

    private void PushAccentResources()
    {
        var r = Application.Current.Resources;
        var a = CurrentAccent;
        SetBrush(r, "AccentBase", a.Base);
        SetBrush(r, "AccentOnAccent", a.OnAccent);
        SetBrush(r, "AccentHover", a.Hover);
        SetBrush(r, "AccentPressed", a.Pressed);
        SetBrush(r, "AccentMuted", a.Muted);
        SetBrush(r, "AccentSubtle", a.Subtle);
        SetBrush(r, "AccentGlow", a.Glow);
        SetBrush(r, "AccentTint06", a.Tint06);
        SetBrush(r, "AccentTint12", a.Tint12);
        SetBrush(r, "AccentTint25", a.Tint25);
        SetBrush(r, "AccentHeaderWash", a.HeaderWash);
        OnAccentChanged?.Invoke();
    }

    private static void SetBrush(ResourceDictionary r, string key, RgbaColor c)
    {
        var color = Color.FromArgb(c.A, c.R, c.G, c.B);
        r[key + "Color"] = color;
        if (r[key] is SolidColorBrush existing && !existing.IsFrozen)
            existing.Color = color;
        else
            r[key] = new SolidColorBrush(color);
    }

    public static bool IsWindowsLightMode()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            var val = key?.GetValue("AppsUseLightTheme");
            return val is int i && i == 1;
        }
        catch { return false; }
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

    public static void ApplyWindowChromeAttributes(Window window, bool isLight, bool mica)
    {
        var hwnd = new WindowInteropHelper(window).Handle;
        if (hwnd == IntPtr.Zero) return;
        int dark = isLight ? 0 : 1;
        DwmSetWindowAttribute(hwnd, 20, ref dark, sizeof(int)); // DWMWA_USE_IMMERSIVE_DARK_MODE
        int backdrop = mica ? 2 : 0; // DWMSBT_MAINWINDOW (Mica)
        DwmSetWindowAttribute(hwnd, 38, ref backdrop, sizeof(int));
    }
}
