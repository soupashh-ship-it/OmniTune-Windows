using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using OmniTune.App.Controls;

namespace OmniTune.App.Views;

internal sealed class SettingsRowEntry
{
    public Border Container { get; init; } = null!;
    public string SearchIndex { get; set; } = "";
}

internal sealed class SettingsCardEntry
{
    public string Id { get; init; } = "";
    public Border CardBorder { get; init; } = null!;
    public StackPanel BodyPanel { get; init; } = null!;
    public Border BodySeparator { get; init; } = null!;
    public Border IconTile { get; init; } = null!;
    public SvgIcon Icon { get; init; } = null!;
    public SvgIcon Chevron { get; init; } = null!;
    public string HeaderSearchIndex { get; init; } = "";
    public List<SettingsRowEntry> Rows { get; } = [];
    public Action<bool> ApplyOpenState { get; init; } = _ => { };
}

internal static class SettingsControls
{
    private static Brush ResBrush(string key) => (Brush)Application.Current.Resources[key];
    private static Style ResStyle(string key) => (Style)Application.Current.Resources[key];
    private static FontFamily ResFont(string key) => (FontFamily)Application.Current.Resources[key];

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
            Background = ResBrush("BgRaised"),
            BorderBrush = ResBrush("HairSubtle"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(10),
            Margin = new Thickness(0, 0, 0, 10),
            SnapsToDevicePixels = true
        };

        var stack = new StackPanel();
        cardBorder.Child = stack;

        var headerBorder = new Border
        {
            Background = Brushes.Transparent,
            Padding = new Thickness(22, 16, 22, 16),
            Cursor = Cursors.Hand,
            CornerRadius = new CornerRadius(9)
        };
        headerBorder.MouseEnter += (_, _) => headerBorder.Background = ResBrush("OverlayHover");
        headerBorder.MouseLeave += (_, _) => headerBorder.Background = Brushes.Transparent;

        var hdrGrid = new Grid();
        hdrGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        hdrGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        hdrGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var iconTile = new Border
        {
            Width = 36,
            Height = 36,
            CornerRadius = new CornerRadius(8),
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 16, 0)
        };
        var icon = new SvgIcon { IconName = iconName, IconSize = 18, Width = 18, Height = 18, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        iconTile.Child = icon;
        Grid.SetColumn(iconTile, 0);
        hdrGrid.Children.Add(iconTile);

        var textCol = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        textCol.Children.Add(new TextBlock
        {
            Text = title,
            FontFamily = ResFont("FontDisplay"),
            FontSize = 15,
            FontWeight = FontWeights.SemiBold,
            Foreground = ResBrush("FgPrimary")
        });
        textCol.Children.Add(new TextBlock
        {
            Text = summary,
            FontSize = 12,
            Foreground = ResBrush("FgSecondary"),
            Margin = new Thickness(0, 2, 0, 0),
            TextTrimming = TextTrimming.CharacterEllipsis
        });
        Grid.SetColumn(textCol, 1);
        hdrGrid.Children.Add(textCol);

        var chevron = new SvgIcon
        {
            IconName = "chevron-down",
            IconSize = 16,
            Width = 16,
            Height = 16,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12, 0, 0, 0)
        };
        Grid.SetColumn(chevron, 2);
        hdrGrid.Children.Add(chevron);

        headerBorder.Child = hdrGrid;
        stack.Children.Add(headerBorder);

        var bodySeparator = new Border
        {
            BorderBrush = ResBrush("HairSubtle"),
            BorderThickness = new Thickness(0, 1, 0, 0),
            Padding = new Thickness(24, 0, 24, 0),
            Visibility = initiallyOpen ? Visibility.Visible : Visibility.Collapsed
        };
        var bodyPanel = new StackPanel();
        bodySeparator.Child = bodyPanel;
        stack.Children.Add(bodySeparator);

        bool isOpen = initiallyOpen;

        void ApplyState(bool open)
        {
            isOpen = open;
            bodySeparator.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
            iconTile.SetResourceReference(Border.BackgroundProperty, open ? "AccentTint12" : "OverlaySelected");
            icon.Tint = open ? ResBrush("AccentBase") : ResBrush("FgSecondary");
            chevron.IconName = open ? "chevron-up" : "chevron-down";
            chevron.Tint = open ? ResBrush("FgPrimary") : ResBrush("FgTertiary");
        }

        ApplyState(initiallyOpen);
        headerBorder.MouseLeftButtonUp += (_, _) =>
        {
            ApplyState(!isOpen);
            onToggled(isOpen);
        };

        return new SettingsCardEntry
        {
            Id = id,
            CardBorder = cardBorder,
            BodyPanel = bodyPanel,
            BodySeparator = bodySeparator,
            IconTile = iconTile,
            Icon = icon,
            Chevron = chevron,
            HeaderSearchIndex = $"{title} {summary}".ToLowerInvariant(),
            ApplyOpenState = ApplyState
        };
    }

    public static void AddSubheader(SettingsCardEntry card, string title)
    {
        var tb = new TextBlock
        {
            Text = title,
            FontSize = 12,
            FontWeight = FontWeights.SemiBold,
            Foreground = ResBrush("FgSecondary"),
            Margin = new Thickness(0, 18, 0, 4)
        };
        var holder = new Border { Child = tb };
        card.BodyPanel.Children.Add(holder);
        card.Rows.Add(new SettingsRowEntry { Container = holder, SearchIndex = title.ToLowerInvariant() });
    }

    public static Border AddSettingRow(
        SettingsCardEntry card,
        string title,
        string description,
        UIElement? rightControl,
        bool hairlineBottom = true)
    {
        var rowGrid = new Grid { Margin = new Thickness(0, 14, 0, 14) };
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var left = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 28, 0) };
        left.Children.Add(new TextBlock
        {
            Text = title,
            FontSize = 13.5,
            FontWeight = FontWeights.SemiBold,
            Foreground = ResBrush("FgPrimary"),
            TextWrapping = TextWrapping.Wrap
        });
        if (!string.IsNullOrEmpty(description))
        {
            left.Children.Add(new TextBlock
            {
                Text = description,
                FontSize = 12,
                LineHeight = 17,
                Foreground = ResBrush("FgSecondary"),
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 3, 0, 0)
            });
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
            BorderBrush = ResBrush("HairSubtle"),
            BorderThickness = hairlineBottom ? new Thickness(0, 0, 0, 1) : new Thickness(0),
            Child = rowGrid
        };
        card.BodyPanel.Children.Add(rowWrap);
        card.Rows.Add(new SettingsRowEntry
        {
            Container = rowWrap,
            SearchIndex = $"{title} {description}".ToLowerInvariant()
        });
        return rowWrap;
    }

    public static Border CreateToggleSwitch(bool initial, Action<bool> onChanged)
    {
        bool state = initial;
        var track = new Border
        {
            Width = 42,
            Height = 22,
            CornerRadius = new CornerRadius(11),
            Cursor = Cursors.Hand,
            BorderThickness = new Thickness(1)
        };
        var knob = new Border
        {
            Width = 16,
            Height = 16,
            CornerRadius = new CornerRadius(8),
            VerticalAlignment = VerticalAlignment.Center
        };
        track.Child = knob;

        void Paint()
        {
            if (state)
            {
                track.SetResourceReference(Border.BackgroundProperty, "AccentBase");
                track.SetResourceReference(Border.BorderBrushProperty, "AccentBase");
                knob.SetResourceReference(Border.BackgroundProperty, "AccentOnAccent");
                knob.HorizontalAlignment = HorizontalAlignment.Right;
                knob.Margin = new Thickness(0, 0, 2, 0);
            }
            else
            {
                track.SetResourceReference(Border.BackgroundProperty, "BgElevated");
                track.SetResourceReference(Border.BorderBrushProperty, "HairControl");
                knob.SetResourceReference(Border.BackgroundProperty, "FgSecondary");
                knob.HorizontalAlignment = HorizontalAlignment.Left;
                knob.Margin = new Thickness(2, 0, 0, 0);
            }
        }

        Paint();
        track.MouseLeftButtonUp += (_, e) =>
        {
            e.Handled = true;
            state = !state;
            Paint();
            onChanged(state);
        };
        return track;
    }

    public static Border CreateSegmentedControl(IReadOnlyList<(string Label, Action OnSelect)> options, int initialIndex)
    {
        int active = Math.Clamp(initialIndex, 0, Math.Max(0, options.Count - 1));
        var shell = new Border
        {
            Background = ResBrush("BgSunken"),
            BorderBrush = ResBrush("HairControl"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(17),
            Padding = new Thickness(3)
        };
        var row = new StackPanel { Orientation = Orientation.Horizontal };
        shell.Child = row;

        var items = new List<(Border Pill, TextBlock Text)>();
        void Paint()
        {
            for (int i = 0; i < items.Count; i++)
            {
                bool sel = i == active;
                if (sel) items[i].Pill.SetResourceReference(Border.BackgroundProperty, "FgPrimary");
                else items[i].Pill.Background = Brushes.Transparent;
                items[i].Text.SetResourceReference(TextBlock.ForegroundProperty, sel ? "FgInverse" : "FgSecondary");
                items[i].Text.FontWeight = sel ? FontWeights.SemiBold : FontWeights.Normal;
            }
        }

        for (int i = 0; i < options.Count; i++)
        {
            int idx = i;
            var lbl = new TextBlock
            {
                Text = options[i].Label,
                FontSize = 12,
                VerticalAlignment = VerticalAlignment.Center
            };
            var pill = new Border
            {
                CornerRadius = new CornerRadius(14),
                Padding = new Thickness(12, 5, 12, 5),
                Cursor = Cursors.Hand,
                Child = lbl
            };
            pill.MouseEnter += (_, _) => { if (active != idx) lbl.SetResourceReference(TextBlock.ForegroundProperty, "FgPrimary"); };
            pill.MouseLeave += (_, _) => { if (active != idx) lbl.SetResourceReference(TextBlock.ForegroundProperty, "FgSecondary"); };
            pill.MouseLeftButtonUp += (_, e) =>
            {
                e.Handled = true;
                if (active == idx) return;
                active = idx;
                Paint();
                options[idx].OnSelect();
            };
            items.Add((pill, lbl));
            row.Children.Add(pill);
        }

        Paint();
        return shell;
    }

    public static Border CreateTextField(string initial, string placeholder, Action<string> onChanged, double width = 240)
    {
        var wrap = new Border
        {
            Width = width,
            Height = 36,
            Background = ResBrush("BgSunken"),
            BorderBrush = ResBrush("HairControl"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(6),
            Padding = new Thickness(10, 0, 10, 0)
        };
        var g = new Grid();
        var ph = new TextBlock
        {
            Text = placeholder,
            FontSize = 12.5,
            Foreground = ResBrush("FgTertiary"),
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
            Visibility = string.IsNullOrEmpty(initial) ? Visibility.Visible : Visibility.Collapsed
        };
        var tb = new TextBox
        {
            Text = initial,
            FontSize = 12.5,
            Foreground = ResBrush("FgPrimary"),
            CaretBrush = ResBrush("FgPrimary"),
            Background = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            VerticalAlignment = VerticalAlignment.Center,
            VerticalContentAlignment = VerticalAlignment.Center
        };
        tb.TextChanged += (_, _) =>
        {
            ph.Visibility = string.IsNullOrEmpty(tb.Text) ? Visibility.Visible : Visibility.Collapsed;
            onChanged(tb.Text);
        };
        tb.GotKeyboardFocus += (_, _) => wrap.SetResourceReference(Border.BorderBrushProperty, "HairStrong");
        tb.LostKeyboardFocus += (_, _) => wrap.SetResourceReference(Border.BorderBrushProperty, "HairControl");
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
            Background = ResBrush("BgRaised"),
            BorderBrush = ResBrush("HairControl"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(18),
            Padding = new Thickness(14, 0, 14, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        var g = new Grid();
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var ic = new SvgIcon
        {
            IconName = "search",
            IconSize = 14,
            Width = 14,
            Height = 14,
            Tint = ResBrush("FgTertiary"),
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 8, 0)
        };
        Grid.SetColumn(ic, 0);
        g.Children.Add(ic);

        var inner = new Grid();
        var ph = new TextBlock
        {
            Text = placeholder,
            FontSize = 12.5,
            Foreground = ResBrush("FgTertiary"),
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false
        };
        var tb = new TextBox
        {
            FontSize = 12.5,
            Foreground = ResBrush("FgPrimary"),
            CaretBrush = ResBrush("FgPrimary"),
            Background = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            VerticalAlignment = VerticalAlignment.Center,
            VerticalContentAlignment = VerticalAlignment.Center
        };
        tb.TextChanged += (_, _) => ph.Visibility = string.IsNullOrEmpty(tb.Text) ? Visibility.Visible : Visibility.Collapsed;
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
                Tint = ResBrush(primary ? "AccentOnAccent" : "FgPrimary"),
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 7, 0)
            });
        }
        sp.Children.Add(new TextBlock { Text = label, VerticalAlignment = VerticalAlignment.Center, FontSize = 12.5, FontWeight = FontWeights.SemiBold });

        var btn = new Button
        {
            Style = ResStyle(primary ? "PillPrimaryButton" : "PillSecondaryButton"),
            Height = 36,
            Padding = new Thickness(16, 0, 18, 0),
            Content = sp
        };
        btn.Click += (_, _) => onClick();
        return btn;
    }
}
