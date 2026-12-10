using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using OmniTune.Core;

namespace OmniTune.App.Theme;

public enum MotionEase
{
    Standard,
    Decelerate,
    Accelerate,
    Spring,
    Linear
}

public enum ScrollFeel
{
    Wheel,      // Notched wheel (~180ms glide + spin acceleration)
    Precision,  // Touchpad / high-resolution wheel (1:1 low-lag smoothing)
    Glide,      // Keyboard / page arrow clicks (~250ms)
    Follow      // Lyrics active-line centering (~420ms)
}

/// <summary>
/// Closed-form critically damped spring physics (matching ShadeTube ui/ScrollPhysics) evaluated
/// identically across 60 Hz, 120 Hz, 144 Hz, 240 Hz, or uneven displays.
/// </summary>
public sealed class ScrollPhysics
{
    public double WheelOmega = 27.0;
    public double PrecisionOmega = 120.0;
    public double GlideOmega = 22.0;
    public double FollowOmega = 11.0;

    public double AccelWindowMs = 80.0;
    public double AccelPerNotch = 0.12;
    public double MaxAccel = 2.5;
    public int FreeNotches = 3;
    public double PrecisionHoldMs = 400.0;
    public double SettleDistance = 0.2;
    public double SettleVelocity = 12.0;

    private double _x, _v, _t;
    private double _omega = 27.0;
    private double _baseMs;
    private double _lo = -1e12, _hi = 1e12;
    private bool _moving;
    private ScrollFeel _feel = ScrollFeel.Wheel;

    private double _lastNotchAt = -1e12;
    private double _precisionUntil = -1e12;
    private int _lastDir;
    private double _streak;

    public double Position => _x;
    public double Target => _t;
    public double Velocity => _v;
    public bool Moving => _moving;
    public bool Instant { get; set; }

    private double OmegaFor(ScrollFeel feel) => feel switch
    {
        ScrollFeel.Wheel => WheelOmega,
        ScrollFeel.Precision => PrecisionOmega,
        ScrollFeel.Follow => FollowOmega,
        _ => GlideOmega
    };

    private double CurrentAccel()
    {
        double over = Math.Max(0.0, _streak - FreeNotches);
        return Math.Min(MaxAccel, 1.0 + AccelPerNotch * over);
    }

    private void SettleCheck()
    {
        if (Math.Abs(_x - _t) <= SettleDistance && Math.Abs(_v) <= SettleVelocity)
        {
            _x = _t;
            _v = 0.0;
            _moving = false;
        }
        else
        {
            _moving = true;
        }
    }

    public void Advance(double nowMs)
    {
        if (!_moving)
        {
            _baseMs = Math.Max(_baseMs, nowMs);
            return;
        }
        if (nowMs <= _baseMs) return;

        double dt = (nowMs - _baseMs) * 0.001;
        _baseMs = nowMs;

        // Exact solution: e(t) = (e0 + (v0 + w*e0)*t) * e^(-w*t)
        double w = _omega;
        double e0 = _x - _t;
        double c = _v + w * e0;
        double k = Math.Exp(-w * dt);
        _x = _t + (e0 + c * dt) * k;
        _v = (_v - w * c * dt) * k;

        if (_x < _lo)
        {
            _x = _lo;
            _v = 0.0;
        }
        else if (_x > _hi)
        {
            _x = _hi;
            _v = 0.0;
        }
        SettleCheck();
    }

    public void SetBounds(double lo, double hi, double nowMs)
    {
        if (hi < lo) hi = lo;
        if (Math.Abs(lo - _lo) < 1e-6 && Math.Abs(hi - _hi) < 1e-6) return;
        Advance(nowMs);
        _lo = lo;
        _hi = hi;
        if (_x < _lo || _x > _hi)
        {
            _x = Math.Clamp(_x, _lo, _hi);
            _v = 0.0;
        }
        _t = Math.Clamp(_t, _lo, _hi);
        if (_moving || Math.Abs(_x - _t) > 1e-4)
            SettleCheck();
    }

    private void Retarget(double target, double omega, ScrollFeel feel, double nowMs)
    {
        Advance(nowMs);
        _t = Math.Clamp(target, _lo, _hi);
        _omega = omega;
        _feel = feel;
        if (Instant)
        {
            _x = _t;
            _v = 0.0;
            _moving = false;
            return;
        }
        SettleCheck();
    }

    public bool Wheel(double notches, double stepDip, double nowMs)
    {
        if (notches == 0.0 || stepDip <= 0.0) return false;
        Advance(nowMs);

        bool fractional = Math.Abs(notches - Math.Round(notches)) > 1e-3;
        bool precise = fractional || nowMs < _precisionUntil;
        double delta = -notches * stepDip;
        double before = _t;

        if (precise)
        {
            _precisionUntil = nowMs + PrecisionHoldMs;
            _lastDir = 0;
            _streak = 0;
            Retarget(_t + delta, PrecisionOmega, ScrollFeel.Precision, nowMs);
            return Math.Abs(_t - before) > 1e-6;
        }

        int dir = delta > 0 ? 1 : -1;
        bool reversing = (_t - _x) * dir < -0.5;
        if (!(dir == _lastDir && !reversing && nowMs - _lastNotchAt <= AccelWindowMs))
            _streak = 0;

        double factor = CurrentAccel();
        _streak += Math.Abs(Math.Round(notches));
        _lastDir = dir;
        _lastNotchAt = nowMs;
        Retarget((reversing ? _x : _t) + delta * factor, WheelOmega, ScrollFeel.Wheel, nowMs);
        return Math.Abs(_t - before) > 1e-6;
    }

    public void GlideTo(double y, ScrollFeel feel, double nowMs) => Retarget(y, OmegaFor(feel), feel, nowMs);

    public void Snap(double y)
    {
        _x = _t = Math.Clamp(y, _lo, _hi);
        _v = 0.0;
        _moving = false;
    }
}

/// <summary>
/// Centralized ShadeTube-matched motion tokens, splines, high-refresh animations, VSync spring scrolling,
/// GPU BitmapCache compositor gates, and frame-budgeted UI hydration.
/// </summary>
public static class Motion
{
    public const double FastMs = 120.0;
    public const double NormalMs = 180.0;
    public const double MediumMs = 240.0;
    public const double SlowMs = 320.0;
    public const double PageSlideMs = 220.0;
    public const double PageReplaceMs = 180.0;
    public const double LyricsMs = 420.0;

    public static bool IsReduced =>
        AppSettings.Current.ReduceMotion || !SystemParameters.ClientAreaAnimation;

    public static bool ArePageTransitionsEnabled =>
        !IsReduced && AppSettings.Current.PageTransitions;

    public static double Ms(double ms) => IsReduced ? 0.0 : ms;

    public static IEasingFunction? GetEasing(MotionEase ease) => ease switch
    {
        MotionEase.Standard => new KeySplineEase(0.2, 0.0, 0.0, 1.0),
        MotionEase.Decelerate => new KeySplineEase(0.0, 0.0, 0.0, 1.0),
        MotionEase.Accelerate => new KeySplineEase(0.3, 0.0, 1.0, 1.0),
        MotionEase.Spring => new BackEase { EasingMode = EasingMode.EaseOut, Amplitude = 0.28 },
        _ => null
    };

    private sealed class KeySplineEase(double x1, double y1, double x2, double y2) : IEasingFunction
    {
        private readonly KeySpline _spline = new(x1, y1, x2, y2);
        public double Ease(double normalizedTime) => _spline.GetSplineProgress(Math.Clamp(normalizedTime, 0.0, 1.0));
    }

    public static (ScaleTransform Scale, RotateTransform Rotate, TranslateTransform Translate) EnsureTransforms(UIElement el, bool centerOrigin = true)
    {
        if (centerOrigin)
            el.RenderTransformOrigin = new Point(0.5, 0.5);

        if (el.RenderTransform is TransformGroup tg &&
            tg.Children.Count >= 3 &&
            tg.Children[0] is ScaleTransform sc &&
            tg.Children[1] is RotateTransform rt &&
            tg.Children[2] is TranslateTransform tr)
        {
            return (sc, rt, tr);
        }

        sc = new ScaleTransform(1, 1);
        rt = new RotateTransform(0);
        tr = new TranslateTransform(0, 0);
        var group = new TransformGroup();
        group.Children.Add(sc);
        group.Children.Add(rt);
        group.Children.Add(tr);
        el.RenderTransform = group;
        return (sc, rt, tr);
    }

    // ---- GPU Cache Gate (Hardware BitmapCache during slide/zoom transitions only) --------------------

    private sealed class GpuCacheTicket
    {
        public int Refs;
        public CacheMode? PriorMode;
        public readonly BitmapCache Cache = new() { RenderAtScale = 1.0, EnableClearType = true };
    }

    private static readonly ConditionalWeakTable<UIElement, GpuCacheTicket> GpuCaches = new();

    public static void AcquireGpuCache(UIElement el)
    {
        var tk = GpuCaches.GetOrCreateValue(el);
        if (tk.Refs == 0)
        {
            tk.PriorMode = el.CacheMode;
            if (el.CacheMode == null)
                el.CacheMode = tk.Cache;
        }
        tk.Refs++;
    }

    public static void ReleaseGpuCache(UIElement el)
    {
        if (!GpuCaches.TryGetValue(el, out var tk) || tk.Refs <= 0) return;
        tk.Refs--;
        if (tk.Refs == 0)
            el.CacheMode = tk.PriorMode;
    }

    // ---- Property & Composite Animators (High-Refresh Unlocked) -------------------------------------

    public static void AnimateProperty(
        IAnimatable target,
        DependencyProperty prop,
        double to,
        double durationMs,
        MotionEase ease = MotionEase.Standard,
        Action? onComplete = null)
    {
        double ms = Ms(durationMs);
        if (ms <= 0.5)
        {
            target.BeginAnimation(prop, null);
            if (target is DependencyObject d) d.SetValue(prop, to);
            onComplete?.Invoke();
            return;
        }

        var anim = new DoubleAnimation(to, TimeSpan.FromMilliseconds(ms))
        {
            EasingFunction = GetEasing(ease),
            FillBehavior = FillBehavior.HoldEnd
        };
        Timeline.SetDesiredFrameRate(anim, FrameClock.RefreshHz);
        if (onComplete != null)
            anim.Completed += (_, _) => onComplete();
        target.BeginAnimation(prop, anim, HandoffBehavior.SnapshotAndReplace);
    }

    public static void AnimateProperty(
        IAnimatable target,
        DependencyProperty prop,
        double from,
        double to,
        double durationMs,
        MotionEase ease = MotionEase.Standard,
        Action? onComplete = null)
    {
        double ms = Ms(durationMs);
        if (ms <= 0.5)
        {
            target.BeginAnimation(prop, null);
            if (target is DependencyObject d) d.SetValue(prop, to);
            onComplete?.Invoke();
            return;
        }

        var anim = new DoubleAnimation(from, to, TimeSpan.FromMilliseconds(ms))
        {
            EasingFunction = GetEasing(ease),
            FillBehavior = FillBehavior.HoldEnd
        };
        Timeline.SetDesiredFrameRate(anim, FrameClock.RefreshHz);
        if (onComplete != null)
            anim.Completed += (_, _) => onComplete();
        target.BeginAnimation(prop, anim, HandoffBehavior.SnapshotAndReplace);
    }

    public static void AnimateOpacity(
        UIElement el,
        double toOpacity,
        double durationMs = FastMs,
        MotionEase ease = MotionEase.Decelerate,
        Action? onComplete = null)
    {
        AnimateProperty(el, UIElement.OpacityProperty, toOpacity, durationMs, ease, onComplete);
    }

    public static void SlideFadeIn(
        UIElement el,
        double fromOffsetX = 0,
        double fromOffsetY = 0,
        double fromScale = 1.0,
        double durationMs = MediumMs,
        MotionEase ease = MotionEase.Decelerate,
        Action? onComplete = null,
        double fadeFromOpacity = 0.0)
    {
        var (sc, _, tr) = EnsureTransforms(el);
        double ms = Ms(durationMs);
        el.Visibility = Visibility.Visible;

        if (ms <= 0.5)
        {
            el.BeginAnimation(UIElement.OpacityProperty, null);
            el.Opacity = 1;
            tr.BeginAnimation(TranslateTransform.XProperty, null);
            tr.BeginAnimation(TranslateTransform.YProperty, null);
            tr.X = 0;
            tr.Y = 0;
            sc.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            sc.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            sc.ScaleX = sc.ScaleY = 1;
            onComplete?.Invoke();
            return;
        }

        el.Opacity = fadeFromOpacity;
        tr.X = fromOffsetX;
        tr.Y = fromOffsetY;
        sc.ScaleX = sc.ScaleY = fromScale;

        AcquireGpuCache(el);
        AnimateProperty(el, UIElement.OpacityProperty, fadeFromOpacity, 1.0, durationMs, ease);
        if (Math.Abs(fromOffsetX) > 0.1)
            AnimateProperty(tr, TranslateTransform.XProperty, fromOffsetX, 0, durationMs, ease);
        else
            tr.X = 0;
        if (Math.Abs(fromOffsetY) > 0.1)
            AnimateProperty(tr, TranslateTransform.YProperty, fromOffsetY, 0, durationMs, ease);
        else
            tr.Y = 0;
        if (Math.Abs(fromScale - 1.0) > 0.001)
        {
            AnimateProperty(sc, ScaleTransform.ScaleXProperty, fromScale, 1.0, durationMs, ease);
            AnimateProperty(sc, ScaleTransform.ScaleYProperty, fromScale, 1.0, durationMs, ease);
        }
        else
        {
            sc.ScaleX = sc.ScaleY = 1.0;
        }

        var t = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(ms + 8) };
        t.Tick += (_, _) =>
        {
            t.Stop();
            ReleaseGpuCache(el);
            onComplete?.Invoke();
        };
        t.Start();
    }

    public static void SlideFadeOut(
        UIElement el,
        double toOffsetX = 0,
        double toOffsetY = 0,
        double toScale = 1.0,
        double durationMs = 150.0,
        MotionEase ease = MotionEase.Accelerate,
        bool collapseOnComplete = true,
        Action? onComplete = null)
    {
        var (sc, _, tr) = EnsureTransforms(el);
        double ms = Ms(durationMs);

        if (ms <= 0.5)
        {
            el.BeginAnimation(UIElement.OpacityProperty, null);
            el.Opacity = 0;
            if (collapseOnComplete) el.Visibility = Visibility.Collapsed;
            tr.X = 0;
            tr.Y = 0;
            sc.ScaleX = sc.ScaleY = 1;
            onComplete?.Invoke();
            return;
        }

        AcquireGpuCache(el);
        AnimateProperty(el, UIElement.OpacityProperty, 0, durationMs, ease, () =>
        {
            if (collapseOnComplete) el.Visibility = Visibility.Collapsed;
            tr.BeginAnimation(TranslateTransform.XProperty, null);
            tr.BeginAnimation(TranslateTransform.YProperty, null);
            tr.X = 0;
            tr.Y = 0;
            sc.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            sc.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            sc.ScaleX = sc.ScaleY = 1;
            ReleaseGpuCache(el);
            onComplete?.Invoke();
        });
        if (Math.Abs(toOffsetX) > 0.1)
            AnimateProperty(tr, TranslateTransform.XProperty, toOffsetX, durationMs, ease);
        if (Math.Abs(toOffsetY) > 0.1)
            AnimateProperty(tr, TranslateTransform.YProperty, toOffsetY, durationMs, ease);
        if (Math.Abs(toScale - 1.0) > 0.001)
        {
            AnimateProperty(sc, ScaleTransform.ScaleXProperty, toScale, durationMs, ease);
            AnimateProperty(sc, ScaleTransform.ScaleYProperty, toScale, durationMs, ease);
        }
    }

    public static void PulseHeart(UIElement target, bool liked)
    {
        if (IsReduced) return;
        var (sc, _, _) = EnsureTransforms(target);
        double durMs = liked ? 220.0 : 160.0;
        double startMs = FrameClock.RealNowMs;

        HeartPopAdorner? adorner = null;
        AdornerLayer? layer = AdornerLayer.GetAdornerLayer(target);
        if (layer != null)
        {
            var acc = ThemeManager.Instance.CurrentAccent.Base;
            var fillCol = Color.FromArgb(acc.A, acc.R, acc.G, acc.B);
            adorner = new HeartPopAdorner(target, liked, fillCol);
            layer.Add(adorner);
        }

        Func<double, bool>? cb = null;
        cb = now =>
        {
            double u = Math.Clamp((now - startMs) / durMs, 0.0, 1.0);
            double scale = liked
                ? 1.0 + 0.16 * Math.Sin(Math.PI * Math.Min(1.0, u / 0.70))
                : 1.0 - 0.08 * Math.Sin(Math.PI * u);
            sc.ScaleX = scale;
            sc.ScaleY = scale;

            adorner?.SetProgress(u);

            if (u >= 1.0)
            {
                sc.ScaleX = 1.0;
                sc.ScaleY = 1.0;
                if (adorner != null && layer != null)
                {
                    try { layer.Remove(adorner); } catch { }
                }
                return false;
            }
            return true;
        };
        FrameClock.Subscribe(cb);
    }

    private sealed class HeartPopAdorner(UIElement adorned, bool liked, Color fillColor) : Adorner(adorned)
    {
        private double _u;
        private readonly SolidColorBrush _tickBrush = new(fillColor);
        private readonly Pen _tickPen;

        static HeartPopAdorner() { }

        private Pen EnsurePen() => new(_tickBrush, 1.25) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round };

        public void SetProgress(double u)
        {
            _u = u;
            InvalidateVisual();
        }

        protected override void OnRender(DrawingContext dc)
        {
            base.OnRender(dc);
            if (!liked || _u >= 1.0) return;

            var sz = AdornedElement.RenderSize;
            double dim = Math.Min(sz.Width, sz.Height);
            if (dim <= 2) return;
            double cx = sz.Width * 0.5;
            double cy = sz.Height * 0.5;

            // Inner fill glow scale (0.35x -> 1.0x over 55% = 121ms)
            double rawFill = Math.Min(1.0, _u / 0.55);
            double fillEase = 1.0 - Math.Pow(1.0 - rawFill, 3.0);
            double fs = 0.35 + 0.65 * fillEase;
            double ringAlpha = (1.0 - fillEase) * 0.75;
            if (ringAlpha > 0.01)
            {
                var ringPen = new Pen(new SolidColorBrush(Color.FromArgb((byte)(ringAlpha * 255), fillColor.R, fillColor.G, fillColor.B)), 1.5);
                dc.DrawEllipse(null, ringPen, new Point(cx, cy), dim * 0.48 * fs, dim * 0.48 * fs);
            }

            // 6 radiating burst ticks at -90 + 60*k degrees
            double e = 1.0 - Math.Pow(1.0 - _u, 3.0);
            double r0 = dim * (0.62 + 0.34 * e);
            double len = dim * 0.20 * (1.0 - e) + 0.5;
            double fade = 1.0 - _u;
            byte a = (byte)Math.Clamp(Math.Round(255.0 * 0.90 * fade * fade), 0, 255);
            if (a <= 1) return;

            var pen = new Pen(new SolidColorBrush(Color.FromArgb(a, fillColor.R, fillColor.G, fillColor.B)), 1.25)
            {
                StartLineCap = PenLineCap.Round,
                EndLineCap = PenLineCap.Round
            };
            for (int k = 0; k < 6; k++)
            {
                double ang = (-90.0 + 60.0 * k) * Math.PI / 180.0;
                double cos = Math.Cos(ang), sin = Math.Sin(ang);
                dc.DrawLine(pen,
                    new Point(cx + cos * r0, cy + sin * r0),
                    new Point(cx + cos * (r0 + len), cy + sin * (r0 + len)));
            }
        }
    }

    // ---- Attached Property: Button / Interactive Micro-Motion ---------------------------------------

    public static readonly DependencyProperty ButtonMotionProperty =
        DependencyProperty.RegisterAttached(
            "ButtonMotion",
            typeof(string),
            typeof(Motion),
            new PropertyMetadata("", OnButtonMotionChanged));

    public static string GetButtonMotion(DependencyObject d) => (string)d.GetValue(ButtonMotionProperty);
    public static void SetButtonMotion(DependencyObject d, string value) => d.SetValue(ButtonMotionProperty, value);

    private static readonly ConditionalWeakTable<FrameworkElement, object> HookedButtons = new();

    private static void OnButtonMotionChanged(DependencyObject d, DependencyPropertyChangedEventArgs e)
    {
        if (d is not FrameworkElement fe || string.IsNullOrEmpty(e.NewValue as string)) return;
        if (HookedButtons.TryGetValue(fe, out _)) return;
        HookedButtons.Add(fe, new object());

        var kind = ((string)e.NewValue).ToLowerInvariant();
        var (sc, _, _) = EnsureTransforms(fe);

        double hoverScale = kind == "circle" ? 1.04 : 1.0;
        double pressScale = kind == "circle" ? 0.92 : 0.975;
        var releaseEase = kind == "circle" ? MotionEase.Spring : MotionEase.Decelerate;
        double releaseMs = kind == "circle" ? MediumMs : 150.0;

        UIElement? FindTemplateOverlay(string name) =>
            fe is Control c ? c.Template?.FindName(name, c) as UIElement : null;

        fe.MouseEnter += (_, _) =>
        {
            if (FindTemplateOverlay("PART_HoverLayer") is { } hl)
                AnimateOpacity(hl, 1.0, FastMs, MotionEase.Decelerate);
            if (Math.Abs(hoverScale - 1.0) > 0.001)
            {
                AnimateProperty(sc, ScaleTransform.ScaleXProperty, hoverScale, FastMs, MotionEase.Decelerate);
                AnimateProperty(sc, ScaleTransform.ScaleYProperty, hoverScale, FastMs, MotionEase.Decelerate);
            }
        };

        fe.MouseLeave += (_, _) =>
        {
            if (FindTemplateOverlay("PART_HoverLayer") is { } hl)
                AnimateOpacity(hl, 0.0, FastMs, MotionEase.Standard);
            if (FindTemplateOverlay("PART_PressLayer") is { } pl)
                AnimateOpacity(pl, 0.0, FastMs, MotionEase.Standard);
            AnimateProperty(sc, ScaleTransform.ScaleXProperty, 1.0, releaseMs, MotionEase.Decelerate);
            AnimateProperty(sc, ScaleTransform.ScaleYProperty, 1.0, releaseMs, MotionEase.Decelerate);
        };

        fe.PreviewMouseLeftButtonDown += (_, _) =>
        {
            if (FindTemplateOverlay("PART_PressLayer") is { } pl)
                AnimateOpacity(pl, 1.0, 80.0, MotionEase.Accelerate);
            AnimateProperty(sc, ScaleTransform.ScaleXProperty, pressScale, 80.0, MotionEase.Accelerate);
            AnimateProperty(sc, ScaleTransform.ScaleYProperty, pressScale, 80.0, MotionEase.Accelerate);
        };

        fe.PreviewMouseLeftButtonUp += (_, _) =>
        {
            if (FindTemplateOverlay("PART_PressLayer") is { } pl)
                AnimateOpacity(pl, 0.0, 140.0, MotionEase.Decelerate);
            double settle = fe.IsMouseOver ? hoverScale : 1.0;
            AnimateProperty(sc, ScaleTransform.ScaleXProperty, settle, releaseMs, releaseEase);
            AnimateProperty(sc, ScaleTransform.ScaleYProperty, settle, releaseMs, releaseEase);
        };
    }

    // ---- Attached Property: VSync Critically-Damped Smooth Scroll Physics -----------------------------

    public static readonly DependencyProperty SmoothScrollProperty =
        DependencyProperty.RegisterAttached(
            "SmoothScroll",
            typeof(bool),
            typeof(Motion),
            new PropertyMetadata(false, OnSmoothScrollChanged));

    public static bool GetSmoothScroll(DependencyObject d) => (bool)d.GetValue(SmoothScrollProperty);
    public static void SetSmoothScroll(DependencyObject d, bool value) => d.SetValue(SmoothScrollProperty, value);

    public static ScrollViewer EnableSmoothScroll(this ScrollViewer sv)
    {
        SetSmoothScroll(sv, true);
        return sv;
    }

    private sealed class ScrollController
    {
        public readonly ScrollViewer Sv;
        public readonly ScrollPhysics Vert = new();
        public readonly ScrollPhysics Horiz = new();

        // WPF ScrollViewer.ScrollTo* updates offset asynchronously during layout (after OnFrame exits),
        // so track the driven trajectory instead of resetting the spring in ScrollChanged.
        public bool HasDrivenV;
        public double LastDrivenV;
        public double DrivenMinV;
        public double DrivenMaxV;
        public double LastDrivenAtV;
        public bool UserDraggingV;

        public bool HasDrivenH;
        public double LastDrivenH;
        public double DrivenMinH;
        public double DrivenMaxH;
        public double LastDrivenAtH;
        public bool UserDraggingH;

        public Func<double, bool>? FrameCb;

        public ScrollController(ScrollViewer sv)
        {
            Sv = sv;
        }

        public void EnsureSubscribed()
        {
            if (FrameCb != null) return;
            FrameCb = OnFrame;
            FrameClock.Subscribe(FrameCb);
        }

        public void Stop()
        {
            HasDrivenV = false;
            HasDrivenH = false;
            UserDraggingV = false;
            UserDraggingH = false;
            if (FrameCb != null)
            {
                FrameClock.Unsubscribe(FrameCb);
                FrameCb = null;
            }
        }

        private bool OnFrame(double nowMs)
        {
            if (IsReduced || !Sv.IsLoaded)
            {
                Vert.Instant = IsReduced;
                Horiz.Instant = IsReduced;
                Vert.Snap(Vert.Target);
                Horiz.Snap(Horiz.Target);
                HasDrivenV = false;
                HasDrivenH = false;
                if (Sv.ScrollableHeight > 0) Sv.ScrollToVerticalOffset(Vert.Position);
                if (Sv.ScrollableWidth > 0) Sv.ScrollToHorizontalOffset(Horiz.Position);
                FrameCb = null;
                return false;
            }

            bool any = false;
            if (!UserDraggingV && Vert.Moving && Sv.ScrollableHeight > 0)
            {
                Vert.SetBounds(0, Sv.ScrollableHeight, nowMs);
                Vert.Advance(nowMs);
                double pos = Vert.Position;
                double cur = Sv.VerticalOffset;
                if (!HasDrivenV)
                {
                    DrivenMinV = Math.Min(cur, pos);
                    DrivenMaxV = Math.Max(cur, pos);
                }
                else
                {
                    DrivenMinV = Math.Min(DrivenMinV, Math.Min(cur, pos));
                    DrivenMaxV = Math.Max(DrivenMaxV, Math.Max(cur, pos));
                }
                LastDrivenV = pos;
                LastDrivenAtV = nowMs;
                HasDrivenV = true;
                Sv.ScrollToVerticalOffset(pos);
                any |= Vert.Moving;
            }
            if (!UserDraggingH && Horiz.Moving && Sv.ScrollableWidth > 0)
            {
                Horiz.SetBounds(0, Sv.ScrollableWidth, nowMs);
                Horiz.Advance(nowMs);
                double pos = Horiz.Position;
                double cur = Sv.HorizontalOffset;
                if (!HasDrivenH)
                {
                    DrivenMinH = Math.Min(cur, pos);
                    DrivenMaxH = Math.Max(cur, pos);
                }
                else
                {
                    DrivenMinH = Math.Min(DrivenMinH, Math.Min(cur, pos));
                    DrivenMaxH = Math.Max(DrivenMaxH, Math.Max(cur, pos));
                }
                LastDrivenH = pos;
                LastDrivenAtH = nowMs;
                HasDrivenH = true;
                Sv.ScrollToHorizontalOffset(pos);
                any |= Horiz.Moving;
            }

            if (!any)
            {
                FrameCb = null;
                return false;
            }
            return true;
        }
    }

    private static readonly ConditionalWeakTable<ScrollViewer, ScrollController> ScrollControllers = new();

    private static ScrollController EnsureScrollController(ScrollViewer sv)
    {
        if (ScrollControllers.TryGetValue(sv, out var existing)) return existing;
        var ctrl = new ScrollController(sv);
        ScrollControllers.Add(sv, ctrl);

        sv.ScrollChanged += (_, sc) =>
        {
            double now = FrameClock.RealNowMs;

            if (Math.Abs(sc.VerticalChange) > 0.01 || sc.ExtentHeightChange != 0 || sc.ViewportHeightChange != 0)
            {
                if (ctrl.UserDraggingV)
                {
                    ctrl.HasDrivenV = false;
                    ctrl.Vert.SetBounds(0, sv.ScrollableHeight, now);
                    ctrl.Vert.Snap(sv.VerticalOffset);
                }
                else if (ctrl.HasDrivenV &&
                         (ctrl.Vert.Moving || (now - ctrl.LastDrivenAtV) <= 150.0) &&
                         sv.VerticalOffset >= ctrl.DrivenMinV - 1.5 &&
                         sv.VerticalOffset <= ctrl.DrivenMaxV + 1.5)
                {
                    if (sc.ExtentHeightChange != 0 || sc.ViewportHeightChange != 0)
                        ctrl.Vert.SetBounds(0, sv.ScrollableHeight, now);
                    if (!ctrl.Vert.Moving && Math.Abs(sv.VerticalOffset - ctrl.LastDrivenV) <= 1.0)
                        ctrl.HasDrivenV = false;
                }
                else if (Math.Abs(sc.VerticalChange) > 0.05)
                {
                    ctrl.HasDrivenV = false;
                    ctrl.Vert.SetBounds(0, sv.ScrollableHeight, now);
                    ctrl.Vert.Snap(sv.VerticalOffset);
                }
                else if (sc.ExtentHeightChange != 0 || sc.ViewportHeightChange != 0)
                {
                    ctrl.Vert.SetBounds(0, sv.ScrollableHeight, now);
                }
            }

            if (Math.Abs(sc.HorizontalChange) > 0.01 || sc.ExtentWidthChange != 0 || sc.ViewportWidthChange != 0)
            {
                if (ctrl.UserDraggingH)
                {
                    ctrl.HasDrivenH = false;
                    ctrl.Horiz.SetBounds(0, sv.ScrollableWidth, now);
                    ctrl.Horiz.Snap(sv.HorizontalOffset);
                }
                else if (ctrl.HasDrivenH &&
                         (ctrl.Horiz.Moving || (now - ctrl.LastDrivenAtH) <= 150.0) &&
                         sv.HorizontalOffset >= ctrl.DrivenMinH - 1.5 &&
                         sv.HorizontalOffset <= ctrl.DrivenMaxH + 1.5)
                {
                    if (sc.ExtentWidthChange != 0 || sc.ViewportWidthChange != 0)
                        ctrl.Horiz.SetBounds(0, sv.ScrollableWidth, now);
                    if (!ctrl.Horiz.Moving && Math.Abs(sv.HorizontalOffset - ctrl.LastDrivenH) <= 1.0)
                        ctrl.HasDrivenH = false;
                }
                else if (Math.Abs(sc.HorizontalChange) > 0.05)
                {
                    ctrl.HasDrivenH = false;
                    ctrl.Horiz.SetBounds(0, sv.ScrollableWidth, now);
                    ctrl.Horiz.Snap(sv.HorizontalOffset);
                }
                else if (sc.ExtentWidthChange != 0 || sc.ViewportWidthChange != 0)
                {
                    ctrl.Horiz.SetBounds(0, sv.ScrollableWidth, now);
                }
            }
        };

        void SnapAxisForScrollbar(ScrollBar sb, bool draggingStart, bool draggingEnd)
        {
            double now = FrameClock.RealNowMs;
            if (sb.Orientation == Orientation.Vertical)
            {
                if (draggingStart) ctrl.UserDraggingV = true;
                else if (draggingEnd) ctrl.UserDraggingV = false;
                ctrl.HasDrivenV = false;
                ctrl.Vert.SetBounds(0, sv.ScrollableHeight, now);
                ctrl.Vert.Snap(sv.VerticalOffset);
            }
            else
            {
                if (draggingStart) ctrl.UserDraggingH = true;
                else if (draggingEnd) ctrl.UserDraggingH = false;
                ctrl.HasDrivenH = false;
                ctrl.Horiz.SetBounds(0, sv.ScrollableWidth, now);
                ctrl.Horiz.Snap(sv.HorizontalOffset);
            }
        }

        sv.AddHandler(Thumb.DragStartedEvent, new DragStartedEventHandler((_, e) =>
        {
            if (e.OriginalSource is DependencyObject src &&
                FindAncestor<ScrollBar>(src) is { } sb &&
                FindAncestor<ScrollViewer>(sb) == sv)
                SnapAxisForScrollbar(sb, draggingStart: true, draggingEnd: false);
        }), true);

        sv.AddHandler(Thumb.DragCompletedEvent, new DragCompletedEventHandler((_, e) =>
        {
            if (e.OriginalSource is DependencyObject src &&
                FindAncestor<ScrollBar>(src) is { } sb &&
                FindAncestor<ScrollViewer>(sb) == sv)
                SnapAxisForScrollbar(sb, draggingStart: false, draggingEnd: true);
        }), true);

        sv.AddHandler(ScrollBar.ScrollEvent, new ScrollEventHandler((_, se) =>
        {
            if (se.OriginalSource is ScrollBar sb && FindAncestor<ScrollViewer>(sb) == sv)
                SnapAxisForScrollbar(sb, draggingStart: false, draggingEnd: se.ScrollEventType == ScrollEventType.EndScroll);
        }), true);

        sv.AddHandler(UIElement.PreviewMouseLeftButtonDownEvent, new MouseButtonEventHandler((_, me) =>
        {
            if (me.OriginalSource is DependencyObject src &&
                FindAncestor<ScrollBar>(src) is { } sb &&
                FindAncestor<ScrollViewer>(sb) == sv)
                SnapAxisForScrollbar(sb, draggingStart: false, draggingEnd: false);
        }), true);

        sv.Unloaded += (_, _) => ctrl.Stop();
        return ctrl;
    }

    public static void GlideTo(ScrollViewer sv, double targetY, ScrollFeel feel = ScrollFeel.Follow)
    {
        double max = sv.ScrollableHeight;
        if (max <= 0) return;
        double clamped = Math.Clamp(targetY, 0.0, max);

        if (IsReduced)
        {
            sv.ScrollToVerticalOffset(clamped);
            return;
        }

        var ctrl = EnsureScrollController(sv);
        double now = FrameClock.RealNowMs;
        ctrl.Vert.Instant = false;
        ctrl.Vert.SetBounds(0, max, now);
        if (!ctrl.Vert.Moving)
            ctrl.Vert.Snap(sv.VerticalOffset);
        ctrl.Vert.GlideTo(clamped, feel, now);
        ctrl.EnsureSubscribed();
    }

    public static void GlideHorizontalTo(ScrollViewer sv, double targetX, ScrollFeel feel = ScrollFeel.Glide)
    {
        double max = sv.ScrollableWidth;
        if (max <= 0) return;
        double clamped = Math.Clamp(targetX, 0.0, max);

        if (IsReduced)
        {
            sv.ScrollToHorizontalOffset(clamped);
            return;
        }

        var ctrl = EnsureScrollController(sv);
        double now = FrameClock.RealNowMs;
        ctrl.Horiz.Instant = false;
        ctrl.Horiz.SetBounds(0, max, now);
        if (!ctrl.Horiz.Moving)
            ctrl.Horiz.Snap(sv.HorizontalOffset);
        ctrl.Horiz.GlideTo(clamped, feel, now);
        ctrl.EnsureSubscribed();
    }

    public static bool WheelHorizontal(ScrollViewer sv, int delta, double notchDip = 135.0)
    {
        double max = sv.ScrollableWidth;
        if (max <= 0) return false;
        double step = FrameClock.ComputeWheelStep(notchDip, sv.ViewportWidth);
        if (step <= 0) return false;

        var ctrl = EnsureScrollController(sv);
        double now = FrameClock.RealNowMs;
        ctrl.Horiz.Instant = IsReduced;
        ctrl.Horiz.SetBounds(0, max, now);
        if (!ctrl.Horiz.Moving)
            ctrl.Horiz.Snap(sv.HorizontalOffset);
        bool moved = ctrl.Horiz.Wheel(delta / 120.0, step, now);
        if (ctrl.Horiz.Instant)
            sv.ScrollToHorizontalOffset(ctrl.Horiz.Position);
        else if (moved)
            ctrl.EnsureSubscribed();
        return true;
    }

    public static double CurrentHorizontalTarget(ScrollViewer sv)
    {
        if (ScrollControllers.TryGetValue(sv, out var ctrl) && ctrl.Horiz.Moving)
            return ctrl.Horiz.Target;
        return sv.HorizontalOffset;
    }

    private static T? FindAncestor<T>(DependencyObject? d) where T : DependencyObject
    {
        while (d != null)
        {
            if (d is T match) return match;
            d = d is Visual ? VisualTreeHelper.GetParent(d) : LogicalTreeHelper.GetParent(d);
        }
        return null;
    }

    private static void OnSmoothScrollChanged(DependencyObject d, DependencyPropertyChangedEventArgs e)
    {
        if (d is not ScrollViewer sv || e.NewValue is not true) return;
        var ctrl = EnsureScrollController(sv);

        sv.PreviewMouseWheel += (_, me) =>
        {
            if (IsReduced || sv.ScrollableHeight <= 0) return;

            var orig = me.OriginalSource as DependencyObject;
            var ownerSv = FindAncestor<ScrollViewer>(orig);
            if (ownerSv != null && ownerSv != sv)
            {
                if (ownerSv.ScrollableHeight > 0
                    || (ownerSv.ScrollableWidth > 0 && Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))
                    || FindAncestor<ComboBoxItem>(orig) != null)
                    return;
            }
            if (FindAncestor<ComboBox>(orig) != null) return;

            me.Handled = true;
            double max = sv.ScrollableHeight;
            double step = FrameClock.ComputeWheelStep(120.0, sv.ViewportHeight);
            if (step <= 0) return;

            double now = FrameClock.RealNowMs;
            ctrl.UserDraggingV = false;
            ctrl.Vert.Instant = IsReduced;
            ctrl.Vert.SetBounds(0, max, now);
            if (!ctrl.Vert.Moving)
                ctrl.Vert.Snap(sv.VerticalOffset);

            if (ctrl.Vert.Wheel(me.Delta / 120.0, step, now))
                ctrl.EnsureSubscribed();
        };

        sv.PreviewKeyDown += (_, ke) =>
        {
            if (IsReduced || sv.ScrollableHeight <= 0) return;
            if (ke.OriginalSource is TextBoxBase) return;

            double vh = sv.ViewportHeight > 0 ? sv.ViewportHeight : 600.0;
            double cur = ctrl.Vert.Moving ? ctrl.Vert.Target : sv.VerticalOffset;
            double? next = ke.Key switch
            {
                Key.Down => cur + 52.0,
                Key.Up => cur - 52.0,
                Key.PageDown => cur + vh * 0.85,
                Key.PageUp => cur - vh * 0.85,
                Key.Home => 0.0,
                Key.End => sv.ScrollableHeight,
                _ => null
            };
            if (next.HasValue)
            {
                ke.Handled = true;
                GlideTo(sv, next.Value, ScrollFeel.Glide);
            }
        };
    }

    // ---- VSync ColumnDefinition Width & Frame-Budgeted Population -----------------------------------

    private sealed class ColAnimState
    {
        public Func<double, bool>? FrameCb;
        public int Gen;
    }

    private static readonly ConditionalWeakTable<ColumnDefinition, ColAnimState> ColAnims = new();

    public static void AnimateColumnWidth(
        ColumnDefinition col,
        double toPx,
        double durationMs = MediumMs,
        MotionEase ease = MotionEase.Standard,
        Action? onComplete = null)
    {
        var st = ColAnims.GetOrCreateValue(col);
        int gen = ++st.Gen;
        if (st.FrameCb != null)
        {
            FrameClock.Unsubscribe(st.FrameCb);
            st.FrameCb = null;
        }

        double ms = Ms(durationMs);
        double fromPx = col.Width.IsAbsolute ? col.Width.Value : col.ActualWidth;
        if (ms <= 0.5 || Math.Abs(fromPx - toPx) < 0.5)
        {
            col.Width = new GridLength(toPx);
            onComplete?.Invoke();
            return;
        }

        double startMs = FrameClock.RealNowMs;
        var easeFn = GetEasing(ease);
        st.FrameCb = now =>
        {
            if (gen != st.Gen)
            {
                st.FrameCb = null;
                return false;
            }
            double raw = Math.Clamp((now - startMs) / ms, 0.0, 1.0);
            double eased = easeFn != null ? easeFn.Ease(raw) : raw;
            col.Width = new GridLength(fromPx + (toPx - fromPx) * eased);
            if (raw >= 1.0)
            {
                col.Width = new GridLength(toPx);
                st.FrameCb = null;
                onComplete?.Invoke();
                return false;
            }
            return true;
        };
        FrameClock.Subscribe(st.FrameCb);
    }

    private sealed class ChunkState
    {
        public int Gen;
        public bool Unloaded;
        public bool Hooked;
    }

    private static readonly ConditionalWeakTable<Panel, ChunkState> ChunkGens = new();

    /// <summary>
    /// Hydrates synchronous initial batch (full viewport) immediately, then streams remaining UI items
    /// in ~4 ms background slices so opening large playlists/libraries stays locked at full refresh rate.
    /// </summary>
    public static void PopulateChunked<T>(
        Panel host,
        IReadOnlyList<T> items,
        Func<T, int, UIElement> buildItem,
        int immediateCount = 26)
    {
        var state = ChunkGens.GetOrCreateValue(host);
        int nextGen = ++state.Gen;
        state.Unloaded = false;
        if (!state.Hooked)
        {
            state.Hooked = true;
            host.Unloaded += (_, _) => state.Unloaded = true;
        }

        int count = items.Count;
        int first = Math.Min(count, immediateCount);
        for (int i = 0; i < first; i++)
            host.Children.Add(buildItem(items[i], i));

        if (first >= count) return;

        int cursor = first;

        void PumpNext()
        {
            if (state.Unloaded || state.Gen != nextGen)
                return;

            long t0 = Stopwatch.GetTimestamp();
            double budgetMs = 4.5;
            double invMs = 1000.0 / Stopwatch.Frequency;

            while (cursor < count)
            {
                host.Children.Add(buildItem(items[cursor], cursor));
                cursor++;
                if ((Stopwatch.GetTimestamp() - t0) * invMs >= budgetMs && cursor < count)
                    break;
            }

            if (cursor < count)
                host.Dispatcher.BeginInvoke(DispatcherPriority.Background, PumpNext);
        }

        host.Dispatcher.BeginInvoke(DispatcherPriority.Background, PumpNext);
    }
}
