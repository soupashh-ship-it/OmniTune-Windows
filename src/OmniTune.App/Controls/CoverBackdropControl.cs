using System;
using System.IO;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using OmniTune.App.Theme;
using OmniTune.Core;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

/// <summary>
/// 12fps animated 4-blob Lissajous ambient backdrop with 48px k-means 5-color extraction,
/// WCAG contrast band fitting (7:1 primary, 4.5:1 secondary, 6% margin), and subtle procedural grain
/// (1:1 ShadeTube CoverBackdrop / CoverGradient parity).
/// </summary>
public sealed class CoverBackdropControl : SKElement
{
    private readonly record struct Blob(float Hx, float Hy, float Ax, float Ay, float Wx, float Wy, float Px, float Py, float R);

    private static readonly Blob[] Blobs =
    [
        new(0.16f, 0.20f, 0.14f, 0.16f, 0.071f, 0.053f, 0.0f, 1.3f, 0.78f),
        new(0.86f, 0.24f, 0.12f, 0.20f, 0.059f, 0.083f, 2.1f, 0.4f, 0.70f),
        new(0.30f, 0.88f, 0.18f, 0.12f, 0.047f, 0.067f, 4.0f, 2.6f, 0.74f),
        new(0.80f, 0.82f, 0.14f, 0.18f, 0.077f, 0.041f, 1.1f, 5.2f, 0.62f)
    ];

    private static readonly float[] DarkShare = [0.48f, 1.0f, 0.86f, 0.74f, 0.64f];
    private static readonly float[] LightLift = [0.62f, 0.0f, 0.14f, 0.26f, 0.38f];
    private static readonly float[] SrgbLut = BuildSrgbLut();

    private (float R, float G, float B)[] _fromPal = new (float, float, float)[5];
    private (float R, float G, float B)[] _toPal = new (float, float, float)[5];
    private (float R, float G, float B)[] _curPal = new (float, float, float)[5];

    private double _fadeStartMs;
    private float _phaseSec;
    private double _lastStepMs;
    private bool _playing;
    private string? _lastUrl;
    private CancellationTokenSource? _fetchCts;
    private Func<double, bool>? _frameCb;
    private byte[] _texBytes = [];
    private int _texW, _texH;
    private readonly SKPaint _texPaint = new() { IsAntialias = false };

    public CoverBackdropControl()
    {
        IsHitTestVisible = false;
        ResetToThemeFallback();
        Loaded += (_, _) => { ThemeManager.Instance.OnThemeChanged += ResetToThemeFallback; ThemeManager.Instance.OnAccentChanged += ResetToThemeFallback; EnsureLoop(); };
        Unloaded += (_, _) => { ThemeManager.Instance.OnThemeChanged -= ResetToThemeFallback; ThemeManager.Instance.OnAccentChanged -= ResetToThemeFallback; StopLoop(); _fetchCts?.Cancel(); };
        IsVisibleChanged += (_, _) => EnsureLoop();
    }

    public void SetPlaying(bool playing)
    {
        _playing = playing;
        EnsureLoop();
    }

    public void SetCoverUrl(string? url)
    {
        if (string.Equals(url, _lastUrl, StringComparison.Ordinal)) return;
        _lastUrl = url;
        _fetchCts?.Cancel();
        _fetchCts = new CancellationTokenSource();
        var ct = _fetchCts.Token;

        if (string.IsNullOrWhiteSpace(url))
        {
            ApplyFittedTarget(DefaultPaletteFromTheme());
            return;
        }

        _ = Task.Run(async () =>
        {
            try
            {
                byte[]? bytes = null;
                if (File.Exists(url)) bytes = await File.ReadAllBytesAsync(url, ct);
                else if (url.StartsWith("http", StringComparison.OrdinalIgnoreCase))
                {
                    using var resp = await HttpHelper.Client.GetAsync(url, ct);
                    if (resp.IsSuccessStatusCode) bytes = await resp.Content.ReadAsByteArrayAsync(ct);
                }
                if (bytes == null || ct.IsCancellationRequested) return;

                using var bmp = SKBitmap.Decode(bytes);
                if (bmp == null) return;
                var raw5 = Extract5Colors48px(bmp);
                var fitted = FitToWcaGBand(raw5);
                if (!ct.IsCancellationRequested)
                    await Dispatcher.InvokeAsync(() => ApplyFittedTarget(fitted));
            }
            catch { }
        }, ct);
    }

    private void ResetToThemeFallback() => ApplyFittedTarget(DefaultPaletteFromTheme());

    private void ApplyFittedTarget((float R, float G, float B)[] next)
    {
        Array.Copy(_curPal, _fromPal, 5);
        Array.Copy(next, _toPal, 5);
        _fadeStartMs = FrameClock.RealNowMs;
        EnsureLoop();
        InvalidateVisual();
    }

    private void EnsureLoop()
    {
        if (!IsVisible || Motion.IsReduced) { StopLoop(); return; }
        bool fading = FrameClock.RealNowMs - _fadeStartMs < 1200.0;
        if (!_playing && !fading) { StopLoop(); return; }
        if (_frameCb != null) return;

        _lastStepMs = FrameClock.RealNowMs;
        _frameCb = now =>
        {
            if (!IsVisible || Motion.IsReduced) { _frameCb = null; return false; }
            double dt = now - _lastStepMs;
            bool isFading = now - _fadeStartMs < 1200.0;
            double stepMs = isFading ? 30.0 : (1000.0 / 12.0); // 12 fps drift, 33 fps during 1200ms palette fade
            if (dt >= stepMs)
            {
                _lastStepMs = now;
                if (_playing) _phaseSec += (float)(dt * 0.001);
                UpdateCurrentPalette(now);
                InvalidateVisual();
            }
            if (!isFading && !_playing) { _frameCb = null; return false; }
            return true;
        };
        FrameClock.Subscribe(_frameCb);
    }

    private void StopLoop()
    {
        if (_frameCb != null) { FrameClock.Unsubscribe(_frameCb); _frameCb = null; }
    }

    private void UpdateCurrentPalette(double nowMs)
    {
        float t = Math.Clamp((float)((nowMs - _fadeStartMs) / 1200.0), 0f, 1f);
        float s = t * t * (3f - 2f * t);
        for (int i = 0; i < 5; i++)
        {
            _curPal[i] = (
                _fromPal[i].R + (_toPal[i].R - _fromPal[i].R) * s,
                _fromPal[i].G + (_toPal[i].G - _fromPal[i].G) * s,
                _fromPal[i].B + (_toPal[i].B - _fromPal[i].B) * s);
        }
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        int w = e.Info.Width;
        int h = e.Info.Height;
        if (w <= 0 || h <= 0) return;

        UpdateCurrentPalette(FrameClock.RealNowMs);

        int tw = Math.Clamp(w / 10, 8, 400);
        int th = Math.Clamp(h / 10, 8, 300);
        if (_texW != tw || _texH != th || _texBytes.Length != tw * th * 4)
        {
            _texW = tw;
            _texH = th;
            _texBytes = new byte[tw * th * 4];
        }

        float aspect = (float)tw / th;
        Span<(float X, float Y)> pos = stackalloc (float, float)[4];
        for (int b = 0; b < 4; b++)
        {
            ref readonly var bl = ref Blobs[b];
            pos[b] = (
                (bl.Hx + bl.Ax * MathF.Sin(bl.Wx * _phaseSec + bl.Px)) * aspect,
                bl.Hy + bl.Ay * MathF.Cos(bl.Wy * _phaseSec + bl.Py));
        }

        var pal = ThemeManager.Instance.CurrentPalette;
        bool isDark = SrgbLuma(pal.BgBase.R / 255f, pal.BgBase.G / 255f, pal.BgBase.B / 255f) < 0.5f;
        float grainAmp = isDark ? 0.034f : 0.022f;

        int p = 0;
        for (int y = 0; y < th; y++)
        {
            float v = (y + 0.5f) / th;
            for (int x = 0; x < tw; x++)
            {
                float u = ((x + 0.5f) / tw) * aspect;
                float rAcc = _curPal[0].R * 0.42f;
                float gAcc = _curPal[0].G * 0.42f;
                float bAcc = _curPal[0].B * 0.42f;
                float wSum = 0.42f;

                for (int b = 0; b < 4; b++)
                {
                    float dx = u - pos[b].X;
                    float dy = v - pos[b].Y;
                    float rInv = 1f / Blobs[b].R;
                    float d2 = (dx * dx + dy * dy) * rInv * rInv;
                    float q = 1f / (1f + 1.15f * d2);
                    float bw = q * q * q;
                    rAcc += _curPal[b + 1].R * bw;
                    gAcc += _curPal[b + 1].G * bw;
                    bAcc += _curPal[b + 1].B * bw;
                    wSum += bw;
                }

                float inv = 1f / wSum;
                float grain = (((((x * 73856093) ^ (y * 19349663)) & 255) / 255f) - 0.5f) * grainAmp;
                byte br = ToSrgbByte(rAcc * inv + grain);
                byte bg = ToSrgbByte(gAcc * inv + grain);
                byte bb = ToSrgbByte(bAcc * inv + grain);

                _texBytes[p++] = bb; // BGRA
                _texBytes[p++] = bg;
                _texBytes[p++] = br;
                _texBytes[p++] = 255;
            }
        }

        using var img = SKImage.FromPixelCopy(new SKImageInfo(tw, th, SKColorType.Bgra8888, SKAlphaType.Opaque), _texBytes, tw * 4);
        canvas.DrawImage(img, new SKRect(0, 0, w, h), new SKSamplingOptions(SKCubicResampler.CatmullRom), _texPaint);
    }

    private static (float R, float G, float B)[] DefaultPaletteFromTheme()
    {
        var pal = ThemeManager.Instance.CurrentPalette;
        var acc = ThemeManager.Instance.CurrentAccent;
        var a = (ToLin(acc.Base.R / 255f), ToLin(acc.Base.G / 255f), ToLin(acc.Base.B / 255f));
        var bg = (ToLin(pal.BgBase.R / 255f), ToLin(pal.BgBase.G / 255f), ToLin(pal.BgBase.B / 255f));
        return FitToWcaGBand([bg, a, Lerp(a, bg, 0.3f), Lerp(a, bg, 0.55f), bg]);
    }

    private static (float R, float G, float B)[] Extract5Colors48px(SKBitmap src)
    {
        using var scaled = src.Resize(new SKImageInfo(48, 48, SKColorType.Bgra8888, SKAlphaType.Opaque), SKSamplingOptions.Default);
        if (scaled == null) return DefaultPaletteFromTheme();
        var bins = new float[4096];
        var sumR = new float[4096];
        var sumG = new float[4096];
        var sumB = new float[4096];
        for (int y = 0; y < 48; y++)
            for (int x = 0; x < 48; x++)
            {
                var c = scaled.GetPixel(x, y);
                float r = c.Red / 255f, g = c.Green / 255f, b = c.Blue / 255f;
                float mx = Math.Max(r, Math.Max(g, b)), mn = Math.Min(r, Math.Min(g, b));
                float w = 1f + 1.5f * (mx - mn);
                int idx = ((c.Red >> 4) << 8) | ((c.Green >> 4) << 4) | (c.Blue >> 4);
                bins[idx] += w;
                sumR[idx] += r * w;
                sumG[idx] += g * w;
                sumB[idx] += b * w;
            }

        // Greedy distinct seed selection + 2 k-means refinement rounds
        var pts = new System.Collections.Generic.List<(float R, float G, float B, float W)>();
        for (int i = 0; i < 4096; i++)
            if (bins[i] > 0) pts.Add((sumR[i] / bins[i], sumG[i] / bins[i], sumB[i] / bins[i], bins[i]));
        pts.Sort((a, b) => b.W.CompareTo(a.W));

        var seeds = new (float R, float G, float B)[5];
        int filled = 0;
        foreach (var pt in pts)
        {
            bool far = true;
            for (int s = 0; s < filled; s++)
            {
                float d2 = (pt.R - seeds[s].R) * (pt.R - seeds[s].R) + (pt.G - seeds[s].G) * (pt.G - seeds[s].G) + (pt.B - seeds[s].B) * (pt.B - seeds[s].B);
                if (d2 < 0.14f * 0.14f) { far = false; break; }
            }
            if (far) { seeds[filled++] = (pt.R, pt.G, pt.B); if (filled == 5) break; }
        }
        while (filled < 5 && pts.Count > 0)
        {
            seeds[filled] = (pts[Math.Min(filled, pts.Count - 1)].R, pts[Math.Min(filled, pts.Count - 1)].G, pts[Math.Min(filled, pts.Count - 1)].B);
            filled++;
        }

        // 2 rounds of k-means
        for (int r = 0; r < 2; r++)
        {
            var sr = new float[5]; var sg = new float[5]; var sb = new float[5]; var sw = new float[5];
            foreach (var pt in pts)
            {
                int best = 0; float bd = float.MaxValue;
                for (int k = 0; k < 5; k++)
                {
                    float d = (pt.R - seeds[k].R) * (pt.R - seeds[k].R) + (pt.G - seeds[k].G) * (pt.G - seeds[k].G) + (pt.B - seeds[k].B) * (pt.B - seeds[k].B);
                    if (d < bd) { bd = d; best = k; }
                }
                sr[best] += pt.R * pt.W; sg[best] += pt.G * pt.W; sb[best] += pt.B * pt.W; sw[best] += pt.W;
            }
            for (int k = 0; k < 5; k++)
                if (sw[k] > 0) seeds[k] = (ToLin(sr[k] / sw[k]), ToLin(sg[k] / sw[k]), ToLin(sb[k] / sw[k]));
        }
        return seeds;
    }

    private static (float R, float G, float B)[] FitToWcaGBand((float R, float G, float B)[] linearColors)
    {
        var pal = ThemeManager.Instance.CurrentPalette;
        var bg = (ToLin(pal.BgBase.R / 255f), ToLin(pal.BgBase.G / 255f), ToLin(pal.BgBase.B / 255f));
        float bgY = Luma(bg);
        bool dark = bgY < 0.25f;
        float yPri = Luma((ToLin(pal.FgPrimary.R / 255f), ToLin(pal.FgPrimary.G / 255f), ToLin(pal.FgPrimary.B / 255f)));
        float ySec = Luma((ToLin(pal.FgSecondary.R / 255f), ToLin(pal.FgSecondary.G / 255f), ToLin(pal.FgSecondary.B / 255f)));

        float maxY = Math.Min((yPri + 0.05f) / 7.0f - 0.05f, (ySec + 0.05f) / 4.5f - 0.05f) * 0.94f;
        float minY = Math.Max((yPri + 0.05f) * 7.0f - 0.05f, (ySec + 0.05f) * 4.5f - 0.05f);
        minY += (1f - minY) * 0.06f;

        var res = new (float R, float G, float B)[5];
        for (int i = 0; i < 5; i++)
        {
            var c = Lerp(linearColors[i], bg, 0.12f);
            float cy = Math.Max(1e-4f, Luma(c));
            if (dark)
            {
                float cap = Math.Clamp(Math.Max(bgY, maxY) * DarkShare[i], 0.01f, 0.55f);
                if (cy > cap)
                {
                    float s = cap / cy;
                    c = (c.R * s, c.G * s, c.B * s);
                }
            }
            else
            {
                float floor = Math.Clamp(minY + (1f - minY) * LightLift[i], 0.35f, 0.98f);
                if (cy < floor)
                    c = Lerp(c, (1f, 1f, 1f), Math.Clamp((floor - cy) / (1f - cy + 1e-4f), 0f, 1f));
            }
            res[i] = c;
        }
        return res;
    }

    private static (float R, float G, float B) Lerp((float R, float G, float B) a, (float R, float G, float B) b, float t) =>
        (a.R + (b.R - a.R) * t, a.G + (b.G - a.G) * t, a.B + (b.B - a.B) * t);

    private static float ToLin(float v) => v <= 0.04045f ? v / 12.92f : MathF.Pow((v + 0.055f) / 1.055f, 2.4f);
    private static float Luma((float R, float G, float B) c) => 0.2126f * c.R + 0.7152f * c.G + 0.0722f * c.B;
    private static float SrgbLuma(float r, float g, float b) => Luma((ToLin(r), ToLin(g), ToLin(b)));

    private static float[] BuildSrgbLut()
    {
        var lut = new float[4097];
        for (int i = 0; i < 4097; i++)
        {
            float lin = i / 4096f;
            lut[i] = lin <= 0.0031308f ? lin * 12.92f : 1.055f * MathF.Pow(lin, 1f / 2.4f) - 0.055f;
        }
        return lut;
    }

    private static byte ToSrgbByte(float lin)
    {
        int idx = Math.Clamp((int)(lin * 4096f + 0.5f), 0, 4096);
        return (byte)Math.Clamp((int)(SrgbLut[idx] * 255f + 0.5f), 0, 255);
    }
}
