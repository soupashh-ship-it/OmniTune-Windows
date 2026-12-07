using System;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Services.Analytics;
using SkiaSharp;

namespace OmniTune.App.Services;

public enum ShareCardTheme { Dark, Light, CoverGradient }

public static class ShareCardService
{
    public static async Task<byte[]> RenderTrackLyricsCardAsync(
        Track track,
        string quoteLines,
        ShareCardTheme theme = ShareCardTheme.CoverGradient)
    {
        const int W = 1080, H = 1350;
        byte[]? artBytes = await LoadCoverBytesAsync(MediaImage.Pick(track.Album.Images, 640)?.Url);

        using var surf = SKSurface.Create(new SKImageInfo(W, H));
        var c = surf.Canvas;
        PaintBackground(c, W, H, theme, artBytes, out var fg, out var fgSub, out var accent);

        if (artBytes != null)
        {
            using var artBmp = SKBitmap.Decode(artBytes);
            if (artBmp != null)
            {
                var artRect = new SKRect(84, 84, 304, 304);
                c.Save();
                c.ClipRoundRect(new SKRoundRect(artRect, 18, 18));
                c.DrawBitmap(artBmp, artRect);
                c.Restore();
            }
        }

        using var boldType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Bold);
        using var regType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Normal);
        using var titleFont = new SKFont(boldType, 44);
        using var subFont = new SKFont(regType, 30);
        using var titlePaint = new SKPaint { Color = fg, IsAntialias = true };
        using var subPaint = new SKPaint { Color = fgSub, IsAntialias = true };
        c.DrawText(Truncate(track.Name, 28), 336, 174, SKTextAlign.Left, titleFont, titlePaint);
        c.DrawText(Truncate(track.ArtistLine, 34), 336, 224, SKTextAlign.Left, subFont, subPaint);

        using var rulePaint = new SKPaint { Color = fgSub.WithAlpha(60), StrokeWidth = 2 };
        c.DrawLine(84, 356, W - 84, 356, rulePaint);

        var lines = (quoteLines ?? "").Split('\n', StringSplitOptions.RemoveEmptyEntries);
        using var lyricFont = new SKFont(boldType, 54);
        using var lyricPaint = new SKPaint { Color = fg, IsAntialias = true };
        float y = 460;
        foreach (var line in lines.Take(6))
        {
            foreach (var wrapped in WrapText(line.Trim(), 30))
            {
                if (y > H - 200) break;
                c.DrawText(wrapped, 84, y, SKTextAlign.Left, lyricFont, lyricPaint);
                y += 74;
            }
            y += 14;
        }

        DrawBrandFooter(c, W, H, fgSub, accent);
        using var img = surf.Snapshot();
        using var data = img.Encode(SKEncodedImageFormat.Png, 100);
        return data.ToArray();
    }

    public static async Task<byte[]> RenderYearReviewCardAsync(YearReviewSummary review)
    {
        const int W = 1080, H = 1920;
        string? topCover = review.TopAlbums.FirstOrDefault().CoverUrl;
        if (string.IsNullOrEmpty(topCover) && review.TopTracks.Count > 0)
            topCover = MediaImage.Pick(review.TopTracks[0].Track.Album.Images, 640)?.Url;
        byte[]? artBytes = await LoadCoverBytesAsync(topCover);

        using var surf = SKSurface.Create(new SKImageInfo(W, H));
        var c = surf.Canvas;
        PaintBackground(c, W, H, ShareCardTheme.CoverGradient, artBytes, out var fg, out var fgSub, out var accent);

        using var monoType = SKTypeface.FromFamilyName("Consolas", SKFontStyle.Bold);
        using var boldType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Bold);
        using var regType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Normal);

        using var monoFont = new SKFont(monoType, 30);
        using var monoPaint = new SKPaint { Color = accent, IsAntialias = true };
        var titleText = review.Rolling ? "LAST 12 MONTHS IN REVIEW" : $"{review.Year} YEAR IN REVIEW";
        c.DrawText(titleText, 84, 150, SKTextAlign.Left, monoFont, monoPaint);

        using var bigFont = new SKFont(boldType, 112);
        using var fgPaint = new SKPaint { Color = fg, IsAntialias = true };
        c.DrawText($"{review.TotalMs / 3600000.0:0.0} hrs", 84, 300, SKTextAlign.Left, bigFont, fgPaint);

        using var subFont = new SKFont(regType, 36);
        using var subPaint = new SKPaint { Color = fgSub, IsAntialias = true };
        c.DrawText($"{review.Streams:N0} streams · {review.DistinctArtists} artists · {review.LongestStreakDays}-day streak", 84, 366, SKTextAlign.Left, subFont, subPaint);

        using var secFont = new SKFont(monoType, 28);
        using var rowFont = new SKFont(boldType, 42);

        c.DrawText("TOP ARTISTS", 84, 520, SKTextAlign.Left, secFont, monoPaint);
        float y = 590;
        for (int i = 0; i < Math.Min(5, review.TopArtists.Count); i++)
        {
            c.DrawText($"{i + 1}. {Truncate(review.TopArtists[i].Name, 26)}", 84, y, SKTextAlign.Left, rowFont, fgPaint);
            y += 74;
        }

        c.DrawText("TOP SONGS", 84, 1080, SKTextAlign.Left, secFont, monoPaint);
        y = 1150;
        for (int i = 0; i < Math.Min(5, review.TopTracks.Count); i++)
        {
            var t = review.TopTracks[i].Track;
            c.DrawText($"{i + 1}. {Truncate(t.Name, 28)}", 84, y, SKTextAlign.Left, rowFont, fgPaint);
            y += 74;
        }

        DrawBrandFooter(c, W, H, fgSub, accent);
        using var img = surf.Snapshot();
        using var data = img.Encode(SKEncodedImageFormat.Png, 100);
        return data.ToArray();
    }

    private static void PaintBackground(SKCanvas c, int w, int h, ShareCardTheme theme, byte[]? artBytes,
        out SKColor fg, out SKColor fgSub, out SKColor accent)
    {
        if (theme == ShareCardTheme.Light)
        {
            c.Clear(new SKColor(246, 246, 248));
            fg = new SKColor(18, 18, 22);
            fgSub = new SKColor(95, 95, 108);
            accent = new SKColor(34, 34, 42);
            return;
        }
        fg = new SKColor(246, 246, 250);
        fgSub = new SKColor(195, 195, 210);
        accent = new SKColor(221, 255, 71);

        var cTop = new SKColor(22, 24, 32);
        var cBot = new SKColor(10, 10, 14);
        if (theme == ShareCardTheme.CoverGradient && artBytes != null)
        {
            using var bmp = SKBitmap.Decode(artBytes);
            if (bmp != null && bmp.Width > 0 && bmp.Height > 0)
            {
                var px = bmp.GetPixel(bmp.Width / 2, bmp.Height / 2);
                cTop = new SKColor((byte)(px.Red / 3 + 18), (byte)(px.Green / 3 + 18), (byte)(px.Blue / 3 + 24));
                cBot = new SKColor((byte)(px.Red / 6 + 8), (byte)(px.Green / 6 + 8), (byte)(px.Blue / 6 + 12));
            }
        }
        using var grad = SKShader.CreateLinearGradient(new SKPoint(0, 0), new SKPoint(w, h), [cTop, cBot], SKShaderTileMode.Clamp);
        using var p = new SKPaint { Shader = grad };
        c.DrawRect(0, 0, w, h, p);
    }

    private static void DrawBrandFooter(SKCanvas c, int w, int h, SKColor fgSub, SKColor accent)
    {
        using var accPaint = new SKPaint { Color = accent, IsAntialias = true };
        c.DrawRoundRect(84, h - 110, 10, 32, 3, 3, accPaint);
        c.DrawRoundRect(100, h - 122, 10, 44, 3, 3, accPaint);
        c.DrawRoundRect(116, h - 114, 10, 36, 3, 3, accPaint);
        using var brandType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Bold);
        using var brandFont = new SKFont(brandType, 30);
        using var brandPaint = new SKPaint { Color = fgSub, IsAntialias = true };
        c.DrawText("OMNITUNE", 146, h - 82, SKTextAlign.Left, brandFont, brandPaint);
    }

    private static async Task<byte[]?> LoadCoverBytesAsync(string? url)
    {
        if (string.IsNullOrWhiteSpace(url)) return null;
        try
        {
            if (File.Exists(url)) return await File.ReadAllBytesAsync(url);
            return await HttpHelper.Client.GetByteArrayAsync(url);
        }
        catch { return null; }
    }

    private static string Truncate(string s, int max) => s.Length <= max ? s : s[..(max - 1)] + "…";

    private static IEnumerable<string> WrapText(string text, int maxChars)
    {
        var words = text.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        var line = "";
        foreach (var w in words)
        {
            if (line.Length + w.Length + 1 > maxChars && line.Length > 0)
            {
                yield return line;
                line = w;
            }
            else line = line.Length == 0 ? w : $"{line} {w}";
        }
        if (line.Length > 0) yield return line;
    }

    public static void CopyPngToClipboard(byte[] pngBytes)
    {
        var bi = new BitmapImage();
        bi.BeginInit();
        bi.CacheOption = BitmapCacheOption.OnLoad;
        bi.StreamSource = new MemoryStream(pngBytes);
        bi.EndInit();
        bi.Freeze();
        var data = new DataObject();
        data.SetImage(bi);
        data.SetData("PNG", new MemoryStream(pngBytes));
        Clipboard.SetDataObject(data, true);
    }

    public static string? SavePngDialog(byte[] pngBytes, string defaultFileName)
    {
        var dlg = new SaveFileDialog
        {
            Filter = "PNG Image|*.png",
            FileName = defaultFileName,
            InitialDirectory = Environment.GetFolderPath(Environment.SpecialFolder.MyPictures)
        };
        if (dlg.ShowDialog() != true) return null;
        File.WriteAllBytes(dlg.FileName, pngBytes);
        return dlg.FileName;
    }
}
