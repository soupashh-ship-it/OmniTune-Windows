using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text.Json;

namespace OmniTune.Core.Theme;

public readonly record struct RgbaColor(byte R, byte G, byte B, byte A = 255)
{
    public string ToHex() => $"#{R:X2}{G:X2}{B:X2}";
    public RgbaColor WithAlpha(byte alpha) => new(R, G, B, alpha);
    public RgbaColor WithOpacity(double opacity) => new(R, G, B, (byte)Math.Clamp(Math.Round(opacity * 255), 0, 255));

    public static RgbaColor Parse(string value)
    {
        value = value.Trim();
        if (value.StartsWith('#'))
        {
            var hex = value[1..];
            if (hex.Length == 6)
            {
                return new RgbaColor(
                    byte.Parse(hex[0..2], NumberStyles.HexNumber),
                    byte.Parse(hex[2..4], NumberStyles.HexNumber),
                    byte.Parse(hex[4..6], NumberStyles.HexNumber),
                    255);
            }
            if (hex.Length == 8)
            {
                return new RgbaColor(
                    byte.Parse(hex[0..2], NumberStyles.HexNumber),
                    byte.Parse(hex[2..4], NumberStyles.HexNumber),
                    byte.Parse(hex[4..6], NumberStyles.HexNumber),
                    byte.Parse(hex[6..8], NumberStyles.HexNumber));
            }
        }
        if (value.StartsWith("rgba(", StringComparison.OrdinalIgnoreCase) && value.EndsWith(')'))
        {
            var parts = value[5..^1].Split(',');
            if (parts.Length == 4)
            {
                var r = byte.Parse(parts[0].Trim(), CultureInfo.InvariantCulture);
                var g = byte.Parse(parts[1].Trim(), CultureInfo.InvariantCulture);
                var b = byte.Parse(parts[2].Trim(), CultureInfo.InvariantCulture);
                var a = double.Parse(parts[3].Trim(), CultureInfo.InvariantCulture);
                return new RgbaColor(r, g, b, (byte)Math.Clamp(Math.Round(a * 255), 0, 255));
            }
        }
        return new RgbaColor(221, 255, 71, 255);
    }

    public static RgbaColor Lerp(RgbaColor a, RgbaColor b, double t)
    {
        t = Math.Clamp(t, 0, 1);
        return new RgbaColor(
            (byte)Math.Round(a.R + (b.R - a.R) * t),
            (byte)Math.Round(a.G + (b.G - a.G) * t),
            (byte)Math.Round(a.B + (b.B - a.B) * t),
            (byte)Math.Round(a.A + (b.A - a.A) * t));
    }

    public double RelativeLuminance()
    {
        static double Linear(byte c)
        {
            var s = c / 255.0;
            return s <= 0.03928 ? s / 12.92 : Math.Pow((s + 0.055) / 1.055, 2.4);
        }
        return 0.2126 * Linear(R) + 0.7152 * Linear(G) + 0.0722 * Linear(B);
    }

    public static double ContrastRatio(RgbaColor a, RgbaColor b)
    {
        var l1 = a.RelativeLuminance();
        var l2 = b.RelativeLuminance();
        return (Math.Max(l1, l2) + 0.05) / (Math.Min(l1, l2) + 0.05);
    }
}

public sealed class AccentSet
{
    public RgbaColor Base { get; init; }
    public RgbaColor OnAccent { get; init; }
    public RgbaColor Hover { get; init; }
    public RgbaColor Pressed { get; init; }
    public RgbaColor Muted { get; init; }
    public RgbaColor Subtle { get; init; }
    public RgbaColor Glow { get; init; }
    public RgbaColor Tint06 { get; init; }
    public RgbaColor Tint12 { get; init; }
    public RgbaColor Tint25 { get; init; }
    public RgbaColor HeaderWash { get; init; }

    public static AccentSet Derive(RgbaColor rawBase, bool lightTheme, RgbaColor bgBase)
    {
        var adapted = AdaptAccent(rawBase, bgBase, lightTheme);
        var (h, s, l) = RgbToHsl(adapted);
        var hover = HslToRgb(h, s, Math.Clamp(l + 0.06, 0, 1));
        var pressed = HslToRgb(h, s, Math.Clamp(l - 0.08, 0, 1));
        var muted = HslToRgb(h, Math.Clamp(s - 0.25, 0, 1), Math.Clamp(l - 0.30, 0.08, 0.92));
        var subtle = HslToRgb(h, Math.Clamp(s - 0.30, 0, 1), Math.Clamp(l - 0.38, 0.04, 0.90));
        var onAccent = adapted.RelativeLuminance() > 0.35
            ? new RgbaColor(15, 13, 11)
            : new RgbaColor(243, 237, 228);

        return new AccentSet
        {
            Base = adapted,
            OnAccent = onAccent,
            Hover = hover,
            Pressed = pressed,
            Muted = muted,
            Subtle = subtle,
            Glow = adapted.WithOpacity(0.18),
            Tint06 = adapted.WithOpacity(0.06),
            Tint12 = adapted.WithOpacity(0.12),
            Tint25 = adapted.WithOpacity(0.25),
            HeaderWash = adapted.WithOpacity(0.10)
        };
    }

    public static RgbaColor AdaptAccent(RgbaColor color, RgbaColor bgBase, bool lightTheme)
    {
        int chroma = Math.Max(color.R, Math.Max(color.G, color.B)) - Math.Min(color.R, Math.Min(color.G, color.B));
        var (h, s, l) = RgbToHsl(color);
        if (chroma > 26 && s >= 0.18)
        {
            s = Math.Max(s, 0.55);
            l = lightTheme ? Math.Clamp(l, 0.30, 0.45) : Math.Clamp(l, 0.55, 0.80);
        }
        else
        {
            s = Math.Min(s, 0.04); // keep monochrome platinum silver crisp, never blue-tinted
            l = lightTheme ? Math.Clamp(l, 0.10, 0.25) : Math.Clamp(l, 0.86, 0.94);
        }
        var c = HslToRgb(h, s, l);
        for (int i = 0; i < 16 && RgbaColor.ContrastRatio(c, bgBase) < 3.0; i++)
        {
            l = lightTheme ? Math.Max(0.08, l - 0.04) : Math.Min(0.96, l + 0.04);
            c = HslToRgb(h, s, l);
        }
        return c;
    }

    public static (double H, double S, double L) RgbToHsl(RgbaColor c)
    {
        double r = c.R / 255.0, g = c.G / 255.0, b = c.B / 255.0;
        double max = Math.Max(r, Math.Max(g, b)), min = Math.Min(r, Math.Min(g, b));
        double h = 0, s, l = (max + min) / 2.0;
        if (Math.Abs(max - min) < 1e-6)
        {
            s = 0;
        }
        else
        {
            double d = max - min;
            s = l > 0.5 ? d / (2.0 - max - min) : d / (max + min);
            if (Math.Abs(max - r) < 1e-6) h = (g - b) / d + (g < b ? 6 : 0);
            else if (Math.Abs(max - g) < 1e-6) h = (b - r) / d + 2;
            else h = (r - g) / d + 4;
            h /= 6.0;
        }
        return (h, s, l);
    }

    public static RgbaColor HslToRgb(double h, double s, double l)
    {
        static double Hue2Rgb(double p, double q, double t)
        {
            if (t < 0) t += 1;
            if (t > 1) t -= 1;
            if (t < 1.0 / 6) return p + (q - p) * 6 * t;
            if (t < 1.0 / 2) return q;
            if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
            return p;
        }
        if (s == 0)
        {
            var v = (byte)Math.Round(l * 255);
            return new RgbaColor(v, v, v);
        }
        double q = l < 0.5 ? l * (1 + s) : l + s - l * s;
        double p = 2 * l - q;
        return new RgbaColor(
            (byte)Math.Clamp(Math.Round(Hue2Rgb(p, q, h + 1.0 / 3) * 255), 0, 255),
            (byte)Math.Clamp(Math.Round(Hue2Rgb(p, q, h) * 255), 0, 255),
            (byte)Math.Clamp(Math.Round(Hue2Rgb(p, q, h - 1.0 / 3) * 255), 0, 255));
    }
}

public sealed class ThemePalette
{
    public string Id { get; set; } = "dark";
    public string Name { get; set; } = "Obsidian Volt";
    public bool IsLight { get; set; }
    public RgbaColor BgBase { get; set; }
    public RgbaColor BgRaised { get; set; }
    public RgbaColor BgOverlay { get; set; }
    public RgbaColor BgSunken { get; set; }
    public RgbaColor BgElevated { get; set; }
    public RgbaColor FgPrimary { get; set; }
    public RgbaColor FgSecondary { get; set; }
    public RgbaColor FgTertiary { get; set; }
    public RgbaColor FgDisabled { get; set; }
    public RgbaColor FgInverse { get; set; }
    public RgbaColor HairSubtle { get; set; }
    public RgbaColor HairDefault { get; set; }
    public RgbaColor HairStrong { get; set; }
    public RgbaColor HairControl { get; set; }
    public RgbaColor OverlayHover { get; set; }
    public RgbaColor OverlayPressed { get; set; }
    public RgbaColor OverlaySelected { get; set; }
    public RgbaColor Scrim { get; set; }
    public RgbaColor ScrimHeavy { get; set; }
    public RgbaColor DefaultAccent { get; set; }
    public RgbaColor Error { get; set; }
    public RgbaColor Warning { get; set; }
    public RgbaColor Success { get; set; }
    public RgbaColor Info { get; set; }
    public RgbaColor Youtube { get; set; }
    public RgbaColor Spotify { get; set; } = RgbaColor.Parse("#1ED760");
    public RgbaColor CaptionHover { get; set; }
    public RgbaColor CloseHover { get; set; } = RgbaColor.Parse("#C42B1C");
    public RgbaColor CloseHoverFg { get; set; } = RgbaColor.Parse("#FFFFFF");
}

public static class ThemeLoader
{
    public static List<ThemePalette> LoadAllThemes(string assetsDir, string? userThemesDir = null)
    {
        var darkBase = LoadTokenFile(Path.Combine(assetsDir, "tokens", "tokens.dark.json"), "dark", "Nocturne Dark", false);
        var lightBase = LoadTokenFile(Path.Combine(assetsDir, "tokens", "tokens.light.json"), "light", "Nocturne Light", true);
        var list = new List<ThemePalette> { darkBase, lightBase };

        var presetsDir = Path.Combine(assetsDir, "themes");
        if (Directory.Exists(presetsDir))
        {
            foreach (var file in Directory.GetFiles(presetsDir, "*.json"))
            {
                var id = Path.GetFileNameWithoutExtension(file);
                list.Add(LoadPresetOverlay(file, id, darkBase, lightBase));
            }
        }
        if (!string.IsNullOrEmpty(userThemesDir) && Directory.Exists(userThemesDir))
        {
            foreach (var file in Directory.GetFiles(userThemesDir, "*.json"))
            {
                var id = "user:" + Path.GetFileNameWithoutExtension(file);
                list.Add(LoadPresetOverlay(file, id, darkBase, lightBase));
            }
        }
        return list;
    }

    private static ThemePalette LoadTokenFile(string path, string id, string name, bool isLight)
    {
        var p = new ThemePalette { Id = id, Name = name, IsLight = isLight };
        if (!File.Exists(path)) return p;
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        ApplyColorBlock(doc.RootElement.GetProperty("color"), p);
        return p;
    }

    private static ThemePalette LoadPresetOverlay(string path, string id, ThemePalette darkBase, ThemePalette lightBase)
    {
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var root = doc.RootElement;
        bool isLight = root.TryGetProperty("base", out var b) && b.GetString() == "light";
        var src = isLight ? lightBase : darkBase;
        var p = new ThemePalette
        {
            Id = id,
            Name = root.TryGetProperty("name", out var n) ? (n.GetString() ?? id) : id,
            IsLight = isLight,
            BgBase = src.BgBase, BgRaised = src.BgRaised, BgOverlay = src.BgOverlay, BgSunken = src.BgSunken, BgElevated = src.BgElevated,
            FgPrimary = src.FgPrimary, FgSecondary = src.FgSecondary, FgTertiary = src.FgTertiary, FgDisabled = src.FgDisabled, FgInverse = src.FgInverse,
            HairSubtle = src.HairSubtle, HairDefault = src.HairDefault, HairStrong = src.HairStrong, HairControl = src.HairControl,
            OverlayHover = src.OverlayHover, OverlayPressed = src.OverlayPressed, OverlaySelected = src.OverlaySelected, Scrim = src.Scrim, ScrimHeavy = src.ScrimHeavy,
            DefaultAccent = src.DefaultAccent, Error = src.Error, Warning = src.Warning, Success = src.Success, Info = src.Info,
            Youtube = src.Youtube, Spotify = src.Spotify, CaptionHover = src.CaptionHover, CloseHover = src.CloseHover, CloseHoverFg = src.CloseHoverFg
        };
        if (root.TryGetProperty("color", out var c)) ApplyColorBlock(c, p);
        return p;
    }

    private static void ApplyColorBlock(JsonElement color, ThemePalette p)
    {
        static void TrySet(JsonElement parent, string prop, Action<RgbaColor> set)
        {
            if (parent.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.String)
                set(RgbaColor.Parse(el.GetString()!));
        }

        if (color.TryGetProperty("bg", out var bg))
        {
            TrySet(bg, "base", v => p.BgBase = v);
            TrySet(bg, "raised", v => p.BgRaised = v);
            TrySet(bg, "overlay", v => p.BgOverlay = v);
            TrySet(bg, "sunken", v => p.BgSunken = v);
            TrySet(bg, "elevated", v => p.BgElevated = v);
        }
        if (color.TryGetProperty("fg", out var fg))
        {
            TrySet(fg, "primary", v => p.FgPrimary = v);
            TrySet(fg, "secondary", v => p.FgSecondary = v);
            TrySet(fg, "tertiary", v => p.FgTertiary = v);
            TrySet(fg, "disabled", v => p.FgDisabled = v);
            TrySet(fg, "inverse", v => p.FgInverse = v);
        }
        if (color.TryGetProperty("hairline", out var hair))
        {
            TrySet(hair, "subtle", v => p.HairSubtle = v);
            TrySet(hair, "default", v => p.HairDefault = v);
            TrySet(hair, "strong", v => p.HairStrong = v);
            TrySet(hair, "control", v => p.HairControl = v);
        }
        if (color.TryGetProperty("overlay", out var ov))
        {
            TrySet(ov, "hover", v => p.OverlayHover = v);
            TrySet(ov, "pressed", v => p.OverlayPressed = v);
            TrySet(ov, "selected", v => p.OverlaySelected = v);
            TrySet(ov, "scrim", v => p.Scrim = v);
            TrySet(ov, "scrimHeavy", v => p.ScrimHeavy = v);
        }
        if (color.TryGetProperty("accent", out var acc))
        {
            TrySet(acc, "base", v => p.DefaultAccent = v);
        }
        if (color.TryGetProperty("status", out var st))
        {
            TrySet(st, "error", v => p.Error = v);
            TrySet(st, "warning", v => p.Warning = v);
            TrySet(st, "success", v => p.Success = v);
            TrySet(st, "info", v => p.Info = v);
            TrySet(st, "youtube", v => p.Youtube = v);
            TrySet(st, "spotify", v => p.Spotify = v);
        }
        if (color.TryGetProperty("chrome", out var ch))
        {
            TrySet(ch, "captionHover", v => p.CaptionHover = v);
            TrySet(ch, "closeHover", v => p.CloseHover = v);
            TrySet(ch, "closeHoverFg", v => p.CloseHoverFg = v);
        }
    }
}
