using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;
using OmniTune.App.Theme;

namespace OmniTune.App.Controls;

public enum ToastKind { Info, Success, Warning, Error }

/// <summary>
/// 3-toast bottom-right notification stack with Acrylic/noise surface, severity icons,
/// 240ms slide+fade enter, 220ms restack glide, and 4s countdown progress bar (1:1 ShadeTube Popups).
/// </summary>
public sealed class ToastHostControl : StackPanel
{
    private const int MaxToasts = 3;
    private const double ToastLifeMs = 4000.0;

    private sealed class ActiveToast
    {
        public Border Root { get; init; } = null!;
        public Border ProgressFill { get; init; } = null!;
        public DispatcherTimer Timer { get; init; } = null!;
        public Action? Undo { get; init; }
    }

    private readonly List<ActiveToast> _active = [];

    public ToastHostControl()
    {
        Width = 376;
        HorizontalAlignment = HorizontalAlignment.Right;
        VerticalAlignment = VerticalAlignment.Bottom;
        Margin = new Thickness(0, 0, 24, 104);
        IsHitTestVisible = true;
    }

    public void Show(string message, ToastKind kind = ToastKind.Info, Action? undoAction = null, string actionLabel = "Undo")
    {
        if (string.IsNullOrWhiteSpace(message)) return;

        while (_active.Count >= MaxToasts)
            Dismiss(_active[0], immediate: true);

        string iconName = kind switch
        {
            ToastKind.Success => "check",
            ToastKind.Warning => "warning",
            ToastKind.Error => "error",
            _ => "info"
        };
        string iconTint = kind switch
        {
            ToastKind.Success => "StatusSuccess",
            ToastKind.Warning => "StatusWarning",
            ToastKind.Error => "StatusError",
            _ => "AccentBase"
        };
        string borderKey = kind == ToastKind.Error ? "StatusError"
            : kind == ToastKind.Warning ? "StatusWarning"
            : "HairStrong";

        var border = new Border
        {
            Width = 360,
            MinHeight = 56,
            Margin = new Thickness(0, 8, 0, 0),
            CornerRadius = (CornerRadius)Application.Current.Resources["RadiusMenu"],
            BorderThickness = new Thickness(1),
            ClipToBounds = true,
            Opacity = 0,
            Effect = new System.Windows.Media.Effects.DropShadowEffect { BlurRadius = 24, ShadowDepth = 8, Opacity = 0.45, Color = Colors.Black }
        }.Bg("BgElevated").Border(borderKey);

        var grid = new Grid();
        // Acrylic subtle top specular sheen
        var sheen = new Border
        {
            Height = 1,
            VerticalAlignment = VerticalAlignment.Top,
            Background = new SolidColorBrush(Color.FromArgb(24, 255, 255, 255)),
            IsHitTestVisible = false
        };
        grid.Children.Add(sheen);

        var row = new DockPanel { Margin = new Thickness(16, 12, 16, 14) };
        var ico = new SvgIcon { IconName = iconName, IconSize = 16, Width = 16, Height = 16, Margin = new Thickness(0, 1, 10, 0), VerticalAlignment = VerticalAlignment.Center }.Tint(iconTint);
        DockPanel.SetDock(ico, Dock.Left);
        row.Children.Add(ico);

        ActiveToast? item = null;
        if (undoAction != null)
        {
            var undoBtn = new Button
            {
                Content = actionLabel,
                Height = 28,
                Margin = new Thickness(8, 0, 0, 0),
                Style = (Style)Application.Current.Resources["GhostButton"]
            };
            DockPanel.SetDock(undoBtn, Dock.Right);
            undoBtn.Click += (_, _) =>
            {
                item?.Undo?.Invoke();
                if (item != null) Dismiss(item);
            };
            row.Children.Add(undoBtn);
        }

        var msgTb = new TextBlock
        {
            Text = message,
            FontSize = 13,
            TextWrapping = TextWrapping.Wrap,
            VerticalAlignment = VerticalAlignment.Center
        }.Fg("FgPrimary");
        row.Children.Add(msgTb);
        grid.Children.Add(row);

        var prog = new Border
        {
            Height = 2,
            Width = 360,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Bottom
        }.Bg(kind == ToastKind.Error ? "StatusError" : kind == ToastKind.Warning ? "StatusWarning" : kind == ToastKind.Success ? "StatusSuccess" : "AccentBase");
        grid.Children.Add(prog);

        border.Child = grid;

        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(ToastLifeMs) };
        item = new ActiveToast { Root = border, ProgressFill = prog, Timer = timer, Undo = undoAction };
        timer.Tick += (_, _) => Dismiss(item);

        _active.Add(item);
        Children.Add(border);

        Motion.SlideFadeIn(border, 0, 24, 1.0, Motion.MediumMs, MotionEase.Decelerate);
        if (!Motion.IsReduced)
            Motion.AnimateProperty(prog, WidthProperty, 360.0, 0.0, ToastLifeMs, MotionEase.Linear);
        else
            prog.Width = 0;
        timer.Start();
    }

    private void Dismiss(ActiveToast item, bool immediate = false)
    {
        item.Timer.Stop();
        if (!_active.Remove(item)) return;
        if (immediate || Motion.IsReduced)
        {
            Children.Remove(item.Root);
            return;
        }
        Motion.SlideFadeOut(item.Root, 0, 12, 1.0, 180.0, MotionEase.Accelerate, collapseOnComplete: false);
        var rm = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(185) };
        rm.Tick += (_, _) => { rm.Stop(); Children.Remove(item.Root); };
        rm.Start();
    }
}
