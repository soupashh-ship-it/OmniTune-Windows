using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Input;
using System.Windows.Threading;
using OmniTune.App.Theme;
using OmniTune.Services.YouTube;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

public sealed class WaveSeekBar : SKElement
{
    public long PositionMs { get; private set; }
    public long DurationMs { get; private set; }
    public bool IsLive { get; set; }
    public bool IsPlaying { get; private set; }
    public List<SponsorSegment> SponsorSegments { get; set; } = [];

    public event Action<long>? OnSeekRequested;

    private bool _hovering;
    private bool _dragging;
    private double _hoverFrac;

    private float _flowAmp;        // 0..1 wave amplitude envelope (420ms ramp)
    private float _hoverT;         // 0..1 hover/drag state (120ms ramp)
    private long _lastTickMs;
    private readonly DispatcherTimer _animTimer;

    public WaveSeekBar()
    {
        Cursor = Cursors.Hand;
        _animTimer = new DispatcherTimer(DispatcherPriority.Render)
        {
            Interval = TimeSpan.FromMilliseconds(25)
        };
        _animTimer.Tick += OnAnimTick;

        MouseEnter += (_, _) => { _hovering = true; EnsureAnimating(); };
        MouseLeave += (_, _) => { _hovering = false; EnsureAnimating(); };
        MouseMove += OnMouseMove;
        MouseLeftButtonDown += OnMouseDown;
        MouseLeftButtonUp += OnMouseUp;

        void Redraw() => Dispatcher.InvokeAsync(InvalidateVisual);
        Loaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged += Redraw;
            ThemeManager.Instance.OnAccentChanged += Redraw;
            EnsureAnimating();
        };
        Unloaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged -= Redraw;
            ThemeManager.Instance.OnAccentChanged -= Redraw;
            _animTimer.Stop();
        };
        IsVisibleChanged += (_, _) => EnsureAnimating();
    }

    public void UpdateProgress(long posMs, long durMs)
    {
        PositionMs = posMs;
        DurationMs = durMs;
        if (!_dragging && !_animTimer.IsEnabled)
            InvalidateVisual();
    }

    public void SetPlaying(bool playing)
    {
        if (IsPlaying == playing) return;
        IsPlaying = playing;
        if (Motion.IsReduced)
            _flowAmp = 0f;
        EnsureAnimating();
        InvalidateVisual();
    }

    private void EnsureAnimating()
    {
        if (!IsVisible)
        {
            _animTimer.Stop();
            return;
        }
        bool needWave = !Motion.IsReduced && (IsPlaying || _flowAmp > 0.004f);
        float hoverTarget = (_hovering || _dragging) ? 1f : 0f;
        bool needHover = !Motion.IsReduced && Math.Abs(_hoverT - hoverTarget) > 0.004f;
        if (needWave || needHover)
        {
            if (!_animTimer.IsEnabled)
            {
                _lastTickMs = Environment.TickCount64;
                _animTimer.Start();
            }
        }
        else
        {
            if (Motion.IsReduced)
            {
                _flowAmp = 0f;
                _hoverT = hoverTarget;
            }
            _animTimer.Stop();
            InvalidateVisual();
        }
    }

    private void OnAnimTick(object? sender, EventArgs e)
    {
        long now = Environment.TickCount64;
        float dt = Math.Clamp((now - _lastTickMs) / 1000f, 0.005f, 0.08f);
        _lastTickMs = now;

        if (Motion.IsReduced)
        {
            _flowAmp = 0f;
            _hoverT = (_hovering || _dragging) ? 1f : 0f;
            _animTimer.Stop();
            InvalidateVisual();
            return;
        }

        // 420ms Standard wave flow envelope (matches ShadeTube motion::lyrics)
        float flowTarget = IsPlaying ? 1f : 0f;
        float flowStep = dt / 0.42f;
        if (_flowAmp < flowTarget) _flowAmp = Math.Min(flowTarget, _flowAmp + flowStep);
        else if (_flowAmp > flowTarget) _flowAmp = Math.Max(flowTarget, _flowAmp - flowStep);

        // 120ms hover/drag envelope
        float hoverTarget = (_hovering || _dragging) ? 1f : 0f;
        float hoverStep = dt / 0.12f;
        if (_hoverT < hoverTarget) _hoverT = Math.Min(hoverTarget, _hoverT + hoverStep);
        else if (_hoverT > hoverTarget) _hoverT = Math.Max(hoverTarget, _hoverT - hoverStep);

        InvalidateVisual();

        bool keepGoing = IsPlaying || _flowAmp > 0.004f || Math.Abs(_hoverT - hoverTarget) > 0.004f;
        if (!keepGoing)
            _animTimer.Stop();
    }

    private void OnMouseDown(object sender, MouseButtonEventArgs e)
    {
        if (IsLive || DurationMs <= 0) return;
        _dragging = true;
        CaptureMouse();
        _hoverFrac = Math.Clamp(e.GetPosition(this).X / Math.Max(1, ActualWidth), 0, 1);
        EnsureAnimating();
        InvalidateVisual();
    }

    private void OnMouseMove(object sender, MouseEventArgs e)
    {
        _hoverFrac = Math.Clamp(e.GetPosition(this).X / Math.Max(1, ActualWidth), 0, 1);
        if (_dragging || _hovering) InvalidateVisual();
    }

    private void OnMouseUp(object sender, MouseButtonEventArgs e)
    {
        if (!_dragging) return;
        _dragging = false;
        ReleaseMouseCapture();
        if (DurationMs > 0)
            OnSeekRequested?.Invoke((long)(_hoverFrac * DurationMs));
        EnsureAnimating();
        InvalidateVisual();
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);

        int w = e.Info.Width;
        int h = e.Info.Height;
        if (w <= 16 || h <= 0) return;

        float cy = h * 0.5f;
        float padX = 6f;
        float trackW = Math.Max(1f, w - padX * 2);

        var p = ThemeManager.Instance.CurrentPalette;
        var acc = ThemeManager.Instance.CurrentAccent;

        float ht = Motion.IsReduced ? ((_hovering || _dragging) ? 1f : 0f) : _hoverT;
        float frac = IsLive ? 1f : _dragging ? (float)_hoverFrac : (DurationMs > 0 ? Math.Clamp((float)PositionMs / DurationMs, 0f, 1f) : 0f);
        float trackH = 2.0f + 1.5f * ht;
        float activeEnd = padX + frac * trackW;
        float headW = 3.0f + 1.0f * ht;
        float gap = IsLive ? 0f : headW * 0.5f + 3f;

        // Remaining unplayed track (starts after playhead gap)
        float restFrom = IsLive ? padX + trackW : Math.Min(padX + trackW, activeEnd + gap);
        if (padX + trackW - restFrom > 0.5f)
        {
            using var bgPaint = new SKPaint
            {
                Color = new SKColor(p.FgPrimary.R, p.FgPrimary.G, p.FgPrimary.B, 42),
                StrokeWidth = trackH,
                StrokeCap = SKStrokeCap.Round,
                IsAntialias = true
            };
            canvas.DrawLine(restFrom, cy, padX + trackW, cy, bgPaint);
        }

        // SponsorBlock segments
        if (DurationMs > 0 && SponsorSegments.Count > 0)
        {
            using var sbPaint = new SKPaint
            {
                Color = new SKColor(p.Warning.R, p.Warning.G, p.Warning.B, 210),
                StrokeWidth = trackH + 1f,
                IsAntialias = true
            };
            double durSec = DurationMs / 1000.0;
            foreach (var seg in SponsorSegments)
            {
                float x0 = padX + (float)(Math.Clamp(seg.StartSec / durSec, 0, 1) * trackW);
                float x1 = padX + (float)(Math.Clamp(seg.EndSec / durSec, 0, 1) * trackW);
                canvas.DrawLine(x0, cy, x1, cy, sbPaint);
            }
        }

        // Active accent played segment (ShadeTube tapered sine wave while playing, smooth settle when paused)
        float waveEnd = IsLive ? padX + trackW : Math.Max(padX, activeEnd - gap);
        if (waveEnd > padX + 0.5f)
        {
            using var accPaint = new SKPaint
            {
                Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
                StrokeWidth = trackH,
                StrokeCap = SKStrokeCap.Round,
                StrokeJoin = SKStrokeJoin.Round,
                Style = SKPaintStyle.Stroke,
                IsAntialias = true
            };

            float amp = Motion.IsReduced ? 0f : 2.6f * _flowAmp;
            if (amp < 0.08f || waveEnd - padX < 10f)
            {
                canvas.DrawLine(padX, cy, waveEnd, cy, accPaint);
            }
            else
            {
                const float wavelength = 26f;
                float k = MathF.PI * 2f / wavelength;
                float phase = (float)((Environment.TickCount64 % 1900L) / 1900.0 * Math.PI * 2.0);
                float rampIn = wavelength * 0.5f;
                float rampOut = wavelength * 0.75f;
                float step = wavelength / 14f;

                static float SmoothStep(float x)
                {
                    x = Math.Clamp(x, 0f, 1f);
                    return x * x * (3f - 2f * x);
                }

                using var path = new SKPath();
                bool first = true;
                for (float px = padX; ; px += step)
                {
                    bool last = px >= waveEnd;
                    if (last) px = waveEnd;
                    float env = SmoothStep((px - padX) / rampIn) * SmoothStep((waveEnd - px) / rampOut);
                    float y = cy - amp * env * MathF.Sin(k * (px - padX) - phase);
                    if (first) { path.MoveTo(px, y); first = false; }
                    else path.LineTo(px, y);
                    if (last) break;
                }
                canvas.DrawPath(path, accPaint);
            }
        }

        // ShadeTube iconic vertical pill playhead bar (3x11 -> taller + circle-softened on hover)
        if (!IsLive)
        {
            using var thumbPaint = new SKPaint
            {
                Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
                IsAntialias = true
            };
            if (ht > 0.05f)
            {
                float haloR = 7.5f * ht;
                using var haloPaint = new SKPaint
                {
                    Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, (byte)(40 * ht)),
                    IsAntialias = true
                };
                canvas.DrawCircle(activeEnd, cy, haloR, haloPaint);
            }
            float pillH = 11f + 4f * ht;
            float rad = headW * 0.5f;
            if (ht > 0.7f && _dragging)
                canvas.DrawCircle(activeEnd, cy, 5.2f, thumbPaint);
            else
                canvas.DrawRoundRect(activeEnd - headW * 0.5f, cy - pillH * 0.5f, headW, pillH, rad, rad, thumbPaint);
        }
    }
}
