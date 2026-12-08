using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;
using System.Windows.Threading;
using OmniTune.App.Controls;
using OmniTune.App.Theme;
using OmniTune.Core;

namespace OmniTune.App.Views;

internal sealed class SettingsRowEntry
{
    public Border Container { get; init; } = null!;
    public string SearchIndex { get; set; } = "";
    public Func<bool> IsConditionallyVisible { get; set; } = () => true;
}

internal sealed class SettingsCardEntry
{
    public string Id { get; init; } = "";
    public Border CardBorder { get; init; } = null!;
    public StackPanel BodyPanel { get; init; } = null!;
    public Border BodySeparator { get; init; } = null!;
    public Grid BodyClipHost { get; init; } = null!;
    public Border IconTile { get; init; } = null!;
    public SvgIcon Icon { get; init; } = null!;
    public SvgIcon Chevron { get; init; } = null!;
    public string HeaderSearchIndex { get; init; } = "";
    public List<SettingsRowEntry> Rows { get; } = [];
    public Action<bool, bool> ApplyOpenState { get; init; } = (_, _) => { };
}

internal sealed class AnimatedToggleSwitch : Border
{
    private readonly Border _accentTrack;
    private readonly Border _knob;
    private readonly Border _knobActiveFill;
    private readonly TranslateTransform _knobX;
    private readonly Action<bool> _onChanged;
    private bool _pressed;

    public bool IsChecked { get; private set; }

    public AnimatedToggleSwitch(bool initial, Action<bool> onChanged)
    {
        IsChecked = initial;
        _onChanged = onChanged;

        Width = 42;
        Height = 22;
        CornerRadius = new CornerRadius(11);
        Cursor = Cursors.Hand;
        SnapsToDevicePixels = true;

        var trackGrid = new Grid();

        var offTrack = new Border
        {
            CornerRadius = new CornerRadius(11),
            BorderThickness = new Thickness(1)
        }.Bg("BgElevated").Border("HairControl");

        _accentTrack = new Border
        {
            CornerRadius = new CornerRadius(11),
            BorderThickness = new Thickness(1),
            Opacity = initial ? 1.0 : 0.0
        }.Bg("AccentBase").Border("AccentBase");

        var hoverTrack = new Border
        {
            CornerRadius = new CornerRadius(11),
            Opacity = 0.0,
            IsHitTestVisible = false
        }.Bg("OverlayHover");

        _knobX = new TranslateTransform(initial ? 20.0 : 0.0, 0.0);

        _knob = new Border
        {
            Width = 16,
            Height = 16,
            CornerRadius = new CornerRadius(8),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(3, 0, 0, 0),
            RenderTransform = _knobX
        }.Bg("FgSecondary");

        _knobActiveFill = new Border
        {
            CornerRadius = new CornerRadius(8),
            Opacity = initial ? 1.0 : 0.0
        }.Bg("AccentOnAccent");
        _knob.Child = _knobActiveFill;

        trackGrid.Children.Add(offTrack);
        trackGrid.Children.Add(_accentTrack);
        trackGrid.Children.Add(hoverTrack);
        trackGrid.Children.Add(_knob);
        Child = trackGrid;

        MouseEnter += (_, _) => Motion.AnimateOpacity(hoverTrack, 1.0, Motion.FastMs, MotionEase.Decelerate);
        MouseLeave += (_, _) =>
        {
            Motion.AnimateOpacity(hoverTrack, 0.0, Motion.FastMs, MotionEase.Standard);
            if (_pressed)
            {
                _pressed = false;
                AnimateKnobGeometry(animate: true);
            }
        };
        MouseLeftButtonDown += (_, e) =>
        {
            e.Handled = true;
            _pressed = true;
            AnimateKnobGeometry(animate: true);
        };
        MouseLeftButtonUp += (_, e) =>
        {
            e.Handled = true;
            _pressed = false;
            SetChecked(!IsChecked, animate: true, notify: true);
        };
    }

    public void SetChecked(bool value, bool animate = true, bool notify = false)
    {
        if (IsChecked == value)
        {
            if (!_pressed) AnimateKnobGeometry(animate);
            return;
        }
        IsChecked = value;
        double dur = animate ? Motion.NormalMs : 0.0;
        Motion.AnimateProperty(_accentTrack, OpacityProperty, IsChecked ? 1.0 : 0.0, dur, MotionEase.Standard);
        Motion.AnimateProperty(_knobActiveFill, OpacityProperty, IsChecked ? 1.0 : 0.0, dur, MotionEase.Standard);
        AnimateKnobGeometry(animate);
        if (notify) _onChanged(IsChecked);
    }

    private void AnimateKnobGeometry(bool animate)
    {
        double w = _pressed ? 19.0 : 16.0;
        double x = IsChecked ? (20.0 - (w - 16.0)) : 0.0;
        double dur = !animate ? 0.0 : (_pressed ? 80.0 : Motion.NormalMs);
        var ease = _pressed ? MotionEase.Accelerate : MotionEase.Standard;
        Motion.AnimateProperty(_knob, WidthProperty, w, dur, ease);
        Motion.AnimateProperty(_knobX, TranslateTransform.XProperty, x, dur, ease);
    }
}

internal sealed class AnimatedSegmentedControl : Border
{
    private readonly List<(Border Pill, Border HoverBg, TextBlock Text, Action OnSelect)> _items = [];
    private readonly Border _activePill;
    private readonly TranslateTransform _pillX;
    private bool _pillInitialized;

    public int SelectedIndex { get; private set; }

    public AnimatedSegmentedControl(IReadOnlyList<(string Label, Action OnSelect)> options, int initialIndex)
    {
        SelectedIndex = Math.Clamp(initialIndex, 0, Math.Max(0, options.Count - 1));

        CornerRadius = new CornerRadius(17);
        BorderThickness = new Thickness(1);
        Padding = new Thickness(3);
        SnapsToDevicePixels = true;
        this.Bg("BgSunken").Border("HairControl");

        var host = new Grid();
        _pillX = new TranslateTransform(0, 0);
        _activePill = new Border
        {
            CornerRadius = new CornerRadius(14),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Stretch,
            Width = 0,
            IsHitTestVisible = false,
            RenderTransform = _pillX
        }.Bg("FgPrimary");
        host.Children.Add(_activePill);

        var row = new StackPanel { Orientation = Orientation.Horizontal };
        host.Children.Add(row);

        for (int i = 0; i < options.Count; i++)
        {
            int idx = i;
            var lbl = new TextBlock
            {
                Text = I18n.Tr(options[i].Label),
                FontSize = 12,
                VerticalAlignment = VerticalAlignment.Center
            }.Font("FontDisplay");

            var hoverBg = new Border
            {
                CornerRadius = new CornerRadius(14),
                Opacity = 0.0,
                IsHitTestVisible = false
            }.Bg("OverlayHover");

            lbl.Margin = new Thickness(12, 5, 12, 5);
            var inner = new Grid();
            inner.Children.Add(hoverBg);
            inner.Children.Add(lbl);

            var pill = new Border
            {
                CornerRadius = new CornerRadius(14),
                Background = Brushes.Transparent,
                Cursor = Cursors.Hand,
                Child = inner
            };

            pill.MouseEnter += (_, _) =>
            {
                if (SelectedIndex == idx) return;
                lbl.Fg("FgPrimary");
                Motion.AnimateOpacity(hoverBg, 1.0, Motion.FastMs, MotionEase.Decelerate);
            };
            pill.MouseLeave += (_, _) =>
            {
                Motion.AnimateOpacity(hoverBg, 0.0, Motion.FastMs, MotionEase.Standard);
                if (SelectedIndex != idx) lbl.Fg("FgSecondary");
            };
            pill.MouseLeftButtonUp += (_, e) =>
            {
                e.Handled = true;
                if (SelectedIndex == idx) return;
                SetIndex(idx, animate: true, notify: true);
            };

            _items.Add((pill, hoverBg, lbl, options[i].OnSelect));
            row.Children.Add(pill);
        }

        Child = host;
        ApplyTextStyles();
        Loaded += (_, _) => UpdateActivePillPosition(animate: false);
        LayoutUpdated += OnFirstLayoutUpdated;
    }

    private void OnFirstLayoutUpdated(object? sender, EventArgs e)
    {
        if (!_pillInitialized && _items.Count > 0 && _items[SelectedIndex].Pill.ActualWidth > 1)
            UpdateActivePillPosition(animate: false);
    }

    public void SetIndex(int idx, bool animate = true, bool notify = false)
    {
        if (_items.Count == 0) return;
        idx = Math.Clamp(idx, 0, _items.Count - 1);
        SelectedIndex = idx;
        ApplyTextStyles();
        UpdateActivePillPosition(animate);
        if (notify) _items[idx].OnSelect();
    }

    private void ApplyTextStyles()
    {
        for (int i = 0; i < _items.Count; i++)
        {
            bool sel = i == SelectedIndex;
            _items[i].Text.Fg(sel ? "FgInverse" : "FgSecondary");
            _items[i].Text.FontWeight = sel ? FontWeights.SemiBold : FontWeights.Normal;
            if (sel) Motion.AnimateOpacity(_items[i].HoverBg, 0.0, Motion.FastMs);
        }
    }

    private void UpdateActivePillPosition(bool animate)
    {
        if (_items.Count == 0 || SelectedIndex < 0 || SelectedIndex >= _items.Count) return;
        double targetW = _items[SelectedIndex].Pill.ActualWidth;
        if (targetW <= 1) return;

        double targetX = 0;
        for (int i = 0; i < SelectedIndex; i++)
            targetX += _items[i].Pill.ActualWidth;

        if (!_pillInitialized || !animate || Motion.IsReduced)
        {
            _pillInitialized = true;
            _activePill.BeginAnimation(WidthProperty, null);
            _pillX.BeginAnimation(TranslateTransform.XProperty, null);
            _activePill.Width = targetW;
            _pillX.X = targetX;
            return;
        }

        Motion.AnimateProperty(_activePill, WidthProperty, targetW, Motion.NormalMs, MotionEase.Standard);
        Motion.AnimateProperty(_pillX, TranslateTransform.XProperty, targetX, Motion.NormalMs, MotionEase.Standard);
    }
}

internal sealed class AccentSwatchesControl : StackPanel
{
    private readonly List<(string Hex, Border Slot, Ellipse Dot, Ellipse Ring)> _swatches = [];

    public AccentSwatchesControl(string[] hexPalette, Func<(bool IsFixed, string FixedHex)> getState, Action<string> onPick)
    {
        Orientation = Orientation.Horizontal;

        foreach (var rawHex in hexPalette)
        {
            string hex = rawHex;
            var slot = new Border
            {
                Width = 30,
                Height = 30,
                Margin = new Thickness(0, 0, 4, 0),
                Background = Brushes.Transparent,
                Cursor = Cursors.Hand,
                ToolTip = hex
            };

            var (sc, _, _) = Motion.EnsureTransforms(slot);
            var grid = new Grid();

            var ring = new Ellipse
            {
                Width = 30,
                Height = 30,
                StrokeThickness = 1.5,
                Opacity = 0.0,
                IsHitTestVisible = false
            };
            ring.SetResourceReference(Shape.StrokeProperty, "FgPrimary");

            var dot = new Ellipse
            {
                Width = 22,
                Height = 22,
                Fill = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex)),
                StrokeThickness = 1
            };
            dot.SetResourceReference(Shape.StrokeProperty, "HairDefault");

            grid.Children.Add(ring);
            grid.Children.Add(dot);
            slot.Child = grid;

            slot.MouseEnter += (_, _) =>
            {
                Motion.AnimateProperty(sc, ScaleTransform.ScaleXProperty, 1.12, Motion.FastMs, MotionEase.Decelerate);
                Motion.AnimateProperty(sc, ScaleTransform.ScaleYProperty, 1.12, Motion.FastMs, MotionEase.Decelerate);
            };
            slot.MouseLeave += (_, _) =>
            {
                Motion.AnimateProperty(sc, ScaleTransform.ScaleXProperty, 1.0, Motion.FastMs, MotionEase.Standard);
                Motion.AnimateProperty(sc, ScaleTransform.ScaleYProperty, 1.0, Motion.FastMs, MotionEase.Standard);
            };
            slot.MouseLeftButtonUp += (_, e) =>
            {
                e.Handled = true;
                onPick(hex);
                SyncSelection(true, hex, animate: true);
            };

            _swatches.Add((hex, slot, dot, ring));
            Children.Add(slot);
        }

        var (isFixed, fixedHex) = getState();
        SyncSelection(isFixed, fixedHex, animate: false);
    }

    public void SyncSelection(bool isFixedMode, string fixedHex, bool animate = true)
    {
        double ms = animate ? Motion.NormalMs : 0.0;
        foreach (var (hex, _, _, ring) in _swatches)
        {
            bool active = isFixedMode && string.Equals(hex, fixedHex, StringComparison.OrdinalIgnoreCase);
            Motion.AnimateProperty(ring, OpacityProperty, active ? 1.0 : 0.0, ms, MotionEase.Standard);
        }
    }
}

internal static class SettingsControls
{
    public static SettingsCardEntry CreateAccordionCard(
        string id,
        string iconName,
        string title,
        string summary,
        bool initiallyOpen,
        Action<bool> onToggled)
    {
        var cardBorder = new Border
        {
            BorderThickness = new Thickness(1),
            Margin = new Thickness(0, 0, 0, 10),
            SnapsToDevicePixels = true
        }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusCard");

        var stack = new StackPanel();
        cardBorder.Child = stack;

        var headerBorder = new Border
        {
            Background = Brushes.Transparent,
            Cursor = Cursors.Hand,
            ClipToBounds = true
        }.Radius("RadiusCard");

        var headerHoverBg = new Border
        {
            Opacity = 0.0,
            IsHitTestVisible = false
        }.Bg("OverlayHover").Radius("RadiusCard");

        var headerGrid = new Grid();
        headerGrid.Children.Add(headerHoverBg);

        var hdrInner = new Grid { Margin = new Thickness(22, 16, 22, 16) };
        hdrInner.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        hdrInner.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        hdrInner.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var iconTile = new Border
        {
            Width = 36,
            Height = 36,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 16, 0)
        }.Bg("OverlaySelected").Radius("RadiusTile");

        var iconTintLayer = new Border
        {
            Opacity = initiallyOpen ? 1.0 : 0.0,
            IsHitTestVisible = false
        }.Bg("AccentTint12").Radius("RadiusTile");

        var icon = new SvgIcon
        {
            IconName = iconName,
            IconSize = 18,
            Width = 18,
            Height = 18,
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Center
        }.Tint(initiallyOpen ? "AccentBase" : "FgSecondary");

        var tileGrid = new Grid();
        tileGrid.Children.Add(iconTintLayer);
        tileGrid.Children.Add(icon);
        iconTile.Child = tileGrid;
        Grid.SetColumn(iconTile, 0);
        hdrInner.Children.Add(iconTile);

        string trTitle = I18n.Tr(title);
        string trSummary = I18n.Tr(summary);

        var textCol = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        textCol.Children.Add(new TextBlock
        {
            Text = trTitle,
            FontSize = 15,
            FontWeight = FontWeights.SemiBold
        }.Font("FontDisplay").Fg("FgPrimary"));
        textCol.Children.Add(new TextBlock
        {
            Text = trSummary,
            FontSize = 12,
            Margin = new Thickness(0, 2, 0, 0),
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgSecondary"));
        Grid.SetColumn(textCol, 1);
        hdrInner.Children.Add(textCol);

        var chevronRotate = new RotateTransform(initiallyOpen ? 180.0 : 0.0);
        var chevron = new SvgIcon
        {
            IconName = "chevron-down",
            IconSize = 16,
            Width = 16,
            Height = 16,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12, 0, 0, 0),
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = chevronRotate
        }.Tint(initiallyOpen ? "FgPrimary" : "FgTertiary");
        Grid.SetColumn(chevron, 2);
        hdrInner.Children.Add(chevron);

        headerGrid.Children.Add(hdrInner);
        headerBorder.Child = headerGrid;
        stack.Children.Add(headerBorder);

        headerBorder.MouseEnter += (_, _) => Motion.AnimateOpacity(headerHoverBg, 1.0, Motion.FastMs, MotionEase.Decelerate);
        headerBorder.MouseLeave += (_, _) => Motion.AnimateOpacity(headerHoverBg, 0.0, Motion.FastMs, MotionEase.Standard);

        var bodyPanel = new StackPanel
        {
            Opacity = initiallyOpen ? 1.0 : 0.0
        };
        var bodyClipHost = new Grid
        {
            ClipToBounds = true,
            Height = initiallyOpen ? double.NaN : 0.0
        };
        bodyClipHost.Children.Add(bodyPanel);

        var bodySeparator = new Border
        {
            BorderThickness = new Thickness(0, 1, 0, 0),
            Padding = new Thickness(24, 0, 24, 0),
            Visibility = initiallyOpen ? Visibility.Visible : Visibility.Collapsed,
            Child = bodyClipHost
        }.Border("HairSubtle");
        stack.Children.Add(bodySeparator);

        bool isOpen = initiallyOpen;
        int animGeneration = 0;

        void ApplyState(bool open, bool animate)
        {
            isOpen = open;
            int gen = ++animGeneration;

            icon.Tint(open ? "AccentBase" : "FgSecondary");
            chevron.Tint(open ? "FgPrimary" : "FgTertiary");

            bool useAnim = animate && !Motion.IsReduced && bodySeparator.IsLoaded;
            double dur = useAnim ? Motion.MediumMs : 0.0;

            Motion.AnimateProperty(iconTintLayer, UIElement.OpacityProperty, open ? 1.0 : 0.0, dur, MotionEase.Standard);
            Motion.AnimateProperty(chevronRotate, RotateTransform.AngleProperty, open ? 180.0 : 0.0, dur, MotionEase.Standard);

            if (!useAnim)
            {
                bodyClipHost.BeginAnimation(FrameworkElement.HeightProperty, null);
                bodyPanel.BeginAnimation(UIElement.OpacityProperty, null);
                bodyPanel.Opacity = open ? 1.0 : 0.0;
                bodyClipHost.Height = open ? double.NaN : 0.0;
                bodySeparator.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
                return;
            }

            if (open)
            {
                double startH = bodySeparator.Visibility == Visibility.Visible && !double.IsNaN(bodyClipHost.Height)
                    ? bodyClipHost.ActualHeight
                    : 0.0;
                bodySeparator.Visibility = Visibility.Visible;
                double w = Math.Max(200.0, bodyPanel.ActualWidth > 10 ? bodyPanel.ActualWidth : cardBorder.ActualWidth - 50.0);
                bodyPanel.Measure(new Size(w, double.PositiveInfinity));
                double targetH = Math.Max(0.0, bodyPanel.DesiredSize.Height);
                if (targetH <= 0.5)
                {
                    bodyClipHost.Height = double.NaN;
                    bodyPanel.Opacity = 1.0;
                    return;
                }

                bodyClipHost.Height = startH;
                Motion.AnimateProperty(bodyPanel, UIElement.OpacityProperty, 1.0, dur, MotionEase.Decelerate);
                Motion.AnimateProperty(bodyClipHost, FrameworkElement.HeightProperty, startH, targetH, dur, MotionEase.Standard, () =>
                {
                    if (gen != animGeneration || !isOpen) return;
                    bodyClipHost.BeginAnimation(FrameworkElement.HeightProperty, null);
                    bodyClipHost.Height = double.NaN;
                });
            }
            else
            {
                if (bodySeparator.Visibility != Visibility.Visible)
                {
                    bodyClipHost.Height = 0.0;
                    bodyPanel.Opacity = 0.0;
                    return;
                }
                double startH = bodyClipHost.ActualHeight > 0.5 ? bodyClipHost.ActualHeight : bodyPanel.ActualHeight;
                bodyClipHost.BeginAnimation(FrameworkElement.HeightProperty, null);
                bodyClipHost.Height = startH;
                Motion.AnimateProperty(bodyPanel, UIElement.OpacityProperty, 0.0, Math.Min(dur, 170.0), MotionEase.Accelerate);
                Motion.AnimateProperty(bodyClipHost, FrameworkElement.HeightProperty, startH, 0.0, dur, MotionEase.Standard, () =>
                {
                    if (gen != animGeneration || isOpen) return;
                    bodySeparator.Visibility = Visibility.Collapsed;
                    bodyClipHost.BeginAnimation(FrameworkElement.HeightProperty, null);
                    bodyClipHost.Height = 0.0;
                });
            }
        }

        headerBorder.MouseLeftButtonUp += (_, _) =>
        {
            ApplyState(!isOpen, true);
            onToggled(isOpen);
        };

        return new SettingsCardEntry
        {
            Id = id,
            CardBorder = cardBorder,
            BodyPanel = bodyPanel,
            BodyClipHost = bodyClipHost,
            BodySeparator = bodySeparator,
            IconTile = iconTile,
            Icon = icon,
            Chevron = chevron,
            HeaderSearchIndex = $"{title} {summary} {trTitle} {trSummary}".ToLowerInvariant(),
            ApplyOpenState = ApplyState
        };
    }

    public static void AddSubheader(SettingsCardEntry card, string title)
    {
        string trTitle = I18n.Tr(title);
        var tb = new TextBlock
        {
            Text = trTitle,
            FontSize = 12,
            FontWeight = FontWeights.SemiBold,
            Margin = new Thickness(0, 18, 0, 4)
        }.Font("FontDisplay").Fg("FgSecondary");
        var holder = new Border { Child = tb };
        card.BodyPanel.Children.Add(holder);
        card.Rows.Add(new SettingsRowEntry { Container = holder, SearchIndex = $"{title} {trTitle}".ToLowerInvariant() });
    }

    public static Border AddSettingRow(
        SettingsCardEntry card,
        string title,
        string description,
        UIElement? rightControl,
        bool hairlineBottom = true,
        TextBlock? descriptionBlock = null)
    {
        string trTitle = I18n.Tr(title);
        string trDesc = I18n.Tr(description);

        var rowGrid = new Grid { Margin = new Thickness(0, 14, 0, 14) };
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var left = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 28, 0) };
        left.Children.Add(new TextBlock
        {
            Text = trTitle,
            FontSize = 13.5,
            FontWeight = FontWeights.SemiBold,
            TextWrapping = TextWrapping.Wrap
        }.Font("FontDisplay").Fg("FgPrimary"));

        if (!string.IsNullOrEmpty(description) || descriptionBlock != null)
        {
            var descTb = descriptionBlock ?? new TextBlock();
            descTb.Text = trDesc;
            descTb.FontSize = 12;
            descTb.LineHeight = 17;
            descTb.TextWrapping = TextWrapping.Wrap;
            descTb.Margin = new Thickness(0, 3, 0, 0);
            descTb.Font("FontDisplay").Fg("FgSecondary");
            left.Children.Add(descTb);
        }
        Grid.SetColumn(left, 0);
        rowGrid.Children.Add(left);

        if (rightControl != null)
        {
            if (rightControl is FrameworkElement fe)
            {
                fe.VerticalAlignment = VerticalAlignment.Center;
                fe.HorizontalAlignment = HorizontalAlignment.Right;
            }
            Grid.SetColumn(rightControl, 1);
            rowGrid.Children.Add(rightControl);
        }

        var rowWrap = new Border
        {
            BorderThickness = hairlineBottom ? new Thickness(0, 0, 0, 1) : new Thickness(0),
            Child = rowGrid
        }.Border("HairSubtle");
        card.BodyPanel.Children.Add(rowWrap);
        card.Rows.Add(new SettingsRowEntry
        {
            Container = rowWrap,
            SearchIndex = $"{title} {description} {trTitle} {trDesc}".ToLowerInvariant()
        });
        return rowWrap;
    }

    public static void SetRowVisible(Border row, bool visible, bool animate = true)
    {
        if (!animate || Motion.IsReduced || !row.IsLoaded)
        {
            row.BeginAnimation(FrameworkElement.HeightProperty, null);
            row.BeginAnimation(UIElement.OpacityProperty, null);
            row.Height = double.NaN;
            row.Opacity = visible ? 1.0 : 0.0;
            row.Visibility = visible ? Visibility.Visible : Visibility.Collapsed;
            return;
        }

        if (visible)
        {
            if (row.Visibility == Visibility.Visible && row.Opacity > 0.99) return;
            row.ClipToBounds = true;
            row.Visibility = Visibility.Visible;
            double availW = row.Parent is FrameworkElement p && p.ActualWidth > 20 ? p.ActualWidth : 640.0;
            row.BeginAnimation(FrameworkElement.HeightProperty, null);
            row.Height = double.NaN;
            row.Measure(new Size(availW, double.PositiveInfinity));
            double targetH = row.DesiredSize.Height;
            if (targetH <= 0.5)
            {
                row.Opacity = 1.0;
                return;
            }
            row.Height = 0;
            row.Opacity = 0;
            Motion.AnimateProperty(row, UIElement.OpacityProperty, 1.0, Motion.MediumMs, MotionEase.Decelerate);
            Motion.AnimateProperty(row, FrameworkElement.HeightProperty, 0.0, targetH, Motion.MediumMs, MotionEase.Standard, () =>
            {
                row.BeginAnimation(FrameworkElement.HeightProperty, null);
                row.Height = double.NaN;
                row.ClipToBounds = false;
            });
        }
        else
        {
            if (row.Visibility != Visibility.Visible) return;
            row.ClipToBounds = true;
            double startH = row.ActualHeight > 0.5 ? row.ActualHeight : 64.0;
            row.Height = startH;
            Motion.AnimateProperty(row, UIElement.OpacityProperty, 0.0, 150.0, MotionEase.Accelerate);
            Motion.AnimateProperty(row, FrameworkElement.HeightProperty, startH, 0.0, Motion.NormalMs, MotionEase.Standard, () =>
            {
                row.Visibility = Visibility.Collapsed;
                row.BeginAnimation(FrameworkElement.HeightProperty, null);
                row.Height = double.NaN;
                row.ClipToBounds = false;
            });
        }
    }

    public static AnimatedToggleSwitch CreateToggleSwitch(bool initial, Action<bool> onChanged) =>
        new(initial, onChanged);

    public static AnimatedSegmentedControl CreateSegmentedControl(IReadOnlyList<(string Label, Action OnSelect)> options, int initialIndex) =>
        new(options, initialIndex);

    public static AccentSwatchesControl CreateAccentSwatches(
        string[] hexPalette,
        Func<(bool IsFixed, string FixedHex)> getState,
        Action<string> onPick) =>
        new(hexPalette, getState, onPick);

    public static Border CreateTextField(string initial, string placeholder, Action<string> onChanged, double width = 240)
    {
        var wrap = new Border
        {
            Width = width,
            Height = 36,
            BorderThickness = new Thickness(1),
            Padding = new Thickness(10, 0, 10, 0)
        }.Bg("BgSunken").Border("HairControl").Radius("RadiusTile");

        var g = new Grid();
        var ph = new TextBlock
        {
            Text = I18n.Tr(placeholder),
            FontSize = 12.5,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
            Visibility = string.IsNullOrEmpty(initial) ? Visibility.Visible : Visibility.Collapsed
        }.Font("FontDisplay").Fg("FgTertiary");

        var tb = new TextBox
        {
            Text = initial,
            FontSize = 12.5,
            Background = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            VerticalAlignment = VerticalAlignment.Center,
            VerticalContentAlignment = VerticalAlignment.Center
        }.Font("FontDisplay").Fg("FgPrimary").Caret("AccentBase");

        tb.TextChanged += (_, _) =>
        {
            ph.Visibility = string.IsNullOrEmpty(tb.Text) ? Visibility.Visible : Visibility.Collapsed;
            onChanged(tb.Text);
        };
        tb.GotKeyboardFocus += (_, _) => wrap.Border("AccentBase");
        tb.LostKeyboardFocus += (_, _) => wrap.Border("HairControl");
        g.Children.Add(ph);
        g.Children.Add(tb);
        wrap.Child = g;
        return wrap;
    }

    public static (Border Container, TextBox Input) CreateSearchPill(string placeholder)
    {
        var wrap = new Border
        {
            Width = 270,
            Height = 36,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(18),
            Padding = new Thickness(14, 0, 14, 0),
            VerticalAlignment = VerticalAlignment.Center
        }.Bg("BgRaised").Border("HairControl");

        var g = new Grid();
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var ic = new SvgIcon
        {
            IconName = "search",
            IconSize = 14,
            Width = 14,
            Height = 14,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 8, 0)
        }.Tint("FgTertiary");
        Grid.SetColumn(ic, 0);
        g.Children.Add(ic);

        var inner = new Grid();
        var ph = new TextBlock
        {
            Text = I18n.Tr(placeholder),
            FontSize = 12.5,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false
        }.Font("FontDisplay").Fg("FgTertiary");

        var tb = new TextBox
        {
            FontSize = 12.5,
            Background = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            VerticalAlignment = VerticalAlignment.Center,
            VerticalContentAlignment = VerticalAlignment.Center
        }.Font("FontDisplay").Fg("FgPrimary").Caret("AccentBase");

        tb.TextChanged += (_, _) => ph.Visibility = string.IsNullOrEmpty(tb.Text) ? Visibility.Visible : Visibility.Collapsed;
        tb.GotKeyboardFocus += (_, _) => wrap.Border("AccentBase");
        tb.LostKeyboardFocus += (_, _) => wrap.Border("HairControl");
        inner.Children.Add(ph);
        inner.Children.Add(tb);
        Grid.SetColumn(inner, 1);
        g.Children.Add(inner);

        wrap.Child = g;
        return (wrap, tb);
    }

    public static Button CreateCtaButton(string label, string? iconName, bool primary, Action onClick)
    {
        var sp = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        if (!string.IsNullOrEmpty(iconName))
        {
            sp.Children.Add(new SvgIcon
            {
                IconName = iconName,
                IconSize = 15,
                Width = 15,
                Height = 15,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 7, 0)
            }.Tint(primary ? "AccentOnAccent" : "FgPrimary"));
        }
        sp.Children.Add(new TextBlock
        {
            Text = I18n.Tr(label),
            VerticalAlignment = VerticalAlignment.Center,
            FontSize = 12.5,
            FontWeight = FontWeights.SemiBold
        }.Font("FontDisplay"));

        var btn = new Button
        {
            Height = 36,
            Padding = new Thickness(16, 0, 18, 0),
            Content = sp
        };
        btn.SetResourceReference(FrameworkElement.StyleProperty, primary ? "PillPrimaryButton" : "PillSecondaryButton");
        btn.Click += (_, _) => onClick();
        return btn;
    }
}
