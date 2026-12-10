using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using OmniTune.App.Controls;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.App.Views;

public sealed class TrackTableOptions
{
    public bool ShowHeader { get; set; } = true;
    public bool HasPlays { get; set; } = true;
    public bool Reorderable { get; set; }
    public string PlaylistId { get; set; } = "";
    public Action<int, Track>? OnPlayAt { get; set; }
    public Action<List<Track>>? OnReorder { get; set; }
    public Action<List<int>>? OnRemoveIndices { get; set; }
}

/// <summary>
/// ShadeTube-parity rich track table with configurable columns (`AppSettings.TrackColumns`),
/// sticky docked header, click-to-sort, BPM range presets & custom range modal,
/// Shift/Ctrl multi-row selection, drag-to-reorder insertion indicator, SNOOZED badges,
/// and full single + batch context menu.
/// </summary>
public sealed class RichTrackTable
{
    private readonly StackPanel _container;
    private readonly Border _headerWrap;
    private readonly Border _stickyDockBar;
    private readonly StackPanel _rowsPanel;
    private readonly PlayContext _context;
    private readonly TrackTableOptions _opts;

    private List<Track> _sourceTracks;
    private List<int> _viewIndices = [];
    private TrackSortKey _sortKey = TrackSortKey.None;
    private bool _sortDesc;
    private (double Min, double Max)? _bpmRange;
    private string _activeBpmLabel = "";

    private readonly HashSet<int> _selectedSourceIndices = [];
    private int _anchorSourceIndex = -1;
    private int _dragSourceViewIdx = -1;
    private ScrollViewer? _scrollViewer;
    private Grid? _overlayHost;

    public UIElement Element => _container;
    public TrackSortKey CurrentSort => _sortKey;
    public bool CurrentSortDescending => _sortDesc;

    private RichTrackTable(List<Track> tracks, PlayContext context, TrackTableOptions opts)
    {
        _sourceTracks = tracks;
        _context = context;
        _opts = opts;

        _container = new StackPanel();
        _headerWrap = new Border
        {
            Padding = new Thickness(0, 4, 0, 4),
            BorderThickness = new Thickness(0, 0, 0, 1),
            Margin = new Thickness(0, 0, 0, 4),
            Visibility = opts.ShowHeader ? Visibility.Visible : Visibility.Collapsed
        }.Border("HairSubtle").Bg("BgBase");

        _stickyDockBar = new Border
        {
            Padding = new Thickness(0, 6, 0, 6),
            BorderThickness = new Thickness(0, 0, 0, 1),
            VerticalAlignment = VerticalAlignment.Top,
            Visibility = Visibility.Collapsed
        }.Border("HairSubtle").Bg("BgBase");

        _rowsPanel = new StackPanel();

        _container.Children.Add(_headerWrap);
        _container.Children.Add(_rowsPanel);

        _container.Focusable = true;
        _container.FocusVisualStyle = FocusScopeHelper.CreateAccentFocusVisualStyle(6, 2);
        _container.KeyDown += OnTableKeyDown;
        _container.SizeChanged += (_, _) => RenderRowsOnlyLayoutRefresh();

        RebuildView();
    }

    public static UIElement Build(List<Track> tracks, PlayContext context, TrackTableOptions? options = null) =>
        new RichTrackTable(tracks, context, options ?? new TrackTableOptions()).Element;

    public static RichTrackTable Create(List<Track> tracks, PlayContext context, TrackTableOptions? options = null) =>
        new(tracks, context, options ?? new TrackTableOptions());

    public void AttachStickyHeader(ScrollViewer scrollViewer, Grid hostGrid)
    {
        _scrollViewer = scrollViewer;
        _overlayHost = hostGrid;
        if (!hostGrid.Children.Contains(_stickyDockBar))
        {
            Panel.SetZIndex(_stickyDockBar, 5);
            hostGrid.Children.Add(_stickyDockBar);
        }
        scrollViewer.ScrollChanged += (_, _) => UpdateStickyHeaderPosition();
    }

    private void UpdateStickyHeaderPosition()
    {
        if (!_opts.ShowHeader || _scrollViewer == null)
        {
            _stickyDockBar.Visibility = Visibility.Collapsed;
            return;
        }
        try
        {
            var pt = _headerWrap.TranslatePoint(new Point(0, 0), _scrollViewer);
            if (pt.Y < 0 && _rowsPanel.ActualHeight > 40)
            {
                _stickyDockBar.Width = _headerWrap.ActualWidth;
                _stickyDockBar.HorizontalAlignment = HorizontalAlignment.Left;
                _stickyDockBar.Margin = new Thickness(pt.X, 0, 0, 0);
                _stickyDockBar.Visibility = Visibility.Visible;
            }
            else
            {
                _stickyDockBar.Visibility = Visibility.Collapsed;
            }
        }
        catch { _stickyDockBar.Visibility = Visibility.Collapsed; }
    }

    private void RenderRowsOnlyLayoutRefresh() => Render();

    public void UpdateTracks(List<Track> tracks)
    {
        _sourceTracks = tracks;
        _selectedSourceIndices.Clear();
        _anchorSourceIndex = -1;
        RebuildView();
    }

    private void RebuildView()
    {
        var list = new List<int>(_sourceTracks.Count);
        for (int i = 0; i < _sourceTracks.Count; i++)
        {
            var t = _sourceTracks[i];
            if (_bpmRange.HasValue)
            {
                if (!t.Bpm.HasValue || t.Bpm.Value < _bpmRange.Value.Min || t.Bpm.Value > _bpmRange.Value.Max)
                    continue;
            }
            list.Add(i);
        }

        if (_sortKey != TrackSortKey.None)
        {
            list.Sort((ia, ib) => CompareTracks(_sourceTracks[ia], _sourceTracks[ib], _sortKey, _sortDesc));
        }
        _viewIndices = list;
        Render();
    }

    private static int CompareTracks(Track a, Track b, TrackSortKey key, bool desc)
    {
        int cmp;
        switch (key)
        {
            case TrackSortKey.Title:
                cmp = string.Compare(a.Name, b.Name, StringComparison.OrdinalIgnoreCase);
                break;
            case TrackSortKey.Album:
                cmp = string.Compare(a.Album.Name, b.Album.Name, StringComparison.OrdinalIgnoreCase);
                break;
            case TrackSortKey.Added:
                cmp = a.AddedAt.CompareTo(b.AddedAt);
                break;
            case TrackSortKey.Year:
                cmp = a.Year.CompareTo(b.Year);
                break;
            case TrackSortKey.Plays:
                cmp = a.ListenCount.CompareTo(b.ListenCount);
                break;
            case TrackSortKey.Duration:
                cmp = a.DurationMs.CompareTo(b.DurationMs);
                break;
            case TrackSortKey.Bpm:
            {
                bool ak = a.Bpm is > 0, bk = b.Bpm is > 0;
                if (!ak && !bk) return 0;
                if (!ak) return 1;
                if (!bk) return -1;
                cmp = a.Bpm!.Value.CompareTo(b.Bpm!.Value);
                break;
            }
            case TrackSortKey.Key:
            {
                var sa = AppSettings.Current.KeyNotation == "musical" ? a.MusicalKey : a.CamelotKey;
                var sb = AppSettings.Current.KeyNotation == "musical" ? b.MusicalKey : b.CamelotKey;
                bool ak = !string.IsNullOrEmpty(sa), bk = !string.IsNullOrEmpty(sb);
                if (!ak && !bk) return 0;
                if (!ak) return 1;
                if (!bk) return -1;
                cmp = string.Compare(sa, sb, StringComparison.OrdinalIgnoreCase);
                break;
            }
            default:
                cmp = 0;
                break;
        }
        return desc ? -cmp : cmp;
    }

    private void CycleSort(TrackSortKey key)
    {
        bool startsDesc = key is TrackSortKey.Added or TrackSortKey.Plays or TrackSortKey.Year;
        if (_sortKey != key)
        {
            _sortKey = key;
            _sortDesc = startsDesc;
        }
        else if (_sortDesc == startsDesc)
        {
            _sortDesc = !startsDesc;
        }
        else
        {
            _sortKey = TrackSortKey.None;
            _sortDesc = false;
        }
        RebuildView();
    }

    private void Render()
    {
        double availW = _container.ActualWidth > 100 ? _container.ActualWidth : 960;
        var cols = TrackColumnsHelper.Parse(AppSettings.Current.TrackColumns);
        bool compact = AppSettings.Current.CompactLists;
        var layout = TrackColumnsHelper.ComputeLayout(availW, cols, _opts.HasPlays, compact);

        var headerContent1 = BuildHeaderRow(layout);
        var headerContent2 = BuildHeaderRow(layout);
        _headerWrap.Child = headerContent1;
        _stickyDockBar.Child = headerContent2;

        _rowsPanel.Children.Clear();
        var viewTracks = _viewIndices.Select(i => _sourceTracks[i]).ToList();

        for (int vi = 0; vi < _viewIndices.Count; vi++)
        {
            int srcIdx = _viewIndices[vi];
            var track = _sourceTracks[srcIdx];
            bool selected = _selectedSourceIndices.Contains(srcIdx);
            bool prevSel = vi > 0 && _selectedSourceIndices.Contains(_viewIndices[vi - 1]);
            bool nextSel = vi + 1 < _viewIndices.Count && _selectedSourceIndices.Contains(_viewIndices[vi + 1]);

            var row = CreateRichRow(track, vi, srcIdx, viewTracks, layout, compact, selected, prevSel, nextSel);
            _rowsPanel.Children.Add(row);
        }

        if (_viewIndices.Count == 0 && _sourceTracks.Count > 0 && _bpmRange.HasValue)
        {
            var clearBtn = new Button
            {
                Content = I18n.Tr("Clear BPM filter"),
                Margin = new Thickness(12, 16, 0, 12),
                HorizontalAlignment = HorizontalAlignment.Left
            };
            clearBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            clearBtn.Click += (_, _) => { _bpmRange = null; _activeBpmLabel = ""; RebuildView(); };
            _rowsPanel.Children.Add(clearBtn);
        }
    }

    private Grid BuildColumnGrid(TrackColumnLayout layout, bool compact)
    {
        var g = new Grid { Margin = new Thickness(TrackColumnLayout.PadX, 0, TrackColumnLayout.PadX, 0) };
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.NumW) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength((compact ? TrackColumnLayout.ArtCompactW : TrackColumnLayout.ArtW) + 12) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        if (layout.ShowAlbum) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(layout.AlbumWidth) });
        if (layout.ShowYear) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.YearW) });
        if (layout.ShowAdded) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.AddedW) });
        if (layout.ShowPlays) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.PlaysW) });
        if (layout.ShowBpm) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.BpmW) });
        if (layout.ShowKey) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.KeyW) });
        if (layout.ShowQueueButton) g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.ActionW) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.ActionW) }); // Heart
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.DurW) });    // Duration
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(TrackColumnLayout.ActionW) }); // More
        return g;
    }

    private UIElement BuildHeaderRow(TrackColumnLayout layout)
    {
        var grid = BuildColumnGrid(layout, AppSettings.Current.CompactLists);
        grid.Height = 28;
        grid.ContextMenu = BuildHeaderColumnsMenu();
        int col = 0;

        grid.Children.Add(MakeHeaderCell("#", TrackSortKey.None, HorizontalAlignment.Center, col++));
        col++; // art gutter spacer
        string titleLbl = _selectedSourceIndices.Count > 1
            ? $"{I18n.Tr("Title").ToUpperInvariant()} · {_selectedSourceIndices.Count} SELECTED"
            : I18n.Tr("Title").ToUpperInvariant();
        grid.Children.Add(MakeHeaderCell(titleLbl, TrackSortKey.Title, HorizontalAlignment.Left, col++));

        if (layout.ShowAlbum) grid.Children.Add(MakeHeaderCell(I18n.Tr("Album").ToUpperInvariant(), TrackSortKey.Album, HorizontalAlignment.Left, col++));
        if (layout.ShowYear) grid.Children.Add(MakeHeaderCell(I18n.Tr("Year").ToUpperInvariant(), TrackSortKey.Year, HorizontalAlignment.Left, col++));
        if (layout.ShowAdded) grid.Children.Add(MakeHeaderCell(I18n.Tr("Added").ToUpperInvariant(), TrackSortKey.Added, HorizontalAlignment.Left, col++));
        if (layout.ShowPlays) grid.Children.Add(MakeHeaderCell(I18n.Tr("Plays").ToUpperInvariant(), TrackSortKey.Plays, HorizontalAlignment.Right, col++));
        if (layout.ShowBpm) grid.Children.Add(MakeHeaderCell("BPM", TrackSortKey.Bpm, HorizontalAlignment.Right, col++, showBpmDot: _bpmRange.HasValue));
        if (layout.ShowKey) grid.Children.Add(MakeHeaderCell(I18n.Tr("Key").ToUpperInvariant(), TrackSortKey.Key, HorizontalAlignment.Left, col++));
        if (layout.ShowQueueButton) col++;
        col++; // heart
        grid.Children.Add(MakeHeaderCell(I18n.Tr("Duration").ToUpperInvariant(), TrackSortKey.Duration, HorizontalAlignment.Right, col++));
        return grid;
    }

    private FrameworkElement MakeHeaderCell(string label, TrackSortKey key, HorizontalAlignment align, int colIdx, bool showBpmDot = false)
    {
        var sp = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = align,
            VerticalAlignment = VerticalAlignment.Center,
            Cursor = key != TrackSortKey.None ? Cursors.Hand : Cursors.Arrow,
            Background = Brushes.Transparent
        };
        if (showBpmDot)
        {
            sp.Children.Add(new System.Windows.Shapes.Ellipse
            {
                Width = 5, Height = 5, Margin = new Thickness(0, 0, 5, 0), VerticalAlignment = VerticalAlignment.Center
            }.FillAccent());
        }
        bool active = key != TrackSortKey.None && _sortKey == key;
        var tb = new TextBlock
        {
            Text = label,
            FontSize = 10,
            FontWeight = active ? FontWeights.Bold : FontWeights.Medium
        }.Font("FontMono").Fg(active ? "AccentBase" : "FgTertiary");
        sp.Children.Add(tb);

        if (active)
        {
            sp.Children.Add(new SvgIcon
            {
                IconName = _sortDesc ? "chevron-down" : "chevron-up",
                IconSize = 11,
                Width = 12,
                Height = 12,
                Margin = new Thickness(3, 0, 0, 0)
            }.Tint("AccentBase"));
        }
        if (key != TrackSortKey.None)
            sp.MouseLeftButtonUp += (_, e) => { e.Handled = true; CycleSort(key); };

        Grid.SetColumn(sp, colIdx);
        return sp;
    }

    private ContextMenu BuildHeaderColumnsMenu()
    {
        var cm = new ContextMenu();
        var cols = TrackColumnsHelper.Parse(AppSettings.Current.TrackColumns);

        void AddColToggle(string label, TrackColumn cFlag, bool enabled = true)
        {
            if (!enabled) return;
            var mi = new MenuItem { Header = label, IsCheckable = true, IsChecked = cols.HasFlag(cFlag) };
            mi.Click += (_, _) =>
            {
                var next = cols.HasFlag(cFlag) ? (cols & ~cFlag) : (cols | cFlag);
                AppSettings.Current.TrackColumns = TrackColumnsHelper.Serialize(next);
                AppSettings.Current.MarkDirty();
                Render();
            };
            cm.Items.Add(mi);
        }

        AddColToggle(I18n.Tr("Album"), TrackColumn.Album);
        AddColToggle(I18n.Tr("Date added"), TrackColumn.Added);
        AddColToggle(I18n.Tr("Plays"), TrackColumn.Plays, _opts.HasPlays);
        AddColToggle("BPM", TrackColumn.Bpm);
        AddColToggle(I18n.Tr("Key"), TrackColumn.Key);

        cm.Items.Add(new Separator());
        var keySub = new MenuItem { Header = I18n.Tr("Key notation") };
        var cam = new MenuItem { Header = "Camelot (8A)", IsCheckable = true, IsChecked = AppSettings.Current.KeyNotation == "camelot" };
        cam.Click += (_, _) => { AppSettings.Current.KeyNotation = "camelot"; AppSettings.Current.MarkDirty(); Render(); };
        var mus = new MenuItem { Header = "Musical (A min)", IsCheckable = true, IsChecked = AppSettings.Current.KeyNotation == "musical" };
        mus.Click += (_, _) => { AppSettings.Current.KeyNotation = "musical"; AppSettings.Current.MarkDirty(); Render(); };
        keySub.Items.Add(cam);
        keySub.Items.Add(mus);
        cm.Items.Add(keySub);

        var bpmSub = new MenuItem { Header = I18n.Tr("BPM range") };
        foreach (var preset in TrackColumnsHelper.Presets)
        {
            var p = preset;
            var pItem = new MenuItem { Header = p.Label, IsCheckable = true, IsChecked = _activeBpmLabel == p.Id };
            pItem.Click += (_, _) =>
            {
                _bpmRange = (p.Min, p.Max);
                _activeBpmLabel = p.Id;
                RebuildView();
            };
            bpmSub.Items.Add(pItem);
        }
        var customBpm = new MenuItem { Header = I18n.Tr("Custom range...") };
        customBpm.Click += (_, _) => ShowCustomBpmModal();
        bpmSub.Items.Add(customBpm);
        if (_bpmRange.HasValue)
        {
            bpmSub.Items.Add(new Separator());
            var clr = new MenuItem { Header = I18n.Tr("Clear range") };
            clr.Click += (_, _) => { _bpmRange = null; _activeBpmLabel = ""; RebuildView(); };
            bpmSub.Items.Add(clr);
        }
        cm.Items.Add(bpmSub);

        cm.Items.Add(new Separator());
        var resetCols = new MenuItem { Header = I18n.Tr("Default columns") };
        resetCols.Click += (_, _) => { AppSettings.Current.TrackColumns = ""; AppSettings.Current.MarkDirty(); Render(); };
        cm.Items.Add(resetCols);
        return cm;
    }

    private void ShowCustomBpmModal()
    {
        var win = new Window
        {
            Title = I18n.Tr("Custom BPM Range"),
            Width = 380,
            Height = 200,
            Owner = Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var sp = new StackPanel { Margin = new Thickness(20) };
        var row = new Grid();
        row.ColumnDefinitions.Add(new ColumnDefinition());
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(12) });
        row.ColumnDefinitions.Add(new ColumnDefinition());

        var minBox = new TextBox { Text = _bpmRange.HasValue ? ((int)_bpmRange.Value.Min).ToString() : "90", Padding = new Thickness(8, 6, 8, 6) };
        var maxBox = new TextBox { Text = _bpmRange.HasValue ? ((int)_bpmRange.Value.Max).ToString() : "130", Padding = new Thickness(8, 6, 8, 6) };
        var sMin = new StackPanel(); sMin.Children.Add(UiFactory.MonoLabel("MIN BPM")); sMin.Children.Add(minBox); Grid.SetColumn(sMin, 0);
        var sMax = new StackPanel(); sMax.Children.Add(UiFactory.MonoLabel("MAX BPM")); sMax.Children.Add(maxBox); Grid.SetColumn(sMax, 2);
        row.Children.Add(sMin);
        row.Children.Add(sMax);
        sp.Children.Add(row);

        var apply = new Button { Content = I18n.Tr("Apply"), HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 16, 0, 0) };
        apply.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        apply.Click += (_, _) =>
        {
            double lo = double.TryParse(minBox.Text, out var vLo) ? Math.Clamp(vLo, 1, 999) : 1;
            double hi = double.TryParse(maxBox.Text, out var vHi) ? Math.Clamp(vHi, 1, 999) : 999;
            if (lo > hi) (lo, hi) = (hi, lo);
            _bpmRange = (lo, hi);
            _activeBpmLabel = "custom";
            win.Close();
            RebuildView();
        };
        sp.Children.Add(apply);
        win.Content = sp;
        win.ShowDialog();
    }

    private Border CreateRichRow(
        Track track, int viewIdx, int srcIdx, List<Track> viewTracks,
        TrackColumnLayout layout, bool compact, bool selected, bool prevSel, bool nextSel)
    {
        var app = AppController.Current;
        bool snoozed = app.Player.IsSnoozed(track, out int snoozeDays);
        bool skipDim = snoozed || app.Player.ShouldSkip(track);

        var row = new Border
        {
            Height = compact ? 42 : 56,
            Background = Brushes.Transparent,
            Cursor = Cursors.Hand,
            Opacity = skipDim ? 0.38 : 1.0,
            AllowDrop = _opts.Reorderable && _sortKey == TrackSortKey.None && !_bpmRange.HasValue
        }.Radius("RadiusSurface");

        var rootGrid = new Grid();
        var selBg = new Border { Opacity = selected ? 1.0 : 0.0, IsHitTestVisible = false }.Bg("AccentTint12");
        selBg.CornerRadius = new CornerRadius(prevSel ? 0 : 4, prevSel ? 0 : 4, nextSel ? 0 : 4, nextSel ? 0 : 4);
        var hoverBg = new Border { Opacity = 0.0, IsHitTestVisible = false }.Bg("OverlayHover").Radius("RadiusSurface");
        rootGrid.Children.Add(selBg);
        rootGrid.Children.Add(hoverBg);

        if (selected)
        {
            rootGrid.Children.Add(new Border
            {
                Width = 2.5,
                HorizontalAlignment = HorizontalAlignment.Left,
                IsHitTestVisible = false
            }.Bg("AccentBase"));
        }

        // Insertion line for drag reorder
        var dropLine = new Border
        {
            Height = 2,
            VerticalAlignment = VerticalAlignment.Top,
            Visibility = Visibility.Collapsed,
            IsHitTestVisible = false
        }.Bg("AccentBase");
        rootGrid.Children.Add(dropLine);

        var grid = BuildColumnGrid(layout, compact);
        int col = 0;

        // # / Checkbox / EQ
        var numHost = new Grid { VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        var numTxt = new TextBlock { Text = (viewIdx + 1).ToString(), FontSize = 12, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center }.Font("FontMono").Fg("FgTertiary");
        var checkBox = new Border
        {
            Width = 14, Height = 14, BorderThickness = new Thickness(1),
            Visibility = (_selectedSourceIndices.Count > 1 && selected) ? Visibility.Visible : Visibility.Collapsed,
            Child = selected ? new SvgIcon { IconName = "check", IconSize = 10, Width = 10, Height = 10 }.Tint("AccentOnAccent") : null
        }.Radius("RadiusBadge");
        if (selected) checkBox.Bg("AccentBase").Border("AccentBase");
        else checkBox.Bg("Transparent").Border("HairControl");

        var eqBars = new EqualizerBars { Visibility = Visibility.Collapsed };
        numHost.Children.Add(numTxt);
        numHost.Children.Add(eqBars);
        numHost.Children.Add(checkBox);
        if (_selectedSourceIndices.Count > 1 && selected) numTxt.Visibility = Visibility.Collapsed;
        numHost.MouseLeftButtonUp += (_, e) =>
        {
            if (_selectedSourceIndices.Count > 1)
            {
                e.Handled = true;
                ToggleSelection(srcIdx);
            }
        };
        Grid.SetColumn(numHost, col++);
        grid.Children.Add(numHost);

        // Art
        var art = new Border
        {
            Width = compact ? TrackColumnLayout.ArtCompactW : TrackColumnLayout.ArtW,
            Height = compact ? TrackColumnLayout.ArtCompactW : TrackColumnLayout.ArtW,
            ClipToBounds = true,
            Child = UiFactory.LoadArt(track.Album.Images, 120)
        }.Bg("BgRaised").Radius("RadiusArt").ClipRounded(false);
        Grid.SetColumn(art, col++);
        grid.Children.Add(art);

        // Title + Badges + Artist
        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(4, 0, 12, 0) };
        var titleRow = new StackPanel { Orientation = Orientation.Horizontal };
        var titleTb = new TextBlock { Text = track.Name, FontWeight = FontWeights.SemiBold, FontSize = 14, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary");
        titleRow.Children.Add(titleTb);
        if (track.Recommended) titleRow.Children.Add(MakeBadge("RECOMMENDED", accent: true));
        if (track.ExplicitContent) titleRow.Children.Add(MakeBadge("E", accent: false));
        if (app.ContentFilter.ShouldMarkTrack(track)) { track.IsAiArtist = true; titleRow.Children.Add(MakeBadge("AI", accent: true)); }
        if (snoozed) titleRow.Children.Add(MakeBadge($"SNOOZED · {snoozeDays}D", accent: false));
        info.Children.Add(titleRow);
        info.Children.Add(new TextBlock { Text = track.ArtistLine, FontSize = 12, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgSecondary"));
        Grid.SetColumn(info, col++);
        grid.Children.Add(info);

        if (layout.ShowAlbum)
        {
            var albTb = new TextBlock { Text = track.Album.Name, FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 0, 12, 0) }.Font("FontDisplay").Fg("FgSecondary");
            Grid.SetColumn(albTb, col++);
            grid.Children.Add(albTb);
        }
        if (layout.ShowYear)
        {
            var yrTb = new TextBlock { Text = track.Year > 0 ? track.Year.ToString() : "-", FontSize = 11, VerticalAlignment = VerticalAlignment.Center }.Font("FontMono").Fg("FgTertiary");
            Grid.SetColumn(yrTb, col++);
            grid.Children.Add(yrTb);
        }
        if (layout.ShowAdded)
        {
            var adTxt = track.AddedAt > 0 ? DateTimeOffset.FromUnixTimeSeconds(track.AddedAt).LocalDateTime.ToString("MMM d, yyyy") : "-";
            var adTb = new TextBlock { Text = adTxt, FontSize = 11.5, VerticalAlignment = VerticalAlignment.Center }.Font("FontDisplay").Fg("FgTertiary");
            Grid.SetColumn(adTb, col++);
            grid.Children.Add(adTb);
        }
        if (layout.ShowPlays)
        {
            var plTb = new TextBlock { Text = track.ListenCount > 0 ? track.ListenCount.ToString("N0") : "-", FontSize = 11, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Right }.Font("FontMono").Fg("FgTertiary");
            Grid.SetColumn(plTb, col++);
            grid.Children.Add(plTb);
        }
        if (layout.ShowBpm)
        {
            var bpmTb = new TextBlock { Text = track.Bpm is > 0 ? $"{track.Bpm:0}" : "-", FontSize = 11, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Right }.Font("FontMono").Fg("FgTertiary");
            Grid.SetColumn(bpmTb, col++);
            grid.Children.Add(bpmTb);
        }
        if (layout.ShowKey)
        {
            var keyStr = AppSettings.Current.KeyNotation == "musical" ? track.MusicalKey : track.CamelotKey;
            var keyTb = new TextBlock { Text = string.IsNullOrEmpty(keyStr) ? "-" : keyStr, FontSize = 11, VerticalAlignment = VerticalAlignment.Center }.Font("FontMono").Fg("FgTertiary");
            Grid.SetColumn(keyTb, col++);
            grid.Children.Add(keyTb);
        }

        // Hover queue button
        Button? qBtn = null;
        if (layout.ShowQueueButton)
        {
            qBtn = new Button
            {
                Width = 26, Height = 26, Padding = new Thickness(0), Opacity = 0, ToolTip = I18n.Tr("Add to Queue"),
                Content = new SvgIcon { IconName = "queue", IconSize = 14, Width = 14, Height = 14 }.Tint("FgSecondary")
            };
            qBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
            qBtn.Click += (_, e) => { e.Handled = true; app.Player.Enqueue([track]); app.Toast(I18n.Tr("Added to queue")); };
            Grid.SetColumn(qBtn, col++);
            grid.Children.Add(qBtn);
        }

        // Heart
        var heartIcon = new SvgIcon
        {
            IconName = app.IsTrackLiked(track) ? "heart-filled" : "heart",
            IconSize = 15, Width = 15, Height = 15
        }.Tint(app.IsTrackLiked(track) ? "AccentBase" : "FgTertiary");
        var heartBtn = new Button { Width = 28, Height = 28, Padding = new Thickness(0), Content = heartIcon };
        heartBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        heartBtn.Click += (_, e) =>
        {
            e.Handled = true;
            app.ToggleLike(track);
            bool liked = app.IsTrackLiked(track);
            heartIcon.IconName = liked ? "heart-filled" : "heart";
            heartIcon.Tint(liked ? "AccentBase" : "FgTertiary");
            Motion.PulseHeart(heartIcon, liked);
        };
        Grid.SetColumn(heartBtn, col++);
        grid.Children.Add(heartBtn);

        // Duration
        var durTb = new TextBlock
        {
            Text = UiFactory.FormatDuration(track.DurationMs),
            FontSize = 11.5, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Right
        }.Font("FontMono").Fg("FgTertiary");
        Grid.SetColumn(durTb, col++);
        grid.Children.Add(durTb);

        // More (...) button
        var moreBtn = new Button
        {
            Width = 26, Height = 26, Padding = new Thickness(0), Opacity = 0,
            Content = new SvgIcon { IconName = "more", IconSize = 14, Width = 14, Height = 14 }.Tint("FgSecondary")
        };
        moreBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        moreBtn.Click += (_, e) => { e.Handled = true; OpenRowContextMenu(moreBtn, srcIdx, track); };
        Grid.SetColumn(moreBtn, col++);
        grid.Children.Add(moreBtn);

        void SyncActiveState()
        {
            var cur = app.Player.CurrentTrack;
            bool active = cur != null && ((cur.Id == track.Id && !string.IsNullOrEmpty(track.Id)) || cur.Name == track.Name);
            titleTb.Fg(active ? "AccentBase" : "FgPrimary");
            eqBars.IsPlaying = active && app.Player.Status == PlaybackStatus.Playing;
            eqBars.Visibility = active ? Visibility.Visible : Visibility.Collapsed;
            numTxt.Visibility = (!active && !(_selectedSourceIndices.Count > 1 && selected)) ? Visibility.Visible : Visibility.Collapsed;
        }
        Action syncCb = () => row.Dispatcher.BeginInvoke(SyncActiveState);
        row.Loaded += (_, _) => { app.Player.OnChanged += syncCb; SyncActiveState(); };
        row.Unloaded += (_, _) => app.Player.OnChanged -= syncCb;

        rootGrid.Children.Add(grid);
        row.Child = rootGrid;

        bool pressed = false, dragged = false;
        Point dragStart = default;

        row.MouseEnter += (_, _) =>
        {
            Motion.AnimateOpacity(hoverBg, 1.0, Motion.FastMs, MotionEase.Decelerate);
            if (qBtn != null) Motion.AnimateOpacity(qBtn, 1.0, Motion.FastMs, MotionEase.Decelerate);
            Motion.AnimateOpacity(moreBtn, 1.0, Motion.FastMs, MotionEase.Decelerate);
        };
        row.MouseLeave += (_, _) =>
        {
            Motion.AnimateOpacity(hoverBg, 0.0, Motion.FastMs, MotionEase.Standard);
            if (qBtn != null) Motion.AnimateOpacity(qBtn, 0.0, Motion.FastMs, MotionEase.Standard);
            Motion.AnimateOpacity(moreBtn, 0.0, Motion.FastMs, MotionEase.Standard);
        };

        row.MouseLeftButtonDown += (_, e) =>
        {
            pressed = true;
            dragged = false;
            dragStart = e.GetPosition(row);
            _container.Focus();
        };
        row.MouseMove += (_, e) =>
        {
            if (!pressed || e.LeftButton != MouseButtonState.Pressed || dragged) return;
            var pos = e.GetPosition(row);
            if (Math.Abs(pos.X - dragStart.X) > 10 || Math.Abs(pos.Y - dragStart.Y) > 10)
            {
                dragged = true;
                _dragSourceViewIdx = viewIdx;
                var dragTracks = _selectedSourceIndices.Contains(srcIdx) && _selectedSourceIndices.Count > 1
                    ? _selectedSourceIndices.OrderBy(i => i).Where(i => i >= 0 && i < _sourceTracks.Count).Select(i => _sourceTracks[i]).ToList()
                    : new List<Track> { track };
                var data = new DataObject("OmniTuneTrack", track);
                if (dragTracks.Count > 1) data.SetData("OmniTuneTracks", dragTracks);
                if (_opts.Reorderable) data.SetData("OmniTuneReorderIndex", viewIdx);
                DragGhostOverlay.ShowTracks(dragTracks);
                try
                {
                    DragDrop.DoDragDrop(row, data, _opts.Reorderable ? DragDropEffects.Move | DragDropEffects.Copy : DragDropEffects.Copy);
                }
                finally
                {
                    DragGhostOverlay.HideCurrent();
                    _dragSourceViewIdx = -1;
                }
            }
        };
        row.MouseLeftButtonUp += (_, e) =>
        {
            pressed = false;
            if (dragged) return;
            var mods = Keyboard.Modifiers;
            if (mods.HasFlag(ModifierKeys.Control))
            {
                ToggleSelection(srcIdx);
                return;
            }
            if (mods.HasFlag(ModifierKeys.Shift))
            {
                SelectRange(srcIdx);
                return;
            }

            if (_selectedSourceIndices.Count > 1)
            {
                _selectedSourceIndices.Clear();
                _selectedSourceIndices.Add(srcIdx);
                _anchorSourceIndex = srcIdx;
                Render();
                return;
            }

            _selectedSourceIndices.Clear();
            _selectedSourceIndices.Add(srcIdx);
            _anchorSourceIndex = srcIdx;
            if (_opts.OnPlayAt != null) _opts.OnPlayAt(viewIdx, track);
            else app.Player.PlayContext(viewTracks, viewIdx, _context);
        };

        if (row.AllowDrop)
        {
            row.DragOver += (_, e) =>
            {
                if (!e.Data.GetDataPresent("OmniTuneReorderIndex")) return;
                e.Effects = DragDropEffects.Move;
                dropLine.Visibility = Visibility.Visible;
                e.Handled = true;
            };
            row.DragLeave += (_, _) => dropLine.Visibility = Visibility.Collapsed;
            row.Drop += (_, e) =>
            {
                dropLine.Visibility = Visibility.Collapsed;
                if (!e.Data.GetDataPresent("OmniTuneReorderIndex")) return;
                int fromView = (int)e.Data.GetData("OmniTuneReorderIndex")!;
                if (fromView >= 0 && fromView != viewIdx && fromView < _sourceTracks.Count)
                {
                    var reordered = _sourceTracks.ToList();
                    var moving = reordered[fromView];
                    reordered.RemoveAt(fromView);
                    int insertAt = viewIdx > fromView ? viewIdx - 1 : viewIdx;
                    insertAt = Math.Clamp(insertAt, 0, reordered.Count);
                    reordered.Insert(insertAt, moving);
                    _sourceTracks.Clear();
                    _sourceTracks.AddRange(reordered);
                    RebuildView();
                    _opts.OnReorder?.Invoke(reordered);
                }
                e.Handled = true;
            };
        }

        row.ContextMenu = new ContextMenu();
        row.ContextMenuOpening += (_, _) => OpenRowContextMenu(row, srcIdx, track);
        return row;
    }

    private void ToggleSelection(int srcIdx)
    {
        if (!_selectedSourceIndices.Add(srcIdx))
            _selectedSourceIndices.Remove(srcIdx);
        else
            _anchorSourceIndex = srcIdx;
        Render();
    }

    private void SelectRange(int endSrcIdx)
    {
        int start = _anchorSourceIndex >= 0 ? _anchorSourceIndex : endSrcIdx;
        int lo = Math.Min(start, endSrcIdx), hi = Math.Max(start, endSrcIdx);
        _selectedSourceIndices.Clear();
        foreach (int i in _viewIndices)
            if (i >= lo && i <= hi) _selectedSourceIndices.Add(i);
        Render();
    }

    private void OnTableKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.A && Keyboard.Modifiers.HasFlag(ModifierKeys.Control))
        {
            _selectedSourceIndices.Clear();
            foreach (int i in _viewIndices) _selectedSourceIndices.Add(i);
            Render();
            e.Handled = true;
        }
        else if (e.Key == Key.Escape && _selectedSourceIndices.Count > 0)
        {
            _selectedSourceIndices.Clear();
            Render();
            e.Handled = true;
        }
        else if (e.Key == Key.Delete && _opts.OnRemoveIndices != null && _selectedSourceIndices.Count > 0)
        {
            _opts.OnRemoveIndices(_selectedSourceIndices.OrderBy(i => i).ToList());
            e.Handled = true;
        }
        else if (_viewIndices.Count > 0 && e.Key is Key.Down or Key.Up or Key.PageDown or Key.PageUp or Key.Home or Key.End)
        {
            int curView = _anchorSourceIndex >= 0 ? _viewIndices.IndexOf(_anchorSourceIndex) : -1;
            int nextView = e.Key switch
            {
                Key.Down => curView < 0 ? 0 : Math.Min(_viewIndices.Count - 1, curView + 1),
                Key.Up => curView <= 0 ? 0 : curView - 1,
                Key.PageDown => Math.Min(_viewIndices.Count - 1, Math.Max(0, curView) + 8),
                Key.PageUp => Math.Max(0, curView - 8),
                Key.Home => 0,
                Key.End => _viewIndices.Count - 1,
                _ => 0
            };
            int nextSrc = _viewIndices[nextView];
            if (Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))
            {
                SelectRange(nextSrc);
            }
            else
            {
                _selectedSourceIndices.Clear();
                _selectedSourceIndices.Add(nextSrc);
                _anchorSourceIndex = nextSrc;
                Render();
            }
            if (nextView >= 0 && nextView < _rowsPanel.Children.Count && _rowsPanel.Children[nextView] is FrameworkElement fe)
                fe.BringIntoView();
            e.Handled = true;
        }
        else if (e.Key == Key.Enter && _viewIndices.Count > 0)
        {
            int curView = _anchorSourceIndex >= 0 ? _viewIndices.IndexOf(_anchorSourceIndex) : 0;
            if (curView < 0) curView = 0;
            var viewTracks = _viewIndices.Select(i => _sourceTracks[i]).ToList();
            if (_opts.OnPlayAt != null) _opts.OnPlayAt(curView, viewTracks[curView]);
            else AppController.Current.Player.PlayContext(viewTracks, curView, _context);
            e.Handled = true;
        }
        else if ((e.Key == Key.Apps || (e.Key == Key.F10 && Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))) && _viewIndices.Count > 0)
        {
            int srcIdx = _anchorSourceIndex >= 0 ? _anchorSourceIndex : _viewIndices[0];
            int viewIdx = Math.Max(0, _viewIndices.IndexOf(srcIdx));
            if (viewIdx < _rowsPanel.Children.Count && _rowsPanel.Children[viewIdx] is FrameworkElement fe)
                OpenRowContextMenu(fe, srcIdx, _sourceTracks[srcIdx]);
            e.Handled = true;
        }
    }

    private void OpenRowContextMenu(FrameworkElement anchor, int srcIdx, Track clickedTrack)
    {
        if (!_selectedSourceIndices.Contains(srcIdx))
        {
            _selectedSourceIndices.Clear();
            _selectedSourceIndices.Add(srcIdx);
            _anchorSourceIndex = srcIdx;
        }
        var pickedIndices = _selectedSourceIndices.OrderBy(i => i).Where(i => i >= 0 && i < _sourceTracks.Count).ToList();
        var pickedTracks = pickedIndices.Select(i => _sourceTracks[i]).ToList();
        if (pickedTracks.Count == 0) pickedTracks.Add(clickedTrack);

        var cm = BuildBatchTrackContextMenu(pickedTracks, _opts.OnRemoveIndices != null ? () => _opts.OnRemoveIndices(pickedIndices) : null);
        if (anchor is Border b && b.ContextMenu != null)
        {
            b.ContextMenu.Items.Clear();
            var list = cm.Items.Cast<object>().ToList();
            cm.Items.Clear();
            foreach (var it in list) b.ContextMenu.Items.Add(it);
        }
        else
        {
            cm.PlacementTarget = anchor;
            cm.IsOpen = true;
        }
    }

    public static ContextMenu BuildBatchTrackContextMenu(List<Track> tracks, Action? onRemoveFromPlaylist = null)
    {
        var app = AppController.Current;
        bool many = tracks.Count > 1;
        var primary = tracks[0];
        var cm = new ContextMenu();

        void AddItem(string header, Action act)
        {
            var mi = new MenuItem { Header = header };
            mi.Click += (_, _) => act();
            cm.Items.Add(mi);
        }

        if (!many)
        {
            AddItem(I18n.Tr("Preview 20s"), () => _ = app.Player.StartPreviewAsync(primary));
        }

        AddItem(many ? $"{I18n.Tr("Play Next")} ({tracks.Count})" : I18n.Tr("Play Next"), () =>
        {
            for (int i = tracks.Count - 1; i >= 0; i--)
                app.Player.PlayNext(tracks[i]);
            app.Toast(I18n.Tr("Added to Play Next"));
        });
        AddItem(many ? $"{I18n.Tr("Add to Queue")} ({tracks.Count})" : I18n.Tr("Add to Queue"), () =>
        {
            app.Player.Enqueue(tracks);
            app.Toast(I18n.Tr("Added to queue"));
        });

        var addPl = new MenuItem { Header = I18n.Tr("Add to Local Playlist") };
        foreach (var pl in app.LocalLibrary.LocalPlaylists)
        {
            var plCopy = pl;
            var sub = new MenuItem { Header = plCopy.Name };
            sub.Click += (_, _) => { app.LocalLibrary.AddTracksToLocalPlaylist(plCopy.Id, tracks); app.Toast($"Added {tracks.Count} to {plCopy.Name}"); };
            addPl.Items.Add(sub);
        }
        var newPl = new MenuItem { Header = "+ " + I18n.Tr("Create New Playlist...") };
        newPl.Click += (_, _) =>
        {
            var created = app.LocalLibrary.CreateLocalPlaylist(primary.Name, tracks);
            app.Toast($"Created playlist '{created.Name}'");
        };
        addPl.Items.Add(newPl);
        cm.Items.Add(addPl);

        if (app.IsSpotifyLoggedIn && tracks.Any(t => t.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase)))
        {
            var addSp = new MenuItem { Header = I18n.Tr("Add to Spotify Playlist") };
            var myId = app.SpotifySession.ActiveAccount?.AccountId ?? "";
            var spUris = tracks.Where(t => t.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase)).Select(t => t.Id).ToList();
            foreach (var sp in app.SpotifySession.Library.Playlists.Where(p => p.Editable || p.Owned || string.Equals(p.OwnerId, myId, StringComparison.OrdinalIgnoreCase)))
            {
                var spCopy = sp;
                var sub = new MenuItem { Header = spCopy.Name };
                sub.Click += async (_, _) =>
                {
                    bool ok = await app.SpotifyApi.AddToPlaylistAsync(spCopy.Id, spUris);
                    app.Toast(ok ? $"Added {spUris.Count} to {spCopy.Name}" : $"Could not add to {spCopy.Name}");
                };
                addSp.Items.Add(sub);
            }
            cm.Items.Add(addSp);
        }

        AddItem(many ? $"{I18n.Tr("Download Offline")} ({tracks.Count})" : I18n.Tr("Download Offline"), () =>
        {
            foreach (var t in tracks) app.Downloads.QueueDownload(t);
            app.Toast($"Queued {tracks.Count} download(s)");
        });

        if (tracks.All(t => !string.IsNullOrEmpty(t.LocalPath)))
            AddItem(I18n.Tr("Edit Tags & Cover..."), () => ExtraFeatures.ShowTagEditorDialog(Application.Current.MainWindow, tracks));

        if (!many)
        {
            cm.Items.Add(new Separator());
            AddItem(app.IsTrackLiked(primary) ? I18n.Tr("Remove from Liked Songs") : I18n.Tr("Save to Liked Songs"), () => app.ToggleLike(primary));
            if (!string.IsNullOrEmpty(primary.Album.Id))
                AddItem(I18n.Tr("Go to Album"), () => app.Navigate(RouteKind.Album, primary.Album.Id, primary.Album.Name));
            var art0 = primary.Artists.FirstOrDefault(a => !string.IsNullOrEmpty(a.Name));
            if (art0 != null && !string.IsNullOrEmpty(art0.Id))
                AddItem(I18n.Tr("Go to Artist"), () => app.Navigate(RouteKind.Artist, art0.Id, art0.Name));

            AddItem(I18n.Tr("Start Track Radio"), async () =>
            {
                var recs = app.IsSpotifyLoggedIn && primary.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase)
                    ? await app.SpotifyApi.GetRadioTracksAsync(primary.Id)
                    : await app.YouTube.GetRadioRecommendationsAsync(primary, default);
                if (recs.Count > 0)
                {
                    if (recs.All(r => r.Id != primary.Id)) recs.Insert(0, primary);
                    app.Player.PlayContext(recs, 0, new PlayContext { Kind = "radio", Id = primary.Id, Name = $"{primary.Name} Radio" });
                }
            });
            AddItem(I18n.Tr("Create Station from Song..."), () =>
                RadioAndConcertsPages.ShowStationBuilderDialog(Application.Current.MainWindow, null, new StationSeed
                {
                    Kind = StationSeedKind.Track,
                    Id = primary.Id,
                    Name = primary.Name,
                    ArtistName = primary.ArtistLine
                }));

            AddItem(I18n.Tr("Credits..."), () => TrackMetadataModals.ShowCreditsModal(Application.Current.MainWindow, primary));
            AddItem(I18n.Tr("Song Info..."), () => TrackMetadataModals.ShowSongInfoModal(Application.Current.MainWindow, primary));
            AddItem(I18n.Tr("Copy Link"), () =>
            {
                string link = primary.Id.StartsWith("spotify:track:", StringComparison.Ordinal)
                    ? $"https://open.spotify.com/track/{primary.Id["spotify:track:".Length..]}"
                    : (!string.IsNullOrEmpty(primary.VideoId) ? $"https://youtu.be/{primary.VideoId}" : primary.Name);
                Clipboard.SetText(link);
                app.Toast(I18n.Tr("Link copied"));
            });

            cm.Items.Add(new Separator());
            bool snoozed = app.Player.IsSnoozed(primary, out _);
            AddItem(snoozed ? I18n.Tr("Unsnooze") : I18n.Tr("Snooze for 30 Days"), () =>
            {
                if (snoozed)
                {
                    app.Player.UnsnoozeTrack(primary.Id);
                    app.Toast($"Unsnoozed {primary.Name}");
                }
                else
                {
                    app.Player.SnoozeTrack30Days(primary);
                    app.Toast($"Snoozed {primary.Name} for 30 days");
                }
                app.RefreshCurrentRoute();
            });
            AddItem(I18n.Tr("Block Song"), () => { app.Player.BlacklistTrack(primary.Id); app.Toast($"Blocked {primary.Name}"); });
        }

        if (onRemoveFromPlaylist != null)
        {
            cm.Items.Add(new Separator());
            AddItem(many ? $"{I18n.Tr("Remove from Playlist")} ({tracks.Count})" : I18n.Tr("Remove from Playlist"), onRemoveFromPlaylist);
        }
        return cm;
    }

    private static Border MakeBadge(string text, bool accent) => new Border
    {
        Padding = new Thickness(5, 1, 5, 1),
        Margin = new Thickness(6, 0, 0, 0),
        VerticalAlignment = VerticalAlignment.Center,
        Child = new TextBlock { Text = text, FontSize = 9, FontWeight = FontWeights.Bold }.Font("FontMono").Fg(accent ? "AccentBase" : "FgSecondary")
    }.Bg(accent ? "AccentTint12" : "BgElevated").Radius("RadiusBadge");
}

internal static class EllipseExtensions
{
    public static System.Windows.Shapes.Ellipse FillAccent(this System.Windows.Shapes.Ellipse el)
    {
        el.SetResourceReference(System.Windows.Shapes.Shape.FillProperty, "AccentBase");
        return el;
    }
}
