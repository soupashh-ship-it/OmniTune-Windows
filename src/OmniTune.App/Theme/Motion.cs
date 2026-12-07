using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Windows;
using System.Windows.Controls;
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

/// <summary>
/// Centralized ShadeTube-matched motion tokens, splines, micro-interactions, and smooth wheel physics.
/// All durations collapse to 0 ms when ReduceMotion or Windows animation effects are disabled.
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
        Action? onComplete = null)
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

        el.Opacity = 0;
        tr.X = fromOffsetX;
        tr.Y = fromOffsetY;
        sc.ScaleX = sc.ScaleY = fromScale;

        AnimateProperty(el, UIElement.OpacityProperty, 0, 1, durationMs, ease);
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

        if (onComplete != null)
        {
            var t = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(ms + 8) };
            t.Tick += (_, _) => { t.Stop(); onComplete(); };
            t.Start();
        }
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
        if (liked)
        {
            var anim = new DoubleAnimationUsingKeyFrames { Duration = TimeSpan.FromMilliseconds(220) };
            anim.KeyFrames.Add(new EasingDoubleKeyFrame(1.0, KeyTime.FromPercent(0)));
            anim.KeyFrames.Add(new EasingDoubleKeyFrame(1.22, KeyTime.FromPercent(0.45), GetEasing(MotionEase.Decelerate)));
            anim.KeyFrames.Add(new EasingDoubleKeyFrame(1.0, KeyTime.FromPercent(1.0), GetEasing(MotionEase.Standard)));
            sc.BeginAnimation(ScaleTransform.ScaleXProperty, anim);
            sc.BeginAnimation(ScaleTransform.ScaleYProperty, anim);
        }
        else
        {
            var anim = new DoubleAnimationUsingKeyFrames { Duration = TimeSpan.FromMilliseconds(160) };
            anim.KeyFrames.Add(new EasingDoubleKeyFrame(1.0, KeyTime.FromPercent(0)));
            anim.KeyFrames.Add(new EasingDoubleKeyFrame(0.88, KeyTime.FromPercent(0.5), GetEasing(MotionEase.Standard)));
            anim.KeyFrames.Add(new EasingDoubleKeyFrame(1.0, KeyTime.FromPercent(1.0), GetEasing(MotionEase.Decelerate)));
            sc.BeginAnimation(ScaleTransform.ScaleXProperty, anim);
            sc.BeginAnimation(ScaleTransform.ScaleYProperty, anim);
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

    // ---- Attached Property: Smooth ScrollViewer Wheel Physics ----------------------------------------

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

    private sealed class SmoothScrollState
    {
        public double Target;
        public double Current;
        public bool Animating;
        public long LastTick;
        public DispatcherTimer? Timer;
    }

    private static T? FindAncestor<T>(DependencyObject? d) where T : DependencyObject
    {
        while (d != null)
        {
            if (d is T match) return match;
            d = VisualTreeHelper.GetParent(d);
        }
        return null;
    }

    private static void OnSmoothScrollChanged(DependencyObject d, DependencyPropertyChangedEventArgs e)
    {
        if (d is not ScrollViewer sv || e.NewValue is not true) return;
        var st = new SmoothScrollState();

        sv.ScrollChanged += (_, sc) =>
        {
            // Keep target synced when scroll changes programmatically or via scrollbar thumb drag
            if (!st.Animating && Math.Abs(sc.VerticalChange) > 0.1)
                st.Target = st.Current = sv.VerticalOffset;
        };

        sv.Unloaded += (_, _) =>
        {
            st.Timer?.Stop();
            st.Animating = false;
        };

        sv.PreviewMouseWheel += (_, me) =>
        {
            if (IsReduced || sv.ScrollableHeight <= 0) return;

            var orig = me.OriginalSource as DependencyObject;
            var ownerSv = FindAncestor<ScrollViewer>(orig);
            if (ownerSv != null && ownerSv != sv)
            {
                // Let nested vertical scrollables, Shift+wheel horizontal shelves, or open ComboBox dropdowns handle themselves
                if (ownerSv.ScrollableHeight > 0
                    || (ownerSv.ScrollableWidth > 0 && Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))
                    || FindAncestor<ComboBoxItem>(orig) != null)
                    return;
            }
            if (FindAncestor<ComboBox>(orig) != null) return;

            me.Handled = true;
            double max = sv.ScrollableHeight;
            if (!st.Animating)
                st.Target = st.Current = sv.VerticalOffset;

            double step = -(me.Delta / 120.0) * 112.0;
            st.Target = Math.Clamp(st.Target + step, 0.0, max);

            if (!st.Animating)
            {
                st.Animating = true;
                st.LastTick = Environment.TickCount64;
                st.Timer ??= new DispatcherTimer(DispatcherPriority.Render) { Interval = TimeSpan.FromMilliseconds(14) };
                st.Timer.Tick -= OnTick;
                st.Timer.Tick += OnTick;
                st.Timer.Start();
            }
        };

        void OnTick(object? _, EventArgs __)
        {
            if (IsReduced || !sv.IsVisible)
            {
                st.Timer?.Stop();
                st.Animating = false;
                sv.ScrollToVerticalOffset(Math.Clamp(st.Target, 0, sv.ScrollableHeight));
                return;
            }

            long now = Environment.TickCount64;
            double dt = Math.Clamp((now - st.LastTick) / 1000.0, 0.004, 0.05);
            st.LastTick = now;

            double max = sv.ScrollableHeight;
            st.Target = Math.Clamp(st.Target, 0, max);
            double diff = st.Target - st.Current;
            if (Math.Abs(diff) < 0.45)
            {
                st.Current = st.Target;
                sv.ScrollToVerticalOffset(st.Current);
                st.Timer?.Stop();
                st.Animating = false;
                return;
            }

            double k = 1.0 - Math.Exp(-14.5 * dt);
            st.Current += diff * k;
            sv.ScrollToVerticalOffset(st.Current);
        }
    }

    // ---- ColumnDefinition Width & Panel Expand Helpers ------------------------------------------------

    private sealed class ColAnimState
    {
        public DispatcherTimer? Timer;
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
        st.Timer?.Stop();

        double ms = Ms(durationMs);
        double fromPx = col.Width.IsAbsolute ? col.Width.Value : col.ActualWidth;
        if (ms <= 0.5 || Math.Abs(fromPx - toPx) < 0.5)
        {
            col.Width = new GridLength(toPx);
            onComplete?.Invoke();
            return;
        }

        long startTick = Environment.TickCount64;
        var easeFn = GetEasing(ease);
        st.Timer = new DispatcherTimer(DispatcherPriority.Render) { Interval = TimeSpan.FromMilliseconds(14) };
        st.Timer.Tick += (_, _) =>
        {
            if (gen != st.Gen) { st.Timer.Stop(); return; }
            double raw = Math.Clamp((Environment.TickCount64 - startTick) / ms, 0.0, 1.0);
            double eased = easeFn != null ? easeFn.Ease(raw) : raw;
            col.Width = new GridLength(fromPx + (toPx - fromPx) * eased);
            if (raw >= 1.0)
            {
                st.Timer.Stop();
                col.Width = new GridLength(toPx);
                onComplete?.Invoke();
            }
        };
        st.Timer.Start();
    }
}
