using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Input;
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
    public List<SponsorSegment> SponsorSegments { get; set; } = [];

    public event Action<long>? OnSeekRequested;

    private bool _hovering;
    private bool _dragging;
    private double _hoverFrac;

    public WaveSeekBar()
    {
        Cursor = Cursors.Hand;
        MouseEnter += (_, _) => { _hovering = true; InvalidateVisual(); };
        MouseLeave += (_, _) => { _hovering = false; InvalidateVisual(); };
        MouseMove += OnMouseMove;
        MouseLeftButtonDown += OnMouseDown;
        MouseLeftButtonUp += OnMouseUp;
    }

    public void UpdateProgress(long posMs, long durMs)
    {
        PositionMs = posMs;
        DurationMs = durMs;
        if (!_dragging) InvalidateVisual();
    }

    private void OnMouseDown(object sender, MouseButtonEventArgs e)
    {
        if (IsLive || DurationMs <= 0) return;
        _dragging = true;
        CaptureMouse();
        _hoverFrac = Math.Clamp(e.GetPosition(this).X / Math.Max(1, ActualWidth), 0, 1);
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
        InvalidateVisual();
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);

        int w = e.Info.Width;
        int h = e.Info.Height;
        float cy = h * 0.5f;
        float padX = 6f;
        float trackW = Math.Max(1f, w - padX * 2);

        var p = ThemeManager.Instance.CurrentPalette;
        var acc = ThemeManager.Instance.CurrentAccent;

        float frac = IsLive ? 1f : _dragging ? (float)_hoverFrac : (DurationMs > 0 ? Math.Clamp((float)PositionMs / DurationMs, 0f, 1f) : 0f);
        float trackH = (_hovering || _dragging) ? 3.5f : 2f;

        // Background track
        using var bgPaint = new SKPaint
        {
            Color = new SKColor(p.FgPrimary.R, p.FgPrimary.G, p.FgPrimary.B, 42),
            StrokeWidth = trackH,
            StrokeCap = SKStrokeCap.Round,
            IsAntialias = true
        };
        canvas.DrawLine(padX, cy, padX + trackW, cy, bgPaint);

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

        // Active accent progress line
        float activeEnd = padX + frac * trackW;
        if (activeEnd > padX + 0.5f)
        {
            using var accPaint = new SKPaint
            {
                Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
                StrokeWidth = trackH,
                StrokeCap = SKStrokeCap.Round,
                IsAntialias = true
            };
            canvas.DrawLine(padX, cy, activeEnd, cy, accPaint);
        }

        // ShadeTube iconic vertical pill playhead bar (3x12) + circle on hover
        using var thumbPaint = new SKPaint
        {
            Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
            IsAntialias = true
        };
        if (_hovering || _dragging)
            canvas.DrawCircle(activeEnd, cy, 5f, thumbPaint);
        else
            canvas.DrawRoundRect(activeEnd - 1.5f, cy - 5.5f, 3f, 11f, 1.5f, 1.5f, thumbPaint);
    }
}
