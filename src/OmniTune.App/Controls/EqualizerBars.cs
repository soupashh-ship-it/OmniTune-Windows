using System;
using System.Windows;
using System.Windows.Threading;
using OmniTune.App.Theme;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

/// <summary>
/// 4-bar playing equalizer indicator (matches ShadeTube ui/Micro.cpp dual-sine phase motion).
/// Runs a 25ms frame timer only while visible and playing; 0% CPU when paused or reduced motion.
/// </summary>
public sealed class EqualizerBars : SKElement
{
    private static readonly float[] Phases = [0f, 0.6f, 1.2f, 1.9f];
    private static readonly float[] StillLevels = [0.55f, 0.85f, 1.0f, 0.7f];

    private readonly DispatcherTimer _timer;
    private bool _playing;
    private float _speed;
    private double _clockMs;
    private long _lastTickMs;

    public EqualizerBars()
    {
        Width = 14;
        Height = 14;
        _timer = new DispatcherTimer(DispatcherPriority.Render)
        {
            Interval = TimeSpan.FromMilliseconds(25)
        };
        _timer.Tick += OnTick;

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
            _timer.Stop();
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

    private void SyncTimer()
    {
        if (!IsVisible || Motion.IsReduced)
        {
            _timer.Stop();
            return;
        }
        if (_playing || _speed > 0.01f)
        {
            if (!_timer.IsEnabled)
            {
                _lastTickMs = Environment.TickCount64;
                _timer.Start();
            }
        }
        else
        {
            _timer.Stop();
        }
    }

    private void OnTick(object? sender, EventArgs e)
    {
        long now = Environment.TickCount64;
        double dt = Math.Clamp(now - _lastTickMs, 4.0, 100.0);
        _lastTickMs = now;

        float target = _playing ? 1f : 0f;
        float step = (float)(dt / Motion.MediumMs);
        if (_speed < target) _speed = Math.Min(target, _speed + step);
        else if (_speed > target) _speed = Math.Max(target, _speed - step);

        _clockMs += dt * _speed;
        InvalidateVisual();

        if (!_playing && _speed <= 0.01f)
            _timer.Stop();
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);

        int w = e.Info.Width;
        int h = e.Info.Height;
        if (w <= 4 || h <= 4) return;

        var acc = ThemeManager.Instance.CurrentAccent;
        using var paint = new SKPaint
        {
            Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
            IsAntialias = true
        };

        float barW = Math.Max(2f, MathF.Round(Math.Min(w, h) / 7f));
        float gap = Math.Clamp((w - 4f * barW) / 3f, 1f, barW);
        float total = 4f * barW + 3f * gap;
        float maxH = MathF.Round(h * 0.82f);
        float minH = Math.Max(2f, MathF.Round(h * 0.2f));
        float x = (w - total) * 0.5f;
        float bottom = h * 0.5f + maxH * 0.5f;

        const double tau = Math.PI * 2.0;
        double a = _clockMs / 792.0 * tau;
        double b = _clockMs / 1310.0 * tau;

        for (int i = 0; i < 4; i++)
        {
            float lvl = Motion.IsReduced
                ? StillLevels[i]
                : (float)Math.Clamp(0.56 + 0.27 * Math.Sin(a - Phases[i]) + 0.17 * Math.Sin(b + 2.3 * Phases[i] + 0.7 * i), 0.08, 1.0);
            float bh = minH + (maxH - minH) * lvl;
            canvas.DrawRoundRect(x, bottom - bh, barW, bh, barW * 0.5f, barW * 0.5f, paint);
            x += barW + gap;
        }
    }
}
