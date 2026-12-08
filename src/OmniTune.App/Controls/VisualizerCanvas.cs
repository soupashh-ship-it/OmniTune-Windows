using System;
using System.Windows;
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
    private AudioEngine? _engine;
    private double _lastFrameMs;
    private float _dt = 1f / 60f;
    private Func<double, bool>? _frameCb;

    // Reusable Skia objects (0 allocations per vblank frame)
    private readonly SKPaint _barPaint = new() { IsAntialias = true };
    private readonly SKPaint _ringGlow = new() { Style = SKPaintStyle.Stroke, StrokeWidth = 2f, IsAntialias = true };
    private readonly SKPaint _spokePaint = new() { StrokeWidth = 3.5f, StrokeCap = SKStrokeCap.Round, IsAntialias = true };
    private readonly SKPaint _waveGlow = new()
    {
        Style = SKPaintStyle.Stroke,
        StrokeWidth = 8f,
        MaskFilter = SKMaskFilter.CreateBlur(SKBlurStyle.Normal, 6f),
        IsAntialias = true
    };
    private readonly SKPaint _waveLine = new() { Style = SKPaintStyle.Stroke, StrokeWidth = 2.5f, IsAntialias = true };
    private readonly SKPaint _auroraPaint = new() { BlendMode = SKBlendMode.Screen, IsAntialias = true };
    private readonly SKPath _wavePath = new();

    public string Mode { get; set; } = "ring"; // bars | ring | wave | aurora

    public VisualizerCanvas()
    {
        IsVisibleChanged += (_, e) => SyncFrameLoop((bool)e.NewValue);
        Unloaded += (_, _) => SyncFrameLoop(false);
    }

    private void SyncFrameLoop(bool active)
    {
        if (active && Visibility == Visibility.Visible)
        {
            if (_frameCb == null)
            {
                _lastFrameMs = FrameClock.RealNowMs;
                _frameCb = OnFrame;
                FrameClock.Subscribe(_frameCb);
            }
        }
        else if (_frameCb != null)
        {
            FrameClock.Unsubscribe(_frameCb);
            _frameCb = null;
        }
    }

    private bool OnFrame(double nowMs)
    {
        if (Visibility != Visibility.Visible || !IsVisible)
        {
            _frameCb = null;
            return false;
        }
        _dt = Math.Clamp((float)((nowMs - _lastFrameMs) * 0.001), 0.002f, 0.05f);
        _lastFrameMs = nowMs;
        InvalidateVisual();
        return true;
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

        // Frame-rate independent exponential smoothing across 60..240 Hz displays
        float alpha = 1f - MathF.Exp(-19f * _dt);
        for (int i = 0; i < _bands.Length; i++)
            _smoothBands[i] += (_bands[i] - _smoothBands[i]) * alpha;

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

        for (int i = 0; i < count; i++)
        {
            float bh = Math.Max(4f, _smoothBands[i] * maxH);
            float x = startX + i * (barW + 4f);
            _barPaint.Color = i % 2 == 0 ? cBase : cMuted;
            canvas.DrawRoundRect(x, bottom - bh, barW, bh, 2f, 2f, _barPaint);
        }
    }

    private void DrawRing(SKCanvas canvas, int w, int h, SKColor cBase, SKColor cMuted)
    {
        float cx = w * 0.5f, cy = h * 0.46f;
        float baseR = Math.Min(w, h) * 0.18f;
        float maxExt = Math.Min(w, h) * 0.17f;

        _ringGlow.Color = cMuted;
        canvas.DrawCircle(cx, cy, baseR, _ringGlow);

        _spokePaint.Color = cBase;
        int count = _smoothBands.Length;
        for (int i = 0; i < count; i++)
        {
            float ang = (i / (float)count) * MathF.PI * 2f - MathF.PI * 0.5f;
            float len = 6f + _smoothBands[i] * maxExt;
            float cos = MathF.Cos(ang), sin = MathF.Sin(ang);
            canvas.DrawLine(cx + cos * (baseR + 4f), cy + sin * (baseR + 4f),
                cx + cos * (baseR + 4f + len), cy + sin * (baseR + 4f + len), _spokePaint);
        }
    }

    private void DrawWave(SKCanvas canvas, int w, int h, SKColor cBase, SKColor cMuted)
    {
        float cy = h * 0.48f;
        float amp = h * 0.22f;
        _wavePath.Rewind();
        for (int i = 0; i < _wave.Length; i++)
        {
            float x = (i / (float)(_wave.Length - 1)) * w;
            float y = cy + _wave[i] * amp;
            if (i == 0) _wavePath.MoveTo(x, y);
            else _wavePath.LineTo(x, y);
        }
        _waveGlow.Color = cMuted;
        _waveLine.Color = cBase;
        canvas.DrawPath(_wavePath, _waveGlow);
        canvas.DrawPath(_wavePath, _waveLine);
    }

    private void DrawAurora(SKCanvas canvas, int w, int h, SKColor cBase, OmniTune.Core.Theme.ThemePalette p)
    {
        double t = FrameClock.RealNowMs * 0.001;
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
            _auroraPaint.Shader = shader;
            canvas.DrawCircle(cx, cy, rad, _auroraPaint);
        }
        _auroraPaint.Shader = null;
    }
}
