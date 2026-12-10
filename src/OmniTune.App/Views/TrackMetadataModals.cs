using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio.Dsp;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Services.Analytics;
using OmniTune.Services.Audio;
using OmniTune.Services.Downloads;
using OmniTune.Services.Lyrics;
using SkiaSharp;

namespace OmniTune.App.Views;

public static class TrackMetadataModals
{
    public const int MaxPlaylistCoverBytes = 256 * 1024;
    public const int PlaylistCoverSide = 640;

    public static byte[]? EncodeSquareJpeg(byte[] inputBytes)
    {
        if (inputBytes == null || inputBytes.Length == 0) return null;
        try
        {
            using var codec = SKCodec.Create(new MemoryStream(inputBytes));
            if (codec == null) return null;
            using var decoded = SKBitmap.Decode(codec);
            if (decoded == null || decoded.Width <= 0 || decoded.Height <= 0) return null;

            int cropSide = Math.Min(decoded.Width, decoded.Height);
            int cropX = (decoded.Width - cropSide) / 2;
            int cropY = (decoded.Height - cropSide) / 2;

            using var square = new SKBitmap(cropSide, cropSide, SKColorType.Bgra8888, SKAlphaType.Opaque);
            using (var c = new SKCanvas(square))
            {
                c.Clear(SKColors.Black);
                c.DrawBitmap(decoded, new SKRect(cropX, cropY, cropX + cropSide, cropY + cropSide), new SKRect(0, 0, cropSide, cropSide));
            }

            int side = Math.Min(PlaylistCoverSide, cropSide);
            int[] qualities = [90, 82, 74, 65, 55];

            while (side >= 64)
            {
                using var scaled = side == cropSide
                    ? square
                    : square.Resize(new SKImageInfo(side, side, SKColorType.Bgra8888, SKAlphaType.Opaque), new SKSamplingOptions(SKFilterMode.Linear, SKMipmapMode.Linear));
                if (scaled != null)
                {
                    using var img = SKImage.FromBitmap(scaled);
                    foreach (int q in qualities)
                    {
                        using var data = img.Encode(SKEncodedImageFormat.Jpeg, q);
                        if (data != null && data.Size <= MaxPlaylistCoverBytes)
                            return data.ToArray();
                    }
                }
                side = Math.Max(63, side * 4 / 5);
            }
        }
        catch { }
        return null;
    }

    public static void ShowCreditsModal(Window? owner, Track track)
    {
        var win = new Window
        {
            Title = I18n.Tr("Credits"),
            Width = 560,
            Height = 520,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new DockPanel { Margin = new Thickness(24) };
        var head = new StackPanel { Margin = new Thickness(0, 0, 0, 14) };
        head.Children.Add(UiFactory.MonoLabel("TRACK CREDITS"));
        head.Children.Add(new TextBlock
        {
            Text = track.Name,
            FontSize = 20,
            FontWeight = FontWeights.Bold,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgPrimary"));
        head.Children.Add(new TextBlock
        {
            Text = track.ArtistLine,
            FontSize = 13,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgSecondary"));
        DockPanel.SetDock(head, Dock.Top);
        root.Children.Add(head);

        var footer = new DockPanel { Margin = new Thickness(0, 12, 0, 0) };
        var provLbl = UiFactory.MonoLabel("LOADING...");
        footer.Children.Add(provLbl);
        var closeBtn = new Button { Content = I18n.Tr("Close"), HorizontalAlignment = HorizontalAlignment.Right };
        closeBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        closeBtn.Click += (_, _) => win.Close();
        DockPanel.SetDock(closeBtn, Dock.Right);
        footer.Children.Insert(0, closeBtn);
        DockPanel.SetDock(footer, Dock.Bottom);
        root.Children.Add(footer);

        var list = new StackPanel();
        list.Children.Add(new TextBlock { Text = I18n.Tr("Loading credits...") }.Fg("FgSecondary"));
        root.Children.Add(new ScrollViewer { Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll());
        win.Content = root;

        _ = Task.Run(async () =>
        {
            var app = AppController.Current;
            bool preferSp = app.IsSpotifyLoggedIn && track.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase);
            var credits = await app.Credits.GetCreditsAsync(
                track,
                (id, ct) => app.SpotifyApi.GetTrackCreditsAsync(id, ct),
                (t, a, dur, ct) => app.MusicBrainz.GetRecordingCreditsAsync(t, a, dur, ct),
                preferSp,
                CancellationToken.None);

            await win.Dispatcher.InvokeAsync(() =>
            {
                list.Children.Clear();
                if (credits == null)
                {
                    provLbl.Text = "";
                    list.Children.Add(new TextBlock { Text = I18n.Tr("No contributor credits found for this track.") }.Fg("FgSecondary"));
                    return;
                }

                provLbl.Text = $"SOURCE: {(string.IsNullOrEmpty(credits.Provider) ? "MUSICBRAINZ" : credits.Provider.ToUpperInvariant())}";

                void AddGroup(string title, List<CreditEntry> entries, List<string> flatFallback)
                {
                    var items = entries.Count > 0
                        ? entries
                        : flatFallback.Select(s => new CreditEntry { Name = s }).ToList();
                    if (items.Count == 0) return;

                    list.Children.Add(UiFactory.MonoLabel(title).ApplyMargin(0, 10, 0, 6));
                    foreach (var e in items)
                    {
                        var row = new Border
                        {
                            Padding = new Thickness(12, 8, 12, 8),
                            Margin = new Thickness(0, 0, 0, 4),
                            Cursor = !string.IsNullOrEmpty(e.ArtistId) ? Cursors.Hand : Cursors.Arrow
                        }.Bg("BgRaised").Radius("RadiusSurface");

                        var dp = new DockPanel();
                        if (!string.IsNullOrEmpty(e.ArtistId))
                        {
                            var chevron = new SvgIcon { IconName = "chevron-right", IconSize = 14, Width = 14, Height = 14 }.Tint("FgTertiary");
                            DockPanel.SetDock(chevron, Dock.Right);
                            dp.Children.Add(chevron);
                            row.MouseLeftButtonUp += (_, _) =>
                            {
                                win.Close();
                                app.Navigate(RouteKind.Artist, e.ArtistId, e.Name);
                            };
                        }
                        var sp = new StackPanel();
                        sp.Children.Add(new TextBlock { Text = e.Name, FontSize = 14, FontWeight = FontWeights.SemiBold }.Font("FontDisplay").Fg("FgPrimary"));
                        if (e.Roles.Count > 0)
                            sp.Children.Add(new TextBlock { Text = string.Join(", ", e.Roles), FontSize = 12 }.Font("FontDisplay").Fg("FgSecondary"));
                        dp.Children.Add(sp);
                        row.Child = dp;
                        list.Children.Add(row);
                    }
                }

                AddGroup("PERFORMERS", credits.PerformerEntries, credits.Performers);
                AddGroup("WRITERS", credits.WriterEntries, credits.Writers);
                AddGroup("PRODUCERS", credits.ProducerEntries, credits.Producers);
                AddGroup("ENGINEERS", credits.EngineerEntries, []);
                AddGroup("OTHER CONTRIBUTORS", credits.OtherEntries, []);

                if (credits.Sources.Count > 0)
                {
                    list.Children.Add(UiFactory.MonoLabel("SOURCES").ApplyMargin(0, 12, 0, 4));
                    list.Children.Add(new TextBlock { Text = string.Join(" · ", credits.Sources), FontSize = 12, TextWrapping = TextWrapping.Wrap }.Fg("FgSecondary"));
                }
            });
        });

        win.ShowDialog();
    }

    public static void ShowSongInfoModal(Window? owner, Track track)
    {
        var win = new Window
        {
            Title = I18n.Tr("Song Info"),
            Width = 600,
            Height = 560,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new DockPanel { Margin = new Thickness(24) };
        var head = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
        head.Children.Add(UiFactory.MonoLabel("SONG FACTS & RELATIONSHIPS"));
        head.Children.Add(new TextBlock { Text = track.Name, FontSize = 20, FontWeight = FontWeights.Bold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
        head.Children.Add(new TextBlock { Text = track.ArtistLine, FontSize = 13 }.Font("FontDisplay").Fg("FgSecondary"));
        DockPanel.SetDock(head, Dock.Top);
        root.Children.Add(head);

        var footer = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
        var geniusBtn = new Button { Content = I18n.Tr("Open on Genius"), Visibility = Visibility.Collapsed, Margin = new Thickness(0, 0, 8, 0) };
        geniusBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        var closeBtn = new Button { Content = I18n.Tr("Close") };
        closeBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        closeBtn.Click += (_, _) => win.Close();
        footer.Children.Add(geniusBtn);
        footer.Children.Add(closeBtn);
        DockPanel.SetDock(footer, Dock.Bottom);
        root.Children.Add(footer);

        var list = new StackPanel();
        list.Children.Add(new TextBlock { Text = I18n.Tr("Fetching song facts and samples...") }.Fg("FgSecondary"));
        root.Children.Add(new ScrollViewer { Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll());
        win.Content = root;

        _ = Task.Run(async () =>
        {
            var app = AppController.Current;
            var info = await app.SongFacts.GetSongInfoAsync(
                track,
                (t, a, ct) => app.MusicBrainz.GetRecordingRelationsAsync(t, a, ct),
                CancellationToken.None);

            await win.Dispatcher.InvokeAsync(() =>
            {
                list.Children.Clear();
                if (info == null || (string.IsNullOrWhiteSpace(info.Description) && info.Relations.Count == 0))
                {
                    list.Children.Add(new TextBlock { Text = I18n.Tr("No background notes or sample relationships found for this song.") }.Fg("FgSecondary"));
                    return;
                }

                if (!string.IsNullOrEmpty(info.Url) && info.Url.StartsWith("https://genius.com/", StringComparison.OrdinalIgnoreCase))
                {
                    geniusBtn.Visibility = Visibility.Visible;
                    geniusBtn.Click += (_, _) =>
                    {
                        try { Process.Start(new ProcessStartInfo(info.Url) { UseShellExecute = true }); } catch { }
                    };
                }

                if (!string.IsNullOrWhiteSpace(info.Description))
                {
                    foreach (var para in info.Description.Split('\n', StringSplitOptions.RemoveEmptyEntries))
                    {
                        list.Children.Add(new TextBlock
                        {
                            Text = para.Trim(),
                            FontSize = 13.5,
                            TextWrapping = TextWrapping.Wrap,
                            LineHeight = 20,
                            Margin = new Thickness(0, 0, 0, 10)
                        }.Font("FontDisplay").Fg("FgPrimary"));
                    }
                }

                foreach (var grp in info.Relations)
                {
                    if (grp.Songs.Count == 0) continue;
                    string label = string.IsNullOrEmpty(grp.Label) ? grp.Kind.ToString() : grp.Label;
                    list.Children.Add(UiFactory.MonoLabel($"{label.ToUpperInvariant()} · {grp.Songs.Count}").ApplyMargin(0, 8, 0, 6));
                    foreach (var s in grp.Songs)
                    {
                        var row = new Border
                        {
                            Padding = new Thickness(10, 7, 10, 7),
                            Margin = new Thickness(0, 0, 0, 4),
                            Cursor = Cursors.Hand
                        }.Bg("BgRaised").Radius("RadiusSurface");
                        var g = new Grid();
                        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(36) });
                        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                        var art = new Border { Width = 32, Height = 32, ClipToBounds = true }.Bg("BgSunken").Radius("RadiusArt");
                        if (!string.IsNullOrEmpty(s.ImageUrl))
                            art.Child = UiFactory.LoadArt([new MediaImage { Url = s.ImageUrl, Width = 120, Height = 120 }], 100);
                        Grid.SetColumn(art, 0);
                        g.Children.Add(art);

                        var meta = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 8, 0) };
                        meta.Children.Add(new TextBlock { Text = s.Title, FontSize = 13, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
                        meta.Children.Add(new TextBlock { Text = s.Year > 0 ? $"{s.Artist} · {s.Year}" : s.Artist, FontSize = 11.5, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgSecondary"));
                        Grid.SetColumn(meta, 1);
                        g.Children.Add(meta);

                        var playIco = new SvgIcon { IconName = "play", IconSize = 13, Width = 14, Height = 14 }.Tint("FgTertiary");
                        Grid.SetColumn(playIco, 2);
                        g.Children.Add(playIco);

                        row.Child = g;
                        row.MouseLeftButtonUp += async (_, _) =>
                        {
                            var q = $"{s.Title} {s.MainArtist}".Trim();
                            if (app.IsSpotifyLoggedIn)
                            {
                                var sp = await app.SpotifyApi.SearchKindAsync(q, "songs", 0, 5);
                                if (sp.Tracks.Count > 0)
                                {
                                    app.Player.PlaySingle(sp.Tracks[0]);
                                    return;
                                }
                            }
                            var ytm = await app.YtMusic.SearchSongsAsync(q, 3);
                            if (ytm.Count > 0) app.Player.PlaySingle(ytm[0]);
                            else
                            {
                                win.Close();
                                app.Navigate(RouteKind.Search, q, q);
                            }
                        };
                        list.Children.Add(row);
                    }
                }
            });
        });

        win.ShowDialog();
    }

    public static void ShowPlaylistDetailsDialog(Window? owner, Playlist playlist, Action onSaved)
    {
        bool isLocal = playlist.Id.StartsWith("local:", StringComparison.OrdinalIgnoreCase);
        bool isSpotify = playlist.Id.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase);
        if (!isLocal && !isSpotify) return;

        byte[]? pendingJpeg = null;
        bool removeCover = false;

        var win = new Window
        {
            Title = I18n.Tr("Edit Playlist Details"),
            Width = 580,
            Height = 360,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new Grid { Margin = new Thickness(24) };
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var contentGrid = new Grid();
        contentGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(192) });
        contentGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(24) });
        contentGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var coverPanel = new StackPanel();
        var previewImg = ImageLoader.CreateImage(playlist.Images, 320, System.Windows.Media.Stretch.UniformToFill);
        var previewBox = new Border
        {
            Width = 192,
            Height = 192,
            ClipToBounds = true,
            Cursor = Cursors.Hand,
            Child = previewImg,
            ToolTip = I18n.Tr("Choose cover image")
        }.Bg("BgRaised").Radius("RadiusArt").ClipRounded(false);
        coverPanel.Children.Add(previewBox);

        var coverBtns = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 10, 0, 0) };
        var chooseBtn = new Button { Content = I18n.Tr("Choose image..."), Margin = new Thickness(0, 0, 8, 0), Height = 28 };
        chooseBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        var removeBtn = new Button { Content = I18n.Tr("Remove"), Height = 28 };
        removeBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        coverBtns.Children.Add(chooseBtn);
        coverBtns.Children.Add(removeBtn);
        coverPanel.Children.Add(coverBtns);
        Grid.SetColumn(coverPanel, 0);
        contentGrid.Children.Add(coverPanel);

        var form = new StackPanel();
        form.Children.Add(UiFactory.MonoLabel("NAME"));
        var nameBox = new TextBox { Text = playlist.Name, Margin = new Thickness(0, 4, 0, 14), Padding = new Thickness(8, 6, 8, 6) };
        form.Children.Add(nameBox);
        form.Children.Add(UiFactory.MonoLabel("DESCRIPTION (MAX 300)"));
        var descBox = new TextBox
        {
            Text = playlist.Description,
            MaxLength = 300,
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            Height = 96,
            Margin = new Thickness(0, 4, 0, 0),
            Padding = new Thickness(8, 6, 8, 6)
        };
        form.Children.Add(descBox);
        Grid.SetColumn(form, 2);
        contentGrid.Children.Add(form);
        Grid.SetRow(contentGrid, 0);
        root.Children.Add(contentGrid);

        var btns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 16, 0, 0) };
        var cancelBtn = new Button { Content = I18n.Tr("Cancel"), Margin = new Thickness(0, 0, 8, 0) };
        cancelBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        cancelBtn.Click += (_, _) => win.Close();
        var saveBtn = new Button { Content = I18n.Tr("Save") };
        saveBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        btns.Children.Add(cancelBtn);
        btns.Children.Add(saveBtn);
        Grid.SetRow(btns, 1);
        root.Children.Add(btns);

        void PickImage()
        {
            var dlg = new OpenFileDialog
            {
                Filter = "Images|*.jpg;*.jpeg;*.jfif;*.png;*.webp;*.bmp;*.gif"
            };
            if (dlg.ShowDialog() != true) return;
            try
            {
                var raw = File.ReadAllBytes(dlg.FileName);
                var sq = EncodeSquareJpeg(raw);
                if (sq == null)
                {
                    AppController.Current.Toast("Could not decode image.", isError: true);
                    return;
                }
                pendingJpeg = sq;
                removeCover = false;
                var bi = new BitmapImage();
                bi.BeginInit();
                bi.CacheOption = BitmapCacheOption.OnLoad;
                bi.StreamSource = new MemoryStream(sq);
                bi.EndInit();
                bi.Freeze();
                previewImg.Source = bi;
            }
            catch { AppController.Current.Toast("Failed loading image.", isError: true); }
        }

        previewBox.MouseLeftButtonUp += (_, _) => PickImage();
        chooseBtn.Click += (_, _) => PickImage();
        removeBtn.Click += (_, _) => { pendingJpeg = null; removeCover = true; previewImg.Source = null; };

        saveBtn.Click += async (_, _) =>
        {
            var nextName = nameBox.Text.Trim();
            if (string.IsNullOrEmpty(nextName)) return;
            var nextDesc = descBox.Text.Trim();
            saveBtn.IsEnabled = false;
            saveBtn.Content = I18n.Tr("Saving...");

            if (isLocal)
            {
                AppController.Current.LocalLibrary.UpdateLocalPlaylistDetails(playlist.Id, nextName, nextDesc, pendingJpeg, removeCover);
                AppController.Current.Toast("Playlist details updated");
                win.Close();
                onSaved();
            }
            else if (isSpotify)
            {
                string? picToken = null;
                if (pendingJpeg != null)
                    picToken = await AppController.Current.SpotifyApi.UploadPlaylistCoverAsync(playlist.Id, pendingJpeg);
                bool ok = await AppController.Current.SpotifyApi.UpdatePlaylistDetailsAsync(playlist.Id, nextName, nextDesc, picToken, removeCover);
                if (ok)
                {
                    AppController.Current.RuleSources.InvalidatePlaylist(playlist.Id);
                    _ = AppController.Current.SpotifySession.ReloadLibraryAsync();
                    AppController.Current.Toast("Spotify playlist updated");
                    win.Close();
                    onSaved();
                }
                else
                {
                    saveBtn.IsEnabled = true;
                    saveBtn.Content = I18n.Tr("Save");
                    AppController.Current.Toast("Failed saving Spotify playlist changes", isError: true);
                }
            }
        };

        win.Content = root;
        win.ShowDialog();
    }

    public static void ShowPlaylistTransferModal(Window? owner, ExternalMusicService? preselected = null, string? initialUrl = null)
    {
        var win = new Window
        {
            Title = I18n.Tr("Import Playlist"),
            Width = 560,
            Height = 460,
            Owner = owner ?? Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            WindowStyle = WindowStyle.ToolWindow
        }.Bg("BgBase");

        var root = new StackPanel { Margin = new Thickness(24) };
        root.Children.Add(UiFactory.MonoLabel("PLAYLIST TRANSFER & SERVICE IMPORT"));
        root.Children.Add(new TextBlock
        {
            Text = I18n.Tr("Import from YouTube, Deezer, Apple Music, TIDAL, or local files."),
            FontSize = 15,
            FontWeight = FontWeights.SemiBold,
            Margin = new Thickness(0, 4, 0, 14)
        }.Font("FontDisplay").Fg("FgPrimary"));

        var urlBox = new TextBox
        {
            Text = initialUrl ?? "",
            Padding = new Thickness(10, 7, 10, 7),
            Margin = new Thickness(0, 0, 0, 10)
        };
        root.Children.Add(urlBox);

        var statusTxt = new TextBlock { FontSize = 12, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 8) }.Fg("FgSecondary");
        var progress = new ProgressBar { Height = 4, Minimum = 0, Maximum = 100, Visibility = Visibility.Collapsed, Margin = new Thickness(0, 4, 0, 12) };
        var previewHost = new StackPanel { Margin = new Thickness(0, 4, 0, 0) };

        var btnRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 10) };
        var goBtn = new Button { Content = I18n.Tr("Fetch & Match"), Margin = new Thickness(0, 0, 8, 0) };
        goBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        var fileBtn = new Button { Content = I18n.Tr("Import File (M3U/CSV/XSPF/JSON)...") };
        fileBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
        btnRow.Children.Add(goBtn);
        btnRow.Children.Add(fileBtn);

        root.Children.Add(btnRow);
        root.Children.Add(progress);
        root.Children.Add(statusTxt);
        root.Children.Add(new ScrollViewer { Content = previewHost, MaxHeight = 230, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });

        CancellationTokenSource? cts = null;
        win.Closed += (_, _) => cts?.Cancel();

        fileBtn.Click += (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "Playlists|*.m3u;*.m3u8;*.csv;*.tsv;*.xspf;*.json;*.txt" };
            if (dlg.ShowDialog() != true) return;
            var imported = AppController.Current.LocalLibrary.ImportPlaylistFile(dlg.FileName);
            if (imported != null)
            {
                AppController.Current.Toast($"Imported '{imported.Name}' ({imported.TotalTracks} tracks)");
                win.Close();
                AppController.Current.Navigate(RouteKind.Playlist, imported.Id, imported.Name);
            }
        };

        goBtn.Click += async (_, _) =>
        {
            var rawUrl = urlBox.Text.Trim();
            if (string.IsNullOrEmpty(rawUrl)) return;
            cts?.Cancel();
            cts = new CancellationTokenSource();
            var ct = cts.Token;

            goBtn.IsEnabled = false;
            previewHost.Children.Clear();
            progress.Visibility = Visibility.Visible;
            progress.IsIndeterminate = true;
            statusTxt.Text = I18n.Tr("Reading external playlist...");

            var app = AppController.Current;
            var matcher = app.IsSpotifyLoggedIn
                ? PlaylistTransferService.CreateCompositeMatcher(app.SpotifyApi, app.SpotifySession, app.YtMusic)
                : PlaylistTransferService.CreateYtMusicMatcher(app.YtMusic);

            var prog = new Progress<TransferProgress>(p =>
            {
                win.Dispatcher.BeginInvoke(() =>
                {
                    if (p.Total > 0)
                    {
                        progress.IsIndeterminate = false;
                        progress.Maximum = p.Total;
                        progress.Value = p.Done;
                    }
                    statusTxt.Text = $"{p.Phase} ({p.Matched}/{p.Total} matched · {p.ByIsrc} via ISRC)";
                });
            });

            try
            {
                var result = await app.PlaylistTransfer.TransferAsync(
                    rawUrl,
                    matcher,
                    encodeSquareJpeg: EncodeSquareJpeg,
                    progress: prog,
                    ct: ct);

                progress.Visibility = Visibility.Collapsed;
                goBtn.IsEnabled = true;

                if (result.Tracks.Count == 0 && result.MissingTracks.Count == 0)
                {
                    statusTxt.Text = result.Error ?? I18n.Tr("No tracks could be imported from this URL.");
                    return;
                }

                int totalSrc = result.Tracks.Count + result.MissingTracks.Count;
                statusTxt.Text = $"Matched {result.Tracks.Count}/{totalSrc} ({result.ByIsrc} by ISRC, {result.MissingTracks.Count} missing)"
                    + (result.Partial ? " · Partial scrape" : "")
                    + (result.Interrupted ? " · Interrupted" : "");

                previewHost.Children.Add(UiFactory.MonoLabel("PLAYLIST NAME"));
                var nameEdit = new TextBox { Text = string.IsNullOrWhiteSpace(result.Name) ? "Imported Playlist" : result.Name, Margin = new Thickness(0, 4, 0, 10), Padding = new Thickness(8, 6, 8, 6) };
                previewHost.Children.Add(nameEdit);

                var addMissingChk = new CheckBox { Content = I18n.Tr("Include unmatched songs as placeholders"), IsChecked = true, Margin = new Thickness(0, 0, 0, 6) };
                var spCreateChk = new CheckBox
                {
                    Content = I18n.Tr("Also create on Spotify"),
                    IsChecked = false,
                    Visibility = app.IsSpotifyLoggedIn ? Visibility.Visible : Visibility.Collapsed,
                    Margin = new Thickness(0, 0, 0, 8)
                };
                previewHost.Children.Add(addMissingChk);
                previewHost.Children.Add(spCreateChk);

                foreach (var m in result.MissingTracks.Take(6))
                    previewHost.Children.Add(new TextBlock { Text = $"• Missing: {m.Title} — {m.Artist}", FontSize = 11 }.Fg("FgTertiary"));

                var createBtn = new Button { Content = I18n.Tr("Save Imported Playlist"), Margin = new Thickness(0, 10, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
                createBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
                createBtn.Click += async (_, _) =>
                {
                    createBtn.IsEnabled = false;
                    var finalTracks = result.Tracks.Where(t => (addMissingChk.IsChecked == true) || !t.Id.StartsWith("import:", StringComparison.Ordinal)).ToList();
                    var plName = string.IsNullOrWhiteSpace(nameEdit.Text) ? "Imported Playlist" : nameEdit.Text.Trim();
                    var created = app.LocalLibrary.CreateLocalPlaylist(plName, finalTracks);
                    app.LocalLibrary.UpdateLocalPlaylistDetails(created.Id, plName, result.Description, result.CoverJpegBytes, removeCover: false);

                    if (spCreateChk.IsChecked == true && app.IsSpotifyLoggedIn)
                    {
                        var spUris = finalTracks.Where(t => t.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase)).Select(t => t.Id).ToList();
                        var spId = await app.SpotifyApi.CreatePlaylistAsync(plName, result.Description);
                        if (!string.IsNullOrEmpty(spId))
                        {
                            for (int i = 0; i < spUris.Count; i += 100)
                                await app.SpotifyApi.AddToPlaylistAsync(spId, spUris.Skip(i).Take(100));
                            if (result.CoverJpegBytes != null)
                            {
                                var pic = await app.SpotifyApi.UploadPlaylistCoverAsync(spId, result.CoverJpegBytes);
                                if (!string.IsNullOrEmpty(pic))
                                    await app.SpotifyApi.UpdatePlaylistDetailsAsync(spId, null, null, pic, false);
                            }
                            _ = app.SpotifySession.ReloadLibraryAsync();
                        }
                    }

                    app.Toast($"Created '{created.Name}' ({finalTracks.Count} tracks)");
                    win.Close();
                    app.Navigate(RouteKind.Playlist, created.Id, created.Name);
                };
                previewHost.Children.Add(createBtn);
            }
            catch (OperationCanceledException) { }
        };

        win.Content = root;
        win.ShowDialog();
    }

    public static void ShowSmartReorderDialog(Window? owner, string title, List<Track> tracks, Action<List<Track>> onApply)
    {
        if (tracks.Count <= 1)
        {
            AppController.Current.Toast("Need at least 2 tracks to smart-reorder.");
            return;
        }

        BpmService.Current.HydrateTracks(tracks);
        var result = SmartOrderService.Optimize(tracks);

        var win = new Window
        {
            Title = $"Smart Order — {title}",
            Width = 640,
            Height = 520,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Owner = owner,
            ResizeMode = ResizeMode.NoResize
        }.Bg("BgBase");

        var root = new StackPanel { Margin = new Thickness(24) };
        root.Children.Add(new TextBlock { Text = $"Smart Order · {title}", FontSize = 20, FontWeight = FontWeights.Bold }.Fg("FgPrimary"));
        var summaryTb = new TextBlock
        {
            FontSize = 12.5,
            Margin = new Thickness(0, 4, 0, 14)
        }.Fg("FgSecondary");

        var curveCanvas = new Canvas
        {
            Width = 584,
            Height = 132,
            ClipToBounds = true
        };
        var curveBox = new Border
        {
            Height = 148,
            Padding = new Thickness(6),
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Margin = new Thickness(0, 0, 0, 14),
            Child = curveCanvas
        }.Bg("BgSurface").Border("HairSubtle");

        var previewList = new StackPanel();
        var previewScroll = new ScrollViewer
        {
            Height = 175,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            Content = previewList,
            Margin = new Thickness(0, 0, 0, 14)
        };

        void RefreshView()
        {
            result = SmartOrderService.Optimize(tracks);
            int bpmCount = tracks.Count(t => t.Bpm is > 0);
            int keyCount = tracks.Count(t => !string.IsNullOrWhiteSpace(t.CamelotKey) || !string.IsNullOrWhiteSpace(t.MusicalKey));
            summaryTb.Text = $"{tracks.Count} tracks · Cost {result.BeforeCost:0.#} → {result.AfterCost:0.#} · {result.MovedCount} moved · Metadata: {bpmCount} BPM / {keyCount} Keys";

            curveCanvas.Children.Clear();
            double w = 584, h = 132;

            // Target 0.15 -> 1.0 -> 0.50 curve
            var targetLine = new System.Windows.Shapes.Polyline
            {
                StrokeThickness = 1.5,
                StrokeDashArray = [4, 3],
                Opacity = 0.55
            };
            targetLine.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "FgTertiary");

            var afterLine = new System.Windows.Shapes.Polyline { StrokeThickness = 2.2 };
            afterLine.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "AccentBrush");

            int cnt = result.Ordered.Count;
            for (int i = 0; i < cnt; i++)
            {
                double x = cnt > 1 ? i * (w - 8) / (cnt - 1) + 4 : w / 2;
                double tY = h - 10 - SmartOrderService.EnergyArcTarget((double)i / Math.Max(1, cnt - 1)) * (h - 20);
                targetLine.Points.Add(new Point(x, tY));

                double e = result.Ordered[i].Energy is > 0 ? result.Ordered[i].Energy!.Value : 0.55;
                double aY = h - 10 - Math.Clamp(e, 0.05, 1.0) * (h - 20);
                afterLine.Points.Add(new Point(x, aY));
            }
            curveCanvas.Children.Add(targetLine);
            curveCanvas.Children.Add(afterLine);

            previewList.Children.Clear();
            int show = Math.Min(result.Ordered.Count, 30);
            for (int i = 0; i < show; i++)
            {
                var t = result.Ordered[i];
                string meta = $"{(t.Bpm is > 0 ? $"{t.Bpm:0} BPM" : "—"),7} · {(string.IsNullOrEmpty(t.CamelotKey) ? "—" : t.CamelotKey),-3}";
                var row = new DockPanel { Margin = new Thickness(0, 2, 0, 2) };
                var metaTb = new TextBlock { Text = meta, FontSize = 11 }.Font("FontMono").Fg("FgTertiary");
                DockPanel.SetDock(metaTb, Dock.Right);
                row.Children.Add(metaTb);
                row.Children.Add(new TextBlock
                {
                    Text = $"{i + 1,2}. {t.Name} — {t.ArtistLine}",
                    FontSize = 12,
                    TextTrimming = TextTrimming.CharacterEllipsis
                }.Fg("FgPrimary"));
                previewList.Children.Add(row);
            }
        }

        RefreshView();
        root.Children.Add(summaryTb);
        root.Children.Add(curveBox);
        root.Children.Add(previewScroll);

        var btnBar = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        var cts = new CancellationTokenSource();
        win.Closed += (_, _) => cts.Cancel();

        var analyzeBtn = SettingsControls.CreateCtaButton("Analyse now", null, false, async () => { });
        analyzeBtn.Margin = new Thickness(0, 0, 10, 0);
        analyzeBtn.Click += async (_, _) =>
        {
            analyzeBtn.IsEnabled = false;
            analyzeBtn.Content = "Analysing...";
            try
            {
                await BpmService.Current.AnalysePlaylistNowAsync(
                    tracks,
                    AppController.Current.Player.Resolver,
                    (done, tot) => Application.Current.Dispatcher.Invoke(() =>
                    {
                        analyzeBtn.Content = tot > 0 ? $"Analysing {done}/{tot}..." : "Complete";
                    }),
                    cts.Token);
                RefreshView();
                analyzeBtn.Content = "Analyse complete";
            }
            catch
            {
                analyzeBtn.Content = "Analyse now";
            }
            finally { analyzeBtn.IsEnabled = true; }
        };

        var cancelBtn = SettingsControls.CreateCtaButton("Cancel", null, false, () => win.Close());
        cancelBtn.Margin = new Thickness(0, 0, 10, 0);
        var applyBtn = SettingsControls.CreateCtaButton("Apply Order", null, true, () =>
        {
            onApply(result.Ordered);
            win.Close();
        });

        btnBar.Children.Add(analyzeBtn);
        btnBar.Children.Add(cancelBtn);
        btnBar.Children.Add(applyBtn);
        root.Children.Add(btnBar);

        win.Content = root;
        win.ShowDialog();
    }

    public static void ShowAutoEqBrowserDialog(Window? owner, Action<PeqProfile> onSelected)
    {
        var win = new Window
        {
            Title = "AutoEq Headphone Catalog (~8,800+ Profiles)",
            Width = 600,
            Height = 560,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Owner = owner,
            ResizeMode = ResizeMode.NoResize
        }.Bg("BgBase");

        var root = new DockPanel { Margin = new Thickness(24) };
        var header = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
        DockPanel.SetDock(header, Dock.Top);
        header.Children.Add(new TextBlock { Text = "AutoEq Catalog", FontSize = 20, FontWeight = FontWeights.Bold }.Fg("FgPrimary"));
        var statusTb = new TextBlock { Text = "Loading AutoEq index...", FontSize = 12, Margin = new Thickness(0, 3, 0, 8) }.Fg("FgSecondary");
        header.Children.Add(statusTb);

        var searchBox = new TextBox
        {
            Height = 34,
            Padding = new Thickness(10, 6, 10, 6),
            FontSize = 13,
            Tag = "Search headphones / IEMs (e.g. Sennheiser HD 600, AirPods, Moondrop)..."
        };
        header.Children.Add(searchBox);
        root.Children.Add(header);

        var resultsHost = new StackPanel();
        var sv = new ScrollViewer { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Content = resultsHost };
        root.Children.Add(sv);

        var cts = new CancellationTokenSource();
        win.Closed += (_, _) => cts.Cancel();

        void RenderMatches(string query)
        {
            resultsHost.Children.Clear();
            var matches = AutoEqCatalogService.Current.Search(query, 80);
            if (matches.Count == 0)
            {
                resultsHost.Children.Add(new TextBlock { Text = "No matching AutoEq profiles.", FontSize = 12.5, Margin = new Thickness(0, 12, 0, 0) }.Fg("FgTertiary"));
                return;
            }
            foreach (var entry in matches)
            {
                var itemCopy = entry;
                var row = new DockPanel { Margin = new Thickness(0, 3, 0, 3) };
                var applyBtn = SettingsControls.CreateCtaButton("Use", null, false, async () => { });
                applyBtn.Height = 28;
                applyBtn.Click += async (_, _) =>
                {
                    applyBtn.IsEnabled = false;
                    applyBtn.Content = "Downloading...";
                    try
                    {
                        var prof = await AutoEqCatalogService.Current.DownloadProfileAsync(itemCopy, cts.Token);
                        if (prof != null)
                        {
                            onSelected(prof);
                            win.Close();
                        }
                        else
                        {
                            AppController.Current.Toast("Profile had no parametric bands.");
                            applyBtn.Content = "Use";
                            applyBtn.IsEnabled = true;
                        }
                    }
                    catch (Exception ex)
                    {
                        AppController.Current.Toast($"Download failed: {ex.Message}");
                        applyBtn.Content = "Use";
                        applyBtn.IsEnabled = true;
                    }
                };
                DockPanel.SetDock(applyBtn, Dock.Right);
                row.Children.Add(applyBtn);

                var meta = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) };
                meta.Children.Add(new TextBlock { Text = itemCopy.Name, FontSize = 13, TextTrimming = TextTrimming.CharacterEllipsis }.Fg("FgPrimary"));
                if (!string.IsNullOrEmpty(itemCopy.Source))
                    meta.Children.Add(new TextBlock { Text = itemCopy.Source, FontSize = 11 }.Fg("FgTertiary"));
                row.Children.Add(meta);
                resultsHost.Children.Add(new Border { Padding = new Thickness(8, 6, 8, 6), CornerRadius = new CornerRadius(8), Child = row }.Bg("BgSurface"));
            }
        }

        searchBox.TextChanged += (_, _) => RenderMatches(searchBox.Text);

        win.Loaded += async (_, _) =>
        {
            try
            {
                var all = await AutoEqCatalogService.Current.EnsureCatalogAsync(false, cts.Token);
                statusTb.Text = $"{all.Count:N0} headphone & IEM profiles ready (cached 7 days).";
                RenderMatches(searchBox.Text);
            }
            catch
            {
                statusTb.Text = "Offline — showing cached/downloaded profiles only.";
                RenderMatches(searchBox.Text);
            }
        };

        win.Content = root;
        win.ShowDialog();
    }
}

internal static class FrameworkMarginHelper
{
    public static T ApplyMargin<T>(this T el, double l, double t, double r, double b) where T : FrameworkElement
    {
        el.Margin = new Thickness(l, t, r, b);
        return el;
    }
}
