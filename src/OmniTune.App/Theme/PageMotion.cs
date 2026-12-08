using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using OmniTune.Core.Models;

namespace OmniTune.App.Theme;

/// <summary>
/// Shared-element cover flight + ShadeTube asymmetrical page transition choreography.
/// Armed by cards/tiles on navigation click, flying the clicked artwork smoothly into the
/// destination collection/artist header (and reversing smoothly on Back/Forward history hops).
/// </summary>
public static class PageMotion
{
    public sealed record ArmedCover(
        string Key,
        Rect StageRect,
        double CornerRadius,
        ImageSource? Bitmap,
        double ArmedAtMs);

    private sealed record OriginRecord(
        string RouteKey,
        string FromRouteKey,
        string CoverKey,
        Rect StageRect,
        double CornerRadius);

    private sealed class TargetRegistration
    {
        public string CoverKey { get; init; } = "";
        public Border HostBorder { get; init; } = null!;
        public bool IsCircle { get; init; }
    }

    private static readonly List<OriginRecord> Origins = [];
    private static readonly List<(string Key, Rect Rect, double Radius, ImageSource? Source)> RecentSnapshots = [];
    private static ArmedCover? _armed;
    private static TargetRegistration? _pendingTarget;
    private static UIElement? _stageRef;
    private static Canvas? _flightCanvas;
    private static Func<double, bool>? _activeFlightCb;
    private static int _flightGen;

    public static void AttachStage(UIElement stageRoot, Canvas flightCanvas)
    {
        _stageRef = stageRoot;
        _flightCanvas = flightCanvas;
    }

    public static string RouteKey(AppRoute route) => $"{route.Kind}:{route.Id}";

    /// <summary>
    /// Arm a cover border right before navigating so its geometry & bitmap can fly into the target header.
    /// </summary>
    public static void ArmCover(FrameworkElement? sourceBorder, string coverKey, bool isCircle = false)
    {
        if (sourceBorder == null || string.IsNullOrEmpty(coverKey) || _stageRef == null || Motion.IsReduced)
        {
            _armed = null;
            return;
        }

        try
        {
            if (!sourceBorder.IsLoaded || sourceBorder.ActualWidth < 8 || sourceBorder.ActualHeight < 8)
                return;

            var pt = sourceBorder.TranslatePoint(new Point(0, 0), _stageRef);
            var rect = new Rect(pt.X, pt.Y, sourceBorder.ActualWidth, sourceBorder.ActualHeight);
            double rad = isCircle
                ? Math.Min(rect.Width, rect.Height) * 0.5
                : (sourceBorder is Border b ? b.CornerRadius.TopLeft : 6.0);
            ImageSource? bmp = ExtractBitmap(sourceBorder);

            _armed = new ArmedCover(coverKey, rect, rad, bmp, FrameClock.RealNowMs);

            RecentSnapshots.RemoveAll(s => s.Key == coverKey);
            RecentSnapshots.Insert(0, (coverKey, rect, rad, bmp));
            if (RecentSnapshots.Count > 24) RecentSnapshots.RemoveAt(24);
        }
        catch
        {
            _armed = null;
        }
    }

    /// <summary>
    /// Tag a destination header cover border so PageMotion can land an active flight onto it.
    /// </summary>
    public static void RegisterTarget(Border coverBorder, string coverKey, bool isCircle = false)
    {
        if (string.IsNullOrEmpty(coverKey)) return;
        _pendingTarget = new TargetRegistration
        {
            CoverKey = coverKey,
            HostBorder = coverBorder,
            IsCircle = isCircle
        };
    }

    private static string? _reverseSeekKey;

    public static string CoverKey(CardKind kind, string id) => $"{kind}:{id}";

    public static void PrepareReverseSeek(AppRoute fromRoute, AppRoute toRoute, RouteNavDirection dir)
    {
        _reverseSeekKey = null;
        if (dir != RouteNavDirection.Back) return;
        string fromKey = RouteKey(fromRoute);
        string toKey = RouteKey(toRoute);
        var orig = Origins.FindLast(o => o.RouteKey == fromKey && o.FromRouteKey == toKey);
        if (orig != null)
            _reverseSeekKey = orig.CoverKey;
    }

    public static void MatchReverseTarget(Border artBorder, string coverKey, bool isCircle = false)
    {
        if (_reverseSeekKey != null && _reverseSeekKey == coverKey)
        {
            _reverseSeekKey = null;
            RegisterTarget(artBorder, coverKey, isCircle);
        }
    }

    public static void RecordNavigation(AppRoute fromRoute, AppRoute toRoute, RouteNavDirection dir)
    {
        _reverseSeekKey = null;
        if (dir == RouteNavDirection.Push && _armed != null)
        {
            if (FrameClock.RealNowMs - _armed.ArmedAtMs > 1200.0)
            {
                _armed = null;
                return;
            }
            string toKey = RouteKey(toRoute);
            string fromKey = RouteKey(fromRoute);
            Origins.RemoveAll(o => o.RouteKey == toKey && o.FromRouteKey == fromKey);
            Origins.Add(new OriginRecord(toKey, fromKey, _armed.Key, _armed.StageRect, _armed.CornerRadius));
            if (Origins.Count > 32) Origins.RemoveAt(0);
        }
        else if (dir == RouteNavDirection.Back)
        {
            string fromKey = RouteKey(fromRoute);
            string toKey = RouteKey(toRoute);
            var orig = Origins.FindLast(o => o.RouteKey == fromKey && o.FromRouteKey == toKey);
            if (orig != null && _pendingTarget != null && _pendingTarget.CoverKey == orig.CoverKey && _stageRef != null)
            {
                try
                {
                    var pt = _pendingTarget.HostBorder.TranslatePoint(new Point(0, 0), _stageRef);
                    var srcRect = new Rect(pt.X, pt.Y, _pendingTarget.HostBorder.ActualWidth, _pendingTarget.HostBorder.ActualHeight);
                    if (srcRect.Width > 8)
                    {
                        double rad = _pendingTarget.IsCircle
                            ? Math.Min(srcRect.Width, srcRect.Height) * 0.5
                            : _pendingTarget.HostBorder.CornerRadius.TopLeft;
                        _armed = new ArmedCover(orig.CoverKey, srcRect, rad, ExtractBitmap(_pendingTarget.HostBorder), FrameClock.RealNowMs);
                        _reverseSeekKey = orig.CoverKey;
                    }
                }
                catch { }
            }
            _pendingTarget = null;
        }
        else
        {
            _pendingTarget = null;
        }
    }

    public static bool TryStartSharedFlight(RouteNavDirection dir, AppRoute fromRoute, AppRoute toRoute)
    {
        CancelActiveFlight();

        if (!Motion.ArePageTransitionsEnabled || _stageRef == null || _flightCanvas == null || _pendingTarget == null)
        {
            _armed = null;
            return false;
        }

        ArmedCover? flightSource = _armed;
        _armed = null;

        if (flightSource == null && dir == RouteNavDirection.Forward)
        {
            var orig = Origins.FindLast(o => o.RouteKey == RouteKey(toRoute) && o.FromRouteKey == RouteKey(fromRoute));
            if (orig != null)
            {
                var snap = RecentSnapshots.Find(s => s.Key == orig.CoverKey);
                flightSource = new ArmedCover(orig.CoverKey, orig.StageRect, orig.CornerRadius, snap.Source, FrameClock.RealNowMs);
            }
        }

        if (flightSource == null || flightSource.Key != _pendingTarget.CoverKey || flightSource.Bitmap == null)
            return false;

        var target = _pendingTarget;
        var source = flightSource;
        int gen = ++_flightGen;

        // Wait for destination layout so target header coordinates relative to StageRoot are exact
        target.HostBorder.Dispatcher.InvokeAsync(() =>
        {
            if (gen != _flightGen || !target.HostBorder.IsLoaded || target.HostBorder.ActualWidth < 8)
                return;

            Rect dstRect;
            try
            {
                var pt = target.HostBorder.TranslatePoint(new Point(0, 0), _stageRef);
                dstRect = new Rect(pt.X, pt.Y, target.HostBorder.ActualWidth, target.HostBorder.ActualHeight);
            }
            catch { return; }

            double dstRad = target.IsCircle
                ? Math.Min(dstRect.Width, dstRect.Height) * 0.5
                : target.HostBorder.CornerRadius.TopLeft;

            RunCoverFlightAnimation(source, target.HostBorder, dstRect, dstRad, gen);
        }, DispatcherPriority.Loaded);

        return true;
    }

    private static void RunCoverFlightAnimation(
        ArmedCover source,
        Border targetBorder,
        Rect dstRect,
        double dstRadius,
        int gen)
    {
        if (_flightCanvas == null) return;
        _flightCanvas.Children.Clear();
        _flightCanvas.Visibility = Visibility.Visible;

        double w0 = source.StageRect.Width, h0 = source.StageRect.Height;
        var cloneImg = new Image
        {
            Source = source.Bitmap,
            Stretch = Stretch.UniformToFill
        };
        RenderOptions.SetBitmapScalingMode(cloneImg, BitmapScalingMode.Fant);

        var flyer = new Border
        {
            Width = w0,
            Height = h0,
            CornerRadius = new CornerRadius(source.CornerRadius),
            ClipToBounds = true,
            Clip = source.CornerRadius > 0.2 ? new RectangleGeometry(new Rect(0, 0, w0, h0), source.CornerRadius, source.CornerRadius) : null,
            Child = cloneImg
        };
        Motion.AcquireGpuCache(flyer);
        Canvas.SetLeft(flyer, source.StageRect.X);
        Canvas.SetTop(flyer, source.StageRect.Y);
        _flightCanvas.Children.Add(flyer);

        double prevTargetOpacity = targetBorder.Opacity;
        targetBorder.Opacity = 0.0;

        const double flyMs = 240.0;
        const double landMs = 95.0;
        double startMs = FrameClock.RealNowMs;
        var ease = Motion.GetEasing(MotionEase.Standard);

        _activeFlightCb = now =>
        {
            if (gen != _flightGen || !targetBorder.IsLoaded)
            {
                Cleanup();
                return false;
            }

            double elapsed = now - startMs;
            if (elapsed < flyMs)
            {
                double u = Math.Clamp(elapsed / flyMs, 0.0, 1.0);
                double e = ease?.Ease(u) ?? u;

                Rect curDst = dstRect;
                try
                {
                    if (_stageRef != null && targetBorder.ActualWidth > 8)
                    {
                        var pt = targetBorder.TranslatePoint(new Point(0, 0), _stageRef);
                        curDst = new Rect(pt.X, pt.Y, targetBorder.ActualWidth, targetBorder.ActualHeight);
                    }
                }
                catch { }

                double x = source.StageRect.X + (curDst.X - source.StageRect.X) * e;
                double y = source.StageRect.Y + (curDst.Y - source.StageRect.Y) * e;
                double w = source.StageRect.Width + (curDst.Width - source.StageRect.Width) * e;
                double h = source.StageRect.Height + (curDst.Height - source.StageRect.Height) * e;
                double rad = source.CornerRadius + (dstRadius - source.CornerRadius) * e;

                Canvas.SetLeft(flyer, x);
                Canvas.SetTop(flyer, y);
                flyer.Width = Math.Max(1.0, w);
                flyer.Height = Math.Max(1.0, h);
                flyer.CornerRadius = new CornerRadius(rad);
                if (flyer.Clip is RectangleGeometry rg)
                {
                    rg.Rect = new Rect(0, 0, flyer.Width, flyer.Height);
                    rg.RadiusX = rg.RadiusY = rad;
                }
                else if (rad > 0.2)
                {
                    flyer.Clip = new RectangleGeometry(new Rect(0, 0, flyer.Width, flyer.Height), rad, rad);
                }
                targetBorder.Opacity = 0.0;
                return true;
            }

            double landU = Math.Clamp((elapsed - flyMs) / landMs, 0.0, 1.0);
            double landE = ease?.Ease(landU) ?? landU;
            flyer.Opacity = 1.0 - landE;
            targetBorder.Opacity = landE;

            if (landU >= 1.0)
            {
                Cleanup();
                return false;
            }
            return true;
        };

        void Cleanup()
        {
            Motion.ReleaseGpuCache(flyer);
            targetBorder.Opacity = prevTargetOpacity <= 0 ? 1.0 : prevTargetOpacity;
            _flightCanvas?.Children.Clear();
            if (_flightCanvas != null)
                _flightCanvas.Visibility = Visibility.Collapsed;
            _activeFlightCb = null;
        }

        FrameClock.Subscribe(_activeFlightCb);
    }

    public static void CancelActiveFlight()
    {
        _flightGen++;
        if (_activeFlightCb != null)
        {
            FrameClock.Unsubscribe(_activeFlightCb);
            _activeFlightCb = null;
        }
        if (_pendingTarget != null)
            _pendingTarget.HostBorder.Opacity = 1.0;
        _flightCanvas?.Children.Clear();
        if (_flightCanvas != null)
            _flightCanvas.Visibility = Visibility.Collapsed;
    }

    private static ImageSource? ExtractBitmap(FrameworkElement root)
    {
        if (root is Border b)
        {
            if (b.Child is Image img) return img.Source;
            if (b.Child is Panel p)
                foreach (UIElement c in p.Children)
                    if (c is Image ci) return ci.Source;
        }
        return null;
    }
}
