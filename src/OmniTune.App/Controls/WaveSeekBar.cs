using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using OmniTune.App.Theme;
using OmniTune.Core.Models;
using OmniTune.Services.YouTube;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

/// <summary>
/// VSync-locked, zero-allocation Skia seek bar with ShadeTube's tapered playing wave,
/// smooth sub-frame playhead interpolation between engine updates, and 120ms hover/drag polish.
/// </summary>
public sealed class WaveSeekBar : SKElement
{
    public long PositionMs { get; private set; }
    public long DurationMs { get; private set; }
    public bool IsLive { get; set; }
    public bool IsPlaying { get; private set; }
    public float BufferedFraction { get; set; }
    public long KeyStep { get; set; } = 5000;
    public bool ShowHoverTooltip { get; set; } = true;
    public List<SponsorSegment> SponsorSegments { get; set; } = [];
    public List<long> ChapterMarks { get; set; } = [];
    public List<PodcastChapter> Chapters { get; set; } = [];

    public event Action<long>? OnSeekRequested;

    private bool _hovering;
    private bool _dragging;
    private double _hoverFrac;
    private Point _hoverDipPt;

    private readonly Popup _hoverPopup;
    private readonly Border _hoverPill;
    private readonly TextBlock _hoverTxt;

    private float _flowAmp;
    private float _hoverT;
    private double _wavePhaseMs;
    private double _posAnchorMs;
    private double _lastFrameMs;
    private Func<double, bool>? _frameCb;

    // Reusable Skia paints/paths (0 allocations during VSync rendering)
    private readonly SKPaint _bgPaint = new() { StrokeCap = SKStrokeCap.Round, IsAntialias = true };
    private readonly SKPaint _bufPaint = new() { StrokeCap = SKStrokeCap.Round, IsAntialias = true };
    private readonly SKPaint _chapPaint = new() { StrokeCap = SKStrokeCap.Round, IsAntialias = true };
    private readonly SKPaint _sbPaint = new() { IsAntialias = true };
    private readonly SKPaint _accPaint = new()
    {
        StrokeCap = SKStrokeCap.Round,
        StrokeJoin = SKStrokeJoin.Round,
        Style = SKPaintStyle.Stroke,
        IsAntialias = true
    };
    private readonly SKPaint _thumbPaint = new() { IsAntialias = true };
    private readonly SKPaint _haloPaint = new() { IsAntialias = true };
    private readonly SKPath _wavePath = new();

    public WaveSeekBar()
    {
        Cursor = Cursors.Hand;
        Focusable = true;
        FocusVisualStyle = FocusScopeHelper.CreateAccentFocusVisualStyle(4.0);

        _hoverTxt = new TextBlock
        {
            FontSize = 11,
            FontWeight = FontWeights.SemiBold
        }.Font("FontMono").Fg("FgPrimary");

        _hoverPill = new Border
        {
            Padding = new Thickness(8, 4, 8, 4),
            CornerRadius = new CornerRadius(5),
            BorderThickness = new Thickness(1),
            IsHitTestVisible = false,
            Child = _hoverTxt
        }.Bg("BgElevated").Border("HairStrong");

        _hoverPopup = new Popup
        {
            PlacementTarget = this,
            Placement = PlacementMode.Relative,
            AllowsTransparency = true,
            IsHitTestVisible = false,
            StaysOpen = true,
            Child = _hoverPill
        };

        MouseEnter += (_, _) => { _hovering = true; EnsureAnimating(); UpdateHoverPopup(); };
        MouseLeave += (_, _) => { _hovering = false; _hoverPopup.IsOpen = false; EnsureAnimating(); };
        MouseMove += OnMouseMove;
        MouseLeftButtonDown += OnMouseDown;
        MouseLeftButtonUp += OnMouseUp;
        KeyDown += OnKeyDown;

        void Redraw() => Dispatcher.InvokeAsync(() =>
        {
            _hoverPill.Bg("BgElevated").Border("HairStrong");
            _hoverTxt.Fg("FgPrimary");
            InvalidateVisual();
        });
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
            _hoverPopup.IsOpen = false;
            StopAnimating();
        };
        IsVisibleChanged += (_, _) =>
        {
            if (!IsVisible) _hoverPopup.IsOpen = false;
            EnsureAnimating();
        };
    }

    public void UpdateProgress(long posMs, long durMs)
    {
        PositionMs = posMs;
        DurationMs = durMs;
        _posAnchorMs = FrameClock.RealNowMs;
        if (!_dragging && _frameCb == null)
            InvalidateVisual();
    }

    public void SetPlaying(bool playing)
    {
        if (IsPlaying == playing) return;
        IsPlaying = playing;
        _posAnchorMs = FrameClock.RealNowMs;
        if (Motion.IsReduced)
            _flowAmp = 0f;
        EnsureAnimating();
        InvalidateVisual();
    }

    private void StopAnimating()
    {
        if (_frameCb != null)
        {
            FrameClock.Unsubscribe(_frameCb);
            _frameCb = null;
        }
    }

    private void EnsureAnimating()
    {
        if (!IsVisible)
        {
            StopAnimating();
            return;
        }
        bool needWave = !Motion.IsReduced && (IsPlaying || _flowAmp > 0.004f);
        float hoverTarget = (_hovering || _dragging) ? 1f : 0f;
        bool needHover = !Motion.IsReduced && Math.Abs(_hoverT - hoverTarget) > 0.004f;
        if (needWave || needHover)
        {
            if (_frameCb == null)
            {
                _lastFrameMs = FrameClock.RealNowMs;
                _frameCb = OnAnimFrame;
                FrameClock.Subscribe(_frameCb);
            }
        }
        else
        {
            if (Motion.IsReduced)
            {
                _flowAmp = 0f;
                _hoverT = hoverTarget;
            }
            StopAnimating();
            InvalidateVisual();
        }
    }

    private bool OnAnimFrame(double nowMs)
    {
        double dtMs = Math.Clamp(nowMs - _lastFrameMs, 1.0, 80.0);
        float dt = (float)(dtMs * 0.001);
        _lastFrameMs = nowMs;

        if (Motion.IsReduced || !IsVisible)
        {
            _flowAmp = 0f;
            _hoverT = (_hovering || _dragging) ? 1f : 0f;
            _frameCb = null;
            InvalidateVisual();
            return false;
        }

        // 420ms wave flow envelope
        float flowTarget = IsPlaying ? 1f : 0f;
        float flowStep = dt / 0.42f;
        if (_flowAmp < flowTarget) _flowAmp = Math.Min(flowTarget, _flowAmp + flowStep);
        else if (_flowAmp > flowTarget) _flowAmp = Math.Max(flowTarget, _flowAmp - flowStep);

        // Phase freezes naturally as amplitude settles to 0
        _wavePhaseMs += dtMs * (0.25 + 0.75 * _flowAmp);

        // 120ms hover/drag envelope
        float hoverTarget = (_hovering || _dragging) ? 1f : 0f;
        float hoverStep = dt / 0.12f;
        if (_hoverT < hoverTarget) _hoverT = Math.Min(hoverTarget, _hoverT + hoverStep);
        else if (_hoverT > hoverTarget) _hoverT = Math.Max(hoverTarget, _hoverT - hoverStep);

        InvalidateVisual();

        bool keepGoing = IsPlaying || _flowAmp > 0.004f || Math.Abs(_hoverT - hoverTarget) > 0.004f;
        if (!keepGoing)
        {
            _frameCb = null;
            return false;
        }
        return true;
    }

    private void OnMouseDown(object sender, MouseButtonEventArgs e)
    {
        if (IsLive || DurationMs <= 0) return;
        Focus();
        _dragging = true;
        _hoverPopup.IsOpen = false;
        CaptureMouse();
        _hoverDipPt = e.GetPosition(this);
        _hoverFrac = Math.Clamp(_hoverDipPt.X / Math.Max(1, ActualWidth), 0, 1);
        EnsureAnimating();
        InvalidateVisual();
    }

    private void OnMouseMove(object sender, MouseEventArgs e)
    {
        _hoverDipPt = e.GetPosition(this);
        _hoverFrac = Math.Clamp(_hoverDipPt.X / Math.Max(1, ActualWidth), 0, 1);
        UpdateHoverPopup();
        if (_dragging || _hovering) InvalidateVisual();
    }

    private void OnMouseUp(object sender, MouseButtonEventArgs e)
    {
        if (!_dragging) return;
        _dragging = false;
        ReleaseMouseCapture();
        if (DurationMs > 0)
            OnSeekRequested?.Invoke((long)(_hoverFrac * DurationMs));
        UpdateHoverPopup();
        EnsureAnimating();
        InvalidateVisual();
    }

    private void OnKeyDown(object sender, KeyEventArgs e)
    {
        if (IsLive || DurationMs <= 0) return;
        long step = Keyboard.Modifiers.HasFlag(ModifierKeys.Shift) ? KeyStep * 3 : KeyStep;
        long? nextMs = e.Key switch
        {
            Key.Left => Math.Max(0, PositionMs - step),
            Key.Right => Math.Min(DurationMs, PositionMs + step),
            Key.PageUp => Math.Min(DurationMs, PositionMs + KeyStep * 6),
            Key.PageDown => Math.Max(0, PositionMs - KeyStep * 6),
            Key.Home => 0,
            Key.End => DurationMs,
            _ => null
        };
        if (nextMs.HasValue)
        {
            OnSeekRequested?.Invoke(nextMs.Value);
            e.Handled = true;
        }
    }

    private void UpdateHoverPopup()
    {
        if (!ShowHoverTooltip || !_hovering || _dragging || IsLive || DurationMs <= 0 || ActualWidth <= 20)
        {
            _hoverPopup.IsOpen = false;
            return;
        }
        long hoverMs = (long)Math.Round(_hoverFrac * DurationMs);
        string ts = FormatDuration(hoverMs);
        var ch = Chapters.LastOrDefault(c => c.StartMs <= hoverMs);
        _hoverTxt.Text = ch != null && !string.IsNullOrWhiteSpace(ch.Title)
            ? $"{ts} · {ch.Title}"
            : ts;
        _hoverPill.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        double pillW = _hoverPill.DesiredSize.Width;
        double x = Math.Clamp(_hoverDipPt.X - pillW * 0.5, 0, Math.Max(0, ActualWidth - pillW));
        _hoverPopup.HorizontalOffset = x;
        _hoverPopup.VerticalOffset = -(_hoverPill.DesiredSize.Height + 6);
        _hoverPopup.IsOpen = true;
    }

    private static string FormatDuration(long ms)
    {
        var ts = TimeSpan.FromMilliseconds(Math.Max(0, ms));
        return ts.TotalHours >= 1 ? ts.ToString(@"h\:mm\:ss") : ts.ToString(@"m\:ss");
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

        // Sub-frame playhead interpolation between engine updates while playing
        double effectivePos = PositionMs;
        if (IsPlaying && !IsLive && DurationMs > 0 && _posAnchorMs > 0)
        {
            double sinceUpdate = Math.Clamp(FrameClock.RealNowMs - _posAnchorMs, 0.0, 260.0);
            effectivePos = Math.Min(DurationMs, PositionMs + sinceUpdate);
        }

        float frac = IsLive ? 1f
            : _dragging ? (float)_hoverFrac
            : (DurationMs > 0 ? Math.Clamp((float)(effectivePos / DurationMs), 0f, 1f) : 0f);

        float trackH = 2.0f + 1.5f * ht;
        float activeEnd = padX + frac * trackW;
        float headW = 3.0f + 1.0f * ht;
        float gap = IsLive ? 0f : headW * 0.5f + 3f;

        float restFrom = IsLive ? padX + trackW : Math.Min(padX + trackW, activeEnd + gap);
        if (padX + trackW - restFrom > 0.5f)
        {
            _bgPaint.Color = new SKColor(p.FgPrimary.R, p.FgPrimary.G, p.FgPrimary.B, 42);
            _bgPaint.StrokeWidth = trackH;
            canvas.DrawLine(restFrom, cy, padX + trackW, cy, _bgPaint);

            float bufFrac = Math.Clamp(BufferedFraction, 0f, 1f);
            if (!IsLive && bufFrac > frac)
            {
                float bufEnd = padX + bufFrac * trackW;
                if (bufEnd - restFrom > 0.5f)
                {
                    _bufPaint.Color = new SKColor(p.FgPrimary.R, p.FgPrimary.G, p.FgPrimary.B, 84);
                    _bufPaint.StrokeWidth = trackH;
                    canvas.DrawLine(restFrom, cy, bufEnd, cy, _bufPaint);
                }
            }
        }

        if (DurationMs > 0 && ChapterMarks.Count > 0)
        {
            _chapPaint.Color = new SKColor(p.BgBase.R, p.BgBase.G, p.BgBase.B, 210);
            _chapPaint.StrokeWidth = 1.6f;
            foreach (long ms in ChapterMarks)
            {
                if (ms <= 0 || ms >= DurationMs) continue;
                float cx = padX + (float)(ms / (double)DurationMs) * trackW;
                canvas.DrawLine(cx, cy - trackH * 0.9f, cx, cy + trackH * 0.9f, _chapPaint);
            }
        }

        if (DurationMs > 0 && SponsorSegments.Count > 0)
        {
            _sbPaint.Color = new SKColor(p.Warning.R, p.Warning.G, p.Warning.B, 210);
            _sbPaint.StrokeWidth = trackH + 1f;
            double durSec = DurationMs / 1000.0;
            foreach (var seg in SponsorSegments)
            {
                float x0 = padX + (float)(Math.Clamp(seg.StartSec / durSec, 0, 1) * trackW);
                float x1 = padX + (float)(Math.Clamp(seg.EndSec / durSec, 0, 1) * trackW);
                canvas.DrawLine(x0, cy, x1, cy, _sbPaint);
            }
        }

        float waveEnd = IsLive ? padX + trackW : Math.Max(padX, activeEnd - gap);
        if (waveEnd > padX + 0.5f)
        {
            _accPaint.Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255);
            _accPaint.StrokeWidth = trackH;

            float amp = Motion.IsReduced ? 0f : 2.6f * _flowAmp;
            if (amp < 0.08f || waveEnd - padX < 10f)
            {
                canvas.DrawLine(padX, cy, waveEnd, cy, _accPaint);
            }
            else
            {
                const float wavelength = 26f;
                float k = MathF.PI * 2f / wavelength;
                float phase = (float)((_wavePhaseMs % 1900.0) / 1900.0 * Math.PI * 2.0);
                float rampIn = wavelength * 0.5f;
                float rampOut = wavelength * 0.75f;
                float step = wavelength / 14f;

                static float SmoothStep(float x)
                {
                    x = Math.Clamp(x, 0f, 1f);
                    return x * x * (3f - 2f * x);
                }

                _wavePath.Rewind();
                bool first = true;
                for (float px = padX; ; px += step)
                {
                    bool last = px >= waveEnd;
                    if (last) px = waveEnd;
                    float env = SmoothStep((px - padX) / rampIn) * SmoothStep((waveEnd - px) / rampOut);
                    float y = cy - amp * env * MathF.Sin(k * (px - padX) - phase);
                    if (first) { _wavePath.MoveTo(px, y); first = false; }
                    else _wavePath.LineTo(px, y);
                    if (last) break;
                }
                canvas.DrawPath(_wavePath, _accPaint);
            }
        }

        if (!IsLive)
        {
            _thumbPaint.Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255);
            if (ht > 0.05f)
            {
                _haloPaint.Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, (byte)(40 * ht));
                canvas.DrawCircle(activeEnd, cy, 7.5f * ht, _haloPaint);
            }
            float pillH = 11f + 4f * ht;
            float rad = headW * 0.5f;
            if (ht > 0.7f && _dragging)
                canvas.DrawCircle(activeEnd, cy, 5.2f, _thumbPaint);
            else
                canvas.DrawRoundRect(activeEnd - headW * 0.5f, cy - pillH * 0.5f, headW, pillH, rad, rad, _thumbPaint);
        }
    }
}
