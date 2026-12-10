using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Audio.Dsp;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Social;

namespace OmniTune.App.Views;

public static class PagesPart2
{
    public static UIElement BuildLocalFilesPage()
    {
        var lib = AppController.Current.LocalLibrary;
        var pageHost = new Grid();
        var root = new StackPanel { Margin = new Thickness(48, 36, 48, 48) };
        var sv = new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
        pageHost.Children.Add(sv);
        root.Children.Add(UiFactory.MonoLabel("LOCAL FILES · INCREMENTAL INDEX · FOLDER TREE · TAG EDITOR"));

        var hdr = new DockPanel { Margin = new Thickness(0, 6, 0, 14) };
        var btns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        DockPanel.SetDock(btns, Dock.Right);

        var addFolder = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Content = "+ Add Music Folder", Margin = new Thickness(0, 0, 8, 0) };
        addFolder.Click += async (_, _) =>
        {
            var dlg = new OpenFolderDialog { Title = "Select Music Folder" };
            if (dlg.ShowDialog() == true)
            {
                lib.AddFolder(dlg.FolderName);
                AppController.Current.Toast("Scanning local music...");
                await lib.ScanFoldersAsync();
                AppController.Current.Navigate(RouteKind.LocalFiles);
            }
        };
        var rescan = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Content = lib.IsScanning ? "Scanning..." : "Rescan", IsEnabled = !lib.IsScanning };
        rescan.Click += async (_, _) =>
        {
            await lib.ScanFoldersAsync();
            AppController.Current.Toast($"Indexed {lib.LocalTracks.Count} local tracks");
            AppController.Current.Navigate(RouteKind.LocalFiles);
        };
        btns.Children.Add(addFolder);
        btns.Children.Add(rescan);
        hdr.Children.Add(btns);

        var titleCol = new StackPanel();
        titleCol.Children.Add(new TextBlock
        {
            Text = I18n.Tr("Local Files"),
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 36,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        });
        var st = lib.LastStats;
        var statsMsg = $"{I18n.Plural("{} şarkı", lib.LocalTracks.Count)} · {st.Reused} cached / {st.Read} updated" +
                       (st.MissingRoots.Count > 0 ? $" · {st.MissingRoots.Count} offline drive(s)" : "");
        titleCol.Children.Add(new TextBlock { Text = statsMsg, FontSize = 12, Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 4, 0, 0) });
        hdr.Children.Add(titleCol);
        root.Children.Add(hdr);

        if (AppSettings.Current.LocalFolders.Count > 0)
        {
            var folderChips = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
            foreach (var f in AppSettings.Current.LocalFolders.ToList())
            {
                var chip = new Button
                {
                    Style = (Style)Application.Current.Resources["PillSecondaryButton"],
                    Height = 26,
                    Padding = new Thickness(10, 0, 10, 0),
                    Margin = new Thickness(0, 0, 6, 6),
                    FontSize = 11.5,
                    Content = $"{f}  ×",
                    ToolTip = "Click to remove watched folder"
                };
                chip.Click += async (_, _) => { lib.RemoveFolder(f); await lib.ScanFoldersAsync(); AppController.Current.Navigate(RouteKind.LocalFiles); };
                folderChips.Children.Add(chip);
            }
            root.Children.Add(folderChips);
        }

        var tabBar = new DockPanel { Margin = new Thickness(0, 0, 0, 16) };
        var filterBox = new TextBox { Style = (Style)Application.Current.Resources["EditorialTextBox"], Width = 240, Height = 32 };
        DockPanel.SetDock(filterBox, Dock.Right);
        tabBar.Children.Add(filterBox);

        string activeView = AppSettings.Current.LocalView;
        if (activeView is not ("songs" or "albums" or "artists" or "folders")) activeView = "songs";
        var tabsStack = new StackPanel { Orientation = Orientation.Horizontal };
        var contentHost = new StackPanel();

        void RenderView()
        {
            contentHost.Children.Clear();
            var q = filterBox.Text.Trim();
            var tracks = lib.LocalTracks
                .Where(t => string.IsNullOrEmpty(q) || t.Name.Contains(q, StringComparison.OrdinalIgnoreCase) || t.ArtistLine.Contains(q, StringComparison.OrdinalIgnoreCase) || t.Album.Name.Contains(q, StringComparison.OrdinalIgnoreCase))
                .ToList();

            if (lib.LocalTracks.Count == 0)
            {
                contentHost.Children.Add(new TextBlock { Text = "No local folders scanned yet. Add a folder or drop MP3/FLAC/M4A/OGG/WAV files onto the window.", Foreground = (Brush)Application.Current.Resources["FgSecondary"], FontSize = 14 });
                return;
            }

            if (activeView == "songs")
            {
                var ctx = new PlayContext { Kind = "local", Id = "local", Name = "Local Files" };
                var table = RichTrackTable.Create(tracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                table.AttachStickyHeader(sv, pageHost);
                contentHost.Children.Add(table.Element);
            }
            else if (activeView == "albums")
            {
                var wrap = new WrapPanel();
                foreach (var alb in lib.GetLocalAlbums().Where(a => string.IsNullOrEmpty(q) || a.Title.Contains(q, StringComparison.OrdinalIgnoreCase) || a.Artist.Contains(q, StringComparison.OrdinalIgnoreCase)).Take(300))
                {
                    var card = new CardItem { Kind = CardKind.Album, Id = $"localalb:{alb.Title}", Title = alb.Title, Subtitle = $"{alb.Artist} · {alb.Tracks.Count} tracks", Images = alb.Cover };
                    wrap.Children.Add(UiFactory.CreateMediaCard(card,
                        _ => AppController.Current.Player.PlayContext(alb.Tracks, 0, new PlayContext { Kind = "local", Id = card.Id, Name = alb.Title }),
                        _ => AppController.Current.Player.PlayContext(alb.Tracks, 0, new PlayContext { Kind = "local", Id = card.Id, Name = alb.Title })));
                }
                contentHost.Children.Add(wrap);
            }
            else if (activeView == "artists")
            {
                var wrap = new WrapPanel();
                foreach (var art in lib.GetLocalArtists().Where(a => string.IsNullOrEmpty(q) || a.Name.Contains(q, StringComparison.OrdinalIgnoreCase)).Take(300))
                {
                    var card = new CardItem { Kind = CardKind.Artist, Id = $"localart:{art.Name}", Title = art.Name, Subtitle = $"{art.Tracks.Count} tracks", Images = art.Cover };
                    wrap.Children.Add(UiFactory.CreateMediaCard(card,
                        _ => AppController.Current.Player.PlayContext(art.Tracks, 0, new PlayContext { Kind = "local", Id = card.Id, Name = art.Name }),
                        _ => AppController.Current.Player.PlayContext(art.Tracks, 0, new PlayContext { Kind = "local", Id = card.Id, Name = art.Name })));
                }
                contentHost.Children.Add(wrap);
            }
            else if (activeView == "folders")
            {
                var tree = lib.BuildFolderTree();
                var curPath = AppSettings.Current.LocalFolder;
                int curIdx = string.IsNullOrEmpty(curPath) ? -1 : tree.FindIndex(n => string.Equals(n.FullPath, curPath, StringComparison.OrdinalIgnoreCase));

                // Breadcrumb bar
                var crumbRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 12) };
                var allBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = "All Folders" };
                allBtn.Click += (_, _) => { AppSettings.Current.LocalFolder = ""; AppSettings.Current.MarkDirty(); RenderView(); };
                crumbRow.Children.Add(allBtn);

                var chain = new List<global::OmniTune.Services.LocalLibrary.LocalFolderNode>();
                for (int walk = curIdx; walk >= 0 && walk < tree.Count; walk = tree[walk].ParentIndex)
                    chain.Insert(0, tree[walk]);
                foreach (var node in chain)
                {
                    crumbRow.Children.Add(new TextBlock { Text = " › ", VerticalAlignment = VerticalAlignment.Center, Foreground = (Brush)Application.Current.Resources["FgTertiary"] });
                    var cb = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = node.Name };
                    var pCopy = node.FullPath;
                    cb.Click += (_, _) => { AppSettings.Current.LocalFolder = pCopy; AppSettings.Current.MarkDirty(); RenderView(); };
                    crumbRow.Children.Add(cb);
                }
                contentHost.Children.Add(crumbRow);

                var childIndices = curIdx < 0
                    ? tree.Select((n, idx) => (n, idx)).Where(x => x.n.ParentIndex < 0).Select(x => x.idx).ToList()
                    : tree[curIdx].Children;

                if (childIndices.Count > 0)
                {
                    var fWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
                    foreach (int ci in childIndices)
                    {
                        var fn = tree[ci];
                        var card = new CardItem { Kind = CardKind.Playlist, Id = fn.FullPath, Title = fn.Name, Subtitle = $"{fn.TotalTracks} tracks", Images = fn.Cover };
                        fWrap.Children.Add(UiFactory.CreateMediaCard(card,
                            _ => { AppSettings.Current.LocalFolder = fn.FullPath; AppSettings.Current.MarkDirty(); RenderView(); },
                            null));
                    }
                    contentHost.Children.Add(fWrap);
                }

                if (curIdx >= 0 && tree[curIdx].DirectTracks.Count > 0)
                {
                    var dTracks = tree[curIdx].DirectTracks;
                    var ctx = new PlayContext { Kind = "local", Id = tree[curIdx].FullPath, Name = tree[curIdx].Name };
                    var dirTable = RichTrackTable.Create(dTracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                    dirTable.AttachStickyHeader(sv, pageHost);
                    contentHost.Children.Add(dirTable.Element);
                }
            }
        }

        var tabButtons = new List<(string Key, Button Btn)>();
        void UpdateTabHighlight()
        {
            foreach (var (key, btn) in tabButtons)
                btn.SetResourceReference(FrameworkElement.StyleProperty, key == activeView ? "PillPrimaryButton" : "PillSecondaryButton");
        }

        foreach (var (key, lbl) in new[] { ("songs", "Songs"), ("albums", "Albums"), ("artists", "Artists"), ("folders", "Folders") })
        {
            var tb = new Button { Height = 30, Content = lbl, Margin = new Thickness(0, 0, 8, 0) };
            tabButtons.Add((key, tb));
            tb.Click += (_, _) =>
            {
                activeView = key;
                AppSettings.Current.LocalView = key;
                AppSettings.Current.MarkDirty();
                UpdateTabHighlight();
                RenderView();
            };
            tabsStack.Children.Add(tb);
        }
        UpdateTabHighlight();
        tabBar.Children.Add(tabsStack);
        root.Children.Add(tabBar);
        filterBox.TextChanged += (_, _) => RenderView();
        root.Children.Add(contentHost);
        RenderView();
        return pageHost;
    }

    public static UIElement BuildDownloadsPage()
    {
        var dm = AppController.Current.Downloads;
        var ds = AppController.Current.DownloadSync;
        var dlHostGrid = new Grid();
        var root = new StackPanel { Margin = new Thickness(48, 36, 48, 48) };
        var dlSv = new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
        dlHostGrid.Children.Add(dlSv);
        root.Children.Add(UiFactory.MonoLabel("OFFLINE LIBRARY · COLLECTIONS · OFFLINE SYNC ENGINE"));

        string activeFolderId = "";
        var headerHost = new DockPanel { Margin = new Thickness(0, 6, 0, 14) };
        var bodyHost = new StackPanel();

        void Rebuild()
        {
            headerHost.Children.Clear();
            bodyHost.Children.Clear();

            var completed = dm.Items.Where(i => i.Status == "Completed").ToList();
            int cutSegs = completed.Sum(i => i.CutSegments);
            long cutMs = completed.Sum(i => i.CutMs);
            var stats = $"{I18n.Plural("{} şarkı", completed.Count)} · {(global::OmniTune.Services.Downloads.DownloadService.FormatBytes(dm.TotalBytes()))}" +
                        (cutSegs > 0 ? $" · {cutSegs} SponsorBlock cuts ({cutMs / 1000}s saved)" : "");

            var actions = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            DockPanel.SetDock(actions, Dock.Right);
            if (!string.IsNullOrEmpty(activeFolderId))
            {
                var backBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 32, Content = "← All Downloads", Margin = new Thickness(0, 0, 8, 0) };
                backBtn.Click += (_, _) => { activeFolderId = ""; Rebuild(); };
                actions.Children.Add(backBtn);
            }
            var openBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "Open Folder", Margin = new Thickness(0, 0, 8, 0) };
            openBtn.Click += (_, _) =>
            {
                Directory.CreateDirectory(dm.GetDownloadsRoot());
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("explorer.exe", dm.GetDownloadsRoot()) { UseShellExecute = true });
            };
            var newColBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "+ New Folder", Margin = new Thickness(0, 0, 8, 0) };
            newColBtn.Click += (_, _) =>
            {
                var name = Microsoft.VisualBasic.Interaction.InputBox("Create virtual download folder:", "New Folder", "Offline Favorites");
                if (!string.IsNullOrWhiteSpace(name)) { dm.CreateCollection(name); Rebuild(); }
            };
            var pauseBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = AppSettings.Current.SyncPaused ? "Resume Sync" : "Pause Sync", Margin = new Thickness(0, 0, 8, 0) };
            pauseBtn.Click += (_, _) =>
            {
                AppSettings.Current.SyncPaused = !AppSettings.Current.SyncPaused;
                AppSettings.Current.MarkDirty();
                Rebuild();
            };
            var syncNowBtn = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Height = 32, Content = "Sync Now" };
            syncNowBtn.Click += async (_, _) => { AppController.Current.Toast("Running offline sync pass..."); await AppController.Current.RunOfflineSyncPassAsync(); Rebuild(); };
            actions.Children.Add(openBtn);
            actions.Children.Add(newColBtn);
            actions.Children.Add(pauseBtn);
            actions.Children.Add(syncNowBtn);
            headerHost.Children.Add(actions);

            var activeFolder = string.IsNullOrEmpty(activeFolderId) ? null : dm.Collections.FirstOrDefault(c => c.Id == activeFolderId);
            var hLeft = new StackPanel();
            hLeft.Children.Add(new TextBlock
            {
                Text = activeFolder?.Name ?? I18n.Tr("Downloads"),
                FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
                FontSize = 36,
                FontWeight = FontWeights.ExtraBold,
                Foreground = (Brush)Application.Current.Resources["FgPrimary"]
            });
            hLeft.Children.Add(new TextBlock { Text = $"{stats} · {dm.GetDownloadsRoot()}", FontFamily = (FontFamily)Application.Current.Resources["FontMono"], FontSize = 11.5, Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 4, 0, 0) });
            headerHost.Children.Add(hLeft);

            if (string.IsNullOrEmpty(activeFolderId))
            {
                // Active / Failed Queue
                var queueItems = dm.Items.Where(i => i.Status is "Queued" or "Downloading" or "Failed").ToList();
                if (queueItems.Count > 0)
                {
                    bodyHost.Children.Add(UiFactory.SectionTitle($"Queue ({queueItems.Count})"));
                    foreach (var d in queueItems)
                    {
                        var row = new DockPanel { Margin = new Thickness(0, 6, 0, 6) };
                        var actBtns = new StackPanel { Orientation = Orientation.Horizontal };
                        DockPanel.SetDock(actBtns, Dock.Right);
                        if (d.Status == "Failed")
                        {
                            var rBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 26, Content = "Retry", Margin = new Thickness(0, 0, 6, 0) };
                            rBtn.Click += (_, _) => dm.RetryDownload(d.Track.Id);
                            actBtns.Children.Add(rBtn);
                        }
                        var cBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = "Cancel" };
                        cBtn.Click += (_, _) => { if (d.Synced) ds.ExcludeTrack(d.Track); else dm.CancelDownload(d.Track.Id); Rebuild(); };
                        actBtns.Children.Add(cBtn);
                        row.Children.Add(actBtns);
                        row.Children.Add(new TextBlock
                        {
                            Text = $"{d.Track.Name} — {d.Track.ArtistLine}   [{d.Status} {d.Progress:P0}] {d.Error}",
                            Foreground = d.Status == "Failed" ? (Brush)Application.Current.Resources["StatusError"] : (Brush)Application.Current.Resources["FgSecondary"],
                            VerticalAlignment = VerticalAlignment.Center,
                            TextTrimming = TextTrimming.CharacterEllipsis
                        });
                        bodyHost.Children.Add(row);
                    }
                }

                // Synced Collections Rules
                if (ds.Rules.Count > 0)
                {
                    var sHdr = UiFactory.SectionTitle($"Synced Collections ({ds.Rules.Count})");
                    sHdr.Margin = new Thickness(0, 16, 0, 8);
                    bodyHost.Children.Add(sHdr);
                    foreach (var r in ds.Rules)
                    {
                        var ruleRow = new DockPanel { Margin = new Thickness(0, 4, 0, 4) };
                        var rBtns = new StackPanel { Orientation = Orientation.Horizontal };
                        DockPanel.SetDock(rBtns, Dock.Right);
                        var retryRule = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = "Retry Failed", Margin = new Thickness(0, 0, 6, 0) };
                        retryRule.Click += (_, _) => ds.RetryFailed(r.Id);
                        var unsyncBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = "Remove Sync" };
                        unsyncBtn.Click += (_, _) =>
                        {
                            var ask = MessageBox.Show($"Delete downloaded files for '{r.Name}' as well?\nYes = Delete synced files, No = Keep as manual downloads.", "Remove Sync", MessageBoxButton.YesNoCancel, MessageBoxImage.Question);
                            if (ask == MessageBoxResult.Cancel) return;
                            ds.DisableRule(r.Id, ask == MessageBoxResult.Yes);
                            Rebuild();
                        };
                        rBtns.Children.Add(retryRule);
                        rBtns.Children.Add(unsyncBtn);
                        ruleRow.Children.Add(rBtns);
                        ruleRow.Children.Add(new TextBlock
                        {
                            Text = $"{r.Name} · {r.TrackIds.Count} tracks{(r.Excluded.Count > 0 ? $" · {r.Excluded.Count} excluded" : "")}",
                            FontSize = 13,
                            Foreground = (Brush)Application.Current.Resources["FgPrimary"],
                            VerticalAlignment = VerticalAlignment.Center
                        });
                        bodyHost.Children.Add(ruleRow);
                    }
                }

                // Virtual Folders
                if (dm.Collections.Count > 0)
                {
                    var fHdr = UiFactory.SectionTitle($"Folders ({dm.Collections.Count})");
                    fHdr.Margin = new Thickness(0, 16, 0, 10);
                    bodyHost.Children.Add(fHdr);
                    var fWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
                    foreach (var col in dm.Collections)
                    {
                        var colTracks = dm.GetCollectionTracks(col.Id);
                        var cover = colTracks.FirstOrDefault(t => t.Album.Images.Count > 0)?.Album.Images ?? [];
                        var card = new CardItem { Kind = CardKind.Playlist, Id = col.Id, Title = col.Name, Subtitle = $"{col.TrackIds.Count} tracks", Images = cover };
                        fWrap.Children.Add(UiFactory.CreateMediaCard(card, _ => { activeFolderId = col.Id; Rebuild(); }, _ =>
                        {
                            if (colTracks.Count > 0) AppController.Current.Player.PlayContext(colTracks, 0, new PlayContext { Kind = "downloads", Id = col.Id, Name = col.Name });
                        }));
                    }
                    bodyHost.Children.Add(fWrap);
                }
            }

            // Track Table
            var tracks = activeFolder != null ? dm.GetCollectionTracks(activeFolder.Id) : completed.Select(i => i.Track).ToList();
            if (tracks.Count == 0 && dm.Items.Count == 0)
            {
                bodyHost.Children.Add(new TextBlock { Text = "Right-click any song and pick 'Download Offline' to save it with cover art and synced lyrics.", Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 12, 0, 0) });
            }
            else if (tracks.Count > 0)
            {
                var tHdr = UiFactory.SectionTitle($"Songs ({tracks.Count})");
                tHdr.Margin = new Thickness(0, 16, 0, 8);
                bodyHost.Children.Add(tHdr);
                var ctx = new PlayContext { Kind = "downloads", Id = activeFolder?.Id ?? "downloads", Name = activeFolder?.Name ?? "Downloads" };
                var table = RichTrackTable.Create(tracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                table.AttachStickyHeader(dlSv, dlHostGrid);
                bodyHost.Children.Add(table.Element);
            }
        }

        root.Children.Add(headerHost);
        root.Children.Add(bodyHost);
        Rebuild();
        return dlHostGrid;
    }

    public static UIElement BuildRadioPage()
    {
        var rad = AppController.Current.Radio;
        var root = new StackPanel { Margin = new Thickness(48, 36, 48, 48) };
        root.Children.Add(RadioAndConcertsPages.BuildStationGridSection(() => AppController.Current.RefreshCurrentRoute()));
        root.Children.Add(UiFactory.MonoLabel("INTERNET RADIO · RADIO-BROWSER FAILOVER · LIVE ICY TITLES"));

        var topDock = new DockPanel { Margin = new Thickness(0, 6, 0, 14) };
        var addCustomBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 34, Content = "+ Custom Stream URL" };
        DockPanel.SetDock(addCustomBtn, Dock.Right);
        addCustomBtn.Click += (_, _) =>
        {
            var url = Microsoft.VisualBasic.Interaction.InputBox("Enter Icecast / Shoutcast / HLS stream URL:", "Add Custom Station", "https://");
            if (string.IsNullOrWhiteSpace(url) || !url.StartsWith("http", StringComparison.OrdinalIgnoreCase)) return;
            var name = Microsoft.VisualBasic.Interaction.InputBox("Station display name:", "Add Custom Station", "My Custom Radio");
            var st = rad.CreateCustomStation(name, url);
            AppController.Current.PlayRadioStation(st);
        };
        topDock.Children.Add(addCustomBtn);
        topDock.Children.Add(new TextBlock
        {
            Text = I18n.Tr("Radio"),
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 36,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        });
        root.Children.Add(topDock);

        var controlsBar = new DockPanel { Margin = new Thickness(0, 0, 0, 12) };
        var countryCombo = new ComboBox { Width = 140, Height = 38, Margin = new Thickness(8, 0, 0, 0) };
        countryCombo.Items.Add(new ComboBoxItem { Content = "All Countries", Tag = "" });
        foreach (var (cc, nm) in new[] { ("US", "United States"), ("GB", "United Kingdom"), ("DE", "Germany"), ("TR", "Turkey"), ("FR", "France"), ("JP", "Japan"), ("IN", "India"), ("BR", "Brazil") })
            countryCombo.Items.Add(new ComboBoxItem { Content = nm, Tag = cc });
        countryCombo.SelectedIndex = 0;
        DockPanel.SetDock(countryCombo, Dock.Right);
        var searchBox = new TextBox { Style = (Style)Application.Current.Resources["EditorialTextBox"], Height = 38 };
        controlsBar.Children.Add(countryCombo);
        controlsBar.Children.Add(searchBox);
        root.Children.Add(controlsBar);

        string activeTab = "discover"; // discover | favorites | recent
        string activeTag = "";
        int offset = 0;
        var genresRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
        var tabsRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 12) };
        var stationsHost = new WrapPanel();
        var moreBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Content = "Load more stations", Margin = new Thickness(0, 14, 0, 0), HorizontalAlignment = HorizontalAlignment.Left, Visibility = Visibility.Collapsed };

        void AddStationCard(RadioStation st)
        {
            var card = new Border
            {
                Width = 260,
                Padding = new Thickness(14),
                Margin = new Thickness(0, 0, 12, 12),
                Background = (Brush)Application.Current.Resources["BgRaised"],
                BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
                BorderThickness = new Thickness(1),
                CornerRadius = (CornerRadius)Application.Current.Resources["RadiusSurface"],
                Cursor = Cursors.Hand
            };
            var dp = new DockPanel();
            var favBtn = new Button
            {
                Style = (Style)Application.Current.Resources["GhostButton"],
                Width = 28,
                Height = 28,
                Content = rad.IsFavorite(st.Uuid) ? "♥" : "♡",
                Foreground = rad.IsFavorite(st.Uuid) ? (Brush)Application.Current.Resources["AccentBase"] : (Brush)Application.Current.Resources["FgTertiary"],
                VerticalAlignment = VerticalAlignment.Top
            };
            favBtn.Click += (_, e) =>
            {
                e.Handled = true;
                rad.ToggleFavorite(st);
                favBtn.Content = rad.IsFavorite(st.Uuid) ? "♥" : "♡";
                favBtn.Foreground = rad.IsFavorite(st.Uuid) ? (Brush)Application.Current.Resources["AccentBase"] : (Brush)Application.Current.Resources["FgTertiary"];
            };
            DockPanel.SetDock(favBtn, Dock.Right);
            dp.Children.Add(favBtn);

            var sp = new StackPanel();
            sp.Children.Add(UiFactory.MonoLabel($"LIVE · {st.Codec} {(st.Bitrate > 0 ? st.Bitrate + "k" : "")} · {st.CountryCode}".Trim(' ', '·')));
            sp.Children.Add(new TextBlock { Text = st.Name, FontWeight = FontWeights.Bold, FontSize = 15, Foreground = (Brush)Application.Current.Resources["FgPrimary"], TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 4, 0, 2) });
            sp.Children.Add(new TextBlock { Text = string.Join(" · ", st.Tags.Take(3)), FontSize = 12, Foreground = (Brush)Application.Current.Resources["FgSecondary"], TextTrimming = TextTrimming.CharacterEllipsis });
            dp.Children.Add(sp);
            card.Child = dp;
            card.MouseLeftButtonUp += (_, _) => AppController.Current.PlayRadioStation(st);
            stationsHost.Children.Add(card);
        }

        async Task LoadAsync(bool append)
        {
            if (activeTab == "favorites")
            {
                stationsHost.Children.Clear();
                moreBtn.Visibility = Visibility.Collapsed;
                foreach (var st in rad.Favorites) AddStationCard(st);
                if (rad.Favorites.Count == 0) stationsHost.Children.Add(new TextBlock { Text = "No favorite radio stations yet.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                return;
            }
            if (activeTab == "recent")
            {
                stationsHost.Children.Clear();
                moreBtn.Visibility = Visibility.Collapsed;
                foreach (var st in rad.Recent) AddStationCard(st);
                if (rad.Recent.Count == 0) stationsHost.Children.Add(new TextBlock { Text = "No recently played stations.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                return;
            }

            if (!append) offset = 0;
            var cc = (countryCombo.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "";
            var stations = await rad.SearchStationsAsync(searchBox.Text, activeTag, cc, string.IsNullOrEmpty(searchBox.Text) && string.IsNullOrEmpty(activeTag) ? "clickcount" : "votes", offset, 40);
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                if (!append) stationsHost.Children.Clear();
                foreach (var st in stations) AddStationCard(st);
                offset += stations.Count;
                moreBtn.Visibility = stations.Count >= 40 ? Visibility.Visible : Visibility.Collapsed;
            });
        }

        foreach (var (tKey, tLbl) in new[] { ("discover", "Discover"), ("favorites", $"Favorites ({rad.Favorites.Count})"), ("recent", "Recently Played") })
        {
            var tb = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Content = tLbl, Margin = new Thickness(0, 0, 8, 0) };
            tb.Click += (_, _) => { activeTab = tKey; _ = LoadAsync(false); };
            tabsRow.Children.Add(tb);
        }
        foreach (var (gTag, gLbl) in global::OmniTune.Services.Radio.RadioService.FeaturedGenres)
        {
            var gb = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(10, 0, 10, 0), Margin = new Thickness(0, 0, 4, 4), Content = gLbl };
            gb.Click += (_, _) => { activeTab = "discover"; activeTag = activeTag == gTag ? "" : gTag; _ = LoadAsync(false); };
            genresRow.Children.Add(gb);
        }

        root.Children.Add(tabsRow);
        root.Children.Add(genresRow);
        root.Children.Add(stationsHost);
        moreBtn.Click += (_, _) => _ = LoadAsync(true);
        root.Children.Add(moreBtn);

        countryCombo.SelectionChanged += (_, _) => { activeTab = "discover"; _ = LoadAsync(false); };
        searchBox.KeyDown += (_, e) => { if (e.Key == Key.Enter) { activeTab = "discover"; _ = LoadAsync(false); } };
        _ = LoadAsync(false);
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static UIElement BuildPodcastsPage()
    {
        var pod = AppController.Current.Podcasts;
        var root = new StackPanel { Margin = new Thickness(48, 36, 48, 48) };
        root.Children.Add(UiFactory.MonoLabel("PODCASTS · RSS FEEDS · CHARTS · CHAPTERS · TRANSCRIPTS · OPML"));

        var topDock = new DockPanel { Margin = new Thickness(0, 6, 0, 14) };
        var opmlBtns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        DockPanel.SetDock(opmlBtns, Dock.Right);
        var impBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "Import OPML...", Margin = new Thickness(0, 0, 8, 0) };
        impBtn.Click += async (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "OPML Files|*.opml;*.xml" };
            if (dlg.ShowDialog() == true)
            {
                AppController.Current.Toast("Importing OPML feeds...");
                int n = await pod.ImportOpmlAsync(dlg.FileName);
                AppController.Current.Toast($"Imported {n} podcast subscriptions");
                AppController.Current.Navigate(RouteKind.Podcasts);
            }
        };
        var expBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "Export OPML" };
        expBtn.Click += (_, _) =>
        {
            var dlg = new SaveFileDialog { FileName = "OmniTune Podcasts.opml", Filter = "OPML File|*.opml" };
            if (dlg.ShowDialog() == true) { pod.ExportOpml(dlg.FileName); AppController.Current.Toast("Exported subscriptions to OPML"); }
        };
        opmlBtns.Children.Add(impBtn);
        opmlBtns.Children.Add(expBtn);
        topDock.Children.Add(opmlBtns);
        var podTitleStack = new StackPanel();
        podTitleStack.Children.Add(new TextBlock
        {
            Text = "Podcasts",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 36,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        });
        if (pod.TotalSavedTimeMs > 0)
        {
            var savedTxt = pod.TotalSavedTimeMs >= 60_000
                ? $"{TimeSpan.FromMilliseconds(pod.TotalSavedTimeMs).TotalMinutes:0.#} min saved by Trim Silence"
                : $"{pod.TotalSavedTimeMs / 1000.0:0.#} sec saved by Trim Silence";
            podTitleStack.Children.Add(new TextBlock
            {
                Text = savedTxt,
                FontSize = 12,
                Foreground = (Brush)Application.Current.Resources["FgSecondary"],
                Margin = new Thickness(0, 2, 0, 0)
            });
        }
        topDock.Children.Add(podTitleStack);
        root.Children.Add(topDock);

        var bar = new Grid { Margin = new Thickness(0, 0, 0, 14) };
        bar.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        bar.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(10) });
        bar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var qBox = new TextBox { Style = (Style)Application.Current.Resources["EditorialTextBox"], Height = 40 };
        Grid.SetColumn(qBox, 0);
        bar.Children.Add(qBox);
        var addRss = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 40, Content = "Search / Add RSS" };
        Grid.SetColumn(addRss, 2);
        bar.Children.Add(addRss);
        root.Children.Add(bar);

        string activeTab = "discover"; // discover | subs | new | downloaded
        var tabsRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 16) };
        var contentHost = new StackPanel();

        void RenderEpisodesList(IEnumerable<PodcastEpisode> eps)
        {
            foreach (var ep in eps)
            {
                var row = new Border
                {
                    Padding = new Thickness(14),
                    Margin = new Thickness(0, 0, 0, 8),
                    Background = (Brush)Application.Current.Resources["BgRaised"],
                    CornerRadius = (CornerRadius)Application.Current.Resources["RadiusSurface"],
                    Cursor = Cursors.Hand
                };
                var dp = new DockPanel();
                var actPanel = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Top };
                DockPanel.SetDock(actPanel, Dock.Right);
                bool hasLocal = !string.IsNullOrEmpty(ep.LocalFile) && File.Exists(ep.LocalFile);
                var dlBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = hasLocal ? "Downloaded ✓" : "Download", Margin = new Thickness(0, 0, 4, 0) };
                dlBtn.Click += async (_, e) =>
                {
                    e.Handled = true;
                    if (hasLocal) { pod.DeleteEpisodeDownload(ep); dlBtn.Content = "Download"; }
                    else { dlBtn.Content = "0%"; dlBtn.IsEnabled = false; await pod.DownloadEpisodeAsync(ep, new Progress<double>(f => dlBtn.Dispatcher.InvokeAsync(() => dlBtn.Content = $"{f:P0}"))); dlBtn.IsEnabled = true; dlBtn.Content = "Downloaded ✓"; }
                };
                var markBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = ep.Completed ? "Played ✓" : "Mark Played" };
                markBtn.Click += (_, e) => { e.Handled = true; pod.TogglePlayed(ep); markBtn.Content = ep.Completed ? "Played ✓" : "Mark Played"; };
                actPanel.Children.Add(dlBtn);
                actPanel.Children.Add(markBtn);
                dp.Children.Add(actPanel);

                var sp = new StackPanel();
                var progText = ep.ProgressMs > 0 && !ep.Completed ? $" · Resume {UiFactory.FormatDuration((int)ep.ProgressMs)}" : ep.Completed ? " · Played" : "";
                sp.Children.Add(new TextBlock { Text = ep.Title, FontWeight = FontWeights.Bold, FontSize = 14, Foreground = (Brush)Application.Current.Resources["FgPrimary"] });
                sp.Children.Add(new TextBlock { Text = $"{ep.ShowName} · {UiFactory.FormatDuration(ep.DurationMs)}{progText} · {ep.Description}", MaxHeight = 36, TextTrimming = TextTrimming.CharacterEllipsis, FontSize = 12, Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                if (ep.Chapters.Count > 0)
                {
                    var chWrap = new WrapPanel { Margin = new Thickness(0, 6, 0, 0) };
                    foreach (var ch in ep.Chapters.Take(10))
                    {
                        var chBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 24, Padding = new Thickness(10, 0, 10, 0), Margin = new Thickness(0, 4, 6, 0), FontSize = 11, Content = $"{UiFactory.FormatDuration((int)ch.StartMs)} {ch.Title}" };
                        chBtn.Click += (_, e) => { e.Handled = true; AppController.Current.Player.PlaySingle(ep.ToTrack()); AppController.Current.Player.Seek(ch.StartMs); };
                        chWrap.Children.Add(chBtn);
                    }
                    sp.Children.Add(chWrap);
                }
                dp.Children.Add(sp);
                row.Child = dp;
                row.MouseLeftButtonUp += (_, _) => AppController.Current.Player.PlaySingle(ep.ToTrack());
                contentHost.Children.Add(row);
            }
        }

        void ShowEpisodes(PodcastShow show)
        {
            Application.Current.Dispatcher.InvokeAsync(() =>
            {
                contentHost.Children.Clear();
                contentHost.Children.Add(UiFactory.BuildCollapsingHeader("PODCAST", show.Name, $"{show.Publisher} · {show.Episodes.Count} episodes",
                    show.Images, () => { if (show.Episodes.Count > 0) AppController.Current.Player.PlaySingle(show.Episodes[0].ToTrack()); }));

                var controlsRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 16) };
                var subBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Margin = new Thickness(0, 0, 8, 0), Content = pod.Subscriptions.Any(s => s.FeedUrl == show.FeedUrl) ? "Subscribed ✓" : "Subscribe" };
                subBtn.Click += (_, _) =>
                {
                    if (pod.Subscriptions.Any(s => s.FeedUrl == show.FeedUrl)) { pod.Unsubscribe(show.FeedUrl); subBtn.Content = "Subscribe"; }
                    else { pod.Subscribe(show); subBtn.Content = "Subscribed ✓"; }
                };
                controlsRow.Children.Add(subBtn);
                var storedShow = pod.Subscriptions.FirstOrDefault(s => s.FeedUrl == show.FeedUrl) ?? show;
                var vbBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Margin = new Thickness(0, 0, 8, 0), Content = (storedShow.VoiceBoostOverride ?? AppSettings.Current.PodcastVoiceBoost) ? "Voice Boost: ON" : "Voice Boost: OFF" };
                vbBtn.Click += (_, _) =>
                {
                    bool next = !(storedShow.VoiceBoostOverride ?? AppSettings.Current.PodcastVoiceBoost);
                    storedShow.VoiceBoostOverride = show.VoiceBoostOverride = next;
                    pod.Save();
                    vbBtn.Content = next ? "Voice Boost: ON" : "Voice Boost: OFF";
                };
                controlsRow.Children.Add(vbBtn);
                var tsBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = (storedShow.TrimSilenceOverride ?? AppSettings.Current.PodcastTrimSilence) ? "Trim Silence: ON" : "Trim Silence: OFF" };
                tsBtn.Click += (_, _) =>
                {
                    bool next = !(storedShow.TrimSilenceOverride ?? AppSettings.Current.PodcastTrimSilence);
                    storedShow.TrimSilenceOverride = show.TrimSilenceOverride = next;
                    pod.Save();
                    tsBtn.Content = next ? "Trim Silence: ON" : "Trim Silence: OFF";
                };
                controlsRow.Children.Add(tsBtn);
                contentHost.Children.Add(controlsRow);
                RenderEpisodesList(show.Episodes.Take(40));
            });
        }

        async Task RenderTabAsync(string input = "")
        {
            if (activeTab == "subs")
            {
                contentHost.Children.Clear();
                var wrap = new WrapPanel();
                foreach (var sh in pod.Subscriptions)
                    wrap.Children.Add(UiFactory.CreateMediaCard(new CardItem { Kind = CardKind.Podcast, Id = sh.FeedUrl, Title = sh.Name, Subtitle = $"{sh.Publisher} · {sh.Episodes.Count} eps", Images = sh.Images }, async _ => { var full = await pod.FetchFeedAsync(sh.FeedUrl); if (full != null) ShowEpisodes(full); }, null));
                contentHost.Children.Add(wrap);
                if (pod.Subscriptions.Count == 0) contentHost.Children.Add(new TextBlock { Text = "No subscribed podcasts yet.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                return;
            }
            if (activeTab == "new")
            {
                contentHost.Children.Clear();
                var eps = pod.GetNewEpisodesAcrossSubscriptions();
                if (eps.Count == 0) contentHost.Children.Add(new TextBlock { Text = "Subscribe to shows to see new episodes here.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                else RenderEpisodesList(eps);
                return;
            }
            if (activeTab == "downloaded")
            {
                contentHost.Children.Clear();
                var eps = pod.GetDownloadedEpisodes();
                if (eps.Count == 0) contentHost.Children.Add(new TextBlock { Text = "No downloaded episodes yet.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                else RenderEpisodesList(eps);
                return;
            }
            if (input.StartsWith("http", StringComparison.OrdinalIgnoreCase))
            {
                var show = await pod.FetchFeedAsync(input);
                if (show != null) { pod.Subscribe(show); ShowEpisodes(show); }
                return;
            }
            var shows = string.IsNullOrWhiteSpace(input) ? await pod.GetTopChartsAsync() : await pod.SearchDirectoryAsync(input);
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                contentHost.Children.Clear();
                var wrap = new WrapPanel();
                foreach (var sh in shows)
                {
                    wrap.Children.Add(UiFactory.CreateMediaCard(new CardItem { Kind = CardKind.Podcast, Id = sh.FeedUrl, Title = sh.Name, Subtitle = sh.Publisher, Images = sh.Images },
                        async _ => { var full = await pod.FetchFeedAsync(sh.FeedUrl); if (full != null) ShowEpisodes(full); }, null));
                }
                contentHost.Children.Add(wrap);
            });
        }

        foreach (var (k, lbl) in new[] { ("discover", "Discover & Charts"), ("subs", $"Subscriptions ({pod.Subscriptions.Count})"), ("new", "New Episodes"), ("downloaded", "Downloaded") })
        {
            var tb = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Content = lbl, Margin = new Thickness(0, 0, 8, 0) };
            tb.Click += (_, _) => { activeTab = k; _ = RenderTabAsync(); };
            tabsRow.Children.Add(tb);
        }
        root.Children.Add(tabsRow);
        root.Children.Add(contentHost);
        addRss.Click += (_, _) => { activeTab = "discover"; _ = RenderTabAsync(qBox.Text); };
        qBox.KeyDown += (_, e) => { if (e.Key == Key.Enter) { activeTab = "discover"; _ = RenderTabAsync(qBox.Text); } };
        _ = RenderTabAsync("");
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static UIElement BuildStatsPage()
    {
        var an = AppController.Current.Analytics;
        var sc = AppController.Current.Scrobbler;
        var root = new StackPanel { Margin = new Thickness(48, 36, 48, 48) };
        root.Children.Add(UiFactory.MonoLabel("LISTENING STATS · YEAR IN REVIEW · HEATMAP · IMPORTS"));

        root.Children.Add(new TextBlock
        {
            Text = "Listening Stats",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 36,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"],
            Margin = new Thickness(0, 6, 0, 14)
        });

        string activeTab = "month"; // week | month | all | year
        int selectedYear = 0;

        var tabBar = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
        var bodyHost = new StackPanel();

        void Render()
        {
            bodyHost.Children.Clear();
            tabBar.Children.Clear();

            foreach (var (k, lbl) in new[] { ("week", "Last 7 Days"), ("month", "Last 30 Days"), ("all", "All Time"), ("year", "Year in Review") })
            {
                var kCopy = k;
                var b = new Button
                {
                    Style = (Style)Application.Current.Resources[activeTab == k ? "PillPrimaryButton" : "PillSecondaryButton"],
                    Height = 32,
                    Content = lbl,
                    Margin = new Thickness(0, 0, 8, 6)
                };
                b.Click += (_, _) => { activeTab = kCopy; Render(); };
                tabBar.Children.Add(b);
            }

            // Imports bar
            var impRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
            var spImpBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Content = "Import Spotify (.zip / .json)", Margin = new Thickness(0, 0, 8, 6) };
            spImpBtn.Click += (_, _) =>
            {
                var dlg = new OpenFileDialog { Filter = "Spotify History|*.json;*.zip", Multiselect = true };
                if (dlg.ShowDialog() == true)
                {
                    var (added, dups) = an.ImportSpotifyHistoryFiles(dlg.FileNames);
                    AppController.Current.Toast($"Imported {added} Spotify plays ({dups} duplicates skipped)");
                    Render();
                }
            };
            var lfmImpBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Content = "Import Last.fm ▾", Margin = new Thickness(0, 0, 8, 6) };
            lfmImpBtn.Click += (_, _) =>
            {
                var cm = new ContextMenu();
                var mApi = new MenuItem { Header = "From Last.fm Username (Full API History)" };
                mApi.Click += async (_, _) =>
                {
                    var user = Microsoft.VisualBasic.Interaction.InputBox("Last.fm username:", "Import Last.fm History", sc.Secrets.LastfmUser);
                    if (string.IsNullOrWhiteSpace(user)) return;
                    var key = !string.IsNullOrEmpty(sc.Secrets.LastfmApiKey)
                        ? sc.Secrets.LastfmApiKey
                        : Microsoft.VisualBasic.Interaction.InputBox("Last.fm API key (Settings › Connections):", "Import Last.fm History", "");
                    if (string.IsNullOrWhiteSpace(key)) return;
                    AppController.Current.Toast("Fetching full Last.fm history...");
                    var (added, dups, err) = await an.ImportLastfmHistoryAsync(user, key);
                    AppController.Current.Toast(string.IsNullOrEmpty(err) ? $"Imported {added} Last.fm plays ({dups} dupes)" : $"Last.fm import failed: {err}", !string.IsNullOrEmpty(err));
                    Render();
                };
                var mFile = new MenuItem { Header = "From Export File (CSV / TSV / JSON / ZIP)..." };
                mFile.Click += (_, _) =>
                {
                    var dlg = new OpenFileDialog { Filter = "Last.fm Export|*.csv;*.tsv;*.txt;*.json;*.jsonl;*.zip", Multiselect = true };
                    if (dlg.ShowDialog() == true)
                    {
                        var (added, dups) = an.ImportLastfmExportFiles(dlg.FileNames);
                        AppController.Current.Toast($"Imported {added} Last.fm plays from file ({dups} dupes)");
                        Render();
                    }
                };
                cm.Items.Add(mApi);
                cm.Items.Add(mFile);
                cm.PlacementTarget = lfmImpBtn;
                cm.IsOpen = true;
            };
            var lbImpBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Content = "Import ListenBrainz ▾", Margin = new Thickness(0, 0, 8, 6) };
            lbImpBtn.Click += (_, _) =>
            {
                var cm = new ContextMenu();
                var mApi = new MenuItem { Header = "From ListenBrainz Username (Full API History)" };
                mApi.Click += async (_, _) =>
                {
                    var user = Microsoft.VisualBasic.Interaction.InputBox("ListenBrainz username:", "Import ListenBrainz History", sc.Secrets.ListenBrainzUser);
                    if (string.IsNullOrWhiteSpace(user)) return;
                    AppController.Current.Toast("Fetching full ListenBrainz listens...");
                    var (added, dups, err) = await an.ImportListenBrainzHistoryAsync(user, sc.Secrets.ListenBrainzToken);
                    AppController.Current.Toast(string.IsNullOrEmpty(err) ? $"Imported {added} ListenBrainz listens ({dups} dupes)" : $"ListenBrainz import failed: {err}", !string.IsNullOrEmpty(err));
                    Render();
                };
                var mFile = new MenuItem { Header = "From Export File (JSONL / JSON / ZIP)..." };
                mFile.Click += (_, _) =>
                {
                    var dlg = new OpenFileDialog { Filter = "ListenBrainz Export|*.jsonl;*.listens;*.json;*.txt;*.zip", Multiselect = true };
                    if (dlg.ShowDialog() == true)
                    {
                        var (added, dups) = an.ImportListenBrainzExportFiles(dlg.FileNames);
                        AppController.Current.Toast($"Imported {added} ListenBrainz listens from file ({dups} dupes)");
                        Render();
                    }
                };
                cm.Items.Add(mApi);
                cm.Items.Add(mFile);
                cm.PlacementTarget = lbImpBtn;
                cm.IsOpen = true;
            };
            impRow.Children.Add(spImpBtn);
            impRow.Children.Add(lfmImpBtn);
            impRow.Children.Add(lbImpBtn);
            if (an.ImportedCount() > 0)
            {
                var clearImp = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 30, Content = $"Remove Imported ({an.ImportedCount():N0}) ▾", Margin = new Thickness(0, 0, 0, 6) };
                clearImp.Click += (_, _) =>
                {
                    var cm = new ContextMenu();
                    foreach (var (srcKey, srcLabel) in new[]
                    {
                        ("spotify-import", "Spotify History Imports"),
                        ("lastfm-import", "Last.fm Imports"),
                        ("listenbrainz-import", "ListenBrainz Imports")
                    })
                    {
                        int cnt = an.ImportedCount(srcKey);
                        if (cnt <= 0) continue;
                        var k = srcKey;
                        var l = srcLabel;
                        var mi = new MenuItem { Header = $"Remove {l} ({cnt:N0})" };
                        mi.Click += (_, _) => { an.RemoveImported(k); AppController.Current.Toast($"Removed {l}"); Render(); };
                        cm.Items.Add(mi);
                    }
                    cm.Items.Add(new Separator());
                    var mAll = new MenuItem { Header = $"Remove All Imported ({an.ImportedCount():N0})" };
                    mAll.Click += (_, _) => { an.RemoveImported(); AppController.Current.Toast("Removed all imported plays"); Render(); };
                    cm.Items.Add(mAll);
                    cm.PlacementTarget = clearImp;
                    cm.IsOpen = true;
                };
                impRow.Children.Add(clearImp);
            }
            bodyHost.Children.Add(impRow);

            void AddKpi(WrapPanel host, string label, string val)
            {
                var card = new Border
                {
                    Width = 205,
                    Padding = new Thickness(16),
                    Margin = new Thickness(0, 0, 12, 12),
                    Background = (Brush)Application.Current.Resources["BgRaised"],
                    BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
                    BorderThickness = new Thickness(1),
                    CornerRadius = (CornerRadius)Application.Current.Resources["RadiusSurface"]
                };
                var sp = new StackPanel();
                sp.Children.Add(UiFactory.MonoLabel(label));
                sp.Children.Add(new TextBlock { Text = val, FontSize = 26, FontWeight = FontWeights.ExtraBold, Foreground = (Brush)Application.Current.Resources["AccentBase"], Margin = new Thickness(0, 6, 0, 0), TextTrimming = TextTrimming.CharacterEllipsis });
                card.Child = sp;
                host.Children.Add(card);
            }

            if (activeTab == "year")
            {
                var availYears = global::OmniTune.Services.Analytics.YearReviewService.GetAvailableYears(an.Events);
                if (!availYears.Contains(selectedYear)) selectedYear = availYears.FirstOrDefault();

                var yrBar = new WrapPanel { Margin = new Thickness(0, 0, 0, 16) };
                foreach (var y in availYears)
                {
                    int yCopy = y;
                    var yb = new Button
                    {
                        Style = (Style)Application.Current.Resources[selectedYear == y ? "PillPrimaryButton" : "GhostButton"],
                        Height = 28,
                        Content = y == 0 ? "Last 12 Months" : y.ToString(),
                        Margin = new Thickness(0, 0, 6, 4)
                    };
                    yb.Click += (_, _) => { selectedYear = yCopy; Render(); };
                    yrBar.Children.Add(yb);
                }
                if (availYears.Count == 0) yrBar.Children.Add(new TextBlock { Text = "Need at least 5 streams for a Year in Review.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                bodyHost.Children.Add(yrBar);

                var rev = global::OmniTune.Services.Analytics.YearReviewService.Build(an.Events, selectedYear, name => AppController.Current.MusicBrainz.GenresStore.GetCached(name));
                var kpi = new WrapPanel { Margin = new Thickness(0, 0, 0, 16) };
                AddKpi(kpi, "HOURS LISTENED", $"{rev.TotalMs / 3600000.0:0.0} hrs");
                AddKpi(kpi, "STREAMS", $"{rev.Streams:N0}");
                AddKpi(kpi, "LONGEST STREAK", $"{rev.LongestStreakDays} days");
                AddKpi(kpi, "ACTIVE DAYS", $"{rev.ActiveDays} / {rev.DaysInPeriod}");
                AddKpi(kpi, "DISCOVERIES", $"{rev.NewArtistsCount} new artists");
                if (rev.BusiestDay.HasValue)
                    AddKpi(kpi, "BUSIEST DAY", $"{rev.BusiestDay.Value:MMM d} ({rev.BusiestDayMs / 60000}m)");
                bodyHost.Children.Add(kpi);

                var shareRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
                var storyBtn = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Height = 32, Content = I18n.Tr("Launch Wrapped Story (10 Slides)"), Margin = new Thickness(0, 0, 8, 6), IsEnabled = rev.Streams >= 5 };
                storyBtn.Click += (_, _) => SecondaryPages.ShowYearReviewStoryOverlay(Application.Current.MainWindow, selectedYear);
                var playTopBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = $"Play Top {rev.TopPlaylistTracks.Count} Songs", Margin = new Thickness(0, 0, 8, 6), IsEnabled = rev.TopPlaylistTracks.Count > 0 };
                playTopBtn.Click += (_, _) => AppController.Current.Player.PlayContext(rev.TopPlaylistTracks, 0, new PlayContext { Kind = "smart", Id = $"review:{rev.Year}", Name = rev.Rolling ? "Last 12 Months" : $"{rev.Year} Top Songs" });
                var savePlBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = I18n.Tr("Save as Playlist"), Margin = new Thickness(0, 0, 8, 6), IsEnabled = rev.TopPlaylistTracks.Count > 0 };
                savePlBtn.Click += (_, _) =>
                {
                    var pl = AppController.Current.LocalLibrary.CreateLocalPlaylist(rev.Rolling ? "Last 12 Months Top Songs" : $"{rev.Year} Top Songs", rev.TopPlaylistTracks);
                    AppController.Current.Toast($"Saved '{pl.Name}' ({pl.TotalTracks} tracks)");
                    AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
                };
                var copyCardBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "Copy Review Card (PNG)", Margin = new Thickness(0, 0, 8, 6) };
                copyCardBtn.Click += async (_, _) =>
                {
                    var png = await Services.ShareCardService.RenderYearReviewCardAsync(rev);
                    Services.ShareCardService.CopyPngToClipboard(png);
                    AppController.Current.Toast("Year in Review card copied to clipboard!");
                };
                var saveCardBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "Save Review Card...", Margin = new Thickness(0, 0, 0, 6) };
                saveCardBtn.Click += async (_, _) =>
                {
                    var png = await Services.ShareCardService.RenderYearReviewCardAsync(rev);
                    var path = Services.ShareCardService.SavePngDialog(png, rev.Rolling ? "OmniTune-Review-12m" : $"OmniTune-Review-{rev.Year}");
                    if (!string.IsNullOrEmpty(path)) AppController.Current.Toast($"Saved {Path.GetFileName(path)}");
                };
                shareRow.Children.Add(storyBtn);
                shareRow.Children.Add(playTopBtn);
                shareRow.Children.Add(savePlBtn);
                shareRow.Children.Add(copyCardBtn);
                shareRow.Children.Add(saveCardBtn);
                bodyHost.Children.Add(shareRow);

                if (rev.TopGenres.Count > 0)
                {
                    bodyHost.Children.Add(UiFactory.SectionTitle(I18n.Tr("Top Genres")));
                    var gWrap = new WrapPanel { Margin = new Thickness(0, 6, 0, 18) };
                    long totalGMs = Math.Max(1, rev.TopGenres.Sum(x => x.ListenedMs));
                    foreach (var g in rev.TopGenres.Take(10))
                    {
                        int pct = (int)Math.Round(100.0 * g.ListenedMs / totalGMs);
                        var pill = new Border
                        {
                            Padding = new Thickness(12, 6, 12, 6),
                            Margin = new Thickness(0, 0, 8, 8),
                            CornerRadius = new CornerRadius(14)
                        }.Bg("BgRaised");
                        pill.Child = new TextBlock { Text = $"{g.Genre} · {pct}%", FontSize = 12, FontWeight = FontWeights.SemiBold }.Font("FontMono").Fg("FgPrimary");
                        gWrap.Children.Add(pill);
                    }
                    bodyHost.Children.Add(gWrap);
                }

                // Monthly bar chart
                bodyHost.Children.Add(UiFactory.SectionTitle("Listening by Month"));
                var mGrid = new Grid { Height = 120, Margin = new Thickness(0, 8, 0, 22), MaxWidth = 680, HorizontalAlignment = HorizontalAlignment.Left };
                for (int i = 0; i < 12; i++) mGrid.ColumnDefinitions.Add(new ColumnDefinition());
                long maxM = Math.Max(1, rev.MonthMs.Max());
                for (int i = 0; i < 12; i++)
                {
                    var col = new DockPanel { Margin = new Thickness(3, 0, 3, 0) };
                    var lbl = new TextBlock { Text = rev.MonthLabels[i], FontSize = 10, Foreground = (Brush)Application.Current.Resources["FgTertiary"], HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 4, 0, 0) };
                    DockPanel.SetDock(lbl, Dock.Bottom);
                    col.Children.Add(lbl);
                    double frac = (double)rev.MonthMs[i] / maxM;
                    col.Children.Add(new Border
                    {
                        VerticalAlignment = VerticalAlignment.Bottom,
                        Height = Math.Max(4, 88 * frac),
                        CornerRadius = new CornerRadius(2),
                        Background = (Brush)Application.Current.Resources[i == rev.TopMonthIndex ? "AccentBase" : "OverlaySelected"],
                        ToolTip = $"{rev.MonthLabels[i]}: {rev.MonthMs[i] / 60000} min"
                    });
                    Grid.SetColumn(col, i);
                    mGrid.Children.Add(col);
                }
                bodyHost.Children.Add(mGrid);

                if (rev.TopArtists.Count > 0)
                {
                    bodyHost.Children.Add(UiFactory.SectionTitle("Top Artists"));
                    for (int i = 0; i < rev.TopArtists.Count; i++)
                    {
                        var a = rev.TopArtists[i];
                        bodyHost.Children.Add(new TextBlock { Text = $"{i + 1}. {a.Name} — {a.Streams} streams ({a.ListenedMs / 60000} min)", FontFamily = (FontFamily)Application.Current.Resources["FontMono"], FontSize = 13, Margin = new Thickness(0, 3, 0, 3) });
                    }
                }
                if (rev.TopTracks.Count > 0)
                {
                    bodyHost.Children.Add(UiFactory.SectionTitle("Top Songs"));
                    for (int i = 0; i < rev.TopTracks.Count; i++)
                    {
                        var t = rev.TopTracks[i];
                        bodyHost.Children.Add(new TextBlock { Text = $"{i + 1}. {t.Track.Name} — {t.Track.ArtistLine} ({t.Streams}×)", FontFamily = (FontFamily)Application.Current.Resources["FontMono"], FontSize = 13, Margin = new Thickness(0, 3, 0, 3) });
                    }
                }
                return;
            }

            int? days = activeTab == "week" ? 7 : activeTab == "month" ? 30 : null;
            var d = an.GetDetailedStats(days);

            var kpiRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
            AddKpi(kpiRow, "LISTENING TIME", $"{d.TotalMs / 3600000.0:0.0} hrs");
            AddKpi(kpiRow, "STREAMS", d.Streams.ToString("N0"));
            AddKpi(kpiRow, "DISTINCT SONGS", d.DistinctTracks.ToString("N0"));
            AddKpi(kpiRow, "DISTINCT ARTISTS", d.DistinctArtists.ToString("N0"));
            bodyHost.Children.Add(kpiRow);

            // 7x24 Heatmap (Mon-Sun x 24h)
            bodyHost.Children.Add(UiFactory.SectionTitle("Listening Hours Heatmap (Mon–Sun × 24h)"));
            var heatGrid = new Grid { Margin = new Thickness(0, 12, 0, 28), Height = 120, MaxWidth = 620, HorizontalAlignment = HorizontalAlignment.Left };
            for (int r = 0; r < 7; r++) heatGrid.RowDefinitions.Add(new RowDefinition());
            for (int h = 0; h < 24; h++) heatGrid.ColumnDefinitions.Add(new ColumnDefinition());
            long maxCell = Math.Max(1, d.Heatmap7x24Ms.Cast<long>().Max());
            var acc = ThemeManager.Instance.CurrentAccent.Base;
            string[] dayNames = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"];
            for (int r = 0; r < 7; r++)
            {
                for (int h = 0; h < 24; h++)
                {
                    byte alpha = (byte)(25 + (int)(230.0 * d.Heatmap7x24Ms[r, h] / maxCell));
                    var cell = new Border
                    {
                        Margin = new Thickness(1.5),
                        CornerRadius = new CornerRadius(1),
                        Background = new SolidColorBrush(Color.FromArgb(alpha, acc.R, acc.G, acc.B)),
                        ToolTip = $"{dayNames[r]} {h:D2}:00 — {d.Heatmap7x24Ms[r, h] / 60000} min"
                    };
                    Grid.SetRow(cell, r);
                    Grid.SetColumn(cell, h);
                    heatGrid.Children.Add(cell);
                }
            }
            bodyHost.Children.Add(heatGrid);

            if (d.TopTracks.Count > 0)
            {
                bodyHost.Children.Add(UiFactory.SectionTitle("Top Tracks"));
                foreach (var (tr, cnt, ms) in d.TopTracks.Take(15))
                    bodyHost.Children.Add(new TextBlock { Text = $"{cnt,4}×  {tr.Name} — {tr.ArtistLine} ({ms / 60000}m)", FontFamily = (FontFamily)Application.Current.Resources["FontMono"], FontSize = 13, Foreground = (Brush)Application.Current.Resources["FgPrimary"], Margin = new Thickness(0, 3, 0, 3) });
            }
            if (d.TopArtists.Count > 0)
            {
                bodyHost.Children.Add(UiFactory.SectionTitle("Top Artists"));
                foreach (var (name, _, cnt, ms) in d.TopArtists.Take(10))
                    bodyHost.Children.Add(new TextBlock { Text = $"{cnt,4}×  {name} ({ms / 60000}m)", FontFamily = (FontFamily)Application.Current.Resources["FontMono"], FontSize = 13, Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 3, 0, 3) });
            }
            if (d.TopAlbums.Count > 0)
            {
                bodyHost.Children.Add(UiFactory.SectionTitle("Top Albums"));
                foreach (var (alb, art, _, va, cnt, ms) in d.TopAlbums.Take(10))
                    bodyHost.Children.Add(new TextBlock { Text = $"{cnt,4}×  {alb} — {art} ({ms / 60000}m)", FontFamily = (FontFamily)Application.Current.Resources["FontMono"], FontSize = 13, Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 3, 0, 3) });
            }
        }

        root.Children.Add(tabBar);
        root.Children.Add(bodyHost);
        Render();
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static UIElement BuildRuleListsPage() => SecondaryPages.BuildRuleListsPage();

    public static UIElement BuildSettingsPage() => SettingsPage.Build();
}
