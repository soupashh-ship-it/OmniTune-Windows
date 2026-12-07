using System;
using System.Diagnostics;
using System.Windows;
using System.Windows.Media;

namespace OmniTune.Setup;

/// <summary>
/// Animated left-panel Platinum vinyl disc, concentric rings, 72-tick radial progress dial, and completion badge.
/// </summary>
public sealed class DialVisual : FrameworkElement
{
    private const double MarkRadius = 56;
    private const double InnerRingRadius = MarkRadius + 22;
    private const double OuterRingRadius = MarkRadius + 44;
    private const double TickInner = 112;
    private const double TickOuter = 121;
    private const int TickCount = 72;

    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private double _lastSec;

    // Animated values
    private double _targetProgress;
    private double _shownProgress;
    private double _targetSpinRps = 0.08;
    private double _spinRps = 0.08;
    private double _angleDeg;

    private double _targetBadge;
    private double _shownBadge;
    private bool _failed;
    private bool _isProgressMode;

    public bool IsAnimating { get; set; } = true;

    public DialVisual()
    {
        IsHitTestVisible = false;
        Loaded += (_, _) =>
        {
            _lastSec = _clock.Elapsed.TotalSeconds;
            CompositionTarget.Rendering += OnRenderFrame;
        };
        Unloaded += (_, _) => CompositionTarget.Rendering -= OnRenderFrame;
    }

    public void SetIdleMode()
    {
        _isProgressMode = false;
        _failed = false;
        _targetProgress = 0;
        _targetSpinRps = 0.08; // Gentle continuous ambient turntable motion
        _targetBadge = 0;
    }

    public void SetProgressMode(bool uninstalling)
    {
        _isProgressMode = true;
        _failed = false;
        _targetProgress = 0;
        _targetSpinRps = uninstalling ? -0.42 : 0.52;
        _targetBadge = 0;
    }

    public void SetProgress(double progress)
    {
        _targetProgress = Math.Clamp(progress, 0, 1);
    }

    public void SetCompleteMode(bool error, bool showFullDial)
    {
        _isProgressMode = false;
        _failed = error;
        _targetProgress = showFullDial ? 1.0 : 0.0;
        _targetSpinRps = 0.0; // Smoothly coasts to rest as badge pops in
        _targetBadge = 1.0;
    }

    public void SnapForScreenshot(double progress, double angleDeg, double badge, bool failed, bool progressMode)
    {
        IsAnimating = false;
        _shownProgress = _targetProgress = Math.Clamp(progress, 0, 1);
        _angleDeg = angleDeg;
        _spinRps = _targetSpinRps = 0;
        _shownBadge = _targetBadge = Math.Clamp(badge, 0, 1);
        _failed = failed;
        _isProgressMode = progressMode;
        InvalidateVisual();
    }

    private void OnRenderFrame(object? sender, EventArgs e)
    {
        if (!IsAnimating || !IsVisible) return;
        double now = _clock.Elapsed.TotalSeconds;
        double dt = Math.Clamp(now - _lastSec, 0.0, 0.05);
        _lastSec = now;

        // Smooth exponential easing (60fps frame-rate independent)
        double kProg = 1.0 - Math.Exp(-dt * 9.0);
        double kSpin = 1.0 - Math.Exp(-dt * 4.5);
        double kBadge = 1.0 - Math.Exp(-dt * 11.0);

        _shownProgress += (_targetProgress - _shownProgress) * kProg;
        _spinRps += (_targetSpinRps - _spinRps) * kSpin;
        _shownBadge += (_targetBadge - _shownBadge) * kBadge;

        if (Math.Abs(_spinRps) > 0.0005)
            _angleDeg = (_angleDeg + dt * _spinRps * 360.0) % 360.0;

        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        double w = ActualWidth;
        double h = ActualHeight;
        if (w <= 0 || h <= 0) return;

        var center = new Point(w * 0.5, 318);
        double now = _clock.Elapsed.TotalSeconds;

        // 1. Subtle breathing radial Platinum glow behind the disc
        double glowPulse = IsAnimating ? 0.08 + 0.025 * Math.Sin(now * 1.8) : 0.095;
        Color glowTint = _failed ? SetupTheme.Error : SetupTheme.Accent;
        var glowBrush = new RadialGradientBrush(
            Color.FromArgb((byte)Math.Round(glowPulse * 255), glowTint.R, glowTint.G, glowTint.B),
            Color.FromArgb(0, glowTint.R, glowTint.G, glowTint.B))
        {
            Center = new Point(0.5, 318.0 / h),
            GradientOrigin = new Point(0.5, 318.0 / h),
            RadiusX = 230.0 / w,
            RadiusY = 230.0 / h
        };
        dc.DrawRectangle(glowBrush, null, new Rect(0, 0, w, h));

        // 2. Two thin concentric rings
        var ringPen = new Pen(SetupTheme.BrushHairSubtle, 1.0);
        dc.DrawEllipse(null, ringPen, center, InnerRingRadius, InnerRingRadius);
        dc.DrawEllipse(null, ringPen, center, OuterRingRadius, OuterRingRadius);

        // 3. 72 radial precision ticks
        double litTicks = Math.Clamp(_shownProgress, 0, 1) * TickCount;
        double idleSweepPos = ((now * 16.0) % TickCount); // subtle orbital radar pulse when idle
        Color activeTint = _failed ? SetupTheme.Error : SetupTheme.Accent;

        for (int i = 0; i < TickCount; i++)
        {
            double angleRad = (i * (360.0 / TickCount) - 90.0) * Math.PI / 180.0;
            bool major = i % 6 == 0;
            double rIn = major ? TickInner - 4.0 : TickInner;

            double lit = Math.Clamp(litTicks - i, 0.0, 1.0);
            if (!_isProgressMode && _targetBadge < 0.05 && IsAnimating && _targetProgress <= 0.001)
            {
                // Ambient subtle platinum shimmer around dial when idle on Welcome/Installed
                double dist = Math.Abs(i - idleSweepPos);
                dist = Math.Min(dist, TickCount - dist);
                if (dist < 7.0)
                    lit = 0.28 * Math.Cos((dist / 7.0) * (Math.PI * 0.5));
            }

            Color baseCol = major ? SetupTheme.HairStrong : SetupTheme.HairDefault;
            Color tickCol = SetupTheme.LerpColor(baseCol, activeTint, lit);
            var pen = new Pen(new SolidColorBrush(tickCol), major ? 1.5 : 1.25)
            {
                StartLineCap = PenLineCap.Round,
                EndLineCap = PenLineCap.Round
            };

            var p1 = new Point(center.X + Math.Cos(angleRad) * rIn, center.Y + Math.Sin(angleRad) * rIn);
            var p2 = new Point(center.X + Math.Cos(angleRad) * TickOuter, center.Y + Math.Sin(angleRad) * TickOuter);
            dc.DrawLine(pen, p1, p2);
        }

        // 4. Spinning OmniTune Platinum disc logo
        var discClip = new EllipseGeometry(center, MarkRadius, MarkRadius);
        dc.PushClip(discClip);
        dc.PushTransform(new RotateTransform(_angleDeg, center.X, center.Y));
        double drawSize = MarkRadius * 2.32;
        dc.DrawImage(SetupTheme.LogoBitmap, new Rect(center.X - drawSize * 0.5, center.Y - drawSize * 0.5, drawSize, drawSize));
        dc.Pop();
        dc.Pop();

        // Subtle dark vinyl rim & Platinum hairline around the disc
        dc.DrawEllipse(null, new Pen(new SolidColorBrush(Color.FromArgb(46, 232, 232, 235)), 1.0), center, MarkRadius, MarkRadius);

        // 5. Done / Error badge
        if (_shownBadge > 0.01)
        {
            var bc = new Point(center.X + MarkRadius * 0.72, center.Y + MarkRadius * 0.72);
            double r = 17.0 * (0.65 + 0.35 * _shownBadge);
            dc.PushOpacity(Math.Min(1.0, _shownBadge * 1.3));
            dc.DrawEllipse(SetupTheme.BrushBgLeft, null, bc, r + 3.0, r + 3.0);
            var badgeFill = _failed ? SetupTheme.BrushError : SetupTheme.BrushAccent;
            dc.DrawEllipse(badgeFill, null, bc, r, r);

            var iconBrush = _failed ? Brushes.White : SetupTheme.BrushOnAccent;
            var iconPen = new Pen(iconBrush, 2.2)
            {
                StartLineCap = PenLineCap.Round,
                EndLineCap = PenLineCap.Round,
                LineJoin = PenLineJoin.Round
            };
            if (_failed)
            {
                double s = 5.0 * (r / 17.0);
                dc.DrawLine(iconPen, new Point(bc.X - s, bc.Y - s), new Point(bc.X + s, bc.Y + s));
                dc.DrawLine(iconPen, new Point(bc.X + s, bc.Y - s), new Point(bc.X - s, bc.Y + s));
            }
            else
            {
                double s = r / 17.0;
                var geo = new StreamGeometry();
                using (var ctx = geo.Open())
                {
                    ctx.BeginFigure(new Point(bc.X - 6.0 * s, bc.Y + 0.5 * s), false, false);
                    ctx.LineTo(new Point(bc.X - 1.5 * s, bc.Y + 5.0 * s), true, true);
                    ctx.LineTo(new Point(bc.X + 6.5 * s, bc.Y - 4.5 * s), true, true);
                }
                geo.Freeze();
                dc.DrawGeometry(null, iconPen, geo);
            }
            dc.Pop();
        }
    }
}
