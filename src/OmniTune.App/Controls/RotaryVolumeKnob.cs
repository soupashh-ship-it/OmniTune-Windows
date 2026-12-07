using System;
using System.Windows;
using System.Windows.Input;
using OmniTune.App.Theme;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

public sealed class RotaryVolumeKnob : SKElement
{
    public float Value { get; private set; } = 0.7f;
    public bool Muted { get; private set; }
    private float _preMuteValue = 0.7f;
    private bool _dragging;
    private bool _hover;
    private Point _dragStart;
    private float _dragStartVal;

    public event Action<float>? OnValueChanged;

    public RotaryVolumeKnob()
    {
        Width = 36;
        Height = 36;
        Cursor = Cursors.Hand;
        ToolTip = "Volume: 70%";

        MouseEnter += (_, _) => { _hover = true; InvalidateVisual(); };
        MouseLeave += (_, _) => { _hover = false; InvalidateVisual(); };
        MouseWheel += (_, e) =>
        {
            SetValue(Value + (e.Delta > 0 ? 0.04f : -0.04f), notify: true);
            e.Handled = true;
        };
        MouseLeftButtonDown += (_, e) =>
        {
            _dragging = true;
            _dragStart = e.GetPosition(this);
            _dragStartVal = Value;
            CaptureMouse();
        };
        MouseMove += (_, e) =>
        {
            if (!_dragging) return;
            var cur = e.GetPosition(this);
            double dy = _dragStart.Y - cur.Y;
            double dx = cur.X - _dragStart.X;
            SetValue(_dragStartVal + (float)((dy + dx * 0.5) / 110.0), notify: true);
        };
        MouseLeftButtonUp += (_, e) =>
        {
            if (!_dragging) return;
            _dragging = false;
            ReleaseMouseCapture();
            if ((e.GetPosition(this) - _dragStart).Length < 3.0)
                ToggleMute();
        };
    }

    public void SetValue(float v, bool notify = false)
    {
        Value = Math.Clamp(v, 0f, 1f);
        Muted = Value <= 0.001f;
        ToolTip = Muted ? "Muted (Click to unmute)" : $"Volume: {(int)Math.Round(Value * 100)}%";
        InvalidateVisual();
        if (notify) OnValueChanged?.Invoke(Value);
    }

    public void ToggleMute()
    {
        if (Muted)
            SetValue(_preMuteValue > 0.05f ? _preMuteValue : 0.5f, notify: true);
        else
        {
            _preMuteValue = Value;
            SetValue(0f, notify: true);
        }
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);

        float cx = e.Info.Width * 0.5f;
        float cy = e.Info.Height * 0.5f;
        float r = Math.Min(cx, cy) - 4f;

        var p = ThemeManager.Instance.CurrentPalette;
        var acc = ThemeManager.Instance.CurrentAccent;

        // Track arc (-225 deg to +45 deg, 270 deg sweep)
        var oval = new SKRect(cx - r, cy - r, cx + r, cy + r);
        using var trackPaint = new SKPaint
        {
            Color = new SKColor(p.FgPrimary.R, p.FgPrimary.G, p.FgPrimary.B, 45),
            Style = SKPaintStyle.Stroke,
            StrokeWidth = 2.2f,
            StrokeCap = SKStrokeCap.Round,
            IsAntialias = true
        };
        canvas.DrawArc(oval, 135f, 270f, false, trackPaint);

        if (Value > 0.005f)
        {
            using var activePaint = new SKPaint
            {
                Color = new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
                Style = SKPaintStyle.Stroke,
                StrokeWidth = 2.4f,
                StrokeCap = SKStrokeCap.Round,
                IsAntialias = true
            };
            canvas.DrawArc(oval, 135f, 270f * Value, false, activePaint);
        }

        // Knob dial body
        float knobR = r - 4f;
        using var bodyPaint = new SKPaint
        {
            Color = _hover || _dragging
                ? new SKColor(p.BgElevated.R, p.BgElevated.G, p.BgElevated.B, 255)
                : new SKColor(p.BgOverlay.R, p.BgOverlay.G, p.BgOverlay.B, 255),
            IsAntialias = true
        };
        canvas.DrawCircle(cx, cy, knobR, bodyPaint);

        using var rimPaint = new SKPaint
        {
            Color = new SKColor(p.HairStrong.R, p.HairStrong.G, p.HairStrong.B, p.HairStrong.A),
            Style = SKPaintStyle.Stroke,
            StrokeWidth = 1.2f,
            IsAntialias = true
        };
        canvas.DrawCircle(cx, cy, knobR, rimPaint);

        // 2x12 indicator needle from tokens
        float angleDeg = 135f + 270f * Value;
        float rad = angleDeg * MathF.PI / 180f;
        float x0 = cx + MathF.Cos(rad) * (knobR * 0.28f);
        float y0 = cy + MathF.Sin(rad) * (knobR * 0.28f);
        float x1 = cx + MathF.Cos(rad) * (knobR * 0.85f);
        float y1 = cy + MathF.Sin(rad) * (knobR * 0.85f);

        using var needlePaint = new SKPaint
        {
            Color = Muted
                ? new SKColor(p.FgTertiary.R, p.FgTertiary.G, p.FgTertiary.B, 255)
                : new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255),
            StrokeWidth = 2.2f,
            StrokeCap = SKStrokeCap.Round,
            IsAntialias = true
        };
        canvas.DrawLine(x0, y0, x1, y1, needlePaint);
    }
}
