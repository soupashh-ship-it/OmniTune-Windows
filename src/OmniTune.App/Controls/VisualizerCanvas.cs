using System;
using System.Windows;
using System.Windows.Threading;
using OmniTune.App.Theme;
using OmniTune.Audio;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

public sealed class VisualizerCanvas : SKElement
{
    private readonly float[] _bands = new float[64];
    private readonly float[] _smoothBands = new float[64];
    private readonly float[] _wave = new float[256];
    private readonly DispatcherTimer _timer;
    private AudioEngine? _engine;

    public string Mode { get; set; } = "ring"; // bars | ring | wave | aurora

    public VisualizerCanvas()
    {
        _timer = new DispatcherTimer(DispatcherPriority.Render) { Interval = TimeSpan.FromMilliseconds(16) };
        _timer.Tick += (_, _) =>
        {
            if (Visibility == Visibility.Visible) InvalidateVisual();
        };
        IsVisibleChanged += (_, e) =>
        {
            if ((bool)e.NewValue) _timer.Start();
            else _timer.Stop();
        };
    }

    public void AttachEngine(AudioEngine engine) => _engine = engine;

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);

        int w = e.Info.Width;
        int h = e.Info.Height;
        if (w <= 0 || h <= 0) return;

        if (_engine != null)
        {
            _engine.ReadSpectrumBands(_bands);
            _engine.ReadWaveform(_wave);
        }

        for (int i = 0; i < _bands.Length; i++)
            _smoothBands[i] = _smoothBands[i] * 0.72f + _bands[i] * 0.28f;

        var acc = ThemeManager.Instance.CurrentAccent;
        var p = ThemeManager.Instance.CurrentPalette;
        var cBase = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 230);
        var cMuted = new SKColor(acc.Muted.R, acc.Muted.G, acc.Muted.B, 140);

        switch (Mode)
        {
            case "bars": DrawBars(canvas, w, h, cBase, cMuted); break;
            case "wave": DrawWave(canvas, w, h, cBase, cMuted); break;
            case "aurora": DrawAurora(canvas, w, h, cBase, p); break;
            default: DrawRing(canvas, w, h, cBase, cMuted); break;
        }
    }

    private void DrawBars(SKCanvas canvas, int w, int h, SKColor cBase, SKColor cMuted)
    {
        int count = _smoothBands.Length;
        float barW = Math.Max(3f, (w * 0.8f) / count - 4f);
        float startX = w * 0.1f;
        float bottom = h * 0.78f;
        float maxH = h * 0.5f;

        using var paint = new SKPaint { IsAntialias = true };
        for (int i = 0; i < count; i++)
        {
            float bh = Math.Max(4f, _smoothBands[i] * maxH);
            float x = startX + i * (barW + 4f);
            paint.Color = i % 2 == 0 ? cBase : cMuted;
            canvas.DrawRoundRect(x, bottom - bh, barW, bh, 2f, 2f, paint);
        }
    }

    private void DrawRing(SKCanvas canvas, int w, int h, SKColor cBase, SKColor cMuted)
    {
        float cx = w * 0.5f, cy = h * 0.46f;
        float baseR = Math.Min(w, h) * 0.18f;
        float maxExt = Math.Min(w, h) * 0.17f;

        using var ringGlow = new SKPaint
        {
            Color = cMuted,
            Style = SKPaintStyle.Stroke,
            StrokeWidth = 2f,
            IsAntialias = true
        };
        canvas.DrawCircle(cx, cy, baseR, ringGlow);

        using var spokePaint = new SKPaint
        {
            Color = cBase,
            StrokeWidth = 3.5f,
            StrokeCap = SKStrokeCap.Round,
            IsAntialias = true
        };
        int count = _smoothBands.Length;
        for (int i = 0; i < count; i++)
        {
            float ang = (i / (float)count) * MathF.PI * 2f - MathF.PI * 0.5f;
            float len = 6f + _smoothBands[i] * maxExt;
            float x0 = cx + MathF.Cos(ang) * (baseR + 4f);
            float y0 = cy + MathF.Sin(ang) * (baseR + 4f);
            float x1 = cx + MathF.Cos(ang) * (baseR + 4f + len);
            float y1 = cy + MathF.Sin(ang) * (baseR + 4f + len);
            canvas.DrawLine(x0, y0, x1, y1, spokePaint);
        }
    }

    private void DrawWave(SKCanvas canvas, int w, int h, SKColor cBase, SKColor cMuted)
    {
        float cy = h * 0.48f;
        float amp = h * 0.22f;
        using var path = new SKPath();
        for (int i = 0; i < _wave.Length; i++)
        {
            float x = (i / (float)(_wave.Length - 1)) * w;
            float y = cy + _wave[i] * amp;
            if (i == 0) path.MoveTo(x, y);
            else path.LineTo(x, y);
        }
        using var glow = new SKPaint
        {
            Color = cMuted,
            Style = SKPaintStyle.Stroke,
            StrokeWidth = 8f,
            MaskFilter = SKMaskFilter.CreateBlur(SKBlurStyle.Normal, 6f),
            IsAntialias = true
        };
        using var line = new SKPaint
        {
            Color = cBase,
            Style = SKPaintStyle.Stroke,
            StrokeWidth = 2.5f,
            IsAntialias = true
        };
        canvas.DrawPath(path, glow);
        canvas.DrawPath(path, line);
    }

    private void DrawAurora(SKCanvas canvas, int w, int h, SKColor cBase, OmniTune.Core.Theme.ThemePalette p)
    {
        double t = DateTime.UtcNow.TimeOfDay.TotalSeconds;
        float bass = (_smoothBands[1] + _smoothBands[2] + _smoothBands[3]) / 3f;
        float mid = (_smoothBands[16] + _smoothBands[20] + _smoothBands[24]) / 3f;

        for (int layer = 0; layer < 3; layer++)
        {
            float cx = w * (0.3f + layer * 0.2f) + MathF.Sin((float)(t * 0.7 + layer)) * w * 0.08f;
            float cy = h * 0.45f + MathF.Cos((float)(t * 0.5 + layer * 1.4)) * h * 0.08f;
            float rad = Math.Min(w, h) * (0.25f + (layer == 0 ? bass : mid) * 0.25f);
            var col = layer == 1 ? new SKColor(p.FgSecondary.R, p.FgSecondary.G, p.FgSecondary.B, 90) : cBase.WithAlpha(110);

            using var shader = SKShader.CreateRadialGradient(
                new SKPoint(cx, cy), rad, [col, SKColors.Transparent], SKShaderTileMode.Clamp);
            using var paint = new SKPaint { Shader = shader, BlendMode = SKBlendMode.Screen };
            canvas.DrawCircle(cx, cy, rad, paint);
        }
    }
}
