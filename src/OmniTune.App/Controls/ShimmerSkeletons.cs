using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Controls;
using OmniTune.App.Theme;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

/// <summary>
/// Synchronized window-space shimmer skeleton controls (1:1 ShadeTube paintSkeletonRows / skeletonBand).
/// 1400ms sweep + 500ms rest across all visible placeholders aligned to shared window X coordinates.
/// </summary>
public sealed class ShimmerSurface : SKElement
{
    public const double SweepMs = 1400.0;
    public const double RestMs = 500.0;
    public const double CycleMs = SweepMs + RestMs;

    private readonly Action<SKCanvas, int, int, double, SKPaint, SKPaint> _draw;
    private readonly SKPaint _basePaint = new() { IsAntialias = true };
    private readonly SKPaint _shinePaint = new() { IsAntialias = true };
    private Func<double, bool>? _frameCb;
    private double _lastTick;

    public ShimmerSurface(Action<SKCanvas, int, int, double, SKPaint, SKPaint> draw)
    {
        _draw = draw;
        IsHitTestVisible = false;
        Loaded += (_, _) => Start();
        Unloaded += (_, _) => Stop();
        IsVisibleChanged += (_, _) => { if (IsVisible) Start(); else Stop(); };
    }

    private void Start()
    {
        if (Motion.IsReduced || !IsVisible) { Stop(); InvalidateVisual(); return; }
        if (_frameCb != null) return;
        _lastTick = FrameClock.RealNowMs;
        _frameCb = now =>
        {
            if (!IsVisible || Motion.IsReduced) { _frameCb = null; return false; }
            if (now - _lastTick >= 33.0) // ~30 fps per ShadeTube skeleton::kFrameMs = 33
            {
                _lastTick = now;
                InvalidateVisual();
            }
            return true;
        };
        FrameClock.Subscribe(_frameCb);
    }

    private void Stop()
    {
        if (_frameCb != null)
        {
            FrameClock.Unsubscribe(_frameCb);
            _frameCb = null;
        }
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);
        int w = e.Info.Width;
        int h = e.Info.Height;
        if (w <= 0 || h <= 0) return;

        var pal = ThemeManager.Instance.CurrentPalette;
        _basePaint.Color = new SKColor(pal.SkeletonBase.R, pal.SkeletonBase.G, pal.SkeletonBase.B, pal.SkeletonBase.A);

        double winW = Application.Current?.MainWindow?.ActualWidth is > 100 ? Application.Current.MainWindow.ActualWidth : w;
        double localXOffset = 0;
        try
        {
            if (Application.Current?.MainWindow != null && PresentationSource.FromVisual(this) != null)
                localXOffset = TranslatePoint(new Point(0, 0), Application.Current.MainWindow).X;
        }
        catch { }

        double bandW = Math.Clamp(winW * 0.30, 240.0, 520.0);
        double t = FrameClock.RealNowMs % CycleMs;
        double bandWinX = t >= SweepMs || Motion.IsReduced
            ? -bandW * 2.0
            : -bandW * 0.5 + (winW + bandW) * (t / SweepMs);
        float bandLocalX = (float)(bandWinX - localXOffset);

        if (bandLocalX > -bandW && bandLocalX < w + bandW && !Motion.IsReduced)
        {
            _shinePaint.Shader = SKShader.CreateLinearGradient(
                new SKPoint(bandLocalX, 0),
                new SKPoint(bandLocalX + (float)bandW, 0),
                [
                    new SKColor(pal.SkeletonBase.R, pal.SkeletonBase.G, pal.SkeletonBase.B, 0),
                    new SKColor(pal.SkeletonShine.R, pal.SkeletonShine.G, pal.SkeletonShine.B, 153),
                    new SKColor(pal.SkeletonBase.R, pal.SkeletonBase.G, pal.SkeletonBase.B, 0)
                ],
                [0f, 0.5f, 1f],
                SKShaderTileMode.Clamp);
        }
        else
        {
            _shinePaint.Shader = null;
        }

        _draw(canvas, w, h, FrameClock.RealNowMs, _basePaint, _shinePaint);
        _shinePaint.Shader?.Dispose();
        _shinePaint.Shader = null;
    }

    private static void FillRoundBone(SKCanvas c, SKRect rect, float radius, SKPaint baseP, SKPaint shineP)
    {
        c.DrawRoundRect(rect, radius, radius, baseP);
        if (shineP.Shader != null)
            c.DrawRoundRect(rect, radius, radius, shineP);
    }

    public static UIElement CreateSkeletonRows(int rows = 8, int seed = 0, bool withArt = true)
    {
        const int rowH = 56;
        return new ShimmerSurface((c, w, h, _, baseP, shineP) =>
        {
            for (int k = 0; k < rows; k++)
            {
                float y = k * rowH;
                if (y >= h) break;
                int v = ((seed + k) * 7) % 5;
                float cy = y + rowH * 0.5f;
                float x = 14f;

                // Track index bar (18x10)
                FillRoundBone(c, new SKRect(x, cy - 5, x + 18, cy + 5), 4, baseP, shineP);
                x += 34f;

                if (withArt)
                {
                    FillRoundBone(c, new SKRect(x, cy - 20, x + 40, cy + 20), 6, baseP, shineP);
                    x += 54f;
                }

                // Title & artist stacked bars
                float titleW = Math.Min(w * 0.35f, 150f + v * 22f);
                float artW = Math.Min(w * 0.25f, 80f + v * 14f);
                FillRoundBone(c, new SKRect(x, cy - 11, x + titleW, cy - 1), 5, baseP, shineP);
                FillRoundBone(c, new SKRect(x, cy + 5, x + artW, cy + 13), 4, baseP, shineP);

                // Album bar
                if (w > 560)
                {
                    float albX = w * 0.56f;
                    float albW = 90f + (4 - v) * 16f;
                    FillRoundBone(c, new SKRect(albX, cy - 4, albX + albW, cy + 4), 4, baseP, shineP);
                }

                // Duration bar (34x8)
                if (w > 280)
                    FillRoundBone(c, new SKRect(w - 50f, cy - 4, w - 16f, cy + 4), 4, baseP, shineP);
            }
        })
        { Height = rows * rowH, Margin = new Thickness(0, 4, 0, 8) };
    }

    public static UIElement CreateSkeletonCards(int count = 6, int cardW = 168)
    {
        return new ShimmerSurface((c, w, h, _, baseP, shineP) =>
        {
            const int gap = 16;
            for (int i = 0; i < count; i++)
            {
                float x = i * (cardW + gap);
                if (x + 40 > w) break;
                FillRoundBone(c, new SKRect(x, 0, x + cardW, cardW), 10, baseP, shineP);
                FillRoundBone(c, new SKRect(x, cardW + 10, x + cardW * 0.78f, cardW + 22), 5, baseP, shineP);
                FillRoundBone(c, new SKRect(x, cardW + 28, x + cardW * 0.52f, cardW + 38), 4, baseP, shineP);
            }
        })
        { Height = cardW + 48, Margin = new Thickness(0, 4, 0, 12) };
    }

    public static UIElement CreateSkeletonHeader()
    {
        return new ShimmerSurface((c, w, h, _, baseP, shineP) =>
        {
            FillRoundBone(c, new SKRect(0, 0, 196, 196), 12, baseP, shineP);
            FillRoundBone(c, new SKRect(224, 34, 330, 46), 5, baseP, shineP);
            FillRoundBone(c, new SKRect(224, 62, Math.Min(w - 32, 620), 98), 8, baseP, shineP);
            FillRoundBone(c, new SKRect(224, 114, Math.Min(w - 32, 460), 130), 5, baseP, shineP);
            FillRoundBone(c, new SKRect(224, 152, 340, 188), 18, baseP, shineP);
        })
        { Height = 208, Margin = new Thickness(0, 8, 0, 18) };
    }
}
