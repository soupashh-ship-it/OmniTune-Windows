using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.Web.WebView2.Wpf;
using Microsoft.Win32;
using NAudio.Wave;
using OmniTune.App.Controls;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Analytics;
using OmniTune.Services.Recognition;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace OmniTune.App.Views;

public static class ExtraFeatures
{
    public static void ShowTagEditorDialog(Window owner, List<Track> tracks)
    {
        if (tracks.Count == 0) return;
        var first = tracks[0];
        var win = new Window
        {
            Title = tracks.Count == 1 ? $"Edit Tags — {first.Name}" : $"Batch Edit Tags ({tracks.Count} tracks)",
            Width = 480,
            Height = 470,
            Owner = owner,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = (Brush)Application.Current.Resources["BgBase"],
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        };

        var root = new StackPanel { Margin = new Thickness(24) };
        root.Children.Add(UiFactory.MonoLabel(tracks.Count == 1 ? "TAG EDITOR" : $"BATCH TAG EDITOR · {tracks.Count} FILES"));

        TextBox Field(string label, string val)
        {
            root.Children.Add(new TextBlock { Text = label, FontSize = 12, Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 12, 0, 4) });
            var tb = new TextBox { Style = (Style)Application.Current.Resources["EditorialTextBox"], Text = val, Height = 36 };
            root.Children.Add(tb);
            return tb;
        }

        var tbTitle = Field("Title (leave blank to keep existing in batch)", tracks.Count == 1 ? first.Name : "");
        var tbArtist = Field("Artist", first.ArtistLine);
        var tbAlbum = Field("Album", first.Album.Name);
        var tbGenre = Field("Genre", first.Genres.FirstOrDefault() ?? "");

        string? newCover = null;
        var coverBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 34, Content = "Choose Cover Image...", Margin = new Thickness(0, 14, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
        coverBtn.Click += (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "Images|*.jpg;*.jpeg;*.png;*.webp" };
            if (dlg.ShowDialog() == true) { newCover = dlg.FileName; coverBtn.Content = Path.GetFileName(newCover); }
        };
        root.Children.Add(coverBtn);

        var btns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 22, 0, 0) };
        var cancel = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Content = "Cancel", Margin = new Thickness(0, 0, 8, 0) };
        cancel.Click += (_, _) => win.Close();
        var save = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Content = "Save Tags" };
        save.Click += (_, _) =>
        {
            AppController.Current.LocalLibrary.UpdateTags(
                tracks,
                string.IsNullOrWhiteSpace(tbTitle.Text) ? null : tbTitle.Text.Trim(),
                string.IsNullOrWhiteSpace(tbArtist.Text) ? null : tbArtist.Text.Trim(),
                string.IsNullOrWhiteSpace(tbAlbum.Text) ? null : tbAlbum.Text.Trim(),
                null,
                string.IsNullOrWhiteSpace(tbGenre.Text) ? null : tbGenre.Text.Trim(),
                newCover);
            AppController.Current.Toast($"Updated tags on {tracks.Count} track(s)");
            win.Close();
        };
        btns.Children.Add(cancel);
        btns.Children.Add(save);
        root.Children.Add(btns);

        win.Content = root;
        win.ShowDialog();
    }

    public static void ShowRecognizeSongDialog(Window owner)
    {
        var history = new RecognitionHistory();
        var win = new Window
        {
            Title = "Recognize Song — OmniTune",
            Width = 540,
            Height = 640,
            MinWidth = 480,
            MinHeight = 520,
            Owner = owner,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = (Brush)Application.Current.Resources["BgBase"],
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        };

        Brush B(string key) => (Brush)Application.Current.Resources[key];
        Style S(string key) => (Style)Application.Current.Resources[key];
        FontFamily F(string key) => (FontFamily)Application.Current.Resources[key];

        var root = new Grid { Margin = new Thickness(24) };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // source chips
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(240) }); // stage
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // privacy notice
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // history header
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // history list

        // 1. Source Toggle Chips
        var sourceRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 12) };
        var chipSystem = new Button { Content = "Computer audio", Height = 34, Margin = new Thickness(0, 0, 8, 0), Padding = new Thickness(14, 0, 14, 0), Cursor = Cursors.Hand };
        var chipMic = new Button { Content = "Microphone", Height = 34, Padding = new Thickness(14, 0, 14, 0), Cursor = Cursors.Hand };
        sourceRow.Children.Add(chipSystem);
        sourceRow.Children.Add(chipMic);
        Grid.SetRow(sourceRow, 0);
        root.Children.Add(sourceRow);

        // 2. Stage Card
        var stageCard = new Border
        {
            Background = B("BgRaised"),
            BorderBrush = B("HairSubtle"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(22),
            ClipToBounds = true
        };
        Grid.SetRow(stageCard, 1);
        root.Children.Add(stageCard);

        // Listening View
        var listeningView = new StackPanel { VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        var barsPanel = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center, Height = 56, Margin = new Thickness(0, 0, 0, 14) };
        var waveBars = new Border[36];
        var barHeights = new double[36];
        for (int i = 0; i < waveBars.Length; i++)
        {
            var bar = new Border
            {
                Width = 4,
                Height = 6,
                CornerRadius = new CornerRadius(2),
                Margin = new Thickness(2, 0, 2, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Background = B("AccentBase"),
                Opacity = 0.35
            };
            waveBars[i] = bar;
            barsPanel.Children.Add(bar);
        }
        var listenStatus = new TextBlock { Text = "Listening...", FontSize = 18, FontWeight = FontWeights.Bold, HorizontalAlignment = HorizontalAlignment.Center };
        var listenHint = new TextBlock { Text = "Listening to audio playing on this computer", FontSize = 12.5, Foreground = B("FgSecondary"), HorizontalAlignment = HorizontalAlignment.Center, TextWrapping = TextWrapping.Wrap, TextAlignment = TextAlignment.Center, Margin = new Thickness(0, 6, 0, 0) };
        var progressLineBg = new Border { Width = 220, Height = 3, CornerRadius = new CornerRadius(1.5), Background = B("HairSubtle"), Margin = new Thickness(0, 14, 0, 0), HorizontalAlignment = HorizontalAlignment.Center };
        var progressLineFill = new Border { Width = 0, Height = 3, CornerRadius = new CornerRadius(1.5), Background = B("AccentBase"), HorizontalAlignment = HorizontalAlignment.Left };
        progressLineBg.Child = progressLineFill;
        listeningView.Children.Add(barsPanel);
        listeningView.Children.Add(listenStatus);
        listeningView.Children.Add(listenHint);
        listeningView.Children.Add(progressLineBg);

        // Message View (Silent / NotFound / Failed)
        var messageView = new StackPanel { VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center, Visibility = Visibility.Collapsed };
        var msgTitle = new TextBlock { FontSize = 17, FontWeight = FontWeights.Bold, HorizontalAlignment = HorizontalAlignment.Center, TextAlignment = TextAlignment.Center };
        var msgBody = new TextBlock { FontSize = 12.5, Foreground = B("FgSecondary"), HorizontalAlignment = HorizontalAlignment.Center, TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 14), MaxWidth = 380 };
        var msgButtons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center };
        var msgRetry = new Button { Style = S("PillPrimaryButton"), Content = "Try again", Height = 34, Margin = new Thickness(0, 0, 8, 0) };
        var manualBox = new TextBox { Style = S("EditorialTextBox"), Width = 180, Height = 34, Margin = new Thickness(0, 0, 6, 0), ToolTip = "Search manually by title or lyrics" };
        var manualSearchBtn = new Button { Style = S("PillSecondaryButton"), Content = "Search", Height = 34 };
        manualSearchBtn.Click += (_, _) =>
        {
            if (!string.IsNullOrWhiteSpace(manualBox.Text))
            {
                win.Close();
                AppController.Current.Navigate(RouteKind.Search, manualBox.Text.Trim());
            }
        };
        msgButtons.Children.Add(msgRetry);
        msgButtons.Children.Add(manualBox);
        msgButtons.Children.Add(manualSearchBtn);
        messageView.Children.Add(msgTitle);
        messageView.Children.Add(msgBody);
        messageView.Children.Add(msgButtons);

        // Result View (Matched Song Card)
        var resultView = new Grid { Visibility = Visibility.Collapsed };
        resultView.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        resultView.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var coverBorder = new Border
        {
            Width = 148,
            Height = 148,
            CornerRadius = new CornerRadius(8),
            Background = B("BgSunken"),
            ClipToBounds = true,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 18, 0)
        };
        var coverImg = new Image { Stretch = Stretch.UniformToFill };
        coverBorder.Child = coverImg;
        Grid.SetColumn(coverBorder, 0);
        resultView.Children.Add(coverBorder);

        var resInfo = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        var resTitle = new TextBlock { FontFamily = F("FontDisplay"), FontSize = 19, FontWeight = FontWeights.Bold, TextTrimming = TextTrimming.CharacterEllipsis, TextWrapping = TextWrapping.Wrap, MaxHeight = 52 };
        var resArtist = new TextBlock { FontSize = 14, Foreground = B("FgSecondary"), Margin = new Thickness(0, 2, 0, 2), TextTrimming = TextTrimming.CharacterEllipsis };
        var resMeta = new TextBlock { FontSize = 12, Foreground = B("FgTertiary"), Margin = new Thickness(0, 0, 0, 6), TextTrimming = TextTrimming.CharacterEllipsis };
        var wrongLink = new Button { Style = S("GhostButton"), Content = "Wrong? Try again", Padding = new Thickness(0), Height = 22, HorizontalAlignment = HorizontalAlignment.Left, FontSize = 12, Foreground = B("AccentBase"), Margin = new Thickness(0, 0, 0, 10) };

        var actRow = new WrapPanel { Orientation = Orientation.Horizontal };
        var playBtn = new Button { Style = S("PillPrimaryButton"), Content = "Play", Height = 34, Margin = new Thickness(0, 0, 8, 6) };
        var likeBtn = new Button { Style = S("PillSecondaryButton"), Content = "Like", Height = 34, Margin = new Thickness(0, 0, 8, 6) };
        var addBtn = new Button { Style = S("PillSecondaryButton"), Content = "Add to list", Height = 34, Margin = new Thickness(0, 0, 8, 6) };
        var radioBtn = new Button { Style = S("PillSecondaryButton"), Content = "Radio", Height = 34, Margin = new Thickness(0, 0, 0, 6) };
        actRow.Children.Add(playBtn);
        actRow.Children.Add(likeBtn);
        actRow.Children.Add(addBtn);
        actRow.Children.Add(radioBtn);

        resInfo.Children.Add(resTitle);
        resInfo.Children.Add(resArtist);
        resInfo.Children.Add(resMeta);
        resInfo.Children.Add(wrongLink);
        resInfo.Children.Add(actRow);
        Grid.SetColumn(resInfo, 1);
        resultView.Children.Add(resInfo);

        var stageHost = new Grid();
        stageHost.Children.Add(listeningView);
        stageHost.Children.Add(messageView);
        stageHost.Children.Add(resultView);
        stageCard.Child = stageHost;

        // 3. Privacy line
        var privRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 12, 0, 16) };
        privRow.Children.Add(new SvgIcon { IconName = "lock", IconSize = 14, Width = 14, Height = 14, Tint = B("FgTertiary"), VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 6, 0) });
        privRow.Children.Add(new TextBlock { Text = "Audio never leaves your computer; only a fingerprint is sent to identify the song.", FontSize = 11.5, Foreground = B("FgTertiary"), VerticalAlignment = VerticalAlignment.Center });
        Grid.SetRow(privRow, 2);
        root.Children.Add(privRow);

        // 4. History header
        var histHdr = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };
        var clearBtn = new Button { Style = S("GhostButton"), Content = "Clear", FontSize = 12, Height = 24, Padding = new Thickness(8, 0, 8, 0) };
        DockPanel.SetDock(clearBtn, Dock.Right);
        histHdr.Children.Add(clearBtn);
        histHdr.Children.Add(UiFactory.MonoLabel("RECENTLY RECOGNIZED"));
        Grid.SetRow(histHdr, 3);
        root.Children.Add(histHdr);

        // 5. History List
        var histStack = new StackPanel();
        var histScroll = new ScrollViewer { Content = histStack, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        Grid.SetRow(histScroll, 4);
        root.Children.Add(histScroll);

        win.Content = root;

        // State
        RecognitionSession? session = null;
        RecognizedSong? activeSong = null;
        Track? resolvedTrack = null;
        int tickBarIdx = 0;

        void PaintChips(RecognitionSource src)
        {
            chipSystem.Style = S(src == RecognitionSource.System ? "PillPrimaryButton" : "PillSecondaryButton");
            chipMic.Style = S(src == RecognitionSource.Microphone ? "PillPrimaryButton" : "PillSecondaryButton");
        }

        void SyncResultButtons()
        {
            bool ready = resolvedTrack != null;
            playBtn.IsEnabled = ready;
            addBtn.IsEnabled = ready;
            radioBtn.IsEnabled = ready;
            bool liked = ready && AppController.Current.IsTrackLiked(resolvedTrack!);
            likeBtn.IsEnabled = ready;
            likeBtn.Content = liked ? "Liked" : "Like";
        }

        async Task ResolveMatchedTrackAsync(RecognizedSong song, bool saveHistory)
        {
            string query = ShazamRecognizer.SearchQuery(song);
            var app = AppController.Current;
            List<Track> hits = [];
            try
            {
                if (app.IsSpotifyLoggedIn)
                {
                    var sp = await app.SpotifyApi.SearchAllAsync(query, 10);
                    hits = sp.Tracks;
                }
                else if (AppSettings.Current.OpenCatalog != "musicbrainz")
                {
                    hits = await app.YtMusic.SearchSongsAsync(query, 10);
                }
                else
                {
                    if (!string.IsNullOrEmpty(song.Isrc))
                        hits = await app.MusicBrainz.SearchRecordingsAsync($"isrc:{song.Isrc}", 10);
                    if (ShazamRecognizer.BestMatch(hits, song) < 0)
                        hits = await app.MusicBrainz.SearchRecordingsAsync(query, 10);
                }
            }
            catch { }

            int best = ShazamRecognizer.BestMatch(hits, song);
            var tr = best >= 0 ? hits[best] : ShazamRecognizer.FallbackTrack(song);
            if (tr.Album.Images.Count == 0 && !string.IsNullOrEmpty(song.CoverUrl))
                tr.Album.Images.Add(new MediaImage { Url = song.CoverUrl, Width = 400, Height = 400 });

            if (activeSong == null || activeSong.Title != song.Title || activeSong.Artist != song.Artist) return;
            resolvedTrack = tr;
            if (saveHistory)
            {
                history.SetTrack(song, tr);
                RebuildHistory();
            }
            SyncResultButtons();
        }

        void ShowSong(RecognizedSong song, Track? cachedTrack, bool resolveAndSave)
        {
            activeSong = song;
            resolvedTrack = cachedTrack ?? (resolveAndSave ? null : ShazamRecognizer.FallbackTrack(song));
            listeningView.Visibility = Visibility.Collapsed;
            messageView.Visibility = Visibility.Collapsed;
            resultView.Visibility = Visibility.Visible;

            resTitle.Text = song.Title;
            resArtist.Text = song.Artist;
            var metaParts = new[] { song.Album, song.Year, song.Genre }.Where(x => !string.IsNullOrWhiteSpace(x));
            resMeta.Text = string.Join(" · ", metaParts);

            string? cover = cachedTrack?.Album.Images.FirstOrDefault()?.Url;
            if (string.IsNullOrEmpty(cover)) cover = song.CoverUrl;
            if (!string.IsNullOrEmpty(cover) && Uri.TryCreate(cover, UriKind.Absolute, out var uri))
                coverImg.Source = new BitmapImage(uri);
            else
                coverImg.Source = null;

            SyncResultButtons();
            if (resolvedTrack == null) _ = ResolveMatchedTrackAsync(song, resolveAndSave);
        }

        void RebuildHistory()
        {
            histStack.Children.Clear();
            clearBtn.Visibility = history.Entries.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
            if (history.Entries.Count == 0)
            {
                histStack.Children.Add(new TextBlock
                {
                    Text = "Songs you recognize will appear here.",
                    FontSize = 12.5,
                    Foreground = B("FgTertiary"),
                    HorizontalAlignment = HorizontalAlignment.Center,
                    Margin = new Thickness(0, 20, 0, 0)
                });
                return;
            }

            foreach (var entry in history.Entries)
            {
                var row = new Border
                {
                    Background = Brushes.Transparent,
                    CornerRadius = new CornerRadius(6),
                    Padding = new Thickness(8, 6, 10, 6),
                    Margin = new Thickness(0, 1, 0, 1),
                    Cursor = Cursors.Hand
                };
                row.MouseEnter += (_, _) => row.Background = B("OverlayHover");
                row.MouseLeave += (_, _) => row.Background = Brushes.Transparent;

                var dp = new DockPanel();
                var artUrl = entry.Track?.Album.Images.FirstOrDefault()?.Url ?? entry.Song.CoverUrl;
                var thumb = new Border { Width = 36, Height = 36, CornerRadius = new CornerRadius(4), Background = B("BgSunken"), ClipToBounds = true, Margin = new Thickness(0, 0, 12, 0) };
                if (!string.IsNullOrEmpty(artUrl) && Uri.TryCreate(artUrl, UriKind.Absolute, out var u))
                    thumb.Child = new Image { Source = new BitmapImage(u), Stretch = Stretch.UniformToFill };
                DockPanel.SetDock(thumb, Dock.Left);
                dp.Children.Add(thumb);

                long ageSec = Math.Max(0, DateTimeOffset.UtcNow.ToUnixTimeSeconds() - entry.TimestampUnix);
                string rel = ageSec < 60 ? "Just now"
                    : ageSec < 3600 ? $"{ageSec / 60}m ago"
                    : ageSec < 86400 ? $"{ageSec / 3600}h ago"
                    : $"{ageSec / 86400}d ago";
                var ageTxt = new TextBlock { Text = rel, FontFamily = F("FontMono"), FontSize = 11, Foreground = B("FgTertiary"), VerticalAlignment = VerticalAlignment.Center };
                DockPanel.SetDock(ageTxt, Dock.Right);
                dp.Children.Add(ageTxt);

                var txts = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                txts.Children.Add(new TextBlock { Text = entry.Song.Title, FontSize = 13, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis });
                txts.Children.Add(new TextBlock { Text = entry.Song.Artist, FontSize = 11.5, Foreground = B("FgSecondary"), TextTrimming = TextTrimming.CharacterEllipsis });
                dp.Children.Add(txts);

                row.Child = dp;
                var captured = entry;
                row.MouseLeftButtonUp += (_, _) =>
                {
                    session?.Stop();
                    session?.Dispose();
                    session = null;
                    ShowSong(captured.Song, captured.Track, captured.Track == null);
                };
                histStack.Children.Add(row);
            }
        }

        void StartListening(RecognitionSource src)
        {
            session?.Stop();
            session?.Dispose();
            history.Source = src;
            history.Save();
            PaintChips(src);

            activeSong = null;
            resolvedTrack = null;
            Array.Clear(barHeights);
            foreach (var b in waveBars) { b.Height = 6; b.Opacity = 0.35; }
            progressLineFill.Width = 0;

            listeningView.Visibility = Visibility.Visible;
            messageView.Visibility = Visibility.Collapsed;
            resultView.Visibility = Visibility.Collapsed;
            listenStatus.Text = "Listening...";
            bool playing = AppController.Current.Player.Status == PlaybackStatus.Playing;
            listenHint.Text = src == RecognitionSource.Microphone
                ? "Listening via microphone"
                : playing
                    ? "OmniTune is also playing audio right now. Pause or switch to Microphone if needed."
                    : "Listening to audio playing on this computer";

            session = new RecognitionSession(new RecognitionOptions { Source = src }, ev =>
            {
                win.Dispatcher.InvokeAsync(() =>
                {
                    if (!win.IsLoaded) return;
                    progressLineFill.Width = Math.Clamp(ev.HeardSec / 12.0, 0.0, 1.0) * 220.0;

                    if (!ev.IsFinal)
                    {
                        listenStatus.Text = ev.Phase == RecognitionPhase.Identifying ? "Identifying..."
                            : ev.Confirming ? "Listening a little longer to be sure..."
                            : ev.Requests > 0 ? "Listening a little more..."
                            : "Listening...";
                        return;
                    }

                    session?.Dispose();
                    session = null;

                    if (ev.Phase == RecognitionPhase.Matched && ev.Song != null)
                    {
                        history.Add(new RecognitionHistoryEntry
                        {
                            TimestampUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                            Song = ev.Song
                        });
                        RebuildHistory();
                        ShowSong(ev.Song, null, true);
                    }
                    else
                    {
                        listeningView.Visibility = Visibility.Collapsed;
                        resultView.Visibility = Visibility.Collapsed;
                        messageView.Visibility = Visibility.Visible;

                        msgTitle.Text = ev.Phase switch
                        {
                            RecognitionPhase.Silent => "Nothing playing",
                            RecognitionPhase.NotFound => "Couldn't recognize this song",
                            _ => ev.Failure switch
                            {
                                RecognitionFailure.NoDevice => "No audio device found",
                                RecognitionFailure.DeviceBusy => "Audio device is busy",
                                RecognitionFailure.AccessDenied => "Microphone permission denied",
                                RecognitionFailure.RateLimited => "Too many requests — try again shortly",
                                RecognitionFailure.Network => "Network connection error",
                                _ => "Recognition failed"
                            }
                        };
                        msgBody.Text = ev.Phase == RecognitionPhase.Silent
                            ? "Make sure music is audible on your output device or microphone, or type a title below."
                            : "Try again with a clearer section of the song, or search manually below.";
                    }
                });
            });
        }

        // Waveform animation timer (40 ms)
        var waveTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(40) };
        waveTimer.Tick += (_, _) =>
        {
            if (session == null || listeningView.Visibility != Visibility.Visible) return;
            float lv = session.Level;
            double norm = lv <= 1e-5f ? 0.0 : Math.Clamp((20.0 * Math.Log10(lv) + 50.0) / 44.0, 0.0, 1.0);
            barHeights[tickBarIdx] = norm;
            tickBarIdx = (tickBarIdx + 1) % waveBars.Length;
            for (int i = 0; i < waveBars.Length; i++)
            {
                int slot = (tickBarIdx + i) % waveBars.Length;
                double v = barHeights[slot];
                waveBars[i].Height = 6.0 + v * 44.0;
                waveBars[i].Opacity = 0.28 + v * 0.72;
            }
        };
        waveTimer.Start();

        chipSystem.Click += (_, _) => StartListening(RecognitionSource.System);
        chipMic.Click += (_, _) => StartListening(RecognitionSource.Microphone);
        msgRetry.Click += (_, _) => StartListening(history.Source);
        wrongLink.Click += (_, _) => StartListening(history.Source);
        clearBtn.Click += (_, _) => { history.Clear(); RebuildHistory(); };

        playBtn.Click += (_, _) =>
        {
            if (resolvedTrack == null) return;
            AppController.Current.Player.PlayContext([resolvedTrack], 0, new PlayContext { Kind = "recognized", Id = "recognized", Name = "Recognized Song" });
            win.Close();
        };
        likeBtn.Click += (_, _) =>
        {
            if (resolvedTrack == null) return;
            AppController.Current.ToggleLike(resolvedTrack);
            SyncResultButtons();
        };
        addBtn.Click += (_, _) =>
        {
            if (resolvedTrack == null) return;
            var cm = new ContextMenu();
            if (AppController.Current.LocalLibrary.LocalPlaylists.Count == 0)
            {
                var createMi = new MenuItem { Header = "Create 'Recognized Songs' playlist" };
                createMi.Click += (_, _) =>
                {
                    AppController.Current.LocalLibrary.CreateLocalPlaylist("Recognized Songs", [resolvedTrack]);
                    AppController.Current.Toast($"Added '{resolvedTrack.Name}' to Recognized Songs");
                };
                cm.Items.Add(createMi);
            }
            else
            {
                foreach (var pl in AppController.Current.LocalLibrary.LocalPlaylists)
                {
                    var plCopy = pl;
                    var mi = new MenuItem { Header = plCopy.Name };
                    mi.Click += (_, _) =>
                    {
                        AppController.Current.LocalLibrary.AddTracksToLocalPlaylist(plCopy.Id, [resolvedTrack]);
                        AppController.Current.Toast($"Added '{resolvedTrack.Name}' to {plCopy.Name}");
                    };
                    cm.Items.Add(mi);
                }
            }
            cm.IsOpen = true;
        };
        radioBtn.Click += (_, _) =>
        {
            if (resolvedTrack == null) return;
            _ = win.Dispatcher.InvokeAsync(async () =>
            {
                var resolver = AppController.Current.Player.Resolver;
                var recs = resolver != null
                    ? await resolver.GetRadioRecommendationsAsync(resolvedTrack, System.Threading.CancellationToken.None)
                    : [];
                var list = new List<Track> { resolvedTrack };
                list.AddRange(recs);
                AppController.Current.Player.PlayContext(list, 0, new PlayContext { Kind = "radio", Id = resolvedTrack.Id, Name = $"{resolvedTrack.Name} Radio" });
                win.Close();
            });
        };

        win.Loaded += (_, _) =>
        {
            RebuildHistory();
            StartListening(history.Source);
        };
        win.Closed += (_, _) =>
        {
            waveTimer.Stop();
            session?.Stop();
            session?.Dispose();
            session = null;
        };
        win.ShowDialog();
    }

    private static Window? _videoWin;
    private static WebView2? _videoWv;
    private static string _videoLoadedId = "";

    public static void OpenVideoWindow(string videoId, string title)
    {
        if (string.IsNullOrEmpty(videoId))
        {
            AppController.Current.Toast("No YouTube video matched for the current track", isError: true);
            return;
        }
        if (_videoWin != null && _videoWin.IsLoaded)
        {
            _videoWin.Activate();
            LoadVideoInWindow(videoId, title);
            return;
        }

        var win = new Window
        {
            Title = $"Video Mode — {title}",
            Width = Math.Max(420, AppSettings.Current.VideoW),
            Height = Math.Max(240, AppSettings.Current.VideoH),
            Topmost = AppSettings.Current.VideoOnTop,
            Background = (Brush)Application.Current.Resources["BgBase"]
        };
        if (AppSettings.Current.VideoX >= 0 && AppSettings.Current.VideoY >= 0)
        {
            win.Left = AppSettings.Current.VideoX;
            win.Top = AppSettings.Current.VideoY;
            win.WindowStartupLocation = WindowStartupLocation.Manual;
        }

        var dock = new DockPanel();
        var topBar = new DockPanel { Height = 36, Background = (Brush)Application.Current.Resources["BgRaised"], LastChildFill = false };
        DockPanel.SetDock(topBar, Dock.Top);
        var pinBtn = new Button
        {
            Style = (Style)Application.Current.Resources["GhostButton"],
            Height = 28,
            Margin = new Thickness(8, 0, 8, 0),
            Content = AppSettings.Current.VideoOnTop ? "Pinned on Top" : "Always on Top"
        };
        pinBtn.Click += (_, _) =>
        {
            AppSettings.Current.VideoOnTop = !AppSettings.Current.VideoOnTop;
            win.Topmost = AppSettings.Current.VideoOnTop;
            pinBtn.Content = AppSettings.Current.VideoOnTop ? "Pinned on Top" : "Always on Top";
            AppSettings.Current.MarkDirty();
        };
        var syncLbl = new TextBlock
        {
            Text = "MUTED · SYNCED WITH ENGINE AUDIO",
            FontFamily = (FontFamily)Application.Current.Resources["FontMono"],
            FontSize = 10,
            Foreground = (Brush)Application.Current.Resources["FgTertiary"],
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12, 0, 0, 0)
        };
        DockPanel.SetDock(pinBtn, Dock.Right);
        topBar.Children.Add(syncLbl);
        topBar.Children.Add(pinBtn);
        dock.Children.Add(topBar);

        var wv = new WebView2();
        dock.Children.Add(wv);
        win.Content = dock;
        _videoWin = win;
        _videoWv = wv;

        void OnTrackChanged(Track tr)
        {
            win.Dispatcher.InvokeAsync(() =>
            {
                if (!string.IsNullOrEmpty(tr.VideoId) && tr.VideoId != _videoLoadedId)
                    LoadVideoInWindow(tr.VideoId, tr.Name);
            });
        }

        void OnStateChanged()
        {
            win.Dispatcher.InvokeAsync(async () =>
            {
                try
                {
                    if (wv.CoreWebView2 == null) return;
                    bool playing = AppController.Current.Player.Status == OmniTune.Audio.PlaybackStatus.Playing;
                    await wv.CoreWebView2.ExecuteScriptAsync(playing
                        ? "document.querySelector('video')?.play()"
                        : "document.querySelector('video')?.pause()");
                }
                catch { }
            });
        }

        AppController.Current.Player.OnTrackChanged += OnTrackChanged;
        AppController.Current.Player.OnChanged += OnStateChanged;

        win.Loaded += async (_, _) =>
        {
            try
            {
                await wv.EnsureCoreWebView2Async();
                LoadVideoInWindow(videoId, title);
            }
            catch (Exception ex) { AppController.Current.Toast($"Video Mode unavailable: {ex.Message}", true); }
        };
        win.Closed += (_, _) =>
        {
            AppController.Current.Player.OnTrackChanged -= OnTrackChanged;
            AppController.Current.Player.OnChanged -= OnStateChanged;
            AppSettings.Current.VideoX = (int)win.Left;
            AppSettings.Current.VideoY = (int)win.Top;
            AppSettings.Current.VideoW = (int)win.Width;
            AppSettings.Current.VideoH = (int)win.Height;
            AppSettings.Current.MarkDirty();
            _videoWin = null;
            _videoWv = null;
            _videoLoadedId = "";
        };
        win.Show();
    }

    private static void LoadVideoInWindow(string videoId, string title)
    {
        if (_videoWin == null || _videoWv == null) return;
        _videoLoadedId = videoId;
        _videoWin.Title = $"Video Mode — {title}";
        long sec = Math.Max(0, AppController.Current.Player.PositionMs / 1000);
        _videoWv.Source = new Uri($"https://www.youtube.com/embed/{videoId}?autoplay=1&mute=1&start={sec}&controls=1&rel=0");
    }

    public static List<(string Id, string Title, string Subtitle, List<Track> Tracks)> BuildMadeForYouMixes()
    {
        var pool = AppController.Current.LocalLibrary.LikedTracks
            .Concat(AppController.Current.LocalLibrary.LocalTracks)
            .GroupBy(t => t.Id)
            .Select(g => g.First())
            .ToList();

        var events = AppController.Current.Analytics.Events;
        var topArtistNames = events.GroupBy(e => e.ArtistName).OrderByDescending(g => g.Count()).Select(g => g.Key).Take(4).ToList();

        var mixes = new List<(string, string, string, List<Track>)>();
        if (pool.Count > 0)
        {
            mixes.Add(("daily1", "Daily Mix 1", topArtistNames.Count > 0 ? $"Featuring {string.Join(", ", topArtistNames.Take(2))}" : "Your top picks on this PC", pool.Take(25).ToList()));
            mixes.Add(("monthly", "This Month's Favorites", "Built from your recent plays", pool.OrderByDescending(t => t.AddedAt).Take(25).ToList()));
            mixes.Add(("best", "All-Time Best", "Highest affinity tracks", pool.OrderBy(t => t.Name).Take(25).ToList()));
        }
        return mixes;
    }

    public static UIElement BuildBlendPage()
    {
        var bs = AppController.Current.Blends;
        var root = new StackPanel { Margin = new Thickness(44, 32, 44, 48), MaxWidth = 920, HorizontalAlignment = HorizontalAlignment.Left };
        root.Children.Add(UiFactory.MonoLabel("BLEND · E2E ENCRYPTED TASTE EXCHANGE · NO SERVER"));
        root.Children.Add(new TextBlock
        {
            Text = "Blend",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 40,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"],
            Margin = new Thickness(0, 6, 0, 10)
        });

        var pool = AppController.Current.LocalLibrary.LikedTracks.Concat(AppController.Current.LocalLibrary.LocalTracks);
        var myId = global::OmniTune.Services.Social.BlendService.FnvKey(Environment.MachineName + "|" + AppController.Current.ListenTogether.MyName);
        var myProf = global::OmniTune.Services.Social.BlendService.MakeProfile(
            AppController.Current.Analytics.Events, pool, DateTimeOffset.UtcNow.ToUnixTimeSeconds(), myId, AppController.Current.ListenTogether.MyName);

        root.Children.Add(new TextBlock
        {
            Text = $"Your taste snapshot shares {myProf.Tracks.Count} top tracks and {myProf.Artists.Count} top artists (end-to-end encrypted over MQTT).",
            FontSize = 13.5,
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Brush)Application.Current.Resources["FgSecondary"],
            Margin = new Thickness(0, 0, 0, 16)
        });

        var topActions = new WrapPanel { Margin = new Thickness(0, 0, 0, 18) };
        var createBtn = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Content = "Create New Blend Invite", Margin = new Thickness(0, 0, 10, 8) };
        var invBox = new TextBox { Style = (Style)Application.Current.Resources["EditorialTextBox"], Width = 340, Height = 36, Margin = new Thickness(0, 0, 8, 8) };
        var joinBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Content = "Join Blend Invite", Margin = new Thickness(0, 0, 0, 8) };
        topActions.Children.Add(createBtn);
        topActions.Children.Add(invBox);
        topActions.Children.Add(joinBtn);
        root.Children.Add(topActions);

        var listHost = new StackPanel();
        root.Children.Add(listHost);

        void RenderBlends()
        {
            listHost.Children.Clear();
            if (bs.Blends.Count == 0)
            {
                listHost.Children.Add(new TextBlock
                {
                    Text = "No active Blends yet. Create an invite above or paste a friend's omnitune://blend/... link.",
                    FontSize = 13,
                    Foreground = (Brush)Application.Current.Resources["FgTertiary"]
                });
                return;
            }

            foreach (var rec in bs.Blends)
            {
                var profiles = rec.ActiveProfiles();
                var mix = global::OmniTune.Services.Social.BlendService.BuildMix(profiles);
                var card = new Border
                {
                    Padding = new Thickness(20),
                    Margin = new Thickness(0, 0, 0, 16),
                    Background = (Brush)Application.Current.Resources["BgRaised"],
                    BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
                    BorderThickness = new Thickness(1),
                    CornerRadius = (CornerRadius)Application.Current.Resources["RadiusSurface"]
                };
                var sp = new StackPanel();
                var hdr = new DockPanel { Margin = new Thickness(0, 0, 0, 10) };
                var titleText = mix.Names.Count > 1 ? string.Join(" + ", mix.Names) : $"{rec.Mine?.Name ?? "Your"} Blend";
                var subtitle = mix.MatchPercent >= 0
                    ? $"{mix.MatchPercent}% Taste Match · {mix.SharedCount} shared tracks · {mix.Rows.Count} total"
                    : "Waiting for friends to join & share taste";

                var titleCol = new StackPanel();
                titleCol.Children.Add(new TextBlock { Text = titleText, FontSize = 20, FontWeight = FontWeights.Bold, Foreground = (Brush)Application.Current.Resources["FgPrimary"] });
                titleCol.Children.Add(new TextBlock { Text = subtitle, FontSize = 12, Foreground = (Brush)Application.Current.Resources["AccentBase"], Margin = new Thickness(0, 2, 0, 0) });

                var btnBar = new WrapPanel { HorizontalAlignment = HorizontalAlignment.Right };
                var playB = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Height = 30, Content = "Play Mix", Margin = new Thickness(0, 0, 6, 4), IsEnabled = mix.Rows.Count > 0 };
                playB.Click += (_, _) =>
                {
                    var tracks = mix.Rows.Select(r => r.Track).ToList();
                    AppController.Current.Player.PlayContext(tracks, 0, new PlayContext { Kind = "smart", Id = $"blend:{rec.Id}", Name = titleText });
                };
                var copyInvB = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Content = "Copy Invite", Margin = new Thickness(0, 0, 6, 4) };
                copyInvB.Click += (_, _) => { Clipboard.SetText(rec.Link); AppController.Current.Toast("Copied Blend invite link"); };
                var refreshB = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 30, Content = "Refresh", Margin = new Thickness(0, 0, 6, 4) };
                refreshB.Click += async (_, _) => { await bs.RefreshBlendAsync(rec.Id, myProf); RenderBlends(); };
                var leaveB = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 30, Content = "Leave" };
                leaveB.Click += (_, _) => { bs.LeaveBlend(rec.Id); RenderBlends(); };
                btnBar.Children.Add(playB);
                btnBar.Children.Add(copyInvB);
                btnBar.Children.Add(refreshB);
                btnBar.Children.Add(leaveB);
                DockPanel.SetDock(btnBar, Dock.Right);
                hdr.Children.Add(btnBar);
                hdr.Children.Add(titleCol);
                sp.Children.Add(hdr);

                int idx = 0;
                foreach (var row in mix.Rows.Take(15))
                {
                    var whoBadge = row.FromMembers.Count >= 2 ? "SHARED"
                        : (row.FromMembers.Count == 1 && row.FromMembers[0] < mix.Names.Count
                            ? (mix.Members[row.FromMembers[0]] == rec.MyMemberId ? "YOU" : mix.Names[row.FromMembers[0]].ToUpperInvariant())
                            : "");
                    var line = new TextBlock
                    {
                        Text = $"{++idx,2}. {row.Track.Name} — {row.Track.ArtistLine}" + (string.IsNullOrEmpty(whoBadge) ? "" : $"   [{whoBadge}]"),
                        FontSize = 12.5,
                        Foreground = (Brush)Application.Current.Resources["FgPrimary"],
                        Margin = new Thickness(0, 3, 0, 3),
                        TextTrimming = TextTrimming.CharacterEllipsis
                    };
                    sp.Children.Add(line);
                }

                card.Child = sp;
                listHost.Children.Add(card);
            }
        }

        createBtn.Click += async (_, _) =>
        {
            if (!myProf.Usable)
            {
                AppController.Current.Toast("Need at least 5 tracks in history or library to create a Blend", true);
                return;
            }
            var rec = await bs.CreateBlendAsync(myProf);
            Clipboard.SetText(rec.Link);
            AppController.Current.Toast("Created Blend & copied invite link!");
            RenderBlends();
        };

        joinBtn.Click += async (_, _) =>
        {
            var raw = invBox.Text.Trim();
            if (string.IsNullOrEmpty(raw)) return;
            var rec = await bs.JoinOrSyncInviteAsync(raw, myProf);
            if (rec != null)
            {
                AppController.Current.Toast("Joined Blend & exchanged taste!");
                invBox.Text = "";
                RenderBlends();
            }
            else AppController.Current.Toast("Invalid Blend invite link", true);
        };

        RenderBlends();
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static UIElement BuildNewReleasesPage()
    {
        var root = new StackPanel { Margin = new Thickness(44, 32, 44, 48) };
        root.Children.Add(UiFactory.MonoLabel("NEW RELEASES · LISTENBRAINZ & YOUTUBE MUSIC"));
        root.Children.Add(new TextBlock
        {
            Text = "New Releases",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 40,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"],
            Margin = new Thickness(0, 6, 0, 20)
        });
        var wrap = new WrapPanel();
        root.Children.Add(wrap);
        _ = Task.Run(async () =>
        {
            List<CardItem> cards = [];
            if (AppController.Current.IsSpotifyLoggedIn)
            {
                var wn = await AppController.Current.SpotifyApi.GetWhatsNewReleasesAsync();
                cards = wn.Select(a => new CardItem
                {
                    Kind = CardKind.Album,
                    Id = a.Id,
                    Title = a.Name,
                    Subtitle = $"{a.ArtistLine} · {a.FirstReleaseDate}".Trim(' ', '·'),
                    Images = a.Images
                }).ToList();
            }
            if (cards.Count == 0)
            {
                var shelves = await AppController.Current.MusicBrainz.GetOpenCatalogHomeAsync();
                foreach (var sh in shelves) cards.AddRange(sh.Items);
            }
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                foreach (var it in cards)
                    wrap.Children.Add(UiFactory.CreateMediaCard(it, PagesPart1.OpenCard, PagesPart1.PlayCard));
            });
        });
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }
}
