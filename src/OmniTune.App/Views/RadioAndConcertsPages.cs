using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Services.Radio;
using OmniTune.Services.Social;

namespace OmniTune.App.Views;

public static class RadioAndConcertsPages
{
    public static UIElement BuildStationGridSection(Action? onChanged = null)
    {
        var app = AppController.Current;
        var root = new StackPanel { Margin = new Thickness(0, 0, 0, 28) };

        var headerDock = new DockPanel { Margin = new Thickness(0, 0, 0, 14) };
        var createBtn = new Button { Content = "+ " + I18n.Tr("Create Custom Station"), Height = 30 };
        createBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        createBtn.Click += (_, _) => ShowStationBuilderDialog(Application.Current.MainWindow, null, null, onSaved: _ => onChanged?.Invoke());
        DockPanel.SetDock(createBtn, Dock.Right);
        headerDock.Children.Add(createBtn);
        headerDock.Children.Add(UiFactory.SectionTitle("Your Stations (StationMix · ListenBrainz)"));
        root.Children.Add(headerDock);

        var stations = app.StationMix.Stations;
        if (stations.Count == 0)
        {
            var empty = new Border
            {
                Padding = new Thickness(18),
                BorderThickness = new Thickness(1)
            }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface");
            var esp = new StackPanel();
            esp.Children.Add(new TextBlock { Text = I18n.Tr("Build custom multi-seed stations combining up to 5 artists, songs, genres, and moods with live Familiar–Discovery tuning."), TextWrapping = TextWrapping.Wrap, FontSize = 13 }.Font("FontDisplay").Fg("FgSecondary"));
            empty.Child = esp;
            root.Children.Add(empty);
            return root;
        }

        var wrap = new WrapPanel();
        foreach (var st in stations)
            wrap.Children.Add(CreateStationCard(st, onChanged));
        root.Children.Add(wrap);
        return root;
    }

    private static Border CreateStationCard(CustomStation st, Action? onChanged)
    {
        var app = AppController.Current;
        var card = new Border
        {
            Width = 176,
            Margin = new Thickness(0, 0, 14, 14),
            Padding = new Thickness(10),
            Cursor = Cursors.Hand
        }.Bg("BgRaised").Radius("RadiusSurface");

        var stack = new StackPanel();
        var artBox = CreateMosaicBox(st.Covers, st.Name);
        stack.Children.Add(artBox);
        stack.Children.Add(new TextBlock
        {
            Text = st.Name,
            FontSize = 14,
            FontWeight = FontWeights.SemiBold,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 10, 0, 2)
        }.Font("FontDisplay").Fg("FgPrimary"));

        var seedNames = string.Join(" · ", st.Seeds.Select(s => s.Name).Take(3));
        stack.Children.Add(new TextBlock
        {
            Text = $"{(int)Math.Round(st.Discovery * 100)}% discovery" + (string.IsNullOrEmpty(seedNames) ? "" : $" · {seedNames}"),
            FontSize = 11.5,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgSecondary"));

        card.Child = stack;

        async void PlayStation()
        {
            app.Toast($"Starting station '{st.Name}'...");
            var batch = await app.GenerateStationBatchAsync(st, starting: true);
            if (batch.Count == 0)
            {
                app.Toast("Could not build tracks for this station yet.", isError: true);
                return;
            }
            st.Covers = batch.SelectMany(t => t.Album.Images).Select(i => i.Url).Where(u => !string.IsNullOrEmpty(u)).Distinct().Take(4).ToList();
            app.StationMix.SaveStation(st);
            app.Player.PlayContext(batch, 0, new PlayContext { Kind = "station", Id = st.Id, Name = st.Name });
        }

        card.MouseLeftButtonUp += (_, _) => PlayStation();

        var cm = new ContextMenu();
        var mPlay = new MenuItem { Header = I18n.Tr("Play Station") }; mPlay.Click += (_, _) => PlayStation();
        var mEdit = new MenuItem { Header = I18n.Tr("Edit Station...") }; mEdit.Click += (_, _) => ShowStationBuilderDialog(Application.Current.MainWindow, st, null, _ => onChanged?.Invoke());
        var mDel = new MenuItem { Header = I18n.Tr("Delete Station") }; mDel.Click += (_, _) => { app.StationMix.DeleteStation(st.Id); onChanged?.Invoke(); };
        cm.Items.Add(mPlay);
        cm.Items.Add(mEdit);
        cm.Items.Add(new Separator());
        cm.Items.Add(mDel);
        card.ContextMenu = cm;

        return card;
    }

    public static Border CreateMosaicBox(IReadOnlyList<string> coverUrls, string title, double size = 156, string kicker = "STATION MIX")
    {
        var box = new Border { Width = size, Height = size, ClipToBounds = true }.Bg("BgSunken").Radius("RadiusArt").ClipRounded(false);
        var root = new Grid();
        var urls = coverUrls.Where(u => !string.IsNullOrWhiteSpace(u)).Distinct().Take(4).ToList();
        if (urls.Count >= 4)
        {
            var g = new Grid();
            g.RowDefinitions.Add(new RowDefinition());
            g.RowDefinitions.Add(new RowDefinition());
            g.ColumnDefinitions.Add(new ColumnDefinition());
            g.ColumnDefinitions.Add(new ColumnDefinition());
            for (int i = 0; i < 4; i++)
            {
                var img = ImageLoader.CreateImage([new MediaImage { Url = urls[i], Width = 250, Height = 250 }], 180, Stretch.UniformToFill);
                Grid.SetRow(img, i / 2);
                Grid.SetColumn(img, i % 2);
                g.Children.Add(img);
            }
            root.Children.Add(g);
        }
        else if (urls.Count > 0)
        {
            root.Children.Add(ImageLoader.CreateImage([new MediaImage { Url = urls[0], Width = 300, Height = 300 }], 300, Stretch.UniformToFill));
        }

        var band = new Border
        {
            VerticalAlignment = VerticalAlignment.Bottom,
            Padding = new Thickness(8, 6, 8, 6),
            BorderThickness = new Thickness(0, 2, 0, 0)
        }.Bg("ScrimHeavyBrush").Border("AccentBase");
        var bsp = new StackPanel();
        bsp.Children.Add(new TextBlock { Text = kicker, FontSize = 8.5, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("AccentBase"));
        bsp.Children.Add(new TextBlock { Text = title, FontSize = 12, FontWeight = FontWeights.Bold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
        band.Child = bsp;
        root.Children.Add(band);

        box.Child = root;
        return box;
    }

    public static void ShowStationBuilderDialog(
        Window? owner,
        CustomStation? existing,
        StationSeed? initialSeed,
        Action<CustomStation>? onSaved = null)
    {
        var app = AppController.Current;
        var draft = existing != null
            ? new CustomStation
            {
                Id = existing.Id,
                Name = existing.Name,
                Seeds = existing.Seeds.Select(s => new StationSeed { Kind = s.Kind, Id = s.Id, Mbid = s.Mbid, Name = s.Name, ArtistName = s.ArtistName, ImageUrl = s.ImageUrl }).ToList(),
                Discovery = existing.Discovery,
                EraFrom = existing.EraFrom,
                EraTo = existing.EraTo,
                CreatedUnix = existing.CreatedUnix,
                Covers = [.. existing.Covers]
            }
            : new CustomStation { Name = initialSeed != null ? $"{initialSeed.Name} Mix" : "Custom Mix", Discovery = 0.45 };

        if (existing == null && initialSeed != null && draft.Seeds.All(s => s.Name != initialSeed.Name))
            draft.Seeds.Add(initialSeed);

        var win = new Window
        {
            Title = existing == null ? I18n.Tr("Create Custom Station") : I18n.Tr("Edit Station"),
            Width = 640,
            Height = 640,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var outer = new DockPanel { Margin = new Thickness(24) };

        // Top
        var topPanel = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
        topPanel.Children.Add(UiFactory.MonoLabel("STATION MIX BUILDER · MAX 5 SEEDS"));
        var nameBox = new TextBox { Text = draft.Name, Margin = new Thickness(0, 6, 0, 0), Padding = new Thickness(8, 6, 8, 6) };
        topPanel.Children.Add(nameBox);
        DockPanel.SetDock(topPanel, Dock.Top);
        outer.Children.Add(topPanel);

        // Footer
        var footer = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
        var cancelBtn = new Button { Content = I18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        cancelBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        cancelBtn.Click += (_, _) => win.Close();
        var saveBtn = new Button { Content = I18n.Tr("Save & Start Station") };
        saveBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        footer.Children.Add(cancelBtn);
        footer.Children.Add(saveBtn);
        DockPanel.SetDock(footer, Dock.Bottom);
        outer.Children.Add(footer);

        var body = new StackPanel();
        var seedWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 12) };

        void RefreshSeeds()
        {
            seedWrap.Children.Clear();
            foreach (var seed in draft.Seeds.ToList())
            {
                var sc = seed;
                var chip = new Border
                {
                    Padding = new Thickness(10, 5, 8, 5),
                    Margin = new Thickness(0, 0, 6, 6),
                    BorderThickness = new Thickness(1),
                    Cursor = Cursors.Hand
                }.Bg("AccentTint12").Border("AccentBase").Radius("RadiusBadge");
                var row = new StackPanel { Orientation = Orientation.Horizontal };
                row.Children.Add(new TextBlock { Text = $"{sc.Kind.ToString().ToUpperInvariant()}: {sc.Name}  ✕", FontSize = 11.5, FontWeight = FontWeights.SemiBold }.Font("FontMono").Fg("AccentBase"));
                chip.Child = row;
                chip.MouseLeftButtonUp += (_, _) => { draft.Seeds.Remove(sc); RefreshSeeds(); };
                seedWrap.Children.Add(chip);
            }
            if (draft.Seeds.Count == 0)
                seedWrap.Children.Add(new TextBlock { Text = I18n.Tr("Pick at least 1 seed below."), FontSize = 12 }.Fg("FgTertiary"));
        }

        void AddSeed(StationSeed s)
        {
            if (draft.Seeds.Count >= StationMixService.MaxSeeds)
            {
                app.Toast($"Maximum {StationMixService.MaxSeeds} seeds allowed.", isError: true);
                return;
            }
            if (draft.Seeds.Any(x => x.Kind == s.Kind && string.Equals(x.Name, s.Name, StringComparison.OrdinalIgnoreCase)))
                return;
            draft.Seeds.Add(s);
            RefreshSeeds();
        }

        body.Children.Add(UiFactory.MonoLabel("SELECTED SEEDS"));
        body.Children.Add(seedWrap);
        RefreshSeeds();

        // Live Artist/Track Search
        body.Children.Add(UiFactory.MonoLabel("SEARCH ARTISTS OR SONGS").ApplyMargin(0, 6, 0, 4));
        var searchBox = new TextBox { Padding = new Thickness(8, 6, 8, 6), Margin = new Thickness(0, 0, 0, 8) };
        var searchResults = new WrapPanel { Margin = new Thickness(0, 0, 0, 12) };
        body.Children.Add(searchBox);
        body.Children.Add(searchResults);

        DispatcherTimer? debounce = null;
        searchBox.TextChanged += (_, _) =>
        {
            debounce?.Stop();
            var q = searchBox.Text.Trim();
            if (q.Length < 2) { searchResults.Children.Clear(); return; }
            debounce = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(350) };
            debounce.Tick += async (_, _) =>
            {
                debounce.Stop();
                var res = await app.YtMusic.SearchAllAsync(q);
                searchResults.Children.Clear();
                foreach (var a in res.Artists.Take(4))
                {
                    var chip = MakePickChip($"Artist: {a.Title}", () => AddSeed(new StationSeed { Kind = StationSeedKind.Artist, Id = a.Id, Name = a.Title, ImageUrl = MediaImage.Pick(a.Images, 200)?.Url ?? "" }));
                    searchResults.Children.Add(chip);
                }
                foreach (var t in res.Songs.Take(4))
                {
                    var chip = MakePickChip($"Song: {t.Name} ({t.ArtistLine})", () => AddSeed(new StationSeed { Kind = StationSeedKind.Track, Id = t.Id, Name = t.Name, ArtistName = t.ArtistLine, ImageUrl = MediaImage.Pick(t.Album.Images, 200)?.Url ?? "" }));
                    searchResults.Children.Add(chip);
                }
            };
            debounce.Start();
        };

        // 18 Genres
        body.Children.Add(UiFactory.MonoLabel("GENRES").ApplyMargin(0, 4, 0, 6));
        var genreWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 12) };
        foreach (var g in StationMixService.Genres)
            genreWrap.Children.Add(MakePickChip(g, () => AddSeed(new StationSeed { Kind = StationSeedKind.Tag, Name = g })));
        body.Children.Add(genreWrap);

        // 9 Moods
        body.Children.Add(UiFactory.MonoLabel("MOODS").ApplyMargin(0, 4, 0, 6));
        var moodWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
        foreach (var m in StationMixService.Moods)
            moodWrap.Children.Add(MakePickChip(m, () => AddSeed(new StationSeed { Kind = StationSeedKind.Mood, Name = m })));
        body.Children.Add(moodWrap);

        // Discovery Slider (Familiar <-> Discovery)
        var discLabel = UiFactory.MonoLabel($"DISCOVERY MIX: {(int)Math.Round(draft.Discovery * 100)}% DISCOVERY / {(int)Math.Round(StationMixService.FamiliarShare(draft.Discovery) * 100)}% FAMILIAR");
        body.Children.Add(discLabel);
        var slider = new Slider { Minimum = 0, Maximum = 100, Value = draft.Discovery * 100, TickFrequency = 5, Margin = new Thickness(0, 4, 0, 14) };
        slider.ValueChanged += (_, _) =>
        {
            draft.Discovery = slider.Value / 100.0;
            discLabel.Text = $"DISCOVERY MIX: {(int)Math.Round(draft.Discovery * 100)}% DISCOVERY / {(int)Math.Round(StationMixService.FamiliarShare(draft.Discovery) * 100)}% FAMILIAR";
        };
        body.Children.Add(slider);

        // Era Decade Range
        body.Children.Add(UiFactory.MonoLabel("ERA DECADE RANGE (OPTIONAL)"));
        var eraRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 6, 0, 0) };
        var fromBox = new TextBox { Width = 90, Text = draft.EraFrom > 0 ? draft.EraFrom.ToString() : "", Margin = new Thickness(0, 0, 10, 0), Padding = new Thickness(6, 4, 6, 4), ToolTip = "Start year e.g. 1990" };
        var toBox = new TextBox { Width = 90, Text = draft.EraTo > 0 ? draft.EraTo.ToString() : "", Padding = new Thickness(6, 4, 6, 4), ToolTip = "End year e.g. 2010" };
        eraRow.Children.Add(fromBox);
        eraRow.Children.Add(new TextBlock { Text = "–", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) }.Fg("FgSecondary"));
        eraRow.Children.Add(toBox);
        body.Children.Add(eraRow);

        saveBtn.Click += async (_, _) =>
        {
            if (draft.Seeds.Count == 0)
            {
                app.Toast("Select at least 1 seed first.", isError: true);
                return;
            }
            draft.Name = string.IsNullOrWhiteSpace(nameBox.Text) ? "Custom Mix" : nameBox.Text.Trim();
            draft.EraFrom = int.TryParse(fromBox.Text, out var ef) ? Math.Clamp(ef, 1900, 2100) : 0;
            draft.EraTo = int.TryParse(toBox.Text, out var et) ? Math.Clamp(et, 1900, 2100) : 0;
            var saved = app.StationMix.SaveStation(draft);
            onSaved?.Invoke(saved);
            win.Close();

            var batch = await app.GenerateStationBatchAsync(saved, starting: true);
            if (batch.Count > 0)
                app.Player.PlayContext(batch, 0, new PlayContext { Kind = "station", Id = saved.Id, Name = saved.Name });
        };

        outer.Children.Add(new ScrollViewer { Content = body, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll());
        win.Content = outer;
        win.ShowDialog();
    }

    private static Button MakePickChip(string label, Action onClick)
    {
        var btn = new Button { Content = label, Height = 26, Padding = new Thickness(10, 0, 10, 0), Margin = new Thickness(0, 0, 6, 6) };
        btn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        btn.Click += (_, _) => onClick();
        return btn;
    }

    public static UIElement BuildConcertsSection(List<Concert> concerts, string artistId, string artistName)
    {
        var panel = new StackPanel { Margin = new Thickness(0, 22, 0, 8) };
        var headDock = new DockPanel { Margin = new Thickness(0, 0, 0, 10) };
        if (concerts.Count > 5)
        {
            var viewAll = new Button { Content = I18n.Tr("View all"), Height = 26 };
            viewAll.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
            viewAll.Click += (_, _) => AppController.Current.Navigate(RouteKind.Artist, $"concerts:{artistId}", $"{artistName} · Concerts");
            DockPanel.SetDock(viewAll, Dock.Right);
            headDock.Children.Add(viewAll);
        }
        headDock.Children.Add(UiFactory.SectionTitle($"{I18n.Tr("Concerts")} ({concerts.Count})"));
        panel.Children.Add(headDock);

        var cities = ArtistEventsService.ParseCities(AppSettings.Current.ConcertCities);
        foreach (var c in concerts.Take(5))
            panel.Children.Add(CreateConcertRow(c, cities));
        return panel;
    }

    public static UIElement BuildArtistConcertsPage(string rawId, string fallbackTitle)
    {
        string artistId = rawId.StartsWith("concerts:", StringComparison.OrdinalIgnoreCase)
            ? rawId["concerts:".Length..]
            : rawId;
        var root = new StackPanel { Margin = new Thickness(44, 32, 44, 48) };
        var backBtn = new Button { Content = "← " + I18n.Tr("Back to Artist"), Height = 28, HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(0, 0, 0, 14) };
        backBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        backBtn.Click += (_, _) => AppController.Current.Navigate(RouteKind.Artist, artistId, fallbackTitle);
        root.Children.Add(backBtn);
        root.Children.Add(UiFactory.MonoLabel("TOUR DATES & CONCERTS"));
        root.Children.Add(new TextBlock { Text = fallbackTitle, FontSize = 32, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 4, 0, 18) }.Font("FontDisplay").Fg("FgPrimary"));

        var list = new StackPanel();
        list.Children.Add(new TextBlock { Text = I18n.Tr("Loading tour dates...") }.Fg("FgSecondary"));
        root.Children.Add(list);

        _ = Task.Run(async () =>
        {
            var (artistConcerts, _, _) = await AppController.Current.SpotifyApi.GetArtistConcertsAsync(artistId, includeNearby: true);
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                list.Children.Clear();
                if (artistConcerts.Count == 0)
                {
                    list.Children.Add(new TextBlock { Text = I18n.Tr("No upcoming concerts listed.") }.Fg("FgSecondary"));
                    return;
                }
                var cities = ArtistEventsService.ParseCities(AppSettings.Current.ConcertCities);
                foreach (var c in artistConcerts)
                    list.Children.Add(CreateConcertRow(c, cities));
            });
        });

        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static Border CreateConcertRow(Concert c, IReadOnlyList<string> cities)
    {
        bool nearby = ArtistEventsService.InCities(c, cities);
        var row = new Border
        {
            Height = 64,
            Margin = new Thickness(0, 0, 0, 8),
            Padding = new Thickness(12, 8, 12, 8),
            BorderThickness = new Thickness(1),
            Cursor = Cursors.Hand
        }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface");

        var g = new Grid();
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(56) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        DateTimeOffset.TryParse(c.StartsAt, out var dt);
        var calBox = new Border
        {
            Width = 48,
            Height = 48,
            BorderThickness = new Thickness(1)
        }.Bg("BgSunken").Border("HairControl").Radius("RadiusArt");
        var calSp = new StackPanel { VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        calSp.Children.Add(new TextBlock { Text = dt == default ? "---" : dt.ToString("MMM").ToUpperInvariant(), FontSize = 9.5, FontWeight = FontWeights.Bold, HorizontalAlignment = HorizontalAlignment.Center }.Font("FontMono").Fg("AccentBase"));
        calSp.Children.Add(new TextBlock { Text = dt == default ? "--" : dt.ToString("dd"), FontSize = 15, FontWeight = FontWeights.Bold, HorizontalAlignment = HorizontalAlignment.Center }.Font("FontMono").Fg("FgPrimary"));
        calBox.Child = calSp;
        Grid.SetColumn(calBox, 0);
        g.Children.Add(calBox);

        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 8, 0) };
        var topLine = new StackPanel { Orientation = Orientation.Horizontal };
        topLine.Children.Add(new TextBlock { Text = string.IsNullOrEmpty(c.Title) ? c.Venue : c.Title, FontSize = 14, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
        if (nearby)
        {
            topLine.Children.Add(new Border { Padding = new Thickness(5, 1, 5, 1), Margin = new Thickness(8, 0, 0, 0), Child = new TextBlock { Text = "NEARBY", FontSize = 9, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("AccentBase") }.Bg("AccentTint12").Radius("RadiusBadge"));
        }
        else if (c.Festival)
        {
            topLine.Children.Add(new Border { Padding = new Thickness(5, 1, 5, 1), Margin = new Thickness(8, 0, 0, 0), BorderThickness = new Thickness(1), Child = new TextBlock { Text = "FESTIVAL", FontSize = 9 }.Font("FontMono").Fg("FgSecondary") }.Border("HairControl").Radius("RadiusBadge"));
        }
        info.Children.Add(topLine);
        info.Children.Add(new TextBlock { Text = $"{c.Venue} · {c.City}".Trim(' ', '·'), FontSize = 12 }.Font("FontDisplay").Fg("FgSecondary"));
        Grid.SetColumn(info, 1);
        g.Children.Add(info);

        var arrow = new SvgIcon { IconName = "chevron-right", IconSize = 14, Width = 14, Height = 14, VerticalAlignment = VerticalAlignment.Center }.Tint("FgTertiary");
        Grid.SetColumn(arrow, 2);
        g.Children.Add(arrow);

        row.Child = g;
        row.MouseLeftButtonUp += async (_, _) => await OpenConcertTicketsAsync(c, row);
        return row;
    }

    public static async Task OpenConcertTicketsAsync(Concert c, FrameworkElement anchor)
    {
        var offers = await AppController.Current.SpotifyApi.GetConcertOffersAsync(c.Id);
        if (offers.Count == 0)
        {
            var url = !string.IsNullOrEmpty(c.TicketUrl) ? c.TicketUrl : $"https://open.spotify.com/concert/{c.Id.Replace("spotify:concert:", "", StringComparison.Ordinal)}";
            try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(url) { UseShellExecute = true }); } catch { }
            return;
        }
        if (offers.Count == 1)
        {
            try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(offers[0].Url) { UseShellExecute = true }); } catch { }
            return;
        }
        var cm = new ContextMenu();
        foreach (var (prov, url, sold) in offers)
        {
            var mi = new MenuItem { Header = sold ? $"{prov} (Sold out)" : prov };
            mi.Click += (_, _) => { try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(url) { UseShellExecute = true }); } catch { } };
            cm.Items.Add(mi);
        }
        cm.Items.Add(new Separator());
        var spItem = new MenuItem { Header = "View on Spotify" };
        spItem.Click += (_, _) =>
        {
            var url = $"https://open.spotify.com/concert/{c.Id.Replace("spotify:concert:", "", StringComparison.Ordinal)}";
            try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(url) { UseShellExecute = true }); } catch { }
        };
        cm.Items.Add(spItem);
        cm.PlacementTarget = anchor;
        cm.IsOpen = true;
    }
}
