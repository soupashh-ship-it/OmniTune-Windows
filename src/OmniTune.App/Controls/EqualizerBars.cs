using System;
using OmniTune.App.Theme;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

/// <summary>
/// 4-bar playing equalizer indicator (matches ShadeTube ui/Micro.cpp dual-sine phase motion).
/// Driven synchronously on VSync FrameClock with shared phase across all visible instances and zero per-frame allocations.
/// </summary>
public sealed class EqualizerBars : SKElement
{
    private static readonly float[] Phases = [0f, 0.6f, 1.2f, 1.9f];
    private static readonly float[] StillLevels = [0.55f, 0.85f, 1.0f, 0.7f];

    // Shared clock so every equalizer on screen stays phase-locked and decelerates together on pause
    private static double _sharedClockMs;
    private static double _sharedLastMs;

    private bool _playing;
    private float _speed;
    private double _lastFrameMs;
    private Func<double, bool>? _frameCb;
    private readonly SKPaint _barPaint = new() { IsAntialias = true };

    public EqualizerBars()
    {
        Width = 14;
        Height = 14;

        void Redraw() => Dispatcher.InvokeAsync(InvalidateVisual);
        Loaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged += Redraw;
            ThemeManager.Instance.OnAccentChanged += Redraw;
            SyncTimer();
        };
        Unloaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged -= Redraw;
            ThemeManager.Instance.OnAccentChanged -= Redraw;
            StopTimer();
        };
        IsVisibleChanged += (_, _) => SyncTimer();
    }

    public bool IsPlaying
    {
        get => _playing;
        set
        {
            if (_playing == value) return;
            _playing = value;
            if (Motion.IsReduced) _speed = value ? 1f : 0f;
            SyncTimer();
            InvalidateVisual();
        }
    }

    private void StopTimer()
    {
        if (_frameCb != null)
        {
            FrameClock.Unsubscribe(_frameCb);
            _frameCb = null;
        }
    }

    private void SyncTimer()
    {
        if (!IsVisible || Motion.IsReduced)
        {
            StopTimer();
            return;
        }
        if (_playing || _speed > 0.01f)
        {
            if (_frameCb == null)
            {
                _lastFrameMs = FrameClock.RealNowMs;
                _frameCb = OnFrame;
                FrameClock.Subscribe(_frameCb);
            }
        }
        else
        {
            StopTimer();
        }
    }

    private bool OnFrame(double nowMs)
    {
        if (!IsVisible || Motion.IsReduced)
        {
            _frameCb = null;
            return false;
        }

        double dt = Math.Clamp(nowMs - _lastFrameMs, 1.0, 100.0);
        _lastFrameMs = nowMs;

        float target = _playing ? 1f : 0f;
        float step = (float)(dt / Motion.MediumMs);
        if (_speed < target) _speed = Math.Min(target, _speed + step);
        else if (_speed > target) _speed = Math.Max(target, _speed - step);

        if (nowMs > _sharedLastMs)
        {
            double sharedDt = Math.Clamp(nowMs - _sharedLastMs, 1.0, 100.0);
            _sharedLastMs = nowMs;
            _sharedClockMs += sharedDt * _speed;
        }

        InvalidateVisual();

        if (!_playing && _speed <= 0.01f)
        {
            _frameCb = null;
            return false;
        }
        return true;
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);

        int w = e.Info.Width;
        int h = e.Info.Height;
        if (w <= 4 || h <= 4) return;

        var acc = ThemeManager.Instance.CurrentAccent;
        _barPaint.Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255);

        float barW = Math.Max(2f, MathF.Round(Math.Min(w, h) / 7f));
        float gap = Math.Clamp((w - 4f * barW) / 3f, 1f, barW);
        float total = 4f * barW + 3f * gap;
        float maxH = MathF.Round(h * 0.8f);
        float minH = Math.Max(2f, MathF.Round(h * 0.2f));
        float x = MathF.Round(w * 0.5f - total * 0.5f);
        float bottom = MathF.Round(h * 0.5f + maxH * 0.5f);

        bool still = Motion.IsReduced;
        for (int i = 0; i < 4; i++)
        {
            float lvl;
            if (still)
            {
                lvl = StillLevels[i];
            }
            else
            {
                double a = _sharedClockMs * (Math.PI * 2.0 / 792.0) + Phases[i];
                double b = _sharedClockMs * (Math.PI * 2.0 / 1310.0) - Phases[i] * 1.4;
                lvl = (float)Math.Clamp(0.5 + 0.34 * Math.Sin(a) + 0.16 * Math.Sin(b), 0.08, 1.0);
            }
            float bh = minH + (maxH - minH) * lvl;
            canvas.DrawRoundRect(x, bottom - bh, barW, bh, barW * 0.5f, barW * 0.5f, _barPaint);
            x += barW + gap;
        }
    }
}
