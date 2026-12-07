using System;
using System.Collections.Generic;
using System.IO;
using System.Windows;
using System.Windows.Media;
using OmniTune.App.Theme;
using OmniTune.Core.Storage;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;
using Svg.Skia;

namespace OmniTune.App.Controls;

public sealed class SvgIcon : SKElement
{
    private static readonly Dictionary<string, SKSvg> SvgCache = [];

    public static readonly DependencyProperty IconNameProperty =
        DependencyProperty.Register(nameof(IconName), typeof(string), typeof(SvgIcon),
            new PropertyMetadata("", (d, _) => ((SvgIcon)d).InvalidateVisual()));

    public static readonly DependencyProperty IconSizeProperty =
        DependencyProperty.Register(nameof(IconSize), typeof(int), typeof(SvgIcon),
            new PropertyMetadata(18, (d, _) => ((SvgIcon)d).InvalidateVisual()));

    public static readonly DependencyProperty TintProperty =
        DependencyProperty.Register(nameof(Tint), typeof(Brush), typeof(SvgIcon),
            new PropertyMetadata(null, (d, _) => ((SvgIcon)d).InvalidateVisual()));

    public string IconName { get => (string)GetValue(IconNameProperty); set => SetValue(IconNameProperty, value); }
    public int IconSize { get => (int)GetValue(IconSizeProperty); set => SetValue(IconSizeProperty, value); }
    public Brush? Tint { get => (Brush?)GetValue(TintProperty); set => SetValue(TintProperty, value); }

    public SvgIcon()
    {
        void Redraw() => Dispatcher.InvokeAsync(InvalidateVisual);
        Loaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged += Redraw;
            ThemeManager.Instance.OnAccentChanged += Redraw;
            InvalidateVisual();
        };
        Unloaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged -= Redraw;
            ThemeManager.Instance.OnAccentChanged -= Redraw;
        };
    }

    protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
    {
        var canvas = e.Surface.Canvas;
        canvas.Clear(SKColors.Transparent);
        if (string.IsNullOrEmpty(IconName)) return;

        var key = $"{IconSize}/{IconName}";
        if (!SvgCache.TryGetValue(key, out var svg))
        {
            var path = Path.Combine(AppPaths.AssetsDir, "icons", IconSize.ToString(), $"{IconName}.svg");
            if (!File.Exists(path))
                path = Path.Combine(AppPaths.AssetsDir, "icons", "24", $"{IconName}.svg");
            if (!File.Exists(path)) return;

            svg = new SKSvg();
            svg.Load(path);
            SvgCache[key] = svg;
        }
        if (svg.Picture == null) return;

        var skCol = SKColors.White;
        if (Tint is SolidColorBrush scb)
            skCol = new SKColor(scb.Color.R, scb.Color.G, scb.Color.B, scb.Color.A);
        else
        {
            var fg = ThemeManager.Instance.CurrentPalette.FgPrimary;
            skCol = new SKColor(fg.R, fg.G, fg.B, fg.A);
        }

        var bounds = svg.Picture.CullRect;
        if (bounds.Width <= 0 || bounds.Height <= 0) return;

        float scale = Math.Min(e.Info.Width / bounds.Width, e.Info.Height / bounds.Height);
        float dx = (e.Info.Width - bounds.Width * scale) * 0.5f;
        float dy = (e.Info.Height - bounds.Height * scale) * 0.5f;

        using var paint = new SKPaint
        {
            ColorFilter = SKColorFilter.CreateBlendMode(skCol, SKBlendMode.SrcIn),
            IsAntialias = true
        };
        canvas.Save();
        canvas.Translate(dx, dy);
        canvas.Scale(scale);
        canvas.DrawPicture(svg.Picture, paint);
        canvas.Restore();
    }
}
