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

public sealed class ThemeKeys
{
    public RgbaColor Background { get; set; }
    public RgbaColor Surface { get; set; }
    public RgbaColor Text { get; set; }
    public RgbaColor Outline { get; set; }
    public RgbaColor Accent { get; set; }

    public ThemeKeys Clone() => new()
    {
        Background = Background,
        Surface = Surface,
        Text = Text,
        Outline = Outline,
        Accent = Accent
    };

    public RgbaColor Get(string key) => key.ToLowerInvariant() switch
    {
        "background" => Background,
        "surface" => Surface,
        "text" => Text,
        "outline" => Outline,
        "accent" => Accent,
        _ => Accent
    };

    public void Set(string key, RgbaColor c)
    {
        switch (key.ToLowerInvariant())
        {
            case "background": Background = c; break;
            case "surface": Surface = c; break;
            case "text": Text = c; break;
            case "outline": Outline = c; break;
            case "accent": Accent = c; break;
        }
    }
}

public sealed class ThemePalette
{
    public string Id { get; set; } = "dark";
    public string Name { get; set; } = "Obsidian Volt";
    public bool IsLight { get; set; }
    public ThemeKeys? Keys { get; set; }
    public string SourcePath { get; set; } = "";
    public bool IsUserCreated => Id.StartsWith("user:", StringComparison.OrdinalIgnoreCase);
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
    public RgbaColor SkeletonBase => RgbaColor.Lerp(BgRaised, FgPrimary, 0.06);
    public RgbaColor SkeletonShine => RgbaColor.Lerp(BgRaised, FgPrimary, IsLight ? 0.14 : 0.16);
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
        p.Keys = KeysFromPalette(p);
        return p;
    }

    private static ThemePalette LoadPresetOverlay(string path, string id, ThemePalette darkBase, ThemePalette lightBase)
    {
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var root = doc.RootElement;
        bool isLight = root.TryGetProperty("base", out var b) && b.GetString() == "light";
        var src = isLight ? lightBase : darkBase;
        var name = root.TryGetProperty("name", out var n) ? (n.GetString() ?? id) : id;

        ThemePalette p;
        if (root.TryGetProperty("keys", out var k))
        {
            var keys = new ThemeKeys
            {
                Background = k.TryGetProperty("background", out var bg) ? RgbaColor.Parse(bg.GetString() ?? "#0D0D10") : src.BgBase,
                Surface = k.TryGetProperty("surface", out var sf) ? RgbaColor.Parse(sf.GetString() ?? "#141418") : src.BgRaised,
                Text = k.TryGetProperty("text", out var tx) ? RgbaColor.Parse(tx.GetString() ?? "#F0F0F4") : src.FgPrimary,
                Outline = k.TryGetProperty("outline", out var ol) ? RgbaColor.Parse(ol.GetString() ?? "#FFFFFF") : src.HairDefault.WithAlpha(255),
                Accent = k.TryGetProperty("accent", out var ac) ? RgbaColor.Parse(ac.GetString() ?? "#DDFF47") : src.DefaultAccent
            };
            p = DerivePalette(keys, isLight, src, id, name);
        }
        else
        {
            p = ClonePalette(src, id, name, isLight);
        }
        p.SourcePath = path;
        if (root.TryGetProperty("color", out var c)) ApplyColorBlock(c, p);
        p.Keys ??= KeysFromPalette(p);
        return p;
    }

    public static ThemeKeys KeysFromPalette(ThemePalette p) => p.Keys?.Clone() ?? new ThemeKeys
    {
        Background = p.BgBase,
        Surface = p.BgRaised,
        Text = p.FgPrimary,
        Outline = new RgbaColor(p.HairDefault.R, p.HairDefault.G, p.HairDefault.B, 255),
        Accent = p.DefaultAccent
    };

    public static ThemePalette ClonePalette(ThemePalette src, string id, string name, bool isLight) => new()
    {
        Id = id, Name = name, IsLight = isLight,
        Keys = src.Keys?.Clone(),
        BgBase = src.BgBase, BgRaised = src.BgRaised, BgOverlay = src.BgOverlay, BgSunken = src.BgSunken, BgElevated = src.BgElevated,
        FgPrimary = src.FgPrimary, FgSecondary = src.FgSecondary, FgTertiary = src.FgTertiary, FgDisabled = src.FgDisabled, FgInverse = src.FgInverse,
        HairSubtle = src.HairSubtle, HairDefault = src.HairDefault, HairStrong = src.HairStrong, HairControl = src.HairControl,
        OverlayHover = src.OverlayHover, OverlayPressed = src.OverlayPressed, OverlaySelected = src.OverlaySelected, Scrim = src.Scrim, ScrimHeavy = src.ScrimHeavy,
        DefaultAccent = src.DefaultAccent, Error = src.Error, Warning = src.Warning, Success = src.Success, Info = src.Info,
        Youtube = src.Youtube, Spotify = src.Spotify, CaptionHover = src.CaptionHover, CloseHover = src.CloseHover, CloseHoverFg = src.CloseHoverFg
    };

    public static RgbaColor MixRgb(RgbaColor a, RgbaColor b, double t)
    {
        t = Math.Clamp(t, 0.0, 1.0);
        return new RgbaColor(
            (byte)Math.Clamp(Math.Round(a.R + (b.R - a.R) * t), 0, 255),
            (byte)Math.Clamp(Math.Round(a.G + (b.G - a.G) * t), 0, 255),
            (byte)Math.Clamp(Math.Round(a.B + (b.B - a.B) * t), 0, 255),
            255);
    }

    public static RgbaColor Shade(RgbaColor tx, RgbaColor bg, double t, double minContrast)
    {
        var cur = t;
        for (int i = 0; i < 60; i++)
        {
            var c = MixRgb(tx, bg, cur);
            if (RgbaColor.ContrastRatio(c, bg) >= minContrast || cur <= 0.01)
                return c;
            cur = Math.Max(0.0, cur - 0.02);
        }
        return tx;
    }

    public static RgbaColor AdaptAccentTo(RgbaColor raw, RgbaColor bg, bool isLight)
    {
        var (h, s, l) = AccentSet.RgbToHsl(raw);
        var cur = raw;
        for (int i = 0; i < 100 && RgbaColor.ContrastRatio(cur, bg) < 3.0; i++)
        {
            l = isLight ? Math.Max(0.02, l - 0.01) : Math.Min(0.98, l + 0.01);
            cur = AccentSet.HslToRgb(h, s, l);
        }
        return cur;
    }

    public static ThemePalette DerivePalette(ThemeKeys keys, bool isLight, ThemePalette? fallbackBase = null, string id = "", string name = "")
    {
        var bg = keys.Background.WithAlpha(255);
        var sf = keys.Surface.WithAlpha(255);
        var tx = keys.Text.WithAlpha(255);
        var ol = keys.Outline.WithAlpha(255);
        var ac = keys.Accent.WithAlpha(255);
        var white = new RgbaColor(255, 255, 255);
        var black = new RgbaColor(0, 0, 0);

        return new ThemePalette
        {
            Id = id,
            Name = name,
            IsLight = isLight,
            Keys = new ThemeKeys { Background = bg, Surface = sf, Text = tx, Outline = ol, Accent = ac },
            BgBase = bg,
            BgRaised = sf,
            BgOverlay = isLight ? MixRgb(sf, white, 0.70) : MixRgb(sf, tx, 0.05),
            BgElevated = isLight ? MixRgb(sf, white, 0.85) : MixRgb(sf, tx, 0.09),
            BgSunken = isLight ? MixRgb(bg, tx, 0.045) : MixRgb(bg, black, 0.35),
            FgPrimary = tx,
            FgSecondary = Shade(tx, bg, 0.38, 4.6),
            FgTertiary = Shade(tx, bg, 0.58, 3.1),
            FgDisabled = MixRgb(tx, bg, 0.72),
            FgInverse = bg,
            HairSubtle = ol.WithOpacity(0.06),
            HairDefault = ol.WithOpacity(0.10),
            HairStrong = ol.WithOpacity(0.16),
            HairControl = ol.WithOpacity(isLight ? 0.22 : 0.20),
            OverlayHover = tx.WithOpacity(0.05),
            OverlayPressed = tx.WithOpacity(0.09),
            OverlaySelected = tx.WithOpacity(0.06),
            Scrim = bg.WithOpacity(0.55),
            ScrimHeavy = bg.WithOpacity(isLight ? 0.85 : 0.80),
            CaptionHover = tx.WithOpacity(0.08),
            DefaultAccent = ac,
            Error = fallbackBase?.Error ?? RgbaColor.Parse("#EF4444"),
            Warning = fallbackBase?.Warning ?? RgbaColor.Parse("#F59E0B"),
            Success = fallbackBase?.Success ?? RgbaColor.Parse("#22C55E"),
            Info = fallbackBase?.Info ?? RgbaColor.Parse("#38BDF8"),
            Youtube = fallbackBase?.Youtube ?? RgbaColor.Parse("#FF3333"),
            Spotify = fallbackBase?.Spotify ?? RgbaColor.Parse("#1ED760"),
            CloseHover = fallbackBase?.CloseHover ?? RgbaColor.Parse("#C42B1C"),
            CloseHoverFg = fallbackBase?.CloseHoverFg ?? white
        };
    }

    public static bool IsReadable(ThemePalette p, out string reason)
    {
        double cBase = RgbaColor.ContrastRatio(p.FgPrimary, p.BgBase);
        if (cBase < 4.5)
        {
            reason = $"Text on Background contrast {cBase:0.1}:1 is below 4.5:1";
            return false;
        }
        double cSurf = RgbaColor.ContrastRatio(p.FgPrimary, p.BgRaised);
        if (cSurf < 4.5)
        {
            reason = $"Text on Surface contrast {cSurf:0.1}:1 is below 4.5:1";
            return false;
        }
        double cSec = RgbaColor.ContrastRatio(p.FgSecondary, p.BgBase);
        if (cSec < 3.0)
        {
            reason = $"Secondary text contrast {cSec:0.1}:1 is below 3.0:1";
            return false;
        }
        reason = $"AA Contrast {cBase:0.1}:1";
        return true;
    }

    public static string Slug(string name)
    {
        var sb = new System.Text.StringBuilder();
        bool prevDash = false;
        foreach (char raw in (name ?? "").Trim().ToLowerInvariant())
        {
            char c = raw switch
            {
                'ı' => 'i', 'ş' => 's', 'ğ' => 'g', 'ü' => 'u', 'ö' => 'o', 'ç' => 'c',
                _ => raw
            };
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            {
                sb.Append(c);
                prevDash = false;
            }
            else if (!prevDash && sb.Length > 0)
            {
                sb.Append('-');
                prevDash = true;
            }
            if (sb.Length >= 40) break;
        }
        var s = sb.ToString().Trim('-');
        return string.IsNullOrEmpty(s) ? "custom-theme" : s;
    }

    public static string ToThemeJson(ThemePalette p)
    {
        var keys = KeysFromPalette(p);
        var obj = new
        {
            schema = "shadetube-theme/1",
            name = p.Name,
            @base = p.IsLight ? "light" : "dark",
            keys = new
            {
                background = keys.Background.ToHex(),
                surface = keys.Surface.ToHex(),
                text = keys.Text.ToHex(),
                outline = keys.Outline.ToHex(),
                accent = keys.Accent.ToHex()
            }
        };
        return JsonSerializer.Serialize(obj, new JsonSerializerOptions { WriteIndented = true })
            .Replace("\"schema\":", "\"$schema\":", StringComparison.Ordinal);
    }

    public static ThemePalette? SaveUserTheme(string userThemesDir, ThemePalette palette, out string error)
    {
        error = "";
        if (!IsReadable(palette, out var reason))
        {
            error = reason;
            return null;
        }
        Directory.CreateDirectory(userThemesDir);
        string stem = palette.IsUserCreated ? palette.Id["user:".Length..] : Slug(palette.Name);
        if (string.IsNullOrWhiteSpace(stem)) stem = Slug(palette.Name);
        if (!palette.IsUserCreated)
        {
            string candidate = stem;
            int n = 2;
            while (File.Exists(Path.Combine(userThemesDir, candidate + ".json")))
                candidate = $"{stem}-{n++}";
            stem = candidate;
        }
        var path = Path.Combine(userThemesDir, stem + ".json");
        var saved = ClonePalette(palette, "user:" + stem, string.IsNullOrWhiteSpace(palette.Name) ? "Custom Theme" : palette.Name.Trim(), palette.IsLight);
        saved.SourcePath = path;
        Storage.SafeStorage.WriteAtomic(path, ToThemeJson(saved));
        return saved;
    }

    public static ThemePalette? DuplicateToUserTheme(string userThemesDir, ThemePalette source, out string error)
    {
        var copy = ClonePalette(source, "", $"{source.Name} (2)", source.IsLight);
        return SaveUserTheme(userThemesDir, copy, out error);
    }

    public static bool DeleteUserTheme(string userThemesDir, ThemePalette palette)
    {
        if (!palette.IsUserCreated) return false;
        string stem = palette.Id["user:".Length..];
        string path = !string.IsNullOrEmpty(palette.SourcePath) ? palette.SourcePath : Path.Combine(userThemesDir, stem + ".json");
        try { if (File.Exists(path)) File.Delete(path); return true; }
        catch { return false; }
    }

    public static ThemePalette? ImportThemeFile(string filePath, string assetsDir, string userThemesDir, out string error)
    {
        error = "";
        const long MaxBytes = 256 * 1024;
        var fi = new FileInfo(filePath);
        if (!fi.Exists || fi.Length > MaxBytes)
        {
            error = "Theme file is missing or exceeds 256 KB limit.";
            return null;
        }
        var darkBase = LoadTokenFile(Path.Combine(assetsDir, "tokens", "tokens.dark.json"), "dark", "Nocturne Dark", false);
        var lightBase = LoadTokenFile(Path.Combine(assetsDir, "tokens", "tokens.light.json"), "light", "Nocturne Light", true);
        var parsed = LoadPresetOverlay(filePath, "", darkBase, lightBase);
        return SaveUserTheme(userThemesDir, parsed, out error);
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
