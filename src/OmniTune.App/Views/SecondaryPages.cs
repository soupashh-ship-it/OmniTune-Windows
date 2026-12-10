using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Theme;
using OmniTune.Services.Analytics;
using SkiaSharp;

namespace OmniTune.App.Views;

/// <summary>
/// Full implementations for ProfilePage, SmartListsPage, RuleListsPage (+ nested RuleEditor),
/// and fullscreen 10-slide animated YearReviewStoryOverlay.
/// </summary>
public static class SecondaryPages
{
    // -------------------------------------------------------------------------
    // 1. PROFILE PAGE (User Profile & Public Playlists)
    // -------------------------------------------------------------------------
    public static UIElement BuildProfilePage(string userId, string fallbackTitle)
    {
        var app = AppController.Current;
        var root = new StackPanel();
        var skelWrap = new StackPanel { Margin = new Thickness(44, 32, 44, 0) };
        skelWrap.Children.Add(ShimmerSurface.CreateSkeletonHeader());
        skelWrap.Children.Add(ShimmerSurface.CreateSkeletonCards(4));
        root.Children.Add(skelWrap);

        _ = Task.Run(async () =>
        {
            string targetId = userId;
            if (string.IsNullOrWhiteSpace(targetId) && app.SpotifySession.ActiveAccount != null)
                targetId = $"spotify:user:{app.SpotifySession.ActiveAccount.AccountId}";

            if (!app.IsSpotifyLoggedIn)
            {
                await Application.Current.Dispatcher.InvokeAsync(() =>
                {
                    root.Children.Clear();
                    root.Children.Add(new TextBlock
                    {
                        Text = I18n.Tr("Connect your Spotify account in Settings to view user profiles."),
                        Margin = new Thickness(44, 32, 44, 0),
                        FontSize = 15
                    }.Fg("FgSecondary"));
                });
                return;
            }

            var profileTask = app.SpotifyApi.GetUserProfileAsync(targetId);
            var plsTask = app.SpotifyApi.GetUserPublicPlaylistsAsync(targetId, 0, 50);
            await Task.WhenAll(profileTask, plsTask);

            var prof = profileTask.Result;
            var (playlists, totalPls, nextOffset) = plsTask.Result;
            if (prof != null && prof.PublicPlaylists < 0)
                prof.PublicPlaylists = totalPls;

            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                root.Children.Clear();
                if (prof == null)
                {
                    var errPanel = new StackPanel { Margin = new Thickness(44, 32, 44, 0) };
                    errPanel.Children.Add(new TextBlock { Text = I18n.Tr("Profile not found."), FontSize = 16, FontWeight = FontWeights.SemiBold }.Fg("FgPrimary"));
                    var retry = new Button { Content = I18n.Tr("Retry"), Margin = new Thickness(0, 12, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
                    retry.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
                    retry.Click += (_, _) => app.RefreshCurrentRoute();
                    errPanel.Children.Add(retry);
                    root.Children.Add(errPanel);
                    return;
                }

                var headerWrap = new Border
                {
                    Padding = new Thickness(44, 36, 44, 28),
                    BorderThickness = new Thickness(0, 0, 0, 1),
                    Margin = new Thickness(0, 0, 0, 24)
                }.Border("HairSubtle");

                var hGrid = new Grid();
                hGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(136) });
                hGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(28) });
                hGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

                var avatar = new Border
                {
                    Width = 136, Height = 136,
                    CornerRadius = new CornerRadius(9999),
                    ClipToBounds = true,
                    Child = UiFactory.LoadArt(prof.Images, 300)
                }.Bg("BgRaised").ClipRounded(isCircle: true);
                Grid.SetColumn(avatar, 0);
                hGrid.Children.Add(avatar);

                var meta = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                var kickerRow = new StackPanel { Orientation = Orientation.Horizontal };
                kickerRow.Children.Add(UiFactory.MonoLabel("PROFILE"));
                if (prof.IsVerified)
                {
                    kickerRow.Children.Add(new Border
                    {
                        Padding = new Thickness(6, 1, 6, 1),
                        Margin = new Thickness(8, 0, 0, 0),
                        Child = new TextBlock { Text = "VERIFIED", FontSize = 9, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("AccentBase")
                    }.Bg("AccentTint12").Radius("RadiusBadge"));
                }
                meta.Children.Add(kickerRow);
                meta.Children.Add(new TextBlock
                {
                    Text = prof.Name,
                    FontSize = 44,
                    FontWeight = FontWeights.ExtraBold,
                    TextTrimming = TextTrimming.CharacterEllipsis,
                    Margin = new Thickness(0, 6, 0, 6)
                }.Font("FontDisplay").Fg("FgPrimary"));

                var parts = new List<string>();
                if (prof.Followers >= 0) parts.Add($"{prof.Followers:N0} followers");
                if (prof.Following >= 0) parts.Add($"{prof.Following:N0} following");
                if (prof.PublicPlaylists >= 0) parts.Add($"{prof.PublicPlaylists:N0} public playlists");
                if (parts.Count > 0)
                    meta.Children.Add(UiFactory.MonoLabel(string.Join(" · ", parts)));

                Grid.SetColumn(meta, 2);
                hGrid.Children.Add(meta);
                headerWrap.Child = hGrid;
                root.Children.Add(headerWrap);

                var body = new StackPanel { Margin = new Thickness(44, 0, 44, 48) };
                if (playlists.Count == 0)
                {
                    body.Children.Add(new TextBlock { Text = I18n.Tr("No public playlists."), FontSize = 14 }.Fg("FgSecondary"));
                    root.Children.Add(body);
                    return;
                }

                body.Children.Add(UiFactory.SectionTitle("Public playlists").ApplyMargin(0, 0, 0, 14));
                var grid = new WrapPanel();
                var seenIds = new HashSet<string>(StringComparer.Ordinal);
                void AppendPlaylists(IEnumerable<Playlist> batch)
                {
                    foreach (var pl in batch)
                    {
                        if (!seenIds.Add(pl.Id)) continue;
                        var item = new CardItem
                        {
                            Kind = CardKind.Playlist,
                            Id = pl.Id,
                            Title = pl.Name,
                            Subtitle = pl.OwnerName,
                            Images = pl.Images
                        };
                        grid.Children.Add(UiFactory.CreateMediaCard(item,
                            c => app.Navigate(RouteKind.Playlist, c.Id, c.Title),
                            async c =>
                            {
                                var trs = await app.SpotifyApi.GetPlaylistTracksAsync(c.Id);
                                if (trs.Count > 0) app.Player.PlayContext(trs, 0, new PlayContext { Kind = "playlist", Id = c.Id, Name = c.Title });
                            }));
                    }
                }
                AppendPlaylists(playlists);
                body.Children.Add(grid);

                if (nextOffset >= 0)
                {
                    int cursor = nextOffset;
                    var moreBtn = new Button { Content = I18n.Tr("Load more"), Margin = new Thickness(0, 12, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
                    moreBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
                    moreBtn.Click += async (_, _) =>
                    {
                        moreBtn.IsEnabled = false;
                        var (more, _, next) = await app.SpotifyApi.GetUserPublicPlaylistsAsync(targetId, cursor, 50);
                        AppendPlaylists(more);
                        cursor = next;
                        if (cursor < 0) moreBtn.Visibility = Visibility.Collapsed;
                        else moreBtn.IsEnabled = true;
                    };
                    body.Children.Add(moreBtn);
                }

                root.Children.Add(body);
            });
        });

        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    // -------------------------------------------------------------------------
    // 2. SMART LISTS PAGE & DETAIL VIEW
    // -------------------------------------------------------------------------
    public static UIElement BuildSmartListsPage(string routeId, string fallbackTitle)
    {
        if (routeId.StartsWith("rule:", StringComparison.OrdinalIgnoreCase))
            return BuildRuleListDetailPage(routeId["rule:".Length..]);
        if (routeId.StartsWith("rule-edit:", StringComparison.OrdinalIgnoreCase))
            return BuildRuleEditorPage(routeId["rule-edit:".Length..]);
        if (string.Equals(routeId, "rule-new", StringComparison.OrdinalIgnoreCase))
            return BuildRuleEditorPage(null);

        if (!string.IsNullOrWhiteSpace(routeId))
            return BuildSmartMixDetailPage(routeId, fallbackTitle);

        var app = AppController.Current;
        var root = new StackPanel { Margin = new Thickness(44, 32, 44, 48) };
        root.Children.Add(UiFactory.MonoLabel("DYNAMIC PERSONALIZED MIXES"));
        root.Children.Add(new TextBlock
        {
            Text = I18n.Tr("Made for you"),
            FontSize = 36,
            FontWeight = FontWeights.ExtraBold,
            Margin = new Thickness(0, 6, 0, 18)
        }.Font("FontDisplay").Fg("FgPrimary"));

        var wrap = new WrapPanel();
        wrap.Children.Add(new TextBlock { Text = I18n.Tr("Building your mixes...") }.Fg("FgSecondary"));
        root.Children.Add(wrap);

        _ = Task.Run(async () =>
        {
            var mixes = await app.GetSmartMixesAsync();
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                wrap.Children.Clear();
                if (mixes.Count == 0)
                {
                    wrap.Children.Add(new TextBlock { Text = I18n.Tr("Play or like a few more tracks to unlock personalized Smart Mixes.") }.Fg("FgSecondary"));
                    return;
                }
                foreach (var mix in mixes)
                    wrap.Children.Add(CreateSmartMixCard(mix));
            });
        });

        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static Border CreateSmartMixCard(SmartMix mix)
    {
        var app = AppController.Current;
        var urls = mix.Tracks.SelectMany(t => t.Album.Images).Select(i => i.Url).Where(u => !string.IsNullOrEmpty(u)).Distinct().Take(4).ToList();
        string kicker = mix.Kind == SmartMixKind.Year ? "YEAR IN REVIEW" : "MADE FOR YOU";

        var card = new Border
        {
            Width = 176,
            Margin = new Thickness(0, 0, 14, 14),
            Padding = new Thickness(10),
            Cursor = Cursors.Hand
        }.Bg("BgRaised").Radius("RadiusSurface");

        var sp = new StackPanel();
        sp.Children.Add(RadioAndConcertsPages.CreateMosaicBox(urls, mix.Name, 156, kicker));
        sp.Children.Add(new TextBlock { Text = mix.Name, FontSize = 14, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 10, 0, 2) }.Font("FontDisplay").Fg("FgPrimary"));
        sp.Children.Add(new TextBlock { Text = string.IsNullOrEmpty(mix.Subtitle) ? $"{mix.Tracks.Count} songs" : mix.Subtitle, FontSize = 11.5, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgSecondary"));
        card.Child = sp;

        card.MouseLeftButtonUp += (_, _) => app.Navigate(RouteKind.SmartLists, mix.Id, mix.Name);
        return card;
    }

    private static UIElement BuildSmartMixDetailPage(string mixId, string fallbackTitle)
    {
        var app = AppController.Current;
        var hostGrid = new Grid();
        var root = new StackPanel { Margin = new Thickness(44, 28, 44, 48) };
        root.Children.Add(ShimmerSurface.CreateSkeletonHeader());
        root.Children.Add(ShimmerSurface.CreateSkeletonRows(7));
        var sv = new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
        hostGrid.Children.Add(sv);

        _ = Task.Run(async () =>
        {
            var mixes = await app.GetSmartMixesAsync();
            var mix = mixes.FirstOrDefault(m => string.Equals(m.Id, mixId, StringComparison.OrdinalIgnoreCase));
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                root.Children.Clear();
                if (mix == null)
                {
                    root.Children.Add(new TextBlock { Text = I18n.Tr("Mix not available yet.") }.Fg("FgSecondary"));
                    return;
                }
                var ctx = new PlayContext { Kind = "smart", Id = mix.Id, Name = mix.Name };
                var urls = mix.Tracks.SelectMany(t => t.Album.Images).Select(i => i.Url).Where(u => !string.IsNullOrEmpty(u)).Distinct().Take(4).ToList();

                var headerGrid = new Grid { Margin = new Thickness(0, 0, 0, 24) };
                headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(210) });
                headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(28) });
                headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

                var mosaic = RadioAndConcertsPages.CreateMosaicBox(urls, mix.Name, 210, mix.Kind == SmartMixKind.Year ? "YEAR TOP" : "SMART MIX");
                Grid.SetColumn(mosaic, 0);
                headerGrid.Children.Add(mosaic);

                var info = new StackPanel { VerticalAlignment = VerticalAlignment.Bottom };
                info.Children.Add(UiFactory.MonoLabel(mix.Kind.ToString().ToUpperInvariant()));
                info.Children.Add(new TextBlock { Text = mix.Name, FontSize = 44, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 6, 0, 6) }.Font("FontDisplay").Fg("FgPrimary"));
                int totalMs = mix.Tracks.Sum(t => Math.Max(0, t.DurationMs));
                info.Children.Add(new TextBlock { Text = $"{mix.Subtitle} · {mix.Tracks.Count} songs · {totalMs / 60000} min".Trim(' ', '·'), FontSize = 13.5, Margin = new Thickness(0, 0, 0, 16) }.Font("FontDisplay").Fg("FgSecondary"));

                var actions = new StackPanel { Orientation = Orientation.Horizontal };
                var playBtn = new Button { Content = I18n.Tr("Play"), Margin = new Thickness(0, 0, 10, 0) };
                playBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
                playBtn.Click += (_, _) => app.Player.PlayContext(mix.Tracks, 0, ctx);

                var savePlBtn = new Button { Content = I18n.Tr("Save as Playlist"), Margin = new Thickness(0, 0, 10, 0) };
                savePlBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
                savePlBtn.Click += (_, _) =>
                {
                    var pl = app.LocalLibrary.CreateLocalPlaylist(mix.Name, mix.Tracks);
                    app.Toast($"Saved '{pl.Name}' ({pl.TotalTracks} tracks)");
                    app.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
                };
                actions.Children.Add(playBtn);
                actions.Children.Add(savePlBtn);
                info.Children.Add(actions);

                Grid.SetColumn(info, 2);
                headerGrid.Children.Add(info);
                root.Children.Add(headerGrid);

                var table = RichTrackTable.Create(mix.Tracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                table.AttachStickyHeader(sv, hostGrid);
                root.Children.Add(table.Element);
            });
        });

        return hostGrid;
    }

    // -------------------------------------------------------------------------
    // 3. RULE LISTS PAGE + NESTED ALL/ANY BUILDER & LIVE PREVIEW
    // -------------------------------------------------------------------------
    public static UIElement BuildRuleListsPage()
    {
        var app = AppController.Current;
        var root = new StackPanel { Margin = new Thickness(44, 32, 44, 48) };

        var headDock = new DockPanel { Margin = new Thickness(0, 0, 0, 18) };
        var btns = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        var syncBtn = new Button { Content = I18n.Tr("Sync Sources"), Margin = new Thickness(0, 0, 8, 0), Height = 30 };
        syncBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        syncBtn.Click += async (_, _) =>
        {
            app.Toast(I18n.Tr("Syncing library & Spotify sources for Rule Playlists..."));
            await app.SyncRuleSourcesAsync(force: true);
            app.RefreshCurrentRoute();
        };

        var impBtn = new Button { Content = I18n.Tr("Import JSON..."), Margin = new Thickness(0, 0, 8, 0), Height = 30 };
        impBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        impBtn.Click += (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "Rule List JSON|*.json" };
            if (dlg.ShowDialog() != true) return;
            var (imported, err) = RuleListsService.ImportJson(File.ReadAllText(dlg.FileName));
            if (imported == null)
            {
                app.Toast(err ?? "Invalid rule list JSON", isError: true);
                return;
            }
            app.RuleLists.Add(imported);
            app.Navigate(RouteKind.SmartLists, $"rule-edit:{imported.Id}", imported.Name);
        };

        var newBtn = new Button { Content = "+ " + I18n.Tr("New Rule Playlist"), Height = 30 };
        newBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        newBtn.Click += (_, _) => app.Navigate(RouteKind.SmartLists, "rule-new", "New Rule Playlist");

        btns.Children.Add(syncBtn);
        btns.Children.Add(impBtn);
        btns.Children.Add(newBtn);
        DockPanel.SetDock(btns, Dock.Right);
        headDock.Children.Add(btns);

        var titleStack = new StackPanel();
        titleStack.Children.Add(UiFactory.MonoLabel("DYNAMIC SMART RULE PLAYLISTS · 20 FIELDS · 22 OPS"));
        titleStack.Children.Add(new TextBlock { Text = I18n.Tr("Rule Playlists"), FontSize = 36, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 6, 0, 0) }.Font("FontDisplay").Fg("FgPrimary"));
        headDock.Children.Add(titleStack);
        root.Children.Add(headDock);

        var pool = app.BuildRulePool();
        if (app.RuleLists.Lists.Count == 0)
        {
            root.Children.Add(new Border
            {
                Padding = new Thickness(18),
                Margin = new Thickness(0, 8, 0, 12),
                BorderThickness = new Thickness(1),
                Child = new TextBlock { Text = I18n.Tr("No rule playlists yet. Click '+ New Rule Playlist' or 'Import JSON...' to build dynamic nested rules."), TextWrapping = TextWrapping.Wrap }.Fg("FgSecondary")
            }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface"));
        }
        foreach (var rl in app.RuleLists.Lists)
        {
            var ruleList = rl;
            var eval = RuleListsService.Evaluate(ruleList, pool);
            var card = new Border
            {
                Padding = new Thickness(18),
                Margin = new Thickness(0, 0, 0, 12),
                BorderThickness = new Thickness(1),
                Cursor = Cursors.Hand
            }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface");

            var dp = new DockPanel();
            var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };

            var playBtn = new Button { Content = I18n.Tr("Play"), Margin = new Thickness(0, 0, 6, 0), Height = 30 };
            playBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
            playBtn.Click += (_, e) => { e.Handled = true; app.Player.PlayContext(eval.Tracks, 0, new PlayContext { Kind = "smart", Id = $"rule:{ruleList.Id}", Name = ruleList.Name }); };

            var editBtn = new Button { Content = I18n.Tr("Edit"), Margin = new Thickness(0, 0, 6, 0), Height = 30 };
            editBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            editBtn.Click += (_, e) => { e.Handled = true; app.Navigate(RouteKind.SmartLists, $"rule-edit:{ruleList.Id}", ruleList.Name); };

            var dupBtn = new Button { Content = I18n.Tr("Duplicate"), Margin = new Thickness(0, 0, 6, 0), Height = 30 };
            dupBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
            dupBtn.Click += (_, e) =>
            {
                e.Handled = true;
                var copy = app.RuleLists.Duplicate(ruleList.Id);
                if (copy != null) app.Navigate(RouteKind.SmartLists, $"rule-edit:{copy.Id}", copy.Name);
            };

            var expBtn = new Button { Content = I18n.Tr("Export"), Margin = new Thickness(0, 0, 6, 0), Height = 30 };
            expBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
            expBtn.Click += (_, e) =>
            {
                e.Handled = true;
                var dlg = new SaveFileDialog { Filter = "Rule List JSON|*.json", FileName = $"{ThemeStudioDialogsSlug(ruleList.Name)}.json" };
                if (dlg.ShowDialog() == true)
                {
                    File.WriteAllText(dlg.FileName, RuleListsService.ExportJson(ruleList));
                    app.Toast("Exported rule JSON");
                }
            };

            var delBtn = new Button { Content = I18n.Tr("Delete"), Height = 30 };
            delBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
            delBtn.Click += (_, e) => { e.Handled = true; app.RuleLists.Remove(ruleList.Id); app.RefreshCurrentRoute(); };

            right.Children.Add(playBtn);
            right.Children.Add(editBtn);
            right.Children.Add(dupBtn);
            right.Children.Add(expBtn);
            right.Children.Add(delBtn);
            DockPanel.SetDock(right, Dock.Right);
            dp.Children.Add(right);

            var info = new StackPanel();
            info.Children.Add(new TextBlock { Text = ruleList.Name, FontWeight = FontWeights.Bold, FontSize = 16 }.Font("FontDisplay").Fg("FgPrimary"));
            var groups = RuleListsService.EffectiveGroups(ruleList);
            int totalRules = groups.Sum(g => g.Rules.Count);
            info.Children.Add(new TextBlock
            {
                Text = $"{eval.MatchedTotal} matched · {eval.Tracks.Count} in list · {eval.TotalMs / 60000} min · {groups.Count} group(s), {totalRules} rule(s) · Sort: {ruleList.SortBy}",
                FontSize = 12,
                Margin = new Thickness(0, 3, 0, 0)
            }.Fg("FgSecondary"));
            dp.Children.Add(info);
            card.Child = dp;
            card.MouseLeftButtonUp += (_, _) => app.Navigate(RouteKind.SmartLists, $"rule:{ruleList.Id}", ruleList.Name);
            root.Children.Add(card);
        }

        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    private static UIElement BuildRuleListDetailPage(string ruleId)
    {
        var app = AppController.Current;
        var rl = app.RuleLists.Get(ruleId);
        if (rl == null) return BuildRuleListsPage();

        var hostGrid = new Grid();
        var root = new StackPanel { Margin = new Thickness(44, 28, 44, 48) };
        var pool = app.BuildRulePool();
        var eval = RuleListsService.Evaluate(rl, pool);
        var ctx = new PlayContext { Kind = "smart", Id = $"rule:{rl.Id}", Name = rl.Name };

        var urls = eval.Tracks.SelectMany(t => t.Album.Images).Select(i => i.Url).Where(u => !string.IsNullOrEmpty(u)).Distinct().Take(4).ToList();
        var hGrid = new Grid { Margin = new Thickness(0, 0, 0, 24) };
        hGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(210) });
        hGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(28) });
        hGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var mosaic = RadioAndConcertsPages.CreateMosaicBox(urls, rl.Name, 210, "RULE PLAYLIST");
        Grid.SetColumn(mosaic, 0);
        hGrid.Children.Add(mosaic);

        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Bottom };
        info.Children.Add(UiFactory.MonoLabel("RULE PLAYLIST"));
        info.Children.Add(new TextBlock { Text = rl.Name, FontSize = 44, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 6, 0, 6) }.Font("FontDisplay").Fg("FgPrimary"));
        info.Children.Add(new TextBlock { Text = $"{eval.Tracks.Count} songs · {eval.TotalMs / 60000} min ({eval.MatchedTotal} total matched)", FontSize = 13.5, Margin = new Thickness(0, 0, 0, 16) }.Fg("FgSecondary"));

        var actions = new StackPanel { Orientation = Orientation.Horizontal };
        var playBtn = new Button { Content = I18n.Tr("Play"), Margin = new Thickness(0, 0, 10, 0) };
        playBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        playBtn.Click += (_, _) => app.Player.PlayContext(eval.Tracks, 0, ctx);

        var editBtn = new Button { Content = I18n.Tr("Edit Rules") };
        editBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        editBtn.Click += (_, _) => app.Navigate(RouteKind.SmartLists, $"rule-edit:{rl.Id}", rl.Name);

        actions.Children.Add(playBtn);
        actions.Children.Add(editBtn);
        info.Children.Add(actions);
        Grid.SetColumn(info, 2);
        hGrid.Children.Add(info);
        root.Children.Add(hGrid);

        var sv = new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
        hostGrid.Children.Add(sv);
        var table = RichTrackTable.Create(eval.Tracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
        table.AttachStickyHeader(sv, hostGrid);
        root.Children.Add(table.Element);
        return hostGrid;
    }

    public static UIElement BuildRuleEditorPage(string? editId)
    {
        var app = AppController.Current;
        var existing = string.IsNullOrEmpty(editId) ? null : app.RuleLists.Get(editId);
        var draft = existing != null
            ? new SmartRuleList
            {
                Id = existing.Id,
                Name = existing.Name,
                MatchAll = existing.MatchAll,
                Limit = existing.Limit,
                LimitKind = existing.LimitKind,
                SortBy = existing.SortBy,
                Descending = existing.Descending,
                Sources = [.. existing.Sources],
                Groups = RuleListsService.EffectiveGroups(existing)
                    .Select(g => new SmartRuleGroup
                    {
                        MatchAny = g.MatchAny,
                        Rules = g.Rules.Select(r => new SmartRule { Field = r.Field, Operator = r.Operator, Value1 = r.Value1, Value2 = r.Value2 }).ToList()
                    }).ToList()
            }
            : new SmartRuleList
            {
                Name = "Custom Rule Mix",
                MatchAll = true,
                Limit = 50,
                LimitKind = "songs",
                SortBy = "plays",
                Descending = true,
                Sources = ["liked", "playlists", "albums", "local", "downloads", "history"],
                Groups = [new SmartRuleGroup { MatchAny = false, Rules = [new SmartRule { Field = "bpm", Operator = "between", Value1 = "110", Value2 = "140" }] }]
            };

        var root = new StackPanel { Margin = new Thickness(44, 28, 44, 48) };
        root.Children.Add(UiFactory.MonoLabel("RULE PLAYLIST EDITOR · NESTED ALL/ANY GROUPS"));

        var topBar = new DockPanel { Margin = new Thickness(0, 6, 0, 16) };
        var topRight = new StackPanel { Orientation = Orientation.Horizontal };
        var cancelBtn = new Button { Content = I18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        cancelBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        cancelBtn.Click += (_, _) => app.Navigate(RouteKind.RuleLists, "", "Rule Playlists");
        var saveBtn = new Button { Content = I18n.Tr("Save Rule Playlist") };
        saveBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        topRight.Children.Add(cancelBtn);
        topRight.Children.Add(saveBtn);
        DockPanel.SetDock(topRight, Dock.Right);
        topBar.Children.Add(topRight);

        var nameBox = new TextBox { Text = draft.Name, FontSize = 20, FontWeight = FontWeights.Bold, Padding = new Thickness(10, 6, 10, 6), Margin = new Thickness(0, 0, 16, 0) };
        topBar.Children.Add(nameBox);
        root.Children.Add(topBar);

        var groupsHost = new StackPanel { Margin = new Thickness(0, 0, 0, 14) };
        var previewHeader = UiFactory.MonoLabel("LIVE PREVIEW · 0 MATCHED").ApplyMargin(0, 10, 0, 8);
        var previewTableHost = new StackPanel();
        var pool = app.BuildRulePool();

        void RefreshPreview()
        {
            draft.Rules = [];
            var res = RuleListsService.Evaluate(draft, pool);
            previewHeader.Text = $"{res.MatchedTotal} MATCHED · IN LIST {res.Tracks.Count} SONGS · {res.TotalMs / 60000} MIN";
            previewTableHost.Children.Clear();
            previewTableHost.Children.Add(RichTrackTable.Build(
                res.Tracks.Take(50).ToList(),
                new PlayContext { Kind = "smart", Id = $"rule:{draft.Id}", Name = draft.Name },
                new TrackTableOptions { ShowHeader = true, HasPlays = true }));
        }

        // Top-level Match ALL / ANY + Sources + Sort + Limit
        var metaBar = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
        metaBar.Children.Add(new TextBlock { Text = "Match:", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 8, 4) }.Fg("FgSecondary"));
        var topMatchSeg = SettingsControls.CreateSegmentedControl(
        [
            ("All groups", () => { draft.MatchAll = true; RefreshPreview(); }),
            ("Any group", () => { draft.MatchAll = false; RefreshPreview(); })
        ], draft.MatchAll ? 0 : 1);
        metaBar.Children.Add(topMatchSeg);
        root.Children.Add(metaBar);

        void RenderGroups()
        {
            groupsHost.Children.Clear();
            for (int gi = 0; gi < draft.Groups.Count; gi++)
            {
                int gIndex = gi;
                var grp = draft.Groups[gi];
                var box = new Border
                {
                    Padding = new Thickness(14),
                    Margin = new Thickness(0, 0, 0, 12),
                    BorderThickness = new Thickness(1)
                }.Bg("BgRaised").Border("HairControl").Radius("RadiusSurface");

                var gStack = new StackPanel();
                var gHead = new DockPanel { Margin = new Thickness(0, 0, 0, 10) };
                var grpSeg = SettingsControls.CreateSegmentedControl(
                [
                    ("Match ALL", () => { grp.MatchAny = false; RefreshPreview(); }),
                    ("Match ANY", () => { grp.MatchAny = true; RefreshPreview(); })
                ], grp.MatchAny ? 1 : 0);
                gHead.Children.Add(grpSeg);

                var gActions = new StackPanel { Orientation = Orientation.Horizontal };
                var addRuleBtn = new Button { Content = "+ " + I18n.Tr("Add Rule"), Height = 26, Margin = new Thickness(0, 0, 6, 0) };
                addRuleBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
                addRuleBtn.Click += (_, _) =>
                {
                    grp.Rules.Add(new SmartRule { Field = "title", Operator = "contains", Value1 = "" });
                    RenderGroups();
                    RefreshPreview();
                };
                gActions.Children.Add(addRuleBtn);

                if (draft.Groups.Count > 1)
                {
                    var remGrpBtn = new Button { Content = I18n.Tr("Remove Group"), Height = 26 };
                    remGrpBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
                    remGrpBtn.Click += (_, _) =>
                    {
                        draft.Groups.RemoveAt(gIndex);
                        RenderGroups();
                        RefreshPreview();
                    };
                    gActions.Children.Add(remGrpBtn);
                }
                DockPanel.SetDock(gActions, Dock.Right);
                gHead.Children.Insert(0, gActions);
                gStack.Children.Add(gHead);

                for (int ri = 0; ri < grp.Rules.Count; ri++)
                {
                    int rIndex = ri;
                    var rule = grp.Rules[ri];
                    gStack.Children.Add(BuildRuleRow(rule, () =>
                    {
                        grp.Rules.RemoveAt(rIndex);
                        RenderGroups();
                        RefreshPreview();
                    }, () =>
                    {
                        RenderGroups();
                        RefreshPreview();
                    }, RefreshPreview));
                }

                box.Child = gStack;
                groupsHost.Children.Add(box);
            }

            var addGroupBtn = new Button { Content = "+ " + I18n.Tr("Add Group"), HorizontalAlignment = HorizontalAlignment.Left, Height = 28 };
            addGroupBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            addGroupBtn.Click += (_, _) =>
            {
                draft.Groups.Add(new SmartRuleGroup { MatchAny = false, Rules = [new SmartRule { Field = "artist", Operator = "contains", Value1 = "" }] });
                RenderGroups();
                RefreshPreview();
            };
            groupsHost.Children.Add(addGroupBtn);
        }

        root.Children.Add(groupsHost);

        // Sources (6 chips)
        root.Children.Add(UiFactory.MonoLabel("SOURCES (SELECT AT LEAST 1)"));
        var srcWrap = new WrapPanel { Margin = new Thickness(0, 6, 0, 14) };
        string[] allSrcs = ["liked", "playlists", "albums", "local", "downloads", "history"];
        void RenderSources()
        {
            srcWrap.Children.Clear();
            foreach (var srcName in allSrcs)
            {
                var sc = srcName;
                bool active = draft.Sources.Contains(sc, StringComparer.OrdinalIgnoreCase);
                var btn = new Button
                {
                    Content = sc.ToUpperInvariant(),
                    Height = 26,
                    Padding = new Thickness(10, 0, 10, 0),
                    Margin = new Thickness(0, 0, 6, 6)
                };
                btn.SetResourceReference(FrameworkElement.StyleProperty, active ? "PillPrimaryButton" : "PillSecondaryButton");
                btn.Click += (_, _) =>
                {
                    if (active && draft.Sources.Count > 1) draft.Sources.RemoveAll(x => string.Equals(x, sc, StringComparison.OrdinalIgnoreCase));
                    else if (!active) draft.Sources.Add(sc);
                    RenderSources();
                    RefreshPreview();
                };
                srcWrap.Children.Add(btn);
            }
        }
        RenderSources();
        root.Children.Add(srcWrap);

        // Sort (15 modes) & Limit (None / Songs / Minutes)
        var sortLimitRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 16) };
        var sortCombo = new ComboBox { Width = 170, Margin = new Thickness(0, 0, 8, 6) };
        foreach (var sk in RuleListsService.AllSortModes)
            sortCombo.Items.Add(new ComboBoxItem { Content = sk, Tag = sk });
        sortCombo.SelectedIndex = Math.Max(0, RuleListsService.AllSortModes.ToList().FindIndex(s => string.Equals(s, RuleListsService.NormalizeSortMode(draft.SortBy), StringComparison.OrdinalIgnoreCase)));
        var dirSeg = SettingsControls.CreateSegmentedControl(
        [
            ("Desc", () => { draft.Descending = true; RefreshPreview(); }),
            ("Asc", () => { draft.Descending = false; RefreshPreview(); })
        ], draft.Descending ? 0 : 1);
        sortCombo.SelectionChanged += (_, _) =>
        {
            if (sortCombo.SelectedItem is ComboBoxItem ci && ci.Tag is string sk)
            {
                draft.SortBy = sk;
                dirSeg.Visibility = sk is "random" or "flow" ? Visibility.Collapsed : Visibility.Visible;
                RefreshPreview();
            }
        };
        dirSeg.Visibility = draft.SortBy is "random" or "flow" ? Visibility.Collapsed : Visibility.Visible;

        var limitCombo = new ComboBox { Width = 120, Margin = new Thickness(12, 0, 8, 6) };
        string[] lKinds = ["none", "songs", "minutes"];
        foreach (var lk in lKinds) limitCombo.Items.Add(new ComboBoxItem { Content = lk, Tag = lk });
        limitCombo.SelectedIndex = Math.Max(0, Array.IndexOf(lKinds, draft.LimitKind));
        var limitValBox = new TextBox { Width = 72, Text = draft.Limit.ToString(), Padding = new Thickness(6, 4, 6, 4), Margin = new Thickness(0, 0, 0, 6) };
        limitValBox.Visibility = draft.LimitKind == "none" ? Visibility.Collapsed : Visibility.Visible;
        limitCombo.SelectionChanged += (_, _) =>
        {
            if (limitCombo.SelectedItem is ComboBoxItem ci && ci.Tag is string lk)
            {
                draft.LimitKind = lk;
                limitValBox.Visibility = lk == "none" ? Visibility.Collapsed : Visibility.Visible;
                RefreshPreview();
            }
        };
        limitValBox.TextChanged += (_, _) =>
        {
            if (int.TryParse(limitValBox.Text, out int lv) && lv > 0)
            {
                draft.Limit = lv;
                RefreshPreview();
            }
        };

        sortLimitRow.Children.Add(new TextBlock { Text = "Sort:", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 6, 6) }.Fg("FgSecondary"));
        sortLimitRow.Children.Add(sortCombo);
        sortLimitRow.Children.Add(dirSeg);
        sortLimitRow.Children.Add(new TextBlock { Text = "Limit:", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(14, 0, 0, 6) }.Fg("FgSecondary"));
        sortLimitRow.Children.Add(limitCombo);
        sortLimitRow.Children.Add(limitValBox);
        root.Children.Add(sortLimitRow);

        root.Children.Add(previewHeader);
        root.Children.Add(previewTableHost);

        saveBtn.Click += (_, _) =>
        {
            draft.Name = string.IsNullOrWhiteSpace(nameBox.Text) ? "Rule Playlist" : nameBox.Text.Trim();
            app.RuleLists.Upsert(draft);
            app.Toast($"Saved '{draft.Name}'");
            app.Navigate(RouteKind.SmartLists, $"rule:{draft.Id}", draft.Name);
        };

        RenderGroups();
        RefreshPreview();
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    private static UIElement BuildRuleRow(SmartRule rule, Action onDelete, Action onRebuildRow, Action onValueChanged)
    {
        var row = new WrapPanel { Margin = new Thickness(0, 0, 0, 8) };

        var fieldCombo = new ComboBox { Width = 140, Margin = new Thickness(0, 0, 6, 4) };
        foreach (var f in RuleListsService.AllFields)
            fieldCombo.Items.Add(new ComboBoxItem { Content = f, Tag = f });
        fieldCombo.SelectedIndex = Math.Max(0, RuleListsService.AllFields.ToList().FindIndex(f => string.Equals(f, RuleListsService.NormalizeField(rule.Field), StringComparison.OrdinalIgnoreCase)));
        fieldCombo.SelectionChanged += (_, _) =>
        {
            if (fieldCombo.SelectedItem is ComboBoxItem ci && ci.Tag is string f)
            {
                rule.Field = f;
                var validOps = RuleListsService.OpsForField(f);
                if (!validOps.Contains(rule.Operator, StringComparer.OrdinalIgnoreCase))
                    rule.Operator = RuleListsService.DefaultOpForField(f);
                onRebuildRow();
            }
        };

        var ops = RuleListsService.OpsForField(rule.Field);
        var opCombo = new ComboBox { Width = 130, Margin = new Thickness(0, 0, 6, 4) };
        foreach (var op in ops)
            opCombo.Items.Add(new ComboBoxItem { Content = op, Tag = op });
        opCombo.SelectedIndex = Math.Max(0, ops.ToList().FindIndex(o => string.Equals(o, rule.Operator, StringComparison.OrdinalIgnoreCase)));
        opCombo.SelectionChanged += (_, _) =>
        {
            if (opCombo.SelectedItem is ComboBoxItem ci && ci.Tag is string op)
            {
                rule.Operator = op;
                onRebuildRow();
            }
        };

        row.Children.Add(fieldCombo);
        row.Children.Add(opCombo);

        var opLower = rule.Operator.ToLowerInvariant();
        bool needsNoValue = opLower is "known" or "unknown" or "never" or "yes" or "no";
        bool needsTwoValues = opLower == "between";
        string fNorm = RuleListsService.NormalizeField(rule.Field);

        if (!needsNoValue)
        {
            if (fNorm == "catalog" && opLower is "in" or "notIn" or "is" or "isNot")
            {
                var catCombo = new ComboBox { Width = 140, Margin = new Thickness(0, 0, 6, 4) };
                string[] cats = ["spotify", "youtube", "musicbrainz", "local", "other"];
                foreach (var c in cats) catCombo.Items.Add(new ComboBoxItem { Content = c, Tag = c });
                catCombo.SelectedIndex = Math.Max(0, Array.IndexOf(cats, rule.Value1.ToLowerInvariant()));
                catCombo.SelectionChanged += (_, _) => { if (catCombo.SelectedItem is ComboBoxItem ci) { rule.Value1 = ci.Tag?.ToString() ?? "spotify"; onValueChanged(); } };
                row.Children.Add(catCombo);
            }
            else if (fNorm == "key" && opLower is "is" or "compatible")
            {
                var keyCombo = new ComboBox { Width = 100, Margin = new Thickness(0, 0, 6, 4) };
                for (int n = 1; n <= 12; n++)
                {
                    keyCombo.Items.Add(new ComboBoxItem { Content = $"{n}A", Tag = $"{n}A" });
                    keyCombo.Items.Add(new ComboBoxItem { Content = $"{n}B", Tag = $"{n}B" });
                }
                int idx = keyCombo.Items.Cast<ComboBoxItem>().ToList().FindIndex(i => string.Equals(i.Tag?.ToString(), rule.Value1, StringComparison.OrdinalIgnoreCase));
                keyCombo.SelectedIndex = Math.Max(0, idx);
                keyCombo.SelectionChanged += (_, _) => { if (keyCombo.SelectedItem is ComboBoxItem ci) { rule.Value1 = ci.Tag?.ToString() ?? "8A"; onValueChanged(); } };
                row.Children.Add(keyCombo);
            }
            else
            {
                var v1 = new TextBox { Width = needsTwoValues ? 96 : 180, Text = rule.Value1, Padding = new Thickness(6, 4, 6, 4), Margin = new Thickness(0, 0, 6, 4) };
                v1.TextChanged += (_, _) => { rule.Value1 = v1.Text; onValueChanged(); };
                row.Children.Add(v1);

                if (needsTwoValues)
                {
                    var v2 = new TextBox { Width = 96, Text = rule.Value2, Padding = new Thickness(6, 4, 6, 4), Margin = new Thickness(0, 0, 6, 4) };
                    v2.TextChanged += (_, _) => { rule.Value2 = v2.Text; onValueChanged(); };
                    row.Children.Add(v2);
                }
            }
        }

        var delBtn = new Button { Content = "✕", Width = 28, Height = 26, Padding = new Thickness(0) };
        delBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        delBtn.Click += (_, _) => onDelete();
        row.Children.Add(delBtn);

        return row;
    }

    // -------------------------------------------------------------------------
    // 4. FULLSCREEN 10-SLIDE WRAPPED YEAR REVIEW STORY OVERLAY
    // -------------------------------------------------------------------------
    private enum ReviewSlide { Intro, Minutes, Songs, Artists, Albums, Genres, Rhythm, Streak, Discoveries, Summary }

    public static void ShowYearReviewStoryOverlay(Window? owner, int initialYear)
    {
        var app = AppController.Current;
        var availYears = YearReviewService.GetAvailableYears(app.Analytics.Events, minStreams: 5);
        if (availYears.Count == 0)
        {
            app.Toast(I18n.Tr("Not enough listening history yet for Year in Review."));
            return;
        }
        int activeYear = availYears.Contains(initialYear) ? initialYear : availYears[0];

        var win = new Window
        {
            Title = "OmniTune — Year in Review",
            WindowStyle = WindowStyle.None,
            WindowState = WindowState.Maximized,
            Background = Brushes.Black,
            Owner = owner ?? Application.Current.MainWindow,
            ShowInTaskbar = false
        };

        YearReviewSummary summary = YearReviewService.Build(app.Analytics.Events, activeYear, name => app.MusicBrainz.GenresStore.GetCached(name));
        List<ReviewSlide> slides = BuildSlidesFor(summary);
        int slideIdx = 0;
        bool paused = false;
        double elapsedSec = 0;

        var acc = ThemeManager.Instance.CurrentAccent.Base;
        var root = new Grid();
        root.Children.Add(new Border
        {
            Background = new RadialGradientBrush(
                Color.FromArgb(110, acc.R, acc.G, acc.B),
                Color.FromArgb(255, 8, 8, 12))
            { GradientOrigin = new Point(0.3, 0.25), Center = new Point(0.3, 0.25), RadiusX = 0.9, RadiusY = 0.9 }
        });

        var mainGrid = new Grid { Margin = new Thickness(40, 22, 40, 28) };
        mainGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        mainGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        mainGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        // Top segmented progress + period selector + pause/close
        var topStack = new StackPanel();
        var segGrid = new Grid { Height = 3, Margin = new Thickness(0, 0, 0, 14) };
        var barFills = new List<Border>();

        var topControls = new DockPanel();
        var periodCombo = new ComboBox { Width = 170 };
        foreach (var y in availYears)
            periodCombo.Items.Add(new ComboBoxItem { Content = y == 0 ? I18n.Tr("Last 12 Months") : y.ToString(), Tag = y });
        periodCombo.SelectedIndex = Math.Max(0, availYears.IndexOf(activeYear));

        var pauseBtn = new Button { Content = I18n.Tr("Pause"), Margin = new Thickness(0, 0, 8, 0), Height = 28 };
        pauseBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        var closeBtn = new Button { Content = "✕ " + I18n.Tr("Close"), Height = 28 };
        closeBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        closeBtn.Click += (_, _) => win.Close();

        var rightTop = new StackPanel { Orientation = Orientation.Horizontal };
        rightTop.Children.Add(pauseBtn);
        rightTop.Children.Add(closeBtn);
        DockPanel.SetDock(rightTop, Dock.Right);
        topControls.Children.Add(rightTop);
        topControls.Children.Add(periodCombo);

        topStack.Children.Add(segGrid);
        topStack.Children.Add(topControls);
        Grid.SetRow(topStack, 0);
        mainGrid.Children.Add(topStack);

        var stageHost = new Grid { Margin = new Thickness(0, 20, 0, 20) };
        Grid.SetRow(stageHost, 1);
        mainGrid.Children.Add(stageHost);

        // Bottom actions (Nav arrows, Save as Playlist, Copy Slide PNG, Save Slide PNG)
        var bottomDock = new DockPanel();
        var leftNav = new StackPanel { Orientation = Orientation.Horizontal };
        var prevBtn = new Button { Content = "← " + I18n.Tr("Prev"), Margin = new Thickness(0, 0, 8, 0), Height = 32 };
        prevBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        var nextBtn = new Button { Content = I18n.Tr("Next") + " →", Height = 32 };
        nextBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        leftNav.Children.Add(prevBtn);
        leftNav.Children.Add(nextBtn);

        var rightAct = new StackPanel { Orientation = Orientation.Horizontal };
        var playTopBtn = new Button { Content = I18n.Tr("Play Top Songs"), Margin = new Thickness(0, 0, 8, 0), Height = 32 };
        playTopBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        var savePlBtn = new Button { Content = I18n.Tr("Save as Playlist"), Margin = new Thickness(0, 0, 8, 0), Height = 32 };
        savePlBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        var copyPngBtn = new Button { Content = I18n.Tr("Copy Slide PNG"), Margin = new Thickness(0, 0, 8, 0), Height = 32 };
        copyPngBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        var savePngBtn = new Button { Content = I18n.Tr("Save Slide PNG..."), Height = 32 };
        savePngBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");

        rightAct.Children.Add(playTopBtn);
        rightAct.Children.Add(savePlBtn);
        rightAct.Children.Add(copyPngBtn);
        rightAct.Children.Add(savePngBtn);
        DockPanel.SetDock(rightAct, Dock.Right);
        bottomDock.Children.Add(rightAct);
        bottomDock.Children.Add(leftNav);
        Grid.SetRow(bottomDock, 2);
        mainGrid.Children.Add(bottomDock);

        root.Children.Add(mainGrid);
        win.Content = root;

        static double SlideDuration(ReviewSlide s) => s switch
        {
            ReviewSlide.Intro => 5.5,
            ReviewSlide.Songs or ReviewSlide.Artists or ReviewSlide.Rhythm => 8.5,
            ReviewSlide.Summary => 1e9,
            _ => 7.0
        };

        void BuildProgressSegments()
        {
            segGrid.ColumnDefinitions.Clear();
            segGrid.Children.Clear();
            barFills.Clear();
            for (int i = 0; i < slides.Count; i++)
            {
                segGrid.ColumnDefinitions.Add(new ColumnDefinition());
                var trackBar = new Border
                {
                    Margin = new Thickness(i == 0 ? 0 : 4, 0, 0, 0),
                    Background = new SolidColorBrush(Color.FromArgb(60, 255, 255, 255)),
                    CornerRadius = new CornerRadius(1.5),
                    ClipToBounds = true
                };
                var fill = new Border
                {
                    HorizontalAlignment = HorizontalAlignment.Left,
                    Background = Brushes.White,
                    Width = 0
                };
                trackBar.Child = fill;
                barFills.Add(fill);
                Grid.SetColumn(trackBar, i);
                segGrid.Children.Add(trackBar);
            }
        }

        void RenderSlide()
        {
            if (slideIdx >= slides.Count) slideIdx = slides.Count - 1;
            elapsedSec = 0;
            stageHost.Children.Clear();
            var content = BuildSlideVisual(slides[slideIdx], summary);
            stageHost.Children.Add(content);
            Motion.SlideFadeIn(content, 0, 16, 1.0, Motion.NormalMs, MotionEase.Decelerate);

            prevBtn.IsEnabled = slideIdx > 0;
            nextBtn.IsEnabled = slideIdx < slides.Count - 1;
        }

        void Go(int delta)
        {
            int next = Math.Clamp(slideIdx + delta, 0, slides.Count - 1);
            if (next != slideIdx) { slideIdx = next; RenderSlide(); }
        }

        prevBtn.Click += (_, _) => Go(-1);
        nextBtn.Click += (_, _) => Go(1);
        pauseBtn.Click += (_, _) =>
        {
            paused = !paused;
            pauseBtn.Content = paused ? I18n.Tr("Resume") : I18n.Tr("Pause");
        };

        playTopBtn.Click += (_, _) =>
        {
            if (summary.TopPlaylistTracks.Count > 0)
            {
                app.Player.PlayContext(summary.TopPlaylistTracks, 0,
                    new PlayContext { Kind = "smart", Id = $"review:{summary.Year}", Name = summary.Rolling ? "Last 12 Months" : $"{summary.Year} Top Songs" });
            }
        };
        savePlBtn.Click += (_, _) =>
        {
            if (summary.TopPlaylistTracks.Count == 0) return;
            var name = summary.Rolling ? "Year in Review — Last 12 Months" : $"{summary.Year} Top Songs";
            var pl = app.LocalLibrary.CreateLocalPlaylist(name, summary.TopPlaylistTracks);
            app.Toast($"Saved playlist '{pl.Name}' ({pl.TotalTracks} tracks)");
        };
        copyPngBtn.Click += async (_, _) =>
        {
            var png = await RenderStorySlidePngAsync(slides[slideIdx], summary);
            ShareCardService.CopyPngToClipboard(png);
            app.Toast("Slide copied to clipboard!");
        };
        savePngBtn.Click += async (_, _) =>
        {
            var png = await RenderStorySlidePngAsync(slides[slideIdx], summary);
            var name = $"OmniTune-Review-{(summary.Rolling ? "12m" : summary.Year.ToString())}-{slides[slideIdx]}";
            var p = ShareCardService.SavePngDialog(png, name);
            if (!string.IsNullOrEmpty(p)) app.Toast($"Saved {Path.GetFileName(p)}");
        };

        periodCombo.SelectionChanged += (_, _) =>
        {
            if (periodCombo.SelectedItem is ComboBoxItem ci && ci.Tag is int y && y != activeYear)
            {
                activeYear = y;
                summary = YearReviewService.Build(app.Analytics.Events, activeYear, name => app.MusicBrainz.GenresStore.GetCached(name));
                slides = BuildSlidesFor(summary);
                slideIdx = 0;
                BuildProgressSegments();
                RenderSlide();
                _ = EnrichReviewAsync();
            }
        };

        async Task EnrichReviewAsync()
        {
            bool enrichedAny = false;
            foreach (var ag in summary.TopArtists)
            {
                if (app.MusicBrainz.GenresStore.NeedsRefresh(ag.Name))
                {
                    await app.MusicBrainz.GetArtistGenresAsync("", ag.Name);
                    enrichedAny = true;
                }
            }
            if (enrichedAny && win.IsVisible)
            {
                await win.Dispatcher.InvokeAsync(() =>
                {
                    var prevSlide = slides[slideIdx];
                    summary = YearReviewService.Build(app.Analytics.Events, activeYear, name => app.MusicBrainz.GenresStore.GetCached(name));
                    slides = BuildSlidesFor(summary);
                    slideIdx = Math.Clamp(slides.IndexOf(prevSlide), 0, slides.Count - 1);
                    BuildProgressSegments();
                    RenderSlide();
                });
            }
        }

        // VSync progress tick
        double lastMs = FrameClock.RealNowMs;
        bool TickStory(double nowMs)
        {
            if (!win.IsVisible) return false;
            double dt = Math.Clamp((nowMs - lastMs) / 1000.0, 0.0, 0.1);
            lastMs = nowMs;
            if (!paused && slideIdx < slides.Count - 1)
            {
                double dur = SlideDuration(slides[slideIdx]);
                elapsedSec += dt;
                if (elapsedSec >= dur)
                {
                    slideIdx++;
                    RenderSlide();
                }
            }

            double curDur = SlideDuration(slides[slideIdx]);
            for (int i = 0; i < barFills.Count; i++)
            {
                double totalW = segGrid.ActualWidth / Math.Max(1, barFills.Count) - 4;
                if (totalW < 1) totalW = 40;
                double frac = i < slideIdx ? 1.0 : (i > slideIdx ? 0.0 : (curDur > 1e6 ? 1.0 : Math.Clamp(elapsedSec / curDur, 0.0, 1.0)));
                barFills[i].Width = totalW * frac;
            }
            return true;
        }

        stageHost.MouseLeftButtonUp += (_, e) =>
        {
            var pt = e.GetPosition(stageHost);
            if (pt.X < stageHost.ActualWidth / 3.0) Go(-1);
            else Go(1);
        };

        win.PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Escape) { win.Close(); e.Handled = true; }
            else if (e.Key is Key.Right or Key.PageDown) { Go(1); e.Handled = true; }
            else if (e.Key is Key.Left or Key.PageUp) { Go(-1); e.Handled = true; }
            else if (e.Key == Key.Home) { slideIdx = 0; RenderSlide(); e.Handled = true; }
            else if (e.Key == Key.End) { slideIdx = slides.Count - 1; RenderSlide(); e.Handled = true; }
            else if (e.Key == Key.Space) { paused = !paused; pauseBtn.Content = paused ? I18n.Tr("Resume") : I18n.Tr("Pause"); e.Handled = true; }
        };

        win.Closed += (_, _) => FrameClock.Unsubscribe(TickStory);

        BuildProgressSegments();
        RenderSlide();
        FrameClock.Subscribe(TickStory);
        _ = EnrichReviewAsync();
        win.ShowDialog();
    }

    private static List<ReviewSlide> BuildSlidesFor(YearReviewSummary r)
    {
        var list = new List<ReviewSlide> { ReviewSlide.Intro, ReviewSlide.Minutes };
        if (r.TopTracks.Count > 0) list.Add(ReviewSlide.Songs);
        if (r.TopArtists.Count > 0) list.Add(ReviewSlide.Artists);
        if (r.TopAlbums.Count >= 2) list.Add(ReviewSlide.Albums);
        if (r.TopGenres.Count > 0) list.Add(ReviewSlide.Genres);
        if (r.TopMonthIndex >= 0) list.Add(ReviewSlide.Rhythm);
        if (r.LongestStreakDays > 0) list.Add(ReviewSlide.Streak);
        if (r.NewArtistsCount > 0 || r.NewTracksCount > 0) list.Add(ReviewSlide.Discoveries);
        list.Add(ReviewSlide.Summary);
        return list;
    }

    private static FrameworkElement BuildSlideVisual(ReviewSlide slide, YearReviewSummary r)
    {
        var sp = new StackPanel { VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center, MaxWidth = 760 };
        string period = r.Rolling ? "LAST 12 MONTHS" : $"{r.Year}";

        switch (slide)
        {
            case ReviewSlide.Intro:
                sp.Children.Add(UiFactory.MonoLabel($"OMNITUNE · {period}"));
                sp.Children.Add(new TextBlock { Text = r.Rolling ? "Your Year in Sound." : $"{r.Year}, Unwrapped.", FontSize = 62, FontWeight = FontWeights.ExtraBold, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 12, 0, 12) }.Font("FontDisplay").Fg("FgPrimary"));
                sp.Children.Add(new TextBlock { Text = $"{r.Streams:N0} streams across {r.DistinctTracks:N0} songs and {r.DistinctArtists:N0} artists.", FontSize = 20 }.Font("FontDisplay").Fg("FgSecondary"));
                break;

            case ReviewSlide.Minutes:
                sp.Children.Add(UiFactory.MonoLabel("TIME LISTENED"));
                sp.Children.Add(new TextBlock { Text = $"{r.TotalMs / 60000:N0} min", FontSize = 74, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 10, 0, 6) }.Font("FontDisplay").Fg("AccentBase"));
                sp.Children.Add(new TextBlock { Text = $"{r.TotalMs / 3600000.0:0.1} hours · ~{r.WeekMs / 60000:N0} min/week · {r.ActiveDays}/{r.DaysInPeriod} active days", FontSize = 18 }.Font("FontDisplay").Fg("FgSecondary"));
                break;

            case ReviewSlide.Songs:
                sp.Children.Add(UiFactory.MonoLabel("TOP SONGS"));
                for (int i = 0; i < r.TopTracks.Count; i++)
                {
                    var (tr, cnt, ms) = r.TopTracks[i];
                    var row = new Border { Padding = new Thickness(14, 10, 14, 10), Margin = new Thickness(0, 8, 0, 0), Width = 620 }.Bg("BgRaised").Radius("RadiusSurface");
                    var dp = new DockPanel();
                    var stat = new TextBlock { Text = $"{cnt}× · {ms / 60000}m", FontSize = 13, VerticalAlignment = VerticalAlignment.Center }.Font("FontMono").Fg("AccentBase");
                    DockPanel.SetDock(stat, Dock.Right);
                    dp.Children.Add(stat);
                    var art = new Border { Width = 42, Height = 42, Margin = new Thickness(0, 0, 12, 0), Child = UiFactory.LoadArt(tr.Album.Images, 120) }.Bg("BgSunken").Radius("RadiusArt");
                    dp.Children.Add(art);
                    var txt = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                    txt.Children.Add(new TextBlock { Text = $"#{i + 1} {tr.Name}", FontSize = 16, FontWeight = FontWeights.Bold }.Font("FontDisplay").Fg("FgPrimary"));
                    txt.Children.Add(new TextBlock { Text = tr.ArtistLine, FontSize = 12.5 }.Font("FontDisplay").Fg("FgSecondary"));
                    dp.Children.Add(txt);
                    row.Child = dp;
                    sp.Children.Add(row);
                }
                break;

            case ReviewSlide.Artists:
                sp.Children.Add(UiFactory.MonoLabel("TOP ARTISTS"));
                for (int i = 0; i < r.TopArtists.Count; i++)
                {
                    var a = r.TopArtists[i];
                    var row = new Border { Padding = new Thickness(14, 10, 14, 10), Margin = new Thickness(0, 8, 0, 0), Width = 580 }.Bg("BgRaised").Radius("RadiusSurface");
                    var dp = new DockPanel();
                    var stat = new TextBlock { Text = $"{a.Streams} plays · {a.ListenedMs / 60000}m", FontSize = 13, VerticalAlignment = VerticalAlignment.Center }.Font("FontMono").Fg("AccentBase");
                    DockPanel.SetDock(stat, Dock.Right);
                    dp.Children.Add(stat);
                    dp.Children.Add(new TextBlock { Text = $"#{i + 1}  {a.Name}", FontSize = 17, FontWeight = FontWeights.Bold }.Font("FontDisplay").Fg("FgPrimary"));
                    row.Child = dp;
                    sp.Children.Add(row);
                }
                break;

            case ReviewSlide.Albums:
                sp.Children.Add(UiFactory.MonoLabel("TOP ALBUMS"));
                for (int i = 0; i < r.TopAlbums.Count; i++)
                {
                    var al = r.TopAlbums[i];
                    var row = new Border { Padding = new Thickness(14, 10, 14, 10), Margin = new Thickness(0, 8, 0, 0), Width = 600 }.Bg("BgRaised").Radius("RadiusSurface");
                    var dp = new DockPanel();
                    var stat = new TextBlock { Text = $"{al.Streams} plays", FontSize = 13, VerticalAlignment = VerticalAlignment.Center }.Font("FontMono").Fg("AccentBase");
                    DockPanel.SetDock(stat, Dock.Right);
                    dp.Children.Add(stat);
                    var art = new Border { Width = 42, Height = 42, Margin = new Thickness(0, 0, 12, 0), Child = UiFactory.LoadArt(string.IsNullOrEmpty(al.CoverUrl) ? [] : [new MediaImage { Url = al.CoverUrl, Width = 200 }], 120) }.Bg("BgSunken").Radius("RadiusArt");
                    dp.Children.Add(art);
                    var txt = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                    txt.Children.Add(new TextBlock { Text = $"#{i + 1} {al.AlbumName}", FontSize = 16, FontWeight = FontWeights.Bold }.Font("FontDisplay").Fg("FgPrimary"));
                    txt.Children.Add(new TextBlock { Text = al.ArtistLine, FontSize = 12.5 }.Font("FontDisplay").Fg("FgSecondary"));
                    dp.Children.Add(txt);
                    row.Child = dp;
                    sp.Children.Add(row);
                }
                break;

            case ReviewSlide.Genres:
                sp.Children.Add(UiFactory.MonoLabel("YOUR TOP GENRES"));
                for (int i = 0; i < r.TopGenres.Count; i++)
                {
                    var g = r.TopGenres[i];
                    sp.Children.Add(new TextBlock { Text = $"#{i + 1}  {g.Genre}", FontSize = 36 - i * 4, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 8, 0, 0) }.Font("FontDisplay").Fg(i == 0 ? "AccentBase" : "FgPrimary"));
                }
                break;

            case ReviewSlide.Rhythm:
                string[] dayparts = ["Late Night (0–6)", "Morning (6–12)", "Afternoon (12–18)", "Evening (18–24)"];
                sp.Children.Add(UiFactory.MonoLabel("LISTENING RHYTHM"));
                if (r.TopMonthIndex >= 0)
                    sp.Children.Add(new TextBlock { Text = $"Peak month: {r.MonthLabels[r.TopMonthIndex]}", FontSize = 44, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 10, 0, 8) }.Font("FontDisplay").Fg("AccentBase"));
                if (r.TopDaypart >= 0)
                    sp.Children.Add(new TextBlock { Text = $"Favorite time: {dayparts[r.TopDaypart]} · Peak hour {r.TopHour:D2}:00", FontSize = 18 }.Font("FontDisplay").Fg("FgSecondary"));
                break;

            case ReviewSlide.Streak:
                sp.Children.Add(UiFactory.MonoLabel("LONGEST STREAK"));
                sp.Children.Add(new TextBlock { Text = $"{r.LongestStreakDays} days", FontSize = 72, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 10, 0, 6) }.Font("FontDisplay").Fg("AccentBase"));
                if (r.BusiestDay.HasValue)
                    sp.Children.Add(new TextBlock { Text = $"Busiest day: {r.BusiestDay.Value:MMMM d, yyyy} ({r.BusiestDayMs / 60000} min · {r.BusiestDayStreams} streams)", FontSize = 18 }.Font("FontDisplay").Fg("FgSecondary"));
                break;

            case ReviewSlide.Discoveries:
                sp.Children.Add(UiFactory.MonoLabel("NEW DISCOVERIES"));
                sp.Children.Add(new TextBlock { Text = $"{r.NewArtistsCount:N0} new artists", FontSize = 54, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 10, 0, 6) }.Font("FontDisplay").Fg("AccentBase"));
                sp.Children.Add(new TextBlock { Text = $"{r.NewTracksCount:N0} first-time tracks" + (r.TopNewArtist.HasValue ? $" · Top breakthrough: {r.TopNewArtist.Value.Name} ({r.TopNewArtist.Value.Streams}×)" : ""), FontSize = 18, TextWrapping = TextWrapping.Wrap }.Font("FontDisplay").Fg("FgSecondary"));
                break;

            case ReviewSlide.Summary:
            default:
                sp.Children.Add(UiFactory.MonoLabel($"SUMMARY · {period}"));
                sp.Children.Add(new TextBlock { Text = $"{r.TotalMs / 3600000.0:0.1} Hours · {r.Streams:N0} Streams", FontSize = 46, FontWeight = FontWeights.ExtraBold, Margin = new Thickness(0, 8, 0, 12) }.Font("FontDisplay").Fg("FgPrimary"));
                if (r.TopArtists.Count > 0) sp.Children.Add(new TextBlock { Text = $"Top Artist: {r.TopArtists[0].Name}", FontSize = 20 }.Font("FontDisplay").Fg("AccentBase"));
                if (r.TopTracks.Count > 0) sp.Children.Add(new TextBlock { Text = $"Top Track: {r.TopTracks[0].Track.Name} — {r.TopTracks[0].Track.ArtistLine}", FontSize = 18, Margin = new Thickness(0, 6, 0, 0) }.Font("FontDisplay").Fg("FgSecondary"));
                break;
        }
        return sp;
    }

    private static async Task<byte[]> RenderStorySlidePngAsync(ReviewSlide slide, YearReviewSummary r)
    {
        if (slide == ReviewSlide.Summary)
            return await ShareCardService.RenderYearReviewCardAsync(r);

        const int W = 1080, H = 1920;
        using var surf = SKSurface.Create(new SKImageInfo(W, H));
        var c = surf.Canvas;
        var acc = ThemeManager.Instance.CurrentAccent.Base;
        var skAcc = new SKColor(acc.R, acc.G, acc.B);
        using var bgPaint = new SKPaint
        {
            Shader = SKShader.CreateRadialGradient(new SKPoint(W * 0.25f, H * 0.25f), W * 0.9f, [skAcc.WithAlpha(85), new SKColor(12, 12, 16)], SKShaderTileMode.Clamp)
        };
        c.DrawRect(0, 0, W, H, bgPaint);

        using var boldType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Bold);
        using var regType = SKTypeface.FromFamilyName("Segoe UI", SKFontStyle.Normal);
        using var kickerFont = new SKFont(boldType, 30);
        using var heroFont = new SKFont(boldType, 86);
        using var subFont = new SKFont(regType, 36);
        using var kickerPaint = new SKPaint { Color = skAcc, IsAntialias = true };
        using var fgPaint = new SKPaint { Color = SKColors.White, IsAntialias = true };
        using var subPaint = new SKPaint { Color = new SKColor(200, 200, 210), IsAntialias = true };

        string period = r.Rolling ? "LAST 12 MONTHS" : $"{r.Year}";
        c.DrawText($"OMNITUNE · {period} · {slide.ToString().ToUpperInvariant()}", 84, 180, SKTextAlign.Left, kickerFont, kickerPaint);

        switch (slide)
        {
            case ReviewSlide.Minutes:
                c.DrawText($"{r.TotalMs / 60000:N0} min", 84, 420, SKTextAlign.Left, heroFont, kickerPaint);
                c.DrawText($"{r.TotalMs / 3600000.0:0.1} hours across {r.Streams:N0} streams", 84, 520, SKTextAlign.Left, subFont, subPaint);
                break;
            case ReviewSlide.Genres:
                c.DrawText("Top Genres", 84, 340, SKTextAlign.Left, heroFont, fgPaint);
                for (int i = 0; i < r.TopGenres.Count; i++)
                    c.DrawText($"{i + 1}. {r.TopGenres[i].Genre}", 84, 480 + i * 95, SKTextAlign.Left, subFont, i == 0 ? kickerPaint : fgPaint);
                break;
            case ReviewSlide.Streak:
                c.DrawText($"{r.LongestStreakDays} Day Streak", 84, 420, SKTextAlign.Left, heroFont, kickerPaint);
                if (r.BusiestDay.HasValue)
                    c.DrawText($"Busiest day: {r.BusiestDay.Value:MMM d, yyyy}", 84, 520, SKTextAlign.Left, subFont, subPaint);
                break;
            default:
                return await ShareCardService.RenderYearReviewCardAsync(r);
        }

        c.DrawText("OMNITUNE", 84, H - 96, SKTextAlign.Left, kickerFont, subPaint);
        using var img = surf.Snapshot();
        using var data = img.Encode(SKEncodedImageFormat.Png, 100);
        return data.ToArray();
    }

    private static string ThemeStudioDialogsSlug(string name) => ThemeLoader.Slug(name);
}
