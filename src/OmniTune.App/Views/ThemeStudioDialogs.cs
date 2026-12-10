using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using OmniTune.App.Controls;
using OmniTune.App.Theme;
using OmniTune.Core;
using OmniTune.Core.Storage;
using OmniTune.Core.Theme;

namespace OmniTune.App.Views;

/// <summary>
/// ThemeStudio & ThemeStore UI: mini-mock gallery tiles, interactive SV/Hue ColorPicker,
/// 5-key custom ThemeEditor with live WCAG readability enforcement, JSON import/export,
/// and searchable live-rendered FontBrowser.
/// </summary>
public static class ThemeStudioDialogs
{
    public static UIElement BuildThemeGallery(Action onChanged)
    {
        var tm = ThemeManager.Instance;
        var s = AppSettings.Current;
        var root = new StackPanel();

        var bar = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 10) };
        var createBtn = new Button { Content = "+ " + I18n.Tr("Create Custom Theme"), Height = 28, Margin = new Thickness(0, 0, 8, 0) };
        createBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        createBtn.Click += (_, _) => ShowThemeEditorDialog(Application.Current.MainWindow, tm.CurrentPalette, createCopy: true, onChanged);

        var importBtn = new Button { Content = I18n.Tr("Import Theme JSON..."), Height = 28 };
        importBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        importBtn.Click += (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "OmniTune/ShadeTube Theme|*.json" };
            if (dlg.ShowDialog() != true) return;
            var imported = ThemeLoader.ImportThemeFile(dlg.FileName, AppPaths.AssetsDir, AppPaths.ThemesDir, out var err);
            if (imported == null)
            {
                AppController.Current.Toast(err, isError: true);
                return;
            }
            tm.ReloadThemes();
            if (imported.IsLight) s.ThemeLight = imported.Id; else s.ThemeDark = imported.Id;
            s.Theme = imported.IsLight ? OmniTune.Core.ThemeMode.Light : OmniTune.Core.ThemeMode.Dark;
            s.MarkDirty();
            tm.ApplyCurrentSettings(animateAccent: true);
            onChanged();
        };
        bar.Children.Add(createBtn);
        bar.Children.Add(importBtn);
        root.Children.Add(bar);

        void AddGroup(string label, IEnumerable<ThemePalette> themes)
        {
            var items = themes.ToList();
            if (items.Count == 0) return;
            root.Children.Add(UiFactory.MonoLabel(label).ApplyMargin(0, 6, 0, 6));
            var wrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 8) };
            foreach (var tp in items)
                wrap.Children.Add(CreateMiniMockTile(tp, onChanged));
            root.Children.Add(wrap);
        }

        AddGroup("DARK THEMES", tm.AllThemes.Where(t => !t.IsLight));
        AddGroup("LIGHT THEMES", tm.AllThemes.Where(t => t.IsLight));
        return root;
    }

    private static Border CreateMiniMockTile(ThemePalette tp, Action onChanged)
    {
        var tm = ThemeManager.Instance;
        var s = AppSettings.Current;
        bool isActive = tm.CurrentPalette.Id == tp.Id;
        bool isSlotSelected = tp.IsLight ? s.ThemeLight == tp.Id : s.ThemeDark == tp.Id;

        var bg = ToColor(tp.BgBase);
        var sf = ToColor(tp.BgRaised);
        var tx = ToColor(tp.FgPrimary);
        var tx2 = ToColor(tp.FgSecondary);
        var acc = ToColor(tp.DefaultAccent);
        var hair = ToColor(tp.HairStrong);

        var card = new Border
        {
            Width = 148,
            Margin = new Thickness(0, 0, 10, 10),
            Padding = new Thickness(6),
            BorderThickness = new Thickness(isActive ? 2 : 1),
            Cursor = Cursors.Hand
        }.Bg("BgSunken").Radius("RadiusSurface");
        card.BorderBrush = isActive
            ? (Brush)Application.Current.Resources["AccentBase"]
            : new SolidColorBrush(Color.FromArgb(isSlotSelected ? (byte)160 : (byte)55, hair.R, hair.G, hair.B));

        var stack = new StackPanel();
        // 134x72 live mini-mock artwork window
        var mock = new Border
        {
            Height = 72,
            CornerRadius = new CornerRadius(4),
            Background = new SolidColorBrush(bg),
            BorderBrush = new SolidColorBrush(hair),
            BorderThickness = new Thickness(1),
            ClipToBounds = true
        };
        var mg = new Grid();
        mg.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        mg.RowDefinitions.Add(new RowDefinition { Height = new GridLength(14) });
        mg.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(32) });
        mg.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        // Mini sidebar
        var side = new Border { Background = new SolidColorBrush(sf), Padding = new Thickness(5, 7, 5, 5) };
        var sideStack = new StackPanel();
        sideStack.Children.Add(new Border { Height = 4, Width = 18, CornerRadius = new CornerRadius(2), Background = new SolidColorBrush(acc), Margin = new Thickness(0, 0, 0, 5), HorizontalAlignment = HorizontalAlignment.Left });
        sideStack.Children.Add(new Border { Height = 3, Width = 14, CornerRadius = new CornerRadius(1.5), Background = new SolidColorBrush(tx2), Margin = new Thickness(0, 0, 0, 4), HorizontalAlignment = HorizontalAlignment.Left });
        sideStack.Children.Add(new Border { Height = 3, Width = 16, CornerRadius = new CornerRadius(1.5), Background = new SolidColorBrush(tx2), HorizontalAlignment = HorizontalAlignment.Left });
        side.Child = sideStack;
        Grid.SetRow(side, 0);
        Grid.SetColumn(side, 0);
        mg.Children.Add(side);

        // Mini main content + cover card + play circle
        var main = new Grid { Margin = new Thickness(6) };
        var coverMock = new Border
        {
            Width = 26, Height = 26, CornerRadius = new CornerRadius(3),
            Background = new SolidColorBrush(sf), BorderBrush = new SolidColorBrush(hair), BorderThickness = new Thickness(1),
            HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top
        };
        var playCircle = new Border
        {
            Width = 14, Height = 14, CornerRadius = new CornerRadius(7),
            Background = new SolidColorBrush(acc),
            HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Bottom
        };
        main.Children.Add(coverMock);
        main.Children.Add(new Border { Width = 38, Height = 4, CornerRadius = new CornerRadius(2), Background = new SolidColorBrush(tx), HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(0, 0, 0, 8) });
        main.Children.Add(new Border { Width = 26, Height = 3, CornerRadius = new CornerRadius(1.5), Background = new SolidColorBrush(tx2), HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(0, 0, 0, 2) });
        main.Children.Add(playCircle);
        Grid.SetRow(main, 0);
        Grid.SetColumn(main, 1);
        mg.Children.Add(main);

        // Bottom mini player bar w/ accent progress line
        var barBorder = new Border { Background = new SolidColorBrush(sf), BorderBrush = new SolidColorBrush(hair), BorderThickness = new Thickness(0, 1, 0, 0) };
        var progLine = new Border { Height = 2, Width = 64, Background = new SolidColorBrush(acc), HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top };
        barBorder.Child = progLine;
        Grid.SetRow(barBorder, 1);
        Grid.SetColumnSpan(barBorder, 2);
        mg.Children.Add(barBorder);

        mock.Child = mg;
        stack.Children.Add(mock);

        var foot = new DockPanel { Margin = new Thickness(2, 6, 2, 0) };
        if (isSlotSelected)
        {
            var dot = new Border { Width = 6, Height = 6, CornerRadius = new CornerRadius(3), Margin = new Thickness(0, 0, 5, 0), VerticalAlignment = VerticalAlignment.Center }.Bg("AccentBase");
            DockPanel.SetDock(dot, Dock.Left);
            foot.Children.Add(dot);
        }
        foot.Children.Add(new TextBlock { Text = tp.Name, FontSize = 11.5, FontWeight = isActive ? FontWeights.Bold : FontWeights.Medium, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
        stack.Children.Add(foot);
        card.Child = stack;

        card.MouseLeftButtonUp += (_, _) =>
        {
            s.Theme = tp.IsLight ? OmniTune.Core.ThemeMode.Light : OmniTune.Core.ThemeMode.Dark;
            if (tp.IsLight) s.ThemeLight = tp.Id; else s.ThemeDark = tp.Id;
            s.MarkDirty();
            tm.ApplyCurrentSettings(animateAccent: true);
            onChanged();
        };

        var cm = new ContextMenu();
        var useItem = new MenuItem { Header = I18n.Tr("Use theme") };
        useItem.Click += (_, _) =>
        {
            s.Theme = tp.IsLight ? OmniTune.Core.ThemeMode.Light : OmniTune.Core.ThemeMode.Dark;
            if (tp.IsLight) s.ThemeLight = tp.Id; else s.ThemeDark = tp.Id;
            s.MarkDirty();
            tm.ApplyCurrentSettings(true);
            onChanged();
        };
        cm.Items.Add(useItem);
        if (tp.IsUserCreated)
        {
            var editItem = new MenuItem { Header = I18n.Tr("Edit...") };
            editItem.Click += (_, _) => ShowThemeEditorDialog(Application.Current.MainWindow, tp, createCopy: false, onChanged);
            cm.Items.Add(editItem);
        }
        var copyEditItem = new MenuItem { Header = I18n.Tr("Copy and edit...") };
        copyEditItem.Click += (_, _) => ShowThemeEditorDialog(Application.Current.MainWindow, tp, createCopy: true, onChanged);
        cm.Items.Add(copyEditItem);

        var expItem = new MenuItem { Header = I18n.Tr("Export JSON...") };
        expItem.Click += (_, _) =>
        {
            var dlg = new SaveFileDialog { Filter = "Theme JSON|*.json", FileName = ThemeLoader.Slug(tp.Name) + ".json" };
            if (dlg.ShowDialog() == true)
            {
                File.WriteAllText(dlg.FileName, ThemeLoader.ToThemeJson(tp));
                AppController.Current.Toast("Exported theme JSON");
            }
        };
        cm.Items.Add(expItem);
        if (tp.IsUserCreated)
        {
            cm.Items.Add(new Separator());
            var delItem = new MenuItem { Header = I18n.Tr("Delete") };
            delItem.Click += (_, _) =>
            {
                if (ThemeLoader.DeleteUserTheme(AppPaths.ThemesDir, tp))
                {
                    tm.ReloadThemes();
                    tm.ApplyCurrentSettings(true);
                    onChanged();
                }
            };
            cm.Items.Add(delItem);
        }
        card.ContextMenu = cm;
        return card;
    }

    public static void ShowThemeEditorDialog(Window? owner, ThemePalette source, bool createCopy, Action onSaved)
    {
        var tm = ThemeManager.Instance;
        var keys = ThemeLoader.KeysFromPalette(source);
        bool isLight = source.IsLight;
        string name = createCopy ? $"{source.Name} (Custom)" : source.Name;

        var win = new Window
        {
            Title = createCopy ? I18n.Tr("Create Custom Theme") : I18n.Tr("Edit Theme"),
            Width = 700,
            Height = 520,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new DockPanel { Margin = new Thickness(24) };

        var head = new StackPanel { Margin = new Thickness(0, 0, 0, 14) };
        head.Children.Add(UiFactory.MonoLabel("5-COLOR THEME STUDIO"));
        var nameBox = new TextBox { Text = name, Margin = new Thickness(0, 6, 0, 10), Padding = new Thickness(8, 6, 8, 6) };
        head.Children.Add(nameBox);

        var readabilityPill = new Border { Padding = new Thickness(10, 4, 10, 4), Margin = new Thickness(0, 0, 0, 10) }.Radius("RadiusBadge");
        var readabilityTxt = new TextBlock { FontSize = 11.5, FontWeight = FontWeights.SemiBold }.Font("FontMono");
        readabilityPill.Child = readabilityTxt;

        var saveBtn = new Button { Content = I18n.Tr("Save Theme") };
        saveBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");

        var keyDefs = new (string Key, string Label, string Desc)[]
        {
            ("background", "Background", "Primary canvas backdrop"),
            ("surface", "Surface", "Cards, sidebar, and raised chrome"),
            ("text", "Text", "Primary typography and active foreground"),
            ("outline", "Outline", "Hairlines and focus borders"),
            ("accent", "Accent", "Signature play buttons and active states")
        };

        var swatchesByKey = new Dictionary<string, (Border Swatch, TextBlock Hex)>();

        ThemePalette CurrentDraft() => ThemeLoader.DerivePalette(
            keys, isLight, source,
            createCopy ? "" : source.Id,
            string.IsNullOrWhiteSpace(nameBox.Text) ? "Custom Theme" : nameBox.Text.Trim());

        void RefreshPreview()
        {
            var draft = CurrentDraft();
            bool readable = ThemeLoader.IsReadable(draft, out var reason);
            readabilityTxt.Text = readable ? $"WCAG OK · {reason}" : $"BLOCKED · {reason}";
            readabilityTxt.Fg(readable ? "AccentBase" : "StatusError");
            readabilityPill.Bg(readable ? "AccentTint12" : "BgRaised");
            saveBtn.IsEnabled = readable;

            foreach (var kd in keyDefs)
            {
                var c = keys.Get(kd.Key);
                if (swatchesByKey.TryGetValue(kd.Key, out var ui))
                {
                    ui.Swatch.Background = new SolidColorBrush(ToColor(c));
                    ui.Hex.Text = c.ToHex();
                }
            }
            tm.StartPreview(draft, animateAccent: false);
        }

        var baseRow = new StackPanel { Orientation = Orientation.Horizontal };
        var baseSeg = SettingsControls.CreateSegmentedControl(
        [
            ("Dark base", () => { isLight = false; RefreshPreview(); }),
            ("Light base", () => { isLight = true; RefreshPreview(); })
        ], isLight ? 1 : 0);
        baseRow.Children.Add(baseSeg);
        head.Children.Add(baseRow);
        DockPanel.SetDock(head, Dock.Top);
        root.Children.Add(head);

        var footer = new DockPanel { Margin = new Thickness(0, 14, 0, 0) };
        var cancelBtn = new Button { Content = I18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        cancelBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        cancelBtn.Click += (_, _) => win.Close();
        var btnsRight = new StackPanel { Orientation = Orientation.Horizontal };
        btnsRight.Children.Add(cancelBtn);
        btnsRight.Children.Add(saveBtn);
        DockPanel.SetDock(btnsRight, Dock.Right);
        footer.Children.Add(btnsRight);
        footer.Children.Add(readabilityPill);
        DockPanel.SetDock(footer, Dock.Bottom);
        root.Children.Add(footer);

        var keysList = new StackPanel();

        foreach (var (k, label, desc) in keyDefs)
        {
            var kCopy = k;
            var row = new Border
            {
                Padding = new Thickness(14, 10, 14, 10),
                Margin = new Thickness(0, 0, 0, 8),
                BorderThickness = new Thickness(1),
                Cursor = Cursors.Hand
            }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface");

            var dp = new DockPanel();
            var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
            var hexLbl = new TextBlock { FontSize = 12, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) }.Font("FontMono").Fg("FgSecondary");
            var sw = new Border { Width = 34, Height = 24, CornerRadius = new CornerRadius(4), BorderThickness = new Thickness(1) }.Border("HairControl");
            right.Children.Add(hexLbl);
            right.Children.Add(sw);
            DockPanel.SetDock(right, Dock.Right);
            dp.Children.Add(right);

            var left = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            left.Children.Add(new TextBlock { Text = I18n.Tr(label), FontSize = 14, FontWeight = FontWeights.SemiBold }.Font("FontDisplay").Fg("FgPrimary"));
            left.Children.Add(new TextBlock { Text = I18n.Tr(desc), FontSize = 12 }.Font("FontDisplay").Fg("FgSecondary"));
            dp.Children.Add(left);
            row.Child = dp;
            swatchesByKey[k] = (sw, hexLbl);

            row.MouseLeftButtonUp += (_, _) =>
            {
                ShowColorPickerDialog(
                    win,
                    $"{label} Color",
                    keys.Get(kCopy),
                    kCopy is "text" or "accent" ? keys.Background : null,
                    picked => { keys.Set(kCopy, picked); RefreshPreview(); });
            };
            keysList.Children.Add(row);
        }

        root.Children.Add(new ScrollViewer { Content = keysList, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });

        bool committed = false;
        saveBtn.Click += (_, _) =>
        {
            var saved = ThemeLoader.SaveUserTheme(AppPaths.ThemesDir, CurrentDraft(), out var err);
            if (saved == null)
            {
                AppController.Current.Toast(err, isError: true);
                return;
            }
            committed = true;
            tm.EndPreview(false);
            tm.ReloadThemes();
            var st = AppSettings.Current;
            st.Theme = saved.IsLight ? OmniTune.Core.ThemeMode.Light : OmniTune.Core.ThemeMode.Dark;
            if (saved.IsLight) st.ThemeLight = saved.Id; else st.ThemeDark = saved.Id;
            st.MarkDirty();
            tm.ApplyCurrentSettings(true);
            win.Close();
            onSaved();
        };

        win.Closed += (_, _) => { if (!committed) tm.EndPreview(false); };
        RefreshPreview();
        win.Content = root;
        win.ShowDialog();
    }

    public static void ShowColorPickerDialog(
        Window? owner,
        string title,
        RgbaColor initial,
        RgbaColor? contrastAgainst,
        Action<RgbaColor> onCommit)
    {
        RgbToHsv(initial, out double hue, out double sat, out double val);

        var win = new Window
        {
            Title = title,
            Width = 360,
            Height = 380,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new StackPanel { Margin = new Thickness(18) };
        const int svW = 316, svH = 160;
        var svImage = new Image { Width = svW, Height = svH, Stretch = Stretch.Fill };
        var svCursor = new Border
        {
            Width = 12, Height = 12, CornerRadius = new CornerRadius(6),
            BorderBrush = Brushes.White, BorderThickness = new Thickness(2),
            HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top,
            IsHitTestVisible = false
        };
        var svGrid = new Grid { Width = svW, Height = svH, ClipToBounds = true, Cursor = Cursors.Cross };
        svGrid.Children.Add(svImage);
        svGrid.Children.Add(svCursor);
        var svBorder = new Border { BorderThickness = new Thickness(1), Child = svGrid, Margin = new Thickness(0, 0, 0, 12) }.Border("HairControl").Radius("RadiusArt");
        root.Children.Add(svBorder);

        var hueBar = new Border
        {
            Height = 14,
            CornerRadius = new CornerRadius(7),
            Margin = new Thickness(0, 0, 0, 14),
            Cursor = Cursors.Hand,
            Background = new LinearGradientBrush(
            [
                new GradientStop(Color.FromRgb(255, 0, 0), 0.0 / 6),
                new GradientStop(Color.FromRgb(255, 255, 0), 1.0 / 6),
                new GradientStop(Color.FromRgb(0, 255, 0), 2.0 / 6),
                new GradientStop(Color.FromRgb(0, 255, 255), 3.0 / 6),
                new GradientStop(Color.FromRgb(0, 0, 255), 4.0 / 6),
                new GradientStop(Color.FromRgb(255, 0, 255), 5.0 / 6),
                new GradientStop(Color.FromRgb(255, 0, 0), 1.0)
            ], 0.0)
        };
        var hueKnob = new Border { Width = 10, Height = 18, CornerRadius = new CornerRadius(5), Background = Brushes.White, BorderBrush = Brushes.Black, BorderThickness = new Thickness(1), HorizontalAlignment = HorizontalAlignment.Left, IsHitTestVisible = false };
        var hueHost = new Grid { Margin = new Thickness(0, 0, 0, 12) };
        hueHost.Children.Add(hueBar);
        hueHost.Children.Add(hueKnob);
        root.Children.Add(hueHost);

        var infoRow = new DockPanel { Margin = new Thickness(0, 0, 0, 12) };
        var swatch = new Border { Width = 34, Height = 30, CornerRadius = new CornerRadius(4), BorderThickness = new Thickness(1), Margin = new Thickness(0, 0, 10, 0) }.Border("HairControl");
        var hexBox = new TextBox { Width = 96, Padding = new Thickness(8, 5, 8, 5), FontFamily = ThemeManager.Instance.MonoFont };
        var contrastTxt = new TextBlock { FontSize = 11.5, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(10, 0, 0, 0) }.Font("FontMono").Fg("FgSecondary");
        infoRow.Children.Add(swatch);
        infoRow.Children.Add(hexBox);
        infoRow.Children.Add(contrastTxt);
        root.Children.Add(infoRow);

        var okBtn = new Button { Content = I18n.Tr("Apply Color"), HorizontalAlignment = HorizontalAlignment.Right };
        okBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        root.Children.Add(okBtn);

        bool syncingHex = false;
        void RenderSvBitmap()
        {
            var wb = new WriteableBitmap(svW, svH, 96, 96, PixelFormats.Bgr32, null);
            var px = new byte[svW * svH * 4];
            for (int y = 0; y < svH; y++)
            {
                double v = 1.0 - (double)y / (svH - 1);
                for (int x = 0; x < svW; x++)
                {
                    double s2 = (double)x / (svW - 1);
                    var c = HsvToRgb(hue, s2, v);
                    int i = (y * svW + x) * 4;
                    px[i] = c.B; px[i + 1] = c.G; px[i + 2] = c.R; px[i + 3] = 255;
                }
            }
            wb.WritePixels(new Int32Rect(0, 0, svW, svH), px, svW * 4, 0);
            svImage.Source = wb;
        }

        void RefreshUi(bool updateHex = true)
        {
            var cur = HsvToRgb(hue, sat, val);
            swatch.Background = new SolidColorBrush(ToColor(cur));
            svCursor.Margin = new Thickness(sat * svW - 6, (1.0 - val) * svH - 6, 0, 0);
            hueKnob.Margin = new Thickness(Math.Clamp(hue, 0, 1) * (svW - 10), -2, 0, 0);
            if (updateHex)
            {
                syncingHex = true;
                hexBox.Text = cur.ToHex();
                syncingHex = false;
            }
            if (contrastAgainst.HasValue)
            {
                double cr = RgbaColor.ContrastRatio(cur, contrastAgainst.Value);
                contrastTxt.Text = $"{cr:0.1}:1 contrast";
                contrastTxt.Fg(cr >= 4.5 ? "AccentBase" : cr >= 3.0 ? "FgSecondary" : "StatusError");
            }
        }

        void PickSv(Point p)
        {
            sat = Math.Clamp(p.X / svW, 0.0, 1.0);
            val = Math.Clamp(1.0 - p.Y / svH, 0.0, 1.0);
            RefreshUi();
        }
        svGrid.MouseLeftButtonDown += (_, e) => { svGrid.CaptureMouse(); PickSv(e.GetPosition(svGrid)); };
        svGrid.MouseMove += (_, e) => { if (svGrid.IsMouseCaptured) PickSv(e.GetPosition(svGrid)); };
        svGrid.MouseLeftButtonUp += (_, _) => svGrid.ReleaseMouseCapture();

        void PickHue(Point p)
        {
            hue = Math.Clamp(p.X / Math.Max(1.0, hueBar.ActualWidth), 0.0, 0.999);
            RenderSvBitmap();
            RefreshUi();
        }
        hueBar.MouseLeftButtonDown += (_, e) => { hueBar.CaptureMouse(); PickHue(e.GetPosition(hueBar)); };
        hueBar.MouseMove += (_, e) => { if (hueBar.IsMouseCaptured) PickHue(e.GetPosition(hueBar)); };
        hueBar.MouseLeftButtonUp += (_, _) => hueBar.ReleaseMouseCapture();

        hexBox.TextChanged += (_, _) =>
        {
            if (syncingHex) return;
            var txt = hexBox.Text.Trim();
            if (txt.Length == 7 && txt[0] == '#')
            {
                var parsed = RgbaColor.Parse(txt);
                RgbToHsv(parsed, out hue, out sat, out val);
                RenderSvBitmap();
                RefreshUi(updateHex: false);
            }
        };

        okBtn.Click += (_, _) => { onCommit(HsvToRgb(hue, sat, val)); win.Close(); };

        RenderSvBitmap();
        RefreshUi();
        win.Content = root;
        win.ShowDialog();
    }

    public static void ShowFontBrowserDialog(Window? owner, Action onChanged)
    {
        var s = AppSettings.Current;
        string origFont = s.UiFont;
        bool saved = false;

        var win = new Window
        {
            Title = I18n.Tr("Choose Interface Font"),
            Width = 520,
            Height = 560,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new DockPanel { Margin = new Thickness(20) };
        var top = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
        top.Children.Add(UiFactory.MonoLabel("FONT BROWSER"));
        var searchBox = new TextBox { Padding = new Thickness(8, 6, 8, 6), Margin = new Thickness(0, 6, 0, 0) };
        top.Children.Add(searchBox);
        DockPanel.SetDock(top, Dock.Top);
        root.Children.Add(top);

        var footer = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
        var cancelBtn = new Button { Content = I18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        cancelBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        cancelBtn.Click += (_, _) => win.Close();
        var applyBtn = new Button { Content = I18n.Tr("Apply Font") };
        applyBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        applyBtn.Click += (_, _) =>
        {
            saved = true;
            s.MarkDirty();
            win.Close();
            onChanged();
        };
        footer.Children.Add(cancelBtn);
        footer.Children.Add(applyBtn);
        DockPanel.SetDock(footer, Dock.Bottom);
        root.Children.Add(footer);

        var allFonts = new List<(string Label, string Value, FontFamily Family)>
        {
            ("Bricolage Grotesque (Default)", "", ThemeManager.Instance.DisplayFont)
        };
        foreach (var ff in Fonts.SystemFontFamilies.OrderBy(f => f.Source))
        {
            var src = ff.Source;
            if (src.Contains("Symbol", StringComparison.OrdinalIgnoreCase) ||
                src.Contains("Wingdings", StringComparison.OrdinalIgnoreCase) ||
                src.Contains("Webdings", StringComparison.OrdinalIgnoreCase) ||
                src.Contains("Marlett", StringComparison.OrdinalIgnoreCase) ||
                src.Contains("MDL2", StringComparison.OrdinalIgnoreCase) ||
                src.Contains("Fluent Icons", StringComparison.OrdinalIgnoreCase))
                continue;
            allFonts.Add((src, src, ff));
        }

        var list = new StackPanel();
        void RenderList(string q)
        {
            list.Children.Clear();
            foreach (var (lbl, val, fam) in allFonts.Where(f => string.IsNullOrWhiteSpace(q) || f.Label.Contains(q, StringComparison.OrdinalIgnoreCase)))
            {
                bool active = string.Equals(s.UiFont, val, StringComparison.OrdinalIgnoreCase);
                var row = new Border
                {
                    Padding = new Thickness(12, 8, 12, 8),
                    Margin = new Thickness(0, 0, 0, 4),
                    BorderThickness = new Thickness(1),
                    Cursor = Cursors.Hand
                }.Bg(active ? "AccentTint12" : "BgRaised").Border(active ? "AccentBase" : "HairSubtle").Radius("RadiusSurface");

                var sp = new StackPanel();
                sp.Children.Add(new TextBlock { Text = lbl, FontFamily = fam, FontSize = 15, FontWeight = FontWeights.SemiBold }.Fg("FgPrimary"));
                sp.Children.Add(new TextBlock { Text = "The quick brown fox jumps · 01:42 · AaBbÇçÖö", FontFamily = fam, FontSize = 11.5 }.Fg("FgSecondary"));
                row.Child = sp;

                row.MouseLeftButtonUp += (_, _) =>
                {
                    s.UiFont = val;
                    ThemeManager.Instance.ApplyCurrentSettings(false);
                    RenderList(searchBox.Text);
                };
                list.Children.Add(row);
            }
        }

        searchBox.TextChanged += (_, _) => RenderList(searchBox.Text);
        win.Closed += (_, _) =>
        {
            if (!saved)
            {
                s.UiFont = origFont;
                ThemeManager.Instance.ApplyCurrentSettings(false);
            }
        };

        RenderList("");
        root.Children.Add(new ScrollViewer { Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll());
        win.Content = root;
        win.ShowDialog();
    }

    private static Color ToColor(RgbaColor c) => Color.FromArgb(c.A, c.R, c.G, c.B);

    private static void RgbToHsv(RgbaColor c, out double h, out double s, out double v)
    {
        double r = c.R / 255.0, g = c.G / 255.0, b = c.B / 255.0;
        double max = Math.Max(r, Math.Max(g, b)), min = Math.Min(r, Math.Min(g, b));
        double d = max - min;
        v = max;
        s = max == 0 ? 0 : d / max;
        if (d == 0) h = 0;
        else if (max == r) h = ((g - b) / d + (g < b ? 6 : 0)) / 6.0;
        else if (max == g) h = ((b - r) / d + 2) / 6.0;
        else h = ((r - g) / d + 4) / 6.0;
    }

    private static RgbaColor HsvToRgb(double h, double s, double v)
    {
        int i = (int)Math.Floor(h * 6) % 6;
        double f = h * 6 - Math.Floor(h * 6);
        double p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
        var (r, g, b) = i switch
        {
            0 => (v, t, p),
            1 => (q, v, p),
            2 => (p, v, t),
            3 => (p, q, v),
            4 => (t, p, v),
            _ => (v, p, q)
        };
        return new RgbaColor((byte)Math.Round(r * 255), (byte)Math.Round(g * 255), (byte)Math.Round(b * 255), 255);
    }
}
