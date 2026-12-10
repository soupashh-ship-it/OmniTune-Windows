using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using OmniTune.App.Controls;
using OmniTune.App.Theme;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Services.Analytics;
using OmniTune.Services.LocalLibrary;
using OmniTune.Services.Social;
using OmniTune.Services.Spotify;
using OmniTune.Services.YouTube;

namespace OmniTune.App.Views;

public static class PagesPart1
{
    public static UIElement BuildHomePage()
    {
        var root = new StackPanel { Margin = new Thickness(44, 28, 44, 56), ClipToBounds = false };

        // 1. Mixed-Weight Greeting Header + Right Mono Date/Counts
        var hour = DateTime.Now.Hour;
        var greetingBold = hour < 12 ? "Good morning," : hour < 18 ? "Good afternoon," : "Good evening,";
        var topDock = new DockPanel { Margin = new Thickness(0, 0, 0, 22) };

        var plCount = AppController.Current.LocalLibrary.LocalPlaylists.Count;
        var lkCount = AppController.Current.LocalLibrary.LikedTracks.Count;
        var rightMeta = new StackPanel { VerticalAlignment = VerticalAlignment.Bottom, HorizontalAlignment = HorizontalAlignment.Right };
        DockPanel.SetDock(rightMeta, Dock.Right);
        rightMeta.Children.Add(new TextBlock
        {
            Text = DateTime.Now.ToString("dddd · MMM d").ToUpperInvariant(),
            FontFamily = (FontFamily)Application.Current.Resources["FontMono"],
            FontSize = 10.5,
            Foreground = (Brush)Application.Current.Resources["FgTertiary"],
            HorizontalAlignment = HorizontalAlignment.Right
        });
        rightMeta.Children.Add(new TextBlock
        {
            Text = $"{plCount} PLAYLIST{(plCount == 1 ? "" : "S")} · {lkCount} LIKED SONG{(lkCount == 1 ? "" : "S")}",
            FontFamily = (FontFamily)Application.Current.Resources["FontMono"],
            FontSize = 10.5,
            Foreground = (Brush)Application.Current.Resources["FgTertiary"],
            HorizontalAlignment = HorizontalAlignment.Right,
            Margin = new Thickness(0, 3, 0, 0)
        });
        var discoveredShelfNames = new List<string>();
        topDock.Children.Add(rightMeta);

        var greetRow = new WrapPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        greetRow.Children.Add(new TextBlock
        {
            Text = greetingBold + " ",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 42,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        });
        greetRow.Children.Add(new TextBlock
        {
            Text = "what should we play?",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 42,
            FontWeight = FontWeights.Light,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        });
        topDock.Children.Add(greetRow);
        root.Children.Add(topDock);

        // 2. Continue Where You Left Off Hero Card
        var heroTrack = AppController.Current.Player.CurrentTrack
            ?? AppController.Current.LocalLibrary.LikedTracks.FirstOrDefault()
            ?? AppController.Current.LocalLibrary.LocalTracks.FirstOrDefault();
        CardItem? featuredCard = null;

        var heroCard = new Border
        {
            Height = 152,
            Margin = new Thickness(0, 0, 0, 20),
            BorderThickness = new Thickness(1),
            Cursor = Cursors.Hand
        }.Border("HairSubtle").Radius("RadiusSurface");

        void PaintHeroBg()
        {
            heroCard.Background = new LinearGradientBrush(
                new GradientStopCollection
                {
                    new GradientStop((Color)Application.Current.Resources["BgOverlayColor"], 0.0),
                    new GradientStop((Color)Application.Current.Resources["BgRaisedColor"], 0.72)
                },
                new Point(0, 0.5),
                new Point(1, 0.5));
        }
        PaintHeroBg();
        void OnHeroThemeChanged() => heroCard.Dispatcher.InvokeAsync(PaintHeroBg);
        heroCard.Loaded += (_, _) => { ThemeManager.Instance.OnThemeChanged += OnHeroThemeChanged; PaintHeroBg(); };
        heroCard.Unloaded += (_, _) => ThemeManager.Instance.OnThemeChanged -= OnHeroThemeChanged;

        var (heroScale, _, _) = Motion.EnsureTransforms(heroCard);
        var heroOuterGrid = new Grid();
        var heroHoverFill = new Border { Opacity = 0.0, IsHitTestVisible = false }.Bg("OverlayHover").Radius("RadiusSurface");
        heroOuterGrid.Children.Add(heroHoverFill);

        heroCard.MouseEnter += (_, _) =>
        {
            heroCard.Border("HairStrong");
            Motion.AnimateOpacity(heroHoverFill, 1.0, Motion.FastMs, MotionEase.Decelerate);
        };
        heroCard.MouseLeave += (_, _) =>
        {
            heroCard.Border("HairSubtle");
            Motion.AnimateOpacity(heroHoverFill, 0.0, Motion.FastMs, MotionEase.Standard);
            Motion.AnimateProperty(heroScale, ScaleTransform.ScaleXProperty, 1.0, 140.0, MotionEase.Decelerate);
            Motion.AnimateProperty(heroScale, ScaleTransform.ScaleYProperty, 1.0, 140.0, MotionEase.Decelerate);
        };
        heroCard.MouseLeftButtonDown += (_, _) =>
        {
            Motion.AnimateProperty(heroScale, ScaleTransform.ScaleXProperty, 0.99, 80.0, MotionEase.Accelerate);
            Motion.AnimateProperty(heroScale, ScaleTransform.ScaleYProperty, 0.99, 80.0, MotionEase.Accelerate);
        };
        heroCard.MouseLeftButtonUp += (_, _) =>
        {
            Motion.AnimateProperty(heroScale, ScaleTransform.ScaleXProperty, 1.0, 150.0, MotionEase.Decelerate);
            Motion.AnimateProperty(heroScale, ScaleTransform.ScaleYProperty, 1.0, 150.0, MotionEase.Decelerate);
            if (heroTrack != null) AppController.Current.Player.PlaySingle(heroTrack);
            else if (featuredCard != null) OpenCard(featuredCard);
            else AppController.Current.Navigate(RouteKind.Search);
        };

        var heroGrid = new Grid { Margin = new Thickness(18) };
        heroGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(114) });
        heroGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        heroGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var heroArt = new Border
        {
            Width = 114,
            Height = 114,
            ClipToBounds = true,
            Child = heroTrack != null
                ? UiFactory.LoadArt(heroTrack.Album.Images, 250)
                : new SvgIcon { IconName = "disc", IconSize = 24, Width = 40, Height = 40 }.Tint("AccentBase")
        }.Bg("BgOverlay").Radius("RadiusArt").ClipRounded(false);
        Grid.SetColumn(heroArt, 0);
        heroGrid.Children.Add(heroArt);

        var heroMid = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(24, 0, 20, 0) };
        heroMid.Children.Add(UiFactory.MonoLabel(heroTrack != null ? "CONTINUE WHERE YOU LEFT OFF" : "READY TO PLAY"));
        var heroTitleTxt = new TextBlock
        {
            Text = heroTrack?.Name ?? "Explore YouTube Music",
            FontSize = 28,
            FontWeight = FontWeights.ExtraBold,
            Margin = new Thickness(0, 4, 0, 4),
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgPrimary");
        var heroSubTxt = new TextBlock
        {
            Text = heroTrack != null ? $"{heroTrack.ArtistLine} · {heroTrack.Album.Name}" : "Discover trending releases, artists, radio & local lossless files",
            FontSize = 13.5,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgSecondary");
        heroMid.Children.Add(heroTitleTxt);
        heroMid.Children.Add(heroSubTxt);
        Grid.SetColumn(heroMid, 1);
        heroGrid.Children.Add(heroMid);

        var heroPlayBtn = new Button
        {
            Margin = new Thickness(0, 0, 12, 0),
            Content = new SvgIcon { IconName = "play", IconSize = 18, Width = 18, Height = 18 }.Tint("AccentOnAccent")
        };
        heroPlayBtn.SetResourceReference(FrameworkElement.StyleProperty, "SolidPlayCircle");
        heroPlayBtn.Click += (_, e) =>
        {
            e.Handled = true;
            if (heroTrack != null) AppController.Current.Player.PlaySingle(heroTrack);
            else if (featuredCard != null) PlayCard(featuredCard);
            else AppController.Current.Navigate(RouteKind.Search);
        };
        Grid.SetColumn(heroPlayBtn, 2);
        heroGrid.Children.Add(heroPlayBtn);
        heroOuterGrid.Children.Add(heroGrid);
        heroCard.Child = heroOuterGrid;
        root.Children.Add(heroCard);

        // 3. 4-Column Quick-Access Grid
        var quickGrid = new UniformGridCompat4Col();
        void AddTile(string title, bool isLiked, string fallbackIcon, IReadOnlyList<MediaImage>? img, Action onClick, Action? onQuickPlay = null)
        {
            var tile = new Border
            {
                Height = 56,
                Margin = new Thickness(0, 0, 12, 12),
                BorderThickness = new Thickness(1),
                ClipToBounds = true,
                Cursor = Cursors.Hand
            }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusArt").ClipRounded(false);
            var (tileScale, _, _) = Motion.EnsureTransforms(tile);

            var rootLayer = new Grid();
            var tileHoverBg = new Border { Opacity = 0.0, IsHitTestVisible = false }.Bg("BgOverlay");
            rootLayer.Children.Add(tileHoverBg);

            var dp = new DockPanel();
            UIElement artChild;
            if (isLiked)
                artChild = new SvgIcon { IconName = "heart-filled", IconSize = 18, Width = 18, Height = 18 }.Tint("AccentOnAccent");
            else if (img != null && img.Count > 0)
                artChild = UiFactory.LoadArt(img, 120);
            else
                artChild = new SvgIcon { IconName = fallbackIcon, IconSize = 18, Width = 18, Height = 18 }.Tint("FgSecondary");

            var art = new Border
            {
                Width = 56,
                Height = 56,
                Child = artChild
            }.Bg(isLiked ? "AccentBase" : "BgOverlay");
            DockPanel.SetDock(art, Dock.Left);
            dp.Children.Add(art);

            Button? qPlay = null;
            ScaleTransform? qPlayScale = null;
            TranslateTransform? qPlayTrans = null;
            if (onQuickPlay != null)
            {
                qPlay = new Button
                {
                    Width = 28,
                    Height = 28,
                    Margin = new Thickness(0, 0, 10, 0),
                    Opacity = 0.0,
                    IsHitTestVisible = false,
                    Content = new SvgIcon { IconName = "play", IconSize = 12, Width = 12, Height = 12 }.Tint("AccentOnAccent")
                };
                qPlay.SetResourceReference(FrameworkElement.StyleProperty, "SolidPlayCircle");
                (qPlayScale, _, qPlayTrans) = Motion.EnsureTransforms(qPlay);
                qPlayScale.ScaleX = qPlayScale.ScaleY = 0.90;
                qPlayTrans.X = 4.0;
                qPlay.Click += (_, e) => { e.Handled = true; onQuickPlay(); };
                DockPanel.SetDock(qPlay, Dock.Right);
                dp.Children.Add(qPlay);
            }

            dp.Children.Add(new TextBlock
            {
                Text = title,
                FontWeight = FontWeights.SemiBold,
                FontSize = 13.5,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(14, 0, 10, 0),
                TextTrimming = TextTrimming.CharacterEllipsis
            }.Font("FontDisplay").Fg("FgPrimary"));
            rootLayer.Children.Add(dp);
            tile.Child = rootLayer;

            tile.MouseEnter += (_, _) =>
            {
                tile.Border("HairStrong");
                Motion.AnimateOpacity(tileHoverBg, 1.0, Motion.FastMs, MotionEase.Decelerate);
                if (qPlay != null && qPlayScale != null && qPlayTrans != null)
                {
                    qPlay.IsHitTestVisible = true;
                    Motion.AnimateOpacity(qPlay, 1.0, 140.0, MotionEase.Decelerate);
                    Motion.AnimateProperty(qPlayTrans, TranslateTransform.XProperty, 0.0, 140.0, MotionEase.Decelerate);
                    Motion.AnimateProperty(qPlayScale, ScaleTransform.ScaleXProperty, 1.0, 140.0, MotionEase.Decelerate);
                    Motion.AnimateProperty(qPlayScale, ScaleTransform.ScaleYProperty, 1.0, 140.0, MotionEase.Decelerate);
                }
            };
            tile.MouseLeave += (_, _) =>
            {
                tile.Border("HairSubtle");
                Motion.AnimateOpacity(tileHoverBg, 0.0, Motion.FastMs, MotionEase.Standard);
                Motion.AnimateProperty(tileScale, ScaleTransform.ScaleXProperty, 1.0, 140.0, MotionEase.Decelerate);
                Motion.AnimateProperty(tileScale, ScaleTransform.ScaleYProperty, 1.0, 140.0, MotionEase.Decelerate);
                if (qPlay != null && qPlayScale != null && qPlayTrans != null)
                {
                    qPlay.IsHitTestVisible = false;
                    Motion.AnimateOpacity(qPlay, 0.0, Motion.FastMs, MotionEase.Accelerate);
                    Motion.AnimateProperty(qPlayTrans, TranslateTransform.XProperty, 4.0, Motion.FastMs, MotionEase.Accelerate);
                    Motion.AnimateProperty(qPlayScale, ScaleTransform.ScaleXProperty, 0.90, Motion.FastMs, MotionEase.Accelerate);
                    Motion.AnimateProperty(qPlayScale, ScaleTransform.ScaleYProperty, 0.90, Motion.FastMs, MotionEase.Accelerate);
                }
            };
            tile.MouseLeftButtonDown += (_, _) =>
            {
                Motion.AnimateProperty(tileScale, ScaleTransform.ScaleXProperty, 0.985, 80.0, MotionEase.Accelerate);
                Motion.AnimateProperty(tileScale, ScaleTransform.ScaleYProperty, 0.985, 80.0, MotionEase.Accelerate);
            };
            tile.MouseLeftButtonUp += (_, _) =>
            {
                Motion.AnimateProperty(tileScale, ScaleTransform.ScaleXProperty, 1.0, 140.0, MotionEase.Decelerate);
                Motion.AnimateProperty(tileScale, ScaleTransform.ScaleYProperty, 1.0, 140.0, MotionEase.Decelerate);
                onClick();
            };
            quickGrid.Children.Add(tile);
        }

        AddTile("Liked Songs", true, "heart-filled", null,
            () => AppController.Current.Navigate(RouteKind.Liked),
            () =>
            {
                var liked = AppController.Current.LocalLibrary.LikedTracks;
                if (liked.Count > 0) AppController.Current.Player.PlayContext(liked, 0, new PlayContext { Kind = "liked", Id = "liked", Name = "Liked Songs" });
            });
        int playlistCount = 0;
        foreach (var pl in AppController.Current.LocalLibrary.LocalPlaylists.Take(3))
        {
            var plCopy = pl;
            AddTile(pl.Name, false, "playlist", pl.Images,
                () => AppController.Current.Navigate(RouteKind.Playlist, plCopy.Id, plCopy.Name),
                () => { if (plCopy.Tracks.Count > 0) AppController.Current.Player.PlayContext(plCopy.Tracks, 0, new PlayContext { Kind = "playlist", Id = plCopy.Id, Name = plCopy.Name }); });
            playlistCount++;
        }
        AddTile("Local files", false, "music-note", AppController.Current.LocalLibrary.LocalTracks.FirstOrDefault()?.Album.Images,
            () => AppController.Current.Navigate(RouteKind.LocalFiles),
            () =>
            {
                var lt = AppController.Current.LocalLibrary.LocalTracks;
                if (lt.Count > 0) AppController.Current.Player.PlayContext(lt, 0, new PlayContext { Kind = "local", Id = "local", Name = "Local files" });
            });
        AddTile("Radio", false, "radio", null, () => AppController.Current.Navigate(RouteKind.Radio));
        AddTile("Podcasts", false, "podcast", AppController.Current.Podcasts.Subscriptions.FirstOrDefault()?.Images, () => AppController.Current.Navigate(RouteKind.Podcasts));
        if (playlistCount < 3)
            AddTile("Downloads", false, "download", null, () => AppController.Current.Navigate(RouteKind.Downloads));
        if (playlistCount < 2)
            AddTile("Listening Stats", false, "stats", null, () => AppController.Current.Navigate(RouteKind.Stats));
        if (playlistCount < 1)
            AddTile("Search", false, "search", null, () => AppController.Current.Navigate(RouteKind.Search));
        root.Children.Add(quickGrid);

        // 4. Local & Personal Horizontal Carousels (Pinned, Recently played, Made for you, Your playlists)
        var localHost = new StackPanel { Margin = new Thickness(0, 10, 0, 0), ClipToBounds = false };
        var layout = AppController.Current.HomeLayout;
        if (layout.Pinned.Count > 0)
        {
            var pinCards = layout.Pinned.Select(p => (UIElement)UiFactory.CreateMediaCard(p, OpenCard, PlayCard)).ToList();
            localHost.Children.Add(UiFactory.CreateHorizontalShelf("Pinned to Home", "PINNED", "Customize →", () => ShowCustomizeHomeDialog(discoveredShelfNames), pinCards));
        }

        // Recently played
        var recentTracks = AppController.Current.Analytics.Events
            .GroupBy(e => e.TrackId)
            .OrderByDescending(g => g.Max(x => x.StartedAtUnix))
            .Select(g => g.OrderByDescending(x => x.StartedAtUnix).First())
            .Take(20)
            .ToList();
        var recentCards = new List<UIElement>();
        foreach (var ev in recentTracks)
        {
            var t = AppController.Current.LocalLibrary.LikedTracks.FirstOrDefault(x => x.Id == ev.TrackId)
                ?? AppController.Current.LocalLibrary.LocalTracks.FirstOrDefault(x => x.Id == ev.TrackId);
            if (t == null)
            {
                var vid = ev.TrackId.StartsWith("yt:", StringComparison.OrdinalIgnoreCase) ? ev.TrackId[3..] : "";
                var imgs = !string.IsNullOrEmpty(ev.CoverUrl)
                    ? new List<MediaImage> { new() { Url = ev.CoverUrl, Width = 300, Height = 300 } }
                    : new List<MediaImage>();
                t = new Track
                {
                    Id = ev.TrackId,
                    VideoId = vid,
                    Name = ev.TrackName,
                    Artists = [new ArtistRef { Id = ev.ArtistId, Name = ev.ArtistName }],
                    Album = new AlbumRef { Id = ev.AlbumId, Name = ev.AlbumName, Images = imgs }
                };
            }
            var card = new CardItem { Kind = CardKind.Track, Id = t.Id, Title = t.Name, Subtitle = t.ArtistLine, Images = t.Album.Images, Track = t };
            recentCards.Add(UiFactory.CreateMediaCard(card, OpenCard, PlayCard));
        }
        if (recentCards.Count > 0)
        {
            localHost.Children.Add(UiFactory.CreateHorizontalShelf(
                "Recently played",
                recentCards.Count.ToString(),
                "Show all →",
                () => AppController.Current.Navigate(RouteKind.Stats),
                recentCards));
        }

        // Made for you (Personalized Smart Mixes + Create a Blend card)
        var smartShelfHost = new StackPanel();
        var madeCards = new List<UIElement>();
        var topPool = AppController.Current.LocalLibrary.LikedTracks.Concat(AppController.Current.LocalLibrary.LocalTracks).Take(25).ToList();
        if (topPool.Count > 0)
        {
            var mixCover = topPool.FirstOrDefault(t => t.Album.Images.Count > 0)?.Album.Images ?? [];
            madeCards.Add(UiFactory.CreateMediaCard(new CardItem
            {
                Kind = CardKind.Playlist,
                Id = "smart:best_of_year",
                Title = $"Best of {DateTime.Now.Year}",
                Subtitle = $"{topPool.Count} song{(topPool.Count == 1 ? "" : "s")}",
                Images = mixCover
            },
            _ => AppController.Current.Player.PlayContext(topPool, 0, new PlayContext { Kind = "playlist", Id = "smart:best_of_year", Name = $"Best of {DateTime.Now.Year}" }),
            _ => AppController.Current.Player.PlayContext(topPool, 0, new PlayContext { Kind = "playlist", Id = "smart:best_of_year", Name = $"Best of {DateTime.Now.Year}" })));
        }
        madeCards.Add(UiFactory.CreateSpecialCard(
            "Create a Blend",
            "A shared list with a friend",
            "plus",
            false,
            () => AppController.Current.Navigate(RouteKind.Blend)));
        smartShelfHost.Children.Add(UiFactory.CreateHorizontalShelf("Made for you", "REFRESHED DAILY", "Show all →", () => AppController.Current.Navigate(RouteKind.SmartLists), madeCards));
        localHost.Children.Add(smartShelfHost);

        _ = Task.Run(async () =>
        {
            var mixes = await AppController.Current.GetSmartMixesAsync();
            if (mixes.Count == 0) return;
            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                var cards = new List<UIElement>();
                foreach (var mix in mixes.Take(8))
                    cards.Add(SecondaryPages.CreateSmartMixCard(mix));
                cards.Add(UiFactory.CreateSpecialCard(
                    "Create a Blend",
                    "A shared list with a friend",
                    "plus",
                    false,
                    () => AppController.Current.Navigate(RouteKind.Blend)));
                smartShelfHost.Children.Clear();
                smartShelfHost.Children.Add(UiFactory.CreateHorizontalShelf(
                    "Made for you", "PERSONALIZED MIXES", "Show all →",
                    () => AppController.Current.Navigate(RouteKind.SmartLists), cards));
            });
        });

        // Your playlists
        var yourPlCards = new List<UIElement>();
        if (lkCount > 0 || plCount == 0)
        {
            yourPlCards.Add(UiFactory.CreateSpecialCard(
                "Liked Songs",
                $"{lkCount} song{(lkCount == 1 ? "" : "s")}",
                "playlist",
                false,
                () => AppController.Current.Navigate(RouteKind.Liked),
                lkCount > 0 ? () => AppController.Current.Player.PlayContext(AppController.Current.LocalLibrary.LikedTracks, 0, new PlayContext { Kind = "liked", Id = "liked", Name = "Liked Songs" }) : null));
        }
        foreach (var pl in AppController.Current.LocalLibrary.LocalPlaylists)
        {
            yourPlCards.Add(UiFactory.CreateMediaCard(new CardItem
            {
                Kind = CardKind.Playlist,
                Id = pl.Id,
                Title = pl.Name,
                Subtitle = $"{pl.Tracks.Count} song{(pl.Tracks.Count == 1 ? "" : "s")}",
                Images = pl.Images
            }, OpenCard, PlayCard));
        }
        if (yourPlCards.Count > 0)
        {
            localHost.Children.Add(UiFactory.CreateHorizontalShelf(
                "Your playlists",
                plCount.ToString(),
                "Show all →",
                () => AppController.Current.Navigate(RouteKind.Library),
                yourPlCards));
        }
        root.Children.Add(localHost);

        // 5. Horizontal Catalog Shelves from YouTube Music / Spotify / MusicBrainz
        var shelvesHost = new StackPanel { Margin = new Thickness(0, 6, 0, 0), ClipToBounds = false };
        shelvesHost.Children.Add(ShimmerSurface.CreateSkeletonCards(5));
        root.Children.Add(shelvesHost);

        var custFooter = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
        var customizeBtn = new Button
        {
            Style = (Style)Application.Current.Resources["PillSecondaryButton"],
            Height = 32,
            Padding = new Thickness(14, 0, 14, 0),
            Content = "Customize Home"
        };
        customizeBtn.Click += (_, _) => ShowCustomizeHomeDialog(discoveredShelfNames);
        custFooter.Children.Add(customizeBtn);
        root.Children.Add(custFooter);

        long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        if (nowUnix - AppSettings.Current.SupportCardHiddenAt >= 30L * 86400L)
        {
            Border? supportCard = null;
            var supInner = new DockPanel();
            var supActions = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
            DockPanel.SetDock(supActions, Dock.Right);
            var starBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 30, Padding = new Thickness(12, 0, 12, 0), Margin = new Thickness(0, 0, 8, 0), Content = "View on GitHub" };
            starBtn.Click += (_, _) => System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("https://github.com/soupashh-ship-it/OmniTune-Windows") { UseShellExecute = true });
            var snoozeBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 30, Padding = new Thickness(10, 0, 10, 0), Content = "Remind me later" };
            snoozeBtn.Click += (_, _) =>
            {
                AppSettings.Current.SupportCardHiddenAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                AppSettings.Current.MarkDirty();
                if (supportCard != null) Motion.SlideFadeOut(supportCard, 0, 8, 1.0, 160.0, MotionEase.Accelerate);
            };
            supActions.Children.Add(starBtn);
            supActions.Children.Add(snoozeBtn);
            supInner.Children.Add(supActions);

            var supText = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            supText.Children.Add(new TextBlock { Text = "Enjoying OmniTune?", FontWeight = FontWeights.SemiBold, FontSize = 14 }.Font("FontDisplay").Fg("FgPrimary"));
            supText.Children.Add(new TextBlock { Text = "Open-source Hi-Fi desktop player. Star the repository or send feedback anytime.", FontSize = 12, Margin = new Thickness(0, 2, 0, 0) }.Fg("FgSecondary"));
            supInner.Children.Add(supText);

            supportCard = new Border
            {
                Margin = new Thickness(0, 18, 0, 0),
                Padding = new Thickness(18, 14, 18, 14),
                BorderThickness = new Thickness(1),
                Child = supInner
            }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusCard");
            root.Children.Add(supportCard);
        }

        _ = LoadHomeShelvesAsync(shelvesHost, discoveredShelfNames, heroTrack == null ? (heroTitleTxt, heroSubTxt, heroArt, c => featuredCard = c) : null);
        return new ScrollViewer
        {
            Content = root,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            PanningMode = PanningMode.VerticalOnly
        }.EnableSmoothScroll();
    }

    private static async Task LoadHomeShelvesAsync(
        StackPanel host,
        List<string> discoveredShelfNames,
        (TextBlock Title, TextBlock Sub, Border Art, Action<CardItem> SetFeatured)? emptyHero)
    {
        List<Shelf> shelves;
        if (AppController.Current.IsSpotifyLoggedIn)
        {
            var spHomeTask = AppController.Current.SpotifyApi.GetHomeAsync();
            var wnTask = AppController.Current.SpotifyApi.GetWhatsNewReleasesAsync();
            await Task.WhenAll(spHomeTask, wnTask);
            shelves = spHomeTask.Result;
            if (wnTask.Result.Count > 0)
            {
                shelves.Insert(0, new Shelf
                {
                    Id = "spotify_whats_new",
                    Title = "New releases · Followed artists",
                    Label = "WHAT'S NEW",
                    Items = wnTask.Result.Select(a => new CardItem
                    {
                        Kind = CardKind.Album,
                        Id = a.Id,
                        Title = a.Name,
                        Subtitle = $"{a.ArtistLine} · {a.FirstReleaseDate}".Trim(' ', '·'),
                        Images = a.Images
                    }).ToList()
                });
            }
            if (shelves.Count == 0)
                shelves = await AppController.Current.YtMusic.GetHomeShelvesAsync();
        }
        else
        {
            shelves = AppSettings.Current.OpenCatalog == "musicbrainz"
                ? await AppController.Current.MusicBrainz.GetOpenCatalogHomeAsync()
                : await AppController.Current.YtMusic.GetHomeShelvesAsync();
        }

        if (!AppController.Current.IsSpotifyLoggedIn && AppSettings.Current.OpenCatalog != "musicbrainz")
        {
            var topArtist = AppController.Current.Analytics.Events
                .Where(e => e.ArtistId.StartsWith("ytm:artist:", StringComparison.OrdinalIgnoreCase) || e.ArtistId.StartsWith("UC", StringComparison.OrdinalIgnoreCase))
                .GroupBy(e => e.ArtistId)
                .OrderByDescending(g => g.Sum(x => x.PlayedMs))
                .FirstOrDefault()?.Key;
            if (!string.IsNullOrEmpty(topArtist))
            {
                var simData = await AppController.Current.YtMusic.GetArtistAsync(topArtist);
                if (simData != null && simData.Similar.Count > 0)
                {
                    var fyShelf = new Shelf
                    {
                        Id = "for_you_similar",
                        Title = "Made for you",
                        Label = $"FANS OF {simData.Artist.Name.ToUpperInvariant()} ALSO LIKE"
                    };
                    foreach (var sim in simData.Similar.Take(20))
                        fyShelf.Items.Add(new CardItem { Kind = CardKind.Artist, Id = sim.Id, Title = sim.Name, Subtitle = "Similar artist", Images = sim.Images });
                    if (shelves.All(x => !x.Title.Equals(fyShelf.Title, StringComparison.OrdinalIgnoreCase)))
                        shelves.Insert(0, fyShelf);
                }
            }
        }

        await Application.Current.Dispatcher.InvokeAsync(() =>
        {
            host.Children.Clear();
            discoveredShelfNames.Clear();
            foreach (var sh in shelves) discoveredShelfNames.Add(sh.Title);

            var layout = AppController.Current.HomeLayout;
            if (shelves.Count == 0)
            {
                host.Children.Add(new TextBlock
                {
                    Text = "Search for any artist, song, or album, or drop local audio files here.",
                    Foreground = (Brush)Application.Current.Resources["FgSecondary"],
                    FontSize = 14
                });
                return;
            }

            if (emptyHero.HasValue && shelves[0].Items.Count > 0)
            {
                var first = shelves[0].Items[0];
                emptyHero.Value.SetFeatured(first);
                emptyHero.Value.Title.Text = first.Title;
                emptyHero.Value.Sub.Text = string.IsNullOrEmpty(first.Subtitle) ? "Featured pick · Click to open" : first.Subtitle;
                emptyHero.Value.Art.Child = UiFactory.LoadArt(first.Images, 250);
            }

            if (AppSettings.Current.ArtistEvents)
            {
                var upcomingReleases = AppController.Current.ArtistEvents.UpcomingReleases();
                if (upcomingReleases.Count > 0)
                {
                    var upCards = upcomingReleases.Select(r => (UIElement)UiFactory.CreateMediaCard(new CardItem
                    {
                        Kind = CardKind.Album,
                        Id = r.Id,
                        Title = r.Title,
                        Subtitle = $"{r.ArtistName} · {r.ReleaseDate}".Trim(' ', '·'),
                        Images = r.Images
                    }, OpenCard, PlayCard)).ToList();
                    host.Children.Add(UiFactory.CreateHorizontalShelf("Upcoming Releases", "PRE-SAVE & ALERTS", null, null, upCards));
                }

                var nearbyConcerts = AppController.Current.ArtistEvents.NearbyConcerts();
                if (nearbyConcerts.Count > 0)
                {
                    var cities = ArtistEventsService.ParseCities(AppSettings.Current.ConcertCities);
                    var cWrap = new StackPanel { Margin = new Thickness(0, 0, 0, 26) };
                    cWrap.Children.Add(UiFactory.SectionTitle(I18n.Tr("Concerts Near You")));
                    var rowsHost = new StackPanel { Margin = new Thickness(0, 10, 0, 0) };
                    foreach (var c in nearbyConcerts.Take(6))
                        rowsHost.Children.Add(RadioAndConcertsPages.CreateConcertRow(c, cities));
                    cWrap.Children.Add(rowsHost);
                    host.Children.Add(cWrap);
                }
            }

            var orderedShelves = shelves
                .Where(s => !layout.HiddenShelves.Contains(s.Title, StringComparer.OrdinalIgnoreCase))
                .OrderBy(s =>
                {
                    int idx = layout.ShelfOrder.FindIndex(t => t.Equals(s.Title, StringComparison.OrdinalIgnoreCase));
                    return idx >= 0 ? idx : int.MaxValue;
                })
                .ToList();

            foreach (var shelf in orderedShelves)
            {
                var cards = shelf.Items
                    .Take(32)
                    .Select(item => (UIElement)UiFactory.CreateMediaCard(item, OpenCard, PlayCard))
                    .ToList();
                var meta = !string.IsNullOrWhiteSpace(shelf.Label) ? shelf.Label : shelf.Items.Count.ToString();
                host.Children.Add(UiFactory.CreateHorizontalShelf(
                    shelf.Title,
                    meta,
                    null,
                    null,
                    cards));
            }
        });
    }

    public static void OpenCard(CardItem c)
    {
        switch (c.Kind)
        {
            case CardKind.Track when c.Track != null: AppController.Current.Player.PlaySingle(c.Track); break;
            case CardKind.Album: AppController.Current.Navigate(RouteKind.Album, c.Id, c.Title); break;
            case CardKind.Artist: AppController.Current.Navigate(RouteKind.Artist, c.Id, c.Title); break;
            case CardKind.Playlist: AppController.Current.Navigate(RouteKind.Playlist, c.Id, c.Title); break;
        }
    }

    public static async void PlayCard(CardItem c)
    {
        if (c.Kind == CardKind.Track && c.Track != null)
        {
            AppController.Current.Player.PlaySingle(c.Track);
            return;
        }
        if (c.Kind == CardKind.Album)
        {
            AppController.Current.Toast($"Loading {c.Title}...");
            var alb = c.Id.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn
                ? await AppController.Current.SpotifyApi.GetAlbumAsync(c.Id)
                : (c.Id.StartsWith("ytm:", StringComparison.OrdinalIgnoreCase) || c.Id.StartsWith("MPRE", StringComparison.OrdinalIgnoreCase))
                    ? await AppController.Current.YtMusic.GetAlbumAsync(c.Id)
                    : (await AppController.Current.MusicBrainz.GetAlbumAsync(c.Id) ?? await AppController.Current.YtMusic.GetAlbumAsync(c.Id));
            if (alb != null && alb.Tracks.Count > 0)
                AppController.Current.Player.PlayContext(alb.Tracks, 0, new PlayContext { Kind = "album", Id = alb.Id, Name = alb.Name });
            else
                AppController.Current.Toast($"No playable tracks found in {c.Title}");
            return;
        }
        if (c.Kind == CardKind.Playlist)
        {
            AppController.Current.Toast($"Loading {c.Title}...");
            if (c.Id.StartsWith("local:", StringComparison.OrdinalIgnoreCase))
            {
                var lp = AppController.Current.LocalLibrary.LocalPlaylists.FirstOrDefault(p => p.Id == c.Id);
                if (lp != null && lp.Tracks.Count > 0)
                    AppController.Current.Player.PlayContext(lp.Tracks, 0, new PlayContext { Kind = "playlist", Id = lp.Id, Name = lp.Name });
                return;
            }
            if (c.Id == SpotifyApiClient.LikedSongsUri || c.Id.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase))
            {
                var tracks = c.Id == SpotifyApiClient.LikedSongsUri
                    ? await AppController.Current.SpotifyApi.GetLikedSongsAsync()
                    : await AppController.Current.SpotifyApi.GetPlaylistTracksAsync(c.Id);
                if (tracks.Count > 0)
                    AppController.Current.Player.PlayContext(tracks, 0, new PlayContext { Kind = "playlist", Id = c.Id, Name = c.Title });
                return;
            }
            var pl = await AppController.Current.YtMusic.GetPlaylistAsync(c.Id);
            if (pl != null && pl.Tracks.Count > 0)
                AppController.Current.Player.PlayContext(pl.Tracks, 0, new PlayContext { Kind = "playlist", Id = pl.Id, Name = pl.Name });
            else
                AppController.Current.Toast($"No playable tracks found in {c.Title}");
            return;
        }
        if (c.Kind == CardKind.Artist)
        {
            AppController.Current.Toast($"Loading {c.Title}...");
            var artistData = c.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn
                ? await AppController.Current.SpotifyApi.GetArtistAsync(c.Id)
                : await AppController.Current.YtMusic.GetArtistAsync(c.Id);
            if (artistData != null && artistData.TopTracks.Count > 0)
                AppController.Current.Player.PlayContext(artistData.TopTracks, 0, new PlayContext { Kind = "artist", Id = artistData.Artist.Id, Name = artistData.Artist.Name });
            else
                AppController.Current.Toast($"No top tracks found for {c.Title}");
        }
    }

    public static UIElement BuildSearchPage(string initialQuery = "")
    {
        var root = new StackPanel { Margin = new Thickness(44, 28, 44, 48) };

        // 1. Giant Pill Search Bar (exact search.webp)
        var searchGrid = new Grid { Margin = new Thickness(0, 0, 0, 16) };
        var box = new TextBox
        {
            Style = (Style)Application.Current.Resources["SearchPillTextBox"],
            Text = initialQuery
        };
        searchGrid.Children.Add(box);
        searchGrid.Children.Add(new SvgIcon
        {
            IconName = "search",
            IconSize = 18,
            Width = 18,
            Height = 18,
            HorizontalAlignment = HorizontalAlignment.Left,
            Margin = new Thickness(16, 0, 0, 0),
            IsHitTestVisible = false
        });
        root.Children.Add(searchGrid);

        // 2. Filter Chips Row (All / Songs / Artists / Albums / Lyric Match)
        var chips = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 26) };
        string activeFilter = "all";
        var chipBtns = new List<(string Key, Button Btn)>();
        var resultsHost = new StackPanel();
        var activeContinuations = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        (string Query, List<Track> Songs, List<CardItem> Albums, List<CardItem> Artists, List<CardItem> Playlists, List<Profile> Users)? lastSearch = null;

        void RefreshChipStyles()
        {
            foreach (var (k, b) in chipBtns)
            {
                bool active = k == activeFilter;
                b.Background = active ? (Brush)Application.Current.Resources["FgPrimary"] : (Brush)Application.Current.Resources["BgRaised"];
                b.Foreground = active ? (Brush)Application.Current.Resources["FgInverse"] : (Brush)Application.Current.Resources["FgPrimary"];
            }
        }

        foreach (var (k, lbl) in new[] { ("all", "All"), ("songs", "Songs"), ("artists", "Artists"), ("albums", "Albums"), ("playlists", "Playlists"), ("users", "Users") })
        {
            var cb = new Button
            {
                Style = (Style)Application.Current.Resources["PillSecondaryButton"],
                Height = 32,
                Padding = new Thickness(16, 0, 16, 0),
                Margin = new Thickness(0, 0, 8, 0),
                Content = lbl
            };
            cb.Click += (_, _) => { activeFilter = k; RefreshChipStyles(); RenderSearchResults(); };
            chipBtns.Add((k, cb));
            chips.Children.Add(cb);
        }
        var lyricSearchBtn = new Button
        {
            Style = (Style)Application.Current.Resources["PillSecondaryButton"],
            Height = 32,
            Padding = new Thickness(16, 0, 16, 0),
            Content = "Find by Lyric Line"
        };
        chips.Children.Add(lyricSearchBtn);
        RefreshChipStyles();
        root.Children.Add(chips);
        root.Children.Add(resultsHost);

        void RenderBrowseEmptyState()
        {
            resultsHost.Children.Clear();
            var recents = AppController.Current.RecentSearches;
            if (recents.Count > 0)
            {
                var rHdrRow = new DockPanel { Margin = new Thickness(0, 4, 0, 12) };
                var clrBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = "Clear recent", HorizontalAlignment = HorizontalAlignment.Right };
                DockPanel.SetDock(clrBtn, Dock.Right);
                clrBtn.Click += (_, _) => { AppController.Current.ClearRecentSearches(); RenderBrowseEmptyState(); };
                rHdrRow.Children.Add(clrBtn);
                rHdrRow.Children.Add(UiFactory.SectionTitle("Recent searches"));
                resultsHost.Children.Add(rHdrRow);

                var rWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 22) };
                foreach (var rec in recents.Take(8))
                {
                    var entry = rec;
                    var chip = new Border
                    {
                        Background = (Brush)Application.Current.Resources["BgRaised"],
                        BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
                        BorderThickness = new Thickness(1),
                        CornerRadius = new CornerRadius(18),
                        Padding = new Thickness(14, 7, 10, 7),
                        Margin = new Thickness(0, 0, 10, 10),
                        Cursor = Cursors.Hand
                    };
                    var sp = new StackPanel { Orientation = Orientation.Horizontal };
                    sp.Children.Add(new TextBlock { Text = entry.Title, FontSize = 13, Foreground = (Brush)Application.Current.Resources["FgPrimary"], VerticalAlignment = VerticalAlignment.Center });
                    var rm = new TextBlock { Text = "  ×", FontSize = 14, Foreground = (Brush)Application.Current.Resources["FgTertiary"], VerticalAlignment = VerticalAlignment.Center };
                    rm.MouseLeftButtonUp += (_, ev) => { ev.Handled = true; AppController.Current.RemoveRecentSearch(entry); RenderBrowseEmptyState(); };
                    sp.Children.Add(rm);
                    chip.Child = sp;
                    chip.MouseLeftButtonUp += (_, _) => { box.Text = entry.Title; _ = RunSearch(entry.Title); };
                    rWrap.Children.Add(chip);
                }
                resultsHost.Children.Add(rWrap);
            }

            var moodHdr = UiFactory.SectionTitle("Moods & genres");
            moodHdr.Margin = new Thickness(0, 4, 0, 14);
            resultsHost.Children.Add(moodHdr);
            var moodWrap = new WrapPanel();
            resultsHost.Children.Add(moodWrap);
            _ = Task.Run(async () =>
            {
                var moods = await AppController.Current.YtMusic.GetMoodsAsync();
                await Application.Current.Dispatcher.InvokeAsync(() =>
                {
                    foreach (var m in moods)
                    {
                        var mood = m;
                        Color stripeCol = Colors.Gray;
                        try { stripeCol = (Color)ColorConverter.ConvertFromString(mood.AccentHex); } catch { }
                        var tile = new Border
                        {
                            Width = 196,
                            Height = 56,
                            Margin = new Thickness(0, 0, 12, 12),
                            Padding = new Thickness(14, 0, 12, 0),
                            Background = (Brush)Application.Current.Resources["BgRaised"],
                            BorderBrush = new SolidColorBrush(stripeCol),
                            BorderThickness = new Thickness(4, 0, 0, 0),
                            CornerRadius = new CornerRadius(4),
                            Cursor = Cursors.Hand
                        };
                        tile.Child = new TextBlock
                        {
                            Text = mood.Title,
                            FontWeight = FontWeights.SemiBold,
                            FontSize = 14,
                            Foreground = (Brush)Application.Current.Resources["FgPrimary"],
                            VerticalAlignment = VerticalAlignment.Center,
                            TextTrimming = TextTrimming.CharacterEllipsis
                        };
                        tile.MouseEnter += (_, _) => tile.Background = (Brush)Application.Current.Resources["OverlayHover"];
                        tile.MouseLeave += (_, _) => tile.Background = (Brush)Application.Current.Resources["BgRaised"];
                        tile.MouseLeftButtonUp += async (_, _) =>
                        {
                            resultsHost.Children.Clear();
                            resultsHost.Children.Add(UiFactory.SectionTitle(mood.Title));
                            var shelves = await AppController.Current.YtMusic.GetMoodShelvesAsync(mood.Params);
                            await Application.Current.Dispatcher.InvokeAsync(() =>
                            {
                                var backBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Content = "← All moods & genres", Margin = new Thickness(0, 8, 0, 16), HorizontalAlignment = HorizontalAlignment.Left };
                                backBtn.Click += (_, _) => RenderBrowseEmptyState();
                                resultsHost.Children.Add(backBtn);
                                foreach (var sh in shelves)
                                {
                                    var sHdr = UiFactory.SectionTitle(sh.Title);
                                    sHdr.Margin = new Thickness(0, 8, 0, 12);
                                    resultsHost.Children.Add(sHdr);
                                    var wrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 18) };
                                    foreach (var item in sh.Items)
                                        wrap.Children.Add(UiFactory.CreateMediaCard(item, OpenCard, PlayCard));
                                    resultsHost.Children.Add(wrap);
                                }
                            });
                        };
                        moodWrap.Children.Add(tile);
                    }
                });
            });
        }

        void RenderSearchResults()
        {
            if (!lastSearch.HasValue) return;
            var (q, songs, albums, artists, playlists, users) = lastSearch.Value;
            resultsHost.Children.Clear();

            if (songs.Count == 0 && albums.Count == 0 && artists.Count == 0 && playlists.Count == 0 && users.Count == 0)
            {
                resultsHost.Children.Add(new TextBlock
                {
                    Text = $"No results found for \"{q}\".",
                    Foreground = (Brush)Application.Current.Resources["FgSecondary"],
                    FontSize = 14
                });
                return;
            }

            if (activeFilter == "all" && (songs.Count > 0 || artists.Count > 0))
            {
                var topGrid = new Grid { Margin = new Thickness(0, 0, 0, 28) };
                topGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(360) });
                topGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(28) });
                topGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

                var leftCol = new StackPanel();
                var trHdr = UiFactory.SectionTitle("Top result");
                trHdr.Margin = new Thickness(0, 0, 0, 14);
                leftCol.Children.Add(trHdr);

                bool hasArtistTop = artists.Count > 0 && (songs.Count == 0 || artists[0].Title.Contains(q, StringComparison.OrdinalIgnoreCase));
                var topCard = new Border
                {
                    Background = (Brush)Application.Current.Resources["BgRaised"],
                    BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
                    BorderThickness = new Thickness(1),
                    CornerRadius = new CornerRadius(4),
                    Padding = new Thickness(24),
                    Height = 236,
                    Cursor = Cursors.Hand
                };
                var tcStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                tcStack.Children.Add(new Border
                {
                    Width = 96,
                    Height = 96,
                    CornerRadius = hasArtistTop ? new CornerRadius(48) : new CornerRadius(4),
                    HorizontalAlignment = HorizontalAlignment.Left,
                    ClipToBounds = true,
                    Child = UiFactory.LoadArt(hasArtistTop ? artists[0].Images : songs[0].Album.Images, 250)
                }.Bg("BgOverlay").ClipRounded(hasArtistTop));
                tcStack.Children.Add(new TextBlock
                {
                    Text = hasArtistTop ? artists[0].Title : songs[0].Name,
                    FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
                    FontSize = 30,
                    FontWeight = FontWeights.ExtraBold,
                    Foreground = (Brush)Application.Current.Resources["FgPrimary"],
                    TextTrimming = TextTrimming.CharacterEllipsis,
                    Margin = new Thickness(0, 16, 0, 8)
                });
                tcStack.Children.Add(new Border
                {
                    Background = (Brush)Application.Current.Resources["BgOverlay"],
                    BorderBrush = (Brush)Application.Current.Resources["HairDefault"],
                    BorderThickness = new Thickness(1),
                    CornerRadius = new CornerRadius(3),
                    Padding = new Thickness(8, 3, 8, 3),
                    HorizontalAlignment = HorizontalAlignment.Left,
                    Child = UiFactory.MonoLabel(hasArtistTop ? "ARTIST" : $"SONG · {songs[0].ArtistLine}")
                });
                topCard.Child = tcStack;
                topCard.MouseLeftButtonUp += (_, _) =>
                {
                    if (hasArtistTop) OpenCard(artists[0]);
                    else AppController.Current.Player.PlayContext(songs, 0, new PlayContext { Kind = "search", Id = q, Name = q });
                };
                leftCol.Children.Add(topCard);
                Grid.SetColumn(leftCol, 0);
                topGrid.Children.Add(leftCol);

                if (songs.Count > 0)
                {
                    var rightCol = new StackPanel();
                    var sHdr = UiFactory.SectionTitle("Songs");
                    sHdr.Margin = new Thickness(0, 0, 0, 14);
                    rightCol.Children.Add(sHdr);
                    var ctx = new PlayContext { Kind = "search", Id = q, Name = q };
                    for (int i = 0; i < Math.Min(4, songs.Count); i++)
                        rightCol.Children.Add(UiFactory.CreateTrackRow(songs[i], i, songs, ctx));
                    Grid.SetColumn(rightCol, 2);
                    topGrid.Children.Add(rightCol);
                }
                resultsHost.Children.Add(topGrid);
            }
            else if (activeFilter == "songs" && songs.Count > 0)
            {
                var sHdr = UiFactory.SectionTitle("Songs");
                sHdr.Margin = new Thickness(0, 0, 0, 14);
                resultsHost.Children.Add(sHdr);
                var ctx = new PlayContext { Kind = "search", Id = q, Name = q };
                resultsHost.Children.Add(RichTrackTable.Build(songs, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true }));
            }

            if ((activeFilter == "all" || activeFilter == "artists") && artists.Count > 0)
            {
                var aHdr = UiFactory.SectionTitle("Artists");
                aHdr.Margin = new Thickness(0, 0, 0, 14);
                resultsHost.Children.Add(aHdr);
                var wrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
                foreach (var a in (activeFilter == "artists" ? artists : artists.Take(8)))
                    wrap.Children.Add(UiFactory.CreateMediaCard(a, OpenCard, PlayCard));
                resultsHost.Children.Add(wrap);
            }

            if ((activeFilter == "all" || activeFilter == "albums") && albums.Count > 0)
            {
                var alHdr = UiFactory.SectionTitle("Albums");
                alHdr.Margin = new Thickness(0, 8, 0, 14);
                resultsHost.Children.Add(alHdr);
                var wrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
                foreach (var al in (activeFilter == "albums" ? albums : albums.Take(8)))
                    wrap.Children.Add(UiFactory.CreateMediaCard(al, OpenCard, PlayCard));
                resultsHost.Children.Add(wrap);
            }

            if ((activeFilter == "all" || activeFilter == "playlists") && playlists.Count > 0)
            {
                var plHdr = UiFactory.SectionTitle("Playlists");
                plHdr.Margin = new Thickness(0, 8, 0, 14);
                resultsHost.Children.Add(plHdr);
                var wrap = new WrapPanel();
                foreach (var pl in (activeFilter == "playlists" ? playlists : playlists.Take(8)))
                    wrap.Children.Add(UiFactory.CreateMediaCard(pl, OpenCard, PlayCard));
                resultsHost.Children.Add(wrap);
            }

            if ((activeFilter == "all" || activeFilter == "users") && users.Count > 0)
            {
                var uHdr = UiFactory.SectionTitle(I18n.Tr("Profiles"));
                uHdr.Margin = new Thickness(0, 14, 0, 12);
                resultsHost.Children.Add(uHdr);
                var uWrap = new WrapPanel();
                foreach (var usr in (activeFilter == "users" ? users : users.Take(8)))
                {
                    var u = usr;
                    string disp = string.IsNullOrEmpty(u.Name) ? u.Username : u.Name;
                    var uCard = UiFactory.CreateMediaCard(new CardItem
                    {
                        Kind = CardKind.Artist,
                        Id = u.Id,
                        Title = disp,
                        Subtitle = string.IsNullOrEmpty(u.Username) ? "Profile" : $"@{u.Username}",
                        Images = u.Images
                    }, _ => AppController.Current.Navigate(RouteKind.Profile, u.Id, disp), null);
                    uWrap.Children.Add(uCard);
                }
                resultsHost.Children.Add(uWrap);
            }

            if (activeFilter != "all" && activeContinuations.TryGetValue(activeFilter, out var contTok) && !string.IsNullOrEmpty(contTok))
            {
                var moreBtn = new Button
                {
                    Style = (Style)Application.Current.Resources["PillSecondaryButton"],
                    Content = "Load more results",
                    Margin = new Thickness(0, 18, 0, 0),
                    HorizontalAlignment = HorizontalAlignment.Left
                };
                moreBtn.Click += async (_, _) =>
                {
                    moreBtn.IsEnabled = false;
                    moreBtn.Content = "Loading...";
                    if (contTok.StartsWith("sp:", StringComparison.Ordinal) && int.TryParse(contTok[3..], out int spOffset))
                    {
                        var spPaged = await AppController.Current.SpotifyApi.SearchKindAsync(q, activeFilter, spOffset);
                        await Application.Current.Dispatcher.InvokeAsync(() =>
                        {
                            if (activeFilter == "songs") songs.AddRange(spPaged.Tracks.Where(s => songs.All(x => x.Id != s.Id)));
                            else if (activeFilter == "albums") albums.AddRange(spPaged.Albums.Select(a => new CardItem { Kind = CardKind.Album, Id = a.Id, Title = a.Name, Subtitle = $"{a.ArtistLine} · {a.FirstReleaseDate}".Trim(' ', '·'), Images = a.Images }).Where(c => albums.All(x => x.Id != c.Id)));
                            else if (activeFilter == "artists") artists.AddRange(spPaged.Artists.Select(ar => new CardItem { Kind = CardKind.Artist, Id = ar.Id, Title = ar.Name, Subtitle = "Artist", Images = ar.Images }).Where(c => artists.All(x => x.Id != c.Id)));
                            else if (activeFilter == "playlists") playlists.AddRange(spPaged.Playlists.Select(pl => new CardItem { Kind = CardKind.Playlist, Id = pl.Id, Title = pl.Name, Subtitle = pl.OwnerName, Images = pl.Images }).Where(c => playlists.All(x => x.Id != c.Id)));
                            activeContinuations[activeFilter] = spPaged.NextOffset > spOffset ? $"sp:{spPaged.NextOffset}" : null;
                            RenderSearchResults();
                        });
                        return;
                    }
                    var paged = await AppController.Current.YtMusic.SearchKindPagedAsync(q, activeFilter, contTok);
                    await Application.Current.Dispatcher.InvokeAsync(() =>
                    {
                        if (activeFilter == "songs") songs.AddRange(paged.Songs.Where(s => songs.All(x => x.Id != s.Id)));
                        else if (activeFilter == "albums") albums.AddRange(paged.Cards.Where(c => albums.All(x => x.Id != c.Id)));
                        else if (activeFilter == "artists") artists.AddRange(paged.Cards.Where(c => artists.All(x => x.Id != c.Id)));
                        else if (activeFilter == "playlists") playlists.AddRange(paged.Cards.Where(c => playlists.All(x => x.Id != c.Id)));
                        activeContinuations[activeFilter] = paged.Continuation;
                        RenderSearchResults();
                    });
                };
                resultsHost.Children.Add(moreBtn);
            }
        }

        async Task RunSearch(string q)
        {
            q = q.Trim();
            if (string.IsNullOrEmpty(q))
            {
                RenderBrowseEmptyState();
                return;
            }

            if (await AppController.Current.TryOpenLinkAsync(q)) return;

            var cleanedQ = TrackColumnsHelper.ExtractSearchFilters(q, out var bpmFilter, out var genreFilter);
            string searchTerm = string.IsNullOrWhiteSpace(cleanedQ) ? q : cleanedQ;

            resultsHost.Children.Clear();
            resultsHost.Children.Add(new TextBlock { Text = $"Searching \"{q}\"...", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });

            List<Track> songs;
            List<CardItem> albums, artists, playlists;
            var usersTask = AppController.Current.SpotifyApi.SearchUsersAsync(searchTerm, 0, 12);

            if (AppController.Current.IsSpotifyLoggedIn)
            {
                var sp = await AppController.Current.SpotifyApi.SearchAllAsync(searchTerm);
                songs = sp.Tracks;
                albums = sp.Albums.Select(a => new CardItem { Kind = CardKind.Album, Id = a.Id, Title = a.Name, Subtitle = $"{a.ArtistLine} · {a.FirstReleaseDate}".Trim(' ', '·'), Images = a.Images }).ToList();
                artists = sp.Artists.Select(ar => new CardItem { Kind = CardKind.Artist, Id = ar.Id, Title = ar.Name, Subtitle = "Artist", Images = ar.Images }).ToList();
                playlists = sp.Playlists.Select(pl => new CardItem { Kind = CardKind.Playlist, Id = pl.Id, Title = pl.Name, Subtitle = pl.OwnerName, Images = pl.Images }).ToList();
                activeContinuations["songs"] = songs.Count >= 15 ? "sp:15" : null;
                activeContinuations["albums"] = albums.Count >= 15 ? "sp:15" : null;
                activeContinuations["artists"] = artists.Count >= 15 ? "sp:15" : null;
                activeContinuations["playlists"] = playlists.Count >= 15 ? "sp:15" : null;
                if (songs.Count == 0 && albums.Count == 0 && artists.Count == 0 && playlists.Count == 0)
                {
                    var ytm = await AppController.Current.YtMusic.SearchAllWithContinuationsAsync(searchTerm);
                    (songs, albums, artists, playlists) = (ytm.Songs, ytm.Albums, ytm.Artists, ytm.Playlists);
                    foreach (var kv in ytm.Continuations) activeContinuations[kv.Key] = kv.Value;
                }
            }
            else
            {
                var ytm = await AppController.Current.YtMusic.SearchAllWithContinuationsAsync(searchTerm);
                (songs, albums, artists, playlists) = (ytm.Songs, ytm.Albums, ytm.Artists, ytm.Playlists);
                foreach (var kv in ytm.Continuations) activeContinuations[kv.Key] = kv.Value;
            }

            List<Profile> foundUsers = [];
            try { foundUsers = (await usersTask).Items; } catch { }

            AppController.Current.RecordRecentSearch(new RecentSearchEntry { Kind = "query", Title = q });

            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                var cf = AppController.Current.ContentFilter;
                songs = cf.ApplyFilterToList(songs);
                if (bpmFilter.HasValue)
                    songs = songs.Where(s => s.Bpm > 0 && s.Bpm >= bpmFilter.Value.Min && s.Bpm <= bpmFilter.Value.Max).ToList();
                if (!string.IsNullOrEmpty(genreFilter))
                    songs = songs.Where(s => s.Genres.Any(g => g.Contains(genreFilter, StringComparison.OrdinalIgnoreCase))).ToList();
                if (AppSettings.Current.AiFilter == "hide")
                {
                    artists = artists.Where(a => !cf.IsAiArtist(new ArtistRef { Id = a.Id, Name = a.Title })).ToList();
                    albums = albums.Where(a => !cf.IsAiArtist(new ArtistRef { Name = a.Subtitle })).ToList();
                }
                lastSearch = (q, songs, albums, artists, playlists, foundUsers);
                RenderSearchResults();
            });
        }

        var debounce = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(350) };
        debounce.Tick += (_, _) =>
        {
            debounce.Stop();
            if (!string.IsNullOrWhiteSpace(box.Text) && box.Text.Trim().Length >= 2)
                _ = RunSearch(box.Text);
        };
        box.TextChanged += (_, _) =>
        {
            debounce.Stop();
            if (!string.IsNullOrWhiteSpace(box.Text)) debounce.Start();
        };
        box.KeyDown += (_, e) => { if (e.Key == Key.Enter) { debounce.Stop(); _ = RunSearch(box.Text); } };
        lyricSearchBtn.Click += async (_, _) =>
        {
            if (string.IsNullOrWhiteSpace(box.Text)) return;
            resultsHost.Children.Clear();
            var hits = await AppController.Current.Lyrics.SearchByLyricLineAsync(box.Text);
            foreach (var (title, artist, snippet) in hits)
            {
                var b = new Border
                {
                    Padding = new Thickness(14),
                    Margin = new Thickness(0, 0, 0, 8),
                    Background = (Brush)Application.Current.Resources["BgRaised"],
                    CornerRadius = new CornerRadius(4),
                    Cursor = Cursors.Hand
                };
                var sp = new StackPanel();
                sp.Children.Add(new TextBlock { Text = $"{title} — {artist}", FontWeight = FontWeights.Bold, Foreground = (Brush)Application.Current.Resources["FgPrimary"] });
                sp.Children.Add(new TextBlock { Text = $"\"{snippet}\"", FontSize = 12, Foreground = (Brush)Application.Current.Resources["AccentBase"] });
                b.Child = sp;
                b.MouseLeftButtonUp += (_, _) => _ = RunSearch($"{artist} {title}");
                resultsHost.Children.Add(b);
            }
        };

        if (!string.IsNullOrEmpty(initialQuery)) _ = RunSearch(initialQuery);
        else RenderBrowseEmptyState();
        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static UIElement BuildLibraryPage()
    {
        var root = new StackPanel { Margin = new Thickness(44, 28, 44, 48) };

        var topRow = new DockPanel { Margin = new Thickness(0, 0, 0, 18) };
        topRow.Children.Add(new TextBlock
        {
            Text = "Library",
            FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
            FontSize = 40,
            FontWeight = FontWeights.ExtraBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        });

        var actions = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Center };
        var importBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Content = I18n.Tr("Import Playlist..."), Margin = new Thickness(0, 0, 8, 0) };
        importBtn.Click += (_, _) => TrackMetadataModals.ShowPlaylistTransferModal(Application.Current.MainWindow);
        var newBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 36, Content = "+ New playlist" };
        newBtn.Click += (_, _) =>
        {
            var pl = AppController.Current.LocalLibrary.CreateLocalPlaylist($"Playlist #{AppController.Current.LocalLibrary.LocalPlaylists.Count + 1}");
            AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
        };
        actions.Children.Add(importBtn);
        actions.Children.Add(newBtn);
        topRow.Children.Add(actions);
        root.Children.Add(topRow);

        // Interactive Underlined Tabs + Filter + Made For You (exact libgrid.webp)
        string activeTab = "playlists";
        var tabBar = new Border
        {
            BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
            BorderThickness = new Thickness(0, 0, 0, 1),
            Margin = new Thickness(0, 0, 0, 16)
        };
        var tabRow = new StackPanel { Orientation = Orientation.Horizontal };
        var contentHost = new StackPanel();
        var controlsBar = new DockPanel { Margin = new Thickness(0, 0, 0, 18) };
        var filterBox = new TextBox
        {
            Style = (Style)Application.Current.Resources["SearchPillTextBox"],
            Height = 36,
            Width = 260,
            FontSize = 13,
            Padding = new Thickness(16, 0, 16, 0),
            HorizontalAlignment = HorizontalAlignment.Left
        };
        var viewSortPanel = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Center };
        DockPanel.SetDock(viewSortPanel, Dock.Right);

        string GetViewMode() => AppSettings.Current.LibraryView.TryGetValue(activeTab, out var v) ? v : "grid";
        string GetSortMode() => AppSettings.Current.LibrarySort.TryGetValue(activeTab, out var st) ? st : "recent";

        var sortCombo = new ComboBox { Width = 140, Height = 32, Margin = new Thickness(0, 0, 10, 0) };
        foreach (var (sk, sl) in new[] { ("recent", "Sort: Recent"), ("az", "Sort: Name A–Z"), ("tracks", "Sort: Tracks") })
            sortCombo.Items.Add(new ComboBoxItem { Content = sl, Tag = sk });
        sortCombo.SelectedIndex = 0;

        var viewToggleBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Padding = new Thickness(14, 0, 14, 0), Content = GetViewMode() == "list" ? "List View" : "Grid View" };
        viewSortPanel.Children.Add(sortCombo);
        viewSortPanel.Children.Add(viewToggleBtn);
        controlsBar.Children.Add(viewSortPanel);
        controlsBar.Children.Add(filterBox);

        var tabButtons = new List<(string Key, Button Btn, Border Line)>();
        static string NaturalSortKey(string s) => System.Text.RegularExpressions.Regex.Replace(s ?? "", @"\d+", m => m.Value.PadLeft(10, '0'));

        void RenderCollectionItems(IEnumerable<(CardItem Card, Action<CardItem>? Click, Action<CardItem>? Play)> rawItems)
        {
            var sort = GetSortMode();
            var list = rawItems.ToList();
            list = sort switch
            {
                "az" => list.OrderBy(x => NaturalSortKey(x.Card.Title), StringComparer.OrdinalIgnoreCase).ToList(),
                "tracks" => list.OrderByDescending(x => x.Card.TrackCount >= 0 ? x.Card.TrackCount : (int.TryParse(System.Text.RegularExpressions.Regex.Match(x.Card.Subtitle, @"\d+").Value, out int n) ? n : 0))
                                .ThenBy(x => NaturalSortKey(x.Card.Title), StringComparer.OrdinalIgnoreCase)
                                .ToList(),
                _ => list.OrderByDescending(x => Math.Max(x.Card.RecentAt, AppController.Current.GetLibraryRecentUnix(x.Card.Id)))
                         .ToList()
            };

            if (GetViewMode() == "list")
            {
                var st = new StackPanel();
                foreach (var it in list)
                    st.Children.Add(UiFactory.CreateListRowCard(it.Card, it.Click, it.Play));
                contentHost.Children.Add(st);
            }
            else
            {
                var wrap = new WrapPanel();
                foreach (var it in list)
                    wrap.Children.Add(UiFactory.CreateMediaCard(it.Card, it.Click, it.Play));
                contentHost.Children.Add(wrap);
            }
        }

        void RenderLibTab()
        {
            viewToggleBtn.Content = GetViewMode() == "list" ? "List View" : "Grid View";
            string curSort = GetSortMode();
            sortCombo.SelectedIndex = curSort == "az" ? 1 : curSort == "tracks" ? 2 : 0;
            foreach (var (k, b, ln) in tabButtons)
            {
                bool on = k == activeTab;
                b.Foreground = on ? (Brush)Application.Current.Resources["FgPrimary"] : (Brush)Application.Current.Resources["FgSecondary"];
                ln.BorderThickness = new Thickness(0, 0, 0, on ? 2 : 0);
            }
            contentHost.Children.Clear();
            var q = filterBox.Text.Trim();

            if (activeTab == "playlists")
            {
                if (string.IsNullOrEmpty(q))
                {
                    var mixesDock = new DockPanel { Margin = new Thickness(0, 0, 0, 12) };
                    var allMixesBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Content = I18n.Tr("All Smart Mixes →"), Height = 26 };
                    DockPanel.SetDock(allMixesBtn, Dock.Right);
                    allMixesBtn.Click += (_, _) => AppController.Current.Navigate(RouteKind.SmartLists, "", "Made for you");
                    mixesDock.Children.Add(allMixesBtn);
                    mixesDock.Children.Add(UiFactory.SectionTitle(I18n.Tr("Made for you")));
                    contentHost.Children.Add(mixesDock);

                    var mRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
                    foreach (var mix in ExtraFeatures.BuildMadeForYouMixes())
                    {
                        mRow.Children.Add(UiFactory.CreateMediaCard(new CardItem
                        {
                            Kind = CardKind.Playlist,
                            Id = mix.Id,
                            Title = mix.Title,
                            Subtitle = mix.Subtitle,
                            Images = mix.Tracks.FirstOrDefault()?.Album.Images ?? []
                        }, _ => AppController.Current.Player.PlayContext(mix.Tracks, 0, new PlayContext { Kind = "smart", Id = mix.Id, Name = mix.Title }),
                        _ => AppController.Current.Player.PlayContext(mix.Tracks, 0, new PlayContext { Kind = "smart", Id = mix.Id, Name = mix.Title })));
                    }
                    contentHost.Children.Add(mRow);

                    _ = Task.Run(async () =>
                    {
                        var smartMixes = await AppController.Current.GetSmartMixesAsync();
                        if (smartMixes.Count == 0) return;
                        await Application.Current.Dispatcher.InvokeAsync(() =>
                        {
                            mRow.Children.Clear();
                            foreach (var sm in smartMixes)
                                mRow.Children.Add(SecondaryPages.CreateSmartMixCard(sm));
                        });
                    });

                    var rulesDock = new DockPanel { Margin = new Thickness(0, 4, 0, 10) };
                    var openRulesBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Content = I18n.Tr("Open Rule Builder →"), Height = 26 };
                    DockPanel.SetDock(openRulesBtn, Dock.Right);
                    openRulesBtn.Click += (_, _) => AppController.Current.Navigate(RouteKind.RuleLists, "", "Rule Playlists");
                    rulesDock.Children.Add(openRulesBtn);
                    rulesDock.Children.Add(UiFactory.SectionTitle(I18n.Tr("Rule Playlists")));
                    contentHost.Children.Add(rulesDock);

                    var rRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 20) };
                    foreach (var rl in AppController.Current.RuleLists.Lists)
                    {
                        var ruleList = rl;
                        var card = new Border
                        {
                            Width = 220,
                            Padding = new Thickness(12, 10, 12, 10),
                            Margin = new Thickness(0, 0, 10, 10),
                            BorderThickness = new Thickness(1),
                            Cursor = Cursors.Hand
                        }.Bg("BgRaised").Border("HairSubtle").Radius("RadiusSurface");
                        var sp = new StackPanel();
                        sp.Children.Add(new TextBlock { Text = ruleList.Name, FontSize = 13.5, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
                        sp.Children.Add(UiFactory.MonoLabel($"SORT: {ruleList.SortBy.ToUpperInvariant()}"));
                        card.Child = sp;
                        card.MouseLeftButtonUp += (_, _) => AppController.Current.Navigate(RouteKind.SmartLists, $"rule:{ruleList.Id}", ruleList.Name);
                        rRow.Children.Add(card);
                    }
                    contentHost.Children.Add(rRow);
                }

                var cards = new List<(CardItem Card, Action<CardItem>? Click, Action<CardItem>? Play)>();
                if (AppController.Current.IsSpotifyLoggedIn && AppController.Current.SpotifySession.Library.Loaded)
                {
                    var snap = AppController.Current.SpotifySession.Library;
                    if (string.IsNullOrEmpty(q) || "Liked Songs".Contains(q, StringComparison.OrdinalIgnoreCase))
                    {
                        cards.Add((new CardItem
                        {
                            Kind = CardKind.Playlist,
                            Id = SpotifyApiClient.LikedSongsUri,
                            Title = "Liked Songs · Spotify",
                            Subtitle = snap.LikedIds.Count > 0 ? $"{snap.LikedIds.Count} songs · Spotify" : "Spotify saved tracks"
                        }, _ => AppController.Current.Navigate(RouteKind.Playlist, SpotifyApiClient.LikedSongsUri, "Liked Songs"),
                        c => PlayCard(c)));
                    }
                    if (string.IsNullOrEmpty(q) && !snap.PlaylistTree.IsEmpty)
                    {
                        var treeRows = SpotifyPlaylistTreeBuilder.BuildTreeRows(
                            snap.Playlists, snap.PlaylistTree, fid => AppSettings.Current.ExpandedFolders.Contains(fid));
                        var treePanel = new StackPanel { Margin = new Thickness(0, 0, 0, 18) };
                        foreach (var r in treeRows)
                        {
                            if (r.IsFolder)
                            {
                                var folder = snap.PlaylistTree.Folders[r.Index];
                                bool exp = AppSettings.Current.ExpandedFolders.Contains(folder.Id);
                                var fBtn = new Button
                                {
                                    Style = (Style)Application.Current.Resources["GhostButton"],
                                    HorizontalAlignment = HorizontalAlignment.Stretch,
                                    HorizontalContentAlignment = HorizontalAlignment.Left,
                                    Height = 36,
                                    Margin = new Thickness(r.Depth * 18, 2, 0, 2),
                                    Padding = new Thickness(10, 0, 10, 0),
                                    Content = $"{(exp ? "▾" : "▸")}  {folder.Name}  ({folder.PlaylistCount})",
                                    FontWeight = FontWeights.SemiBold
                                };
                                fBtn.Click += (_, _) =>
                                {
                                    if (AppSettings.Current.ExpandedFolders.Contains(folder.Id)) AppSettings.Current.ExpandedFolders.Remove(folder.Id);
                                    else AppSettings.Current.ExpandedFolders.Add(folder.Id);
                                    AppSettings.Current.MarkDirty();
                                    RenderLibTab();
                                };
                                treePanel.Children.Add(fBtn);
                            }
                            else
                            {
                                var sp = snap.Playlists[r.Index];
                                var card = new CardItem
                                {
                                    Kind = CardKind.Playlist,
                                    Id = sp.Id,
                                    Title = sp.Name,
                                    Subtitle = $"{sp.TotalTracks} songs · {sp.OwnerName}",
                                    Images = sp.Images
                                };
                                var rowEl = UiFactory.CreateListRowCard(card, _ => AppController.Current.Navigate(RouteKind.Playlist, sp.Id, sp.Name), c => PlayCard(c));
                                rowEl.Margin = new Thickness(r.Depth * 18, 0, 0, 4);
                                treePanel.Children.Add(rowEl);
                            }
                        }
                        if (treePanel.Children.Count > 0)
                        {
                            var fHdr = UiFactory.SectionTitle("Spotify Playlists & Folders");
                            fHdr.Margin = new Thickness(0, 0, 0, 10);
                            contentHost.Children.Add(fHdr);
                            contentHost.Children.Add(treePanel);
                        }
                    }
                    else
                    {
                        foreach (var sp in snap.Playlists.Where(p => string.IsNullOrEmpty(q) || p.Name.Contains(q, StringComparison.OrdinalIgnoreCase) || p.OwnerName.Contains(q, StringComparison.OrdinalIgnoreCase)))
                        {
                            cards.Add((new CardItem
                            {
                                Kind = CardKind.Playlist,
                                Id = sp.Id,
                                Title = sp.Name,
                                Subtitle = $"{sp.TotalTracks} songs · {sp.OwnerName}",
                                TrackCount = sp.TotalTracks,
                                Images = sp.Images
                            }, _ => AppController.Current.Navigate(RouteKind.Playlist, sp.Id, sp.Name),
                            c => PlayCard(c)));
                        }
                    }
                }
                if (string.IsNullOrEmpty(q) || "Liked Songs".Contains(q, StringComparison.OrdinalIgnoreCase))
                {
                    cards.Add((new CardItem
                    {
                        Kind = CardKind.Playlist,
                        Id = "liked",
                        Title = "Liked Songs · Local",
                        TrackCount = AppController.Current.LocalLibrary.LikedTracks.Count,
                        Subtitle = $"{AppController.Current.LocalLibrary.LikedTracks.Count} songs"
                    }, _ => AppController.Current.Navigate(RouteKind.Liked),
                    _ => AppController.Current.Player.PlayContext(AppController.Current.LocalLibrary.LikedTracks, 0, new PlayContext { Kind = "liked", Id = "liked", Name = "Liked Songs" })));
                }
                foreach (var pl in AppController.Current.LocalLibrary.LocalPlaylists.Where(p => string.IsNullOrEmpty(q) || p.Name.Contains(q, StringComparison.OrdinalIgnoreCase)))
                {
                    cards.Add((new CardItem
                    {
                        Kind = CardKind.Playlist,
                        Id = pl.Id,
                        Title = pl.Name,
                        TrackCount = pl.TotalTracks,
                        Subtitle = $"{pl.TotalTracks} songs · Local",
                        Images = pl.Images
                    }, _ => AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name),
                    _ => AppController.Current.Player.PlayContext(pl.Tracks, 0, new PlayContext { Kind = "playlist", Id = pl.Id, Name = pl.Name })));
                }
                RenderCollectionItems(cards);
            }
            else if (activeTab == "albums")
            {
                var pool = AppController.Current.LocalLibrary.LikedTracks.Concat(AppController.Current.LocalLibrary.LocalTracks);
                var grouped = pool.Where(t => !string.IsNullOrWhiteSpace(t.Album.Name))
                    .GroupBy(t => t.Album.Name, StringComparer.OrdinalIgnoreCase)
                    .Where(g => string.IsNullOrEmpty(q) || g.Key.Contains(q, StringComparison.OrdinalIgnoreCase))
                    .Select(g =>
                    {
                        var tracks = g.ToList();
                        var albId = string.IsNullOrEmpty(tracks[0].Album.Id) ? $"local-album:{g.Key}" : tracks[0].Album.Id;
                        return (
                            new CardItem { Kind = CardKind.Album, Id = albId, Title = g.Key, TrackCount = tracks.Count, Subtitle = $"{tracks[0].ArtistLine} · {tracks.Count} tracks", Images = tracks[0].Album.Images },
                            (Action<CardItem>?)(c =>
                            {
                                if (c.Id.StartsWith("local-album:", StringComparison.Ordinal))
                                    AppController.Current.Player.PlayContext(tracks, 0, new PlayContext { Kind = "album", Id = c.Id, Name = g.Key });
                                else OpenCard(c);
                            }),
                            (Action<CardItem>?)(_ => AppController.Current.Player.PlayContext(tracks, 0, new PlayContext { Kind = "album", Id = albId, Name = g.Key }))
                        );
                    }).ToList();
                if (AppController.Current.IsSpotifyLoggedIn && AppController.Current.SpotifySession.Library.Loaded)
                {
                    foreach (var a in AppController.Current.SpotifySession.Library.Albums
                        .Where(a => string.IsNullOrEmpty(q) || a.Name.Contains(q, StringComparison.OrdinalIgnoreCase) || a.ArtistLine.Contains(q, StringComparison.OrdinalIgnoreCase)))
                    {
                        if (grouped.Any(x => string.Equals(x.Item1.Id, a.Id, StringComparison.OrdinalIgnoreCase))) continue;
                        grouped.Add((
                            new CardItem { Kind = CardKind.Album, Id = a.Id, Title = a.Name, Subtitle = $"{a.ArtistLine} · {a.FirstReleaseDate}".Trim(' ', '·'), Images = a.Images },
                            OpenCard,
                            PlayCard));
                    }
                }
                if (grouped.Count == 0)
                    contentHost.Children.Add(new TextBlock { Text = "Save songs, scan Local Files, or connect Spotify to browse saved albums.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                else RenderCollectionItems(grouped);
            }
            else if (activeTab == "artists")
            {
                var pool = AppController.Current.LocalLibrary.LikedTracks.Concat(AppController.Current.LocalLibrary.LocalTracks);
                var grouped = pool.Where(t => !string.IsNullOrWhiteSpace(t.ArtistLine))
                    .GroupBy(t => t.ArtistLine, StringComparer.OrdinalIgnoreCase)
                    .Where(g => string.IsNullOrEmpty(q) || g.Key.Contains(q, StringComparison.OrdinalIgnoreCase))
                    .Select(g =>
                    {
                        var tracks = g.ToList();
                        var artId = tracks[0].Artists.FirstOrDefault()?.Id ?? "";
                        return (
                            new CardItem { Kind = CardKind.Artist, Id = string.IsNullOrEmpty(artId) ? g.Key : artId, Title = g.Key, TrackCount = tracks.Count, Subtitle = $"{tracks.Count} saved track(s)", Images = tracks[0].Album.Images },
                            (Action<CardItem>?)(c =>
                            {
                                if (!string.IsNullOrEmpty(artId)) OpenCard(c);
                                else AppController.Current.Navigate(RouteKind.Search, g.Key, g.Key);
                            }),
                            (Action<CardItem>?)(_ => AppController.Current.Player.PlayContext(tracks, 0, new PlayContext { Kind = "artist", Id = g.Key, Name = g.Key }))
                        );
                    }).ToList();
                if (AppController.Current.IsSpotifyLoggedIn && AppController.Current.SpotifySession.Library.Loaded)
                {
                    foreach (var ar in AppController.Current.SpotifySession.Library.Artists
                        .Where(ar => string.IsNullOrEmpty(q) || ar.Name.Contains(q, StringComparison.OrdinalIgnoreCase)))
                    {
                        if (grouped.Any(x => string.Equals(x.Item1.Id, ar.Id, StringComparison.OrdinalIgnoreCase))) continue;
                        grouped.Add((
                            new CardItem { Kind = CardKind.Artist, Id = ar.Id, Title = ar.Name, Subtitle = "Following · Spotify", Images = ar.Images },
                            OpenCard,
                            PlayCard));
                    }
                }
                if (grouped.Count == 0)
                    contentHost.Children.Add(new TextBlock { Text = "Save songs, scan Local Files, or connect Spotify to browse artists.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                else RenderCollectionItems(grouped);
            }
            else if (activeTab == "history")
            {
                var recent = AppController.Current.Analytics.Events
                    .Where(e => string.IsNullOrEmpty(q) || e.TrackName.Contains(q, StringComparison.OrdinalIgnoreCase) || e.ArtistName.Contains(q, StringComparison.OrdinalIgnoreCase))
                    .OrderByDescending(e => e.StartedAtUnix).Take(40).ToList();
                if (recent.Count == 0)
                    contentHost.Children.Add(new TextBlock { Text = "No listening history recorded yet.", Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                foreach (var ev in recent)
                    contentHost.Children.Add(new TextBlock { Text = $"{ev.TrackName} — {ev.ArtistName}", FontSize = 13.5, Foreground = (Brush)Application.Current.Resources["FgPrimary"], Margin = new Thickness(0, 5, 0, 5) });
            }
        }

        viewToggleBtn.Click += (_, _) =>
        {
            AppSettings.Current.LibraryView[activeTab] = GetViewMode() == "list" ? "grid" : "list";
            AppSettings.Current.MarkDirty();
            RenderLibTab();
        };
        sortCombo.SelectionChanged += (_, _) =>
        {
            if (sortCombo.SelectedItem is ComboBoxItem ci && ci.Tag is string sk)
            {
                AppSettings.Current.LibrarySort[activeTab] = sk;
                AppSettings.Current.MarkDirty();
                RenderLibTab();
            }
        };

        foreach (var (k, lbl) in new[] { ("playlists", "Playlists"), ("albums", "Albums"), ("artists", "Artists"), ("history", "History") })
        {
            var ln = new Border { BorderBrush = (Brush)Application.Current.Resources["AccentBase"], Margin = new Thickness(0, 0, 24, 0) };
            var tb = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 32, Padding = new Thickness(2, 0, 2, 8), Content = lbl, FontWeight = FontWeights.SemiBold };
            tb.Click += (_, _) => { activeTab = k; RenderLibTab(); };
            ln.Child = tb;
            tabButtons.Add((k, tb, ln));
            tabRow.Children.Add(ln);
        }
        tabBar.Child = tabRow;
        root.Children.Add(tabBar);
        filterBox.TextChanged += (_, _) => RenderLibTab();
        root.Children.Add(controlsBar);
        root.Children.Add(contentHost);
        RenderLibTab();

        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    public static UIElement BuildCollectionPage(AppRoute route)
    {
        var pageHost = new Grid();
        var root = new StackPanel { Margin = new Thickness(44, 32, 44, 48) };
        var sv = new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
        pageHost.Children.Add(sv);
        var tracksHost = new StackPanel();

        if (route.Kind == RouteKind.Liked)
        {
            var tracks = AppController.Current.LocalLibrary.LikedTracks;
            var ctx = new PlayContext { Kind = "liked", Id = "liked", Name = "Liked Songs" };
            bool enhOn = AppController.Current.IsEnhanced("liked");
            bool syncOn = AppController.Current.IsCollectionSynced("liked");
            root.Children.Add(UiFactory.BuildCollapsingHeader("COLLECTION", "Liked Songs", $"{tracks.Count} tracks",
                tracks.FirstOrDefault()?.Album.Images,
                () => AppController.Current.Player.PlayContext(tracks, -1, ctx),
                () => TrackMetadataModals.ShowSmartReorderDialog(Application.Current.MainWindow, "Liked Songs", tracks.ToList(), reordered =>
                {
                    AppController.Current.Player.PlayContext(reordered, 0, ctx);
                    AppController.Current.Toast("Playing with Smart Order");
                }),
                () => ExportPlaylistDialog(new Playlist { Name = "Liked Songs", Tracks = tracks }),
                () => { AppController.Current.ToggleEnhanced("liked"); AppController.Current.Navigate(RouteKind.Liked); },
                enhOn,
                () => { AppController.Current.ToggleCollectionSync("liked", "Liked Songs", tracks); AppController.Current.Navigate(RouteKind.Liked); },
                syncOn,
                coverFlightKey: PageMotion.CoverKey(CardKind.Playlist, "liked")));

            void RenderLikedList(List<Track> recs)
            {
                tracksHost.Children.Clear();
                var table = RichTrackTable.Create(tracks.ToList(), ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                table.AttachStickyHeader(sv, pageHost);
                tracksHost.Children.Add(table.Element);
                if (enhOn && recs.Count > 0)
                {
                    tracksHost.Children.Add(UiFactory.SectionTitle(I18n.Tr("Recommended for Liked Songs")).ApplyMargin(0, 18, 0, 8));
                    foreach (var rec in recs.Take(6))
                    {
                        var rCopy = rec;
                        var wrap = new DockPanel();
                        var actBtns = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                        DockPanel.SetDock(actBtns, Dock.Right);
                        var addBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "+ Add" };
                        addBtn.Click += (_, ev) => { ev.Handled = true; AppController.Current.ToggleLike(rCopy.Clone(recommended: false)); RenderLikedList(recs); };
                        var hideBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "−" };
                        hideBtn.Click += (_, ev) => { ev.Handled = true; AppController.Current.HideEnhancedTrack("liked", rCopy.Id); recs.Remove(rCopy); RenderLikedList(recs); };
                        actBtns.Children.Add(addBtn);
                        actBtns.Children.Add(hideBtn);
                        wrap.Children.Add(actBtns);
                        wrap.Children.Add(UiFactory.CreateTrackRow(rCopy, 0, recs, ctx, showBpmKey: true));
                        tracksHost.Children.Add(wrap);
                    }
                }
            }

            RenderLikedList([]);
            if (enhOn && tracks.Count > 0)
            {
                _ = Task.Run(async () =>
                {
                    var recs = await AppController.Current.GetEnhancedRecommendationsAsync("liked", tracks);
                    await Application.Current.Dispatcher.InvokeAsync(() => RenderLikedList(recs));
                });
            }
            root.Children.Add(tracksHost);
        }
        else if (route.Kind == RouteKind.Playlist && route.Id.StartsWith("local:"))
        {
            var pl = AppController.Current.LocalLibrary.LocalPlaylists.FirstOrDefault(p => p.Id == route.Id);
            if (pl != null)
            {
                var ctx = new PlayContext { Kind = "playlist", Id = pl.Id, Name = pl.Name };
                bool enhOn = AppController.Current.IsEnhanced(pl.Id);
                bool syncOn = AppController.Current.IsCollectionSynced(pl.Id);
                root.Children.Add(UiFactory.BuildCollapsingHeader("PLAYLIST · LOCAL", pl.Name, $"{pl.Tracks.Count} tracks",
                    pl.Images,
                    () => AppController.Current.Player.PlayContext(pl.Tracks, -1, ctx),
                    () => TrackMetadataModals.ShowSmartReorderDialog(Application.Current.MainWindow, pl.Name, pl.Tracks.ToList(), reordered =>
                    {
                        pl.Tracks = reordered;
                        AppController.Current.LocalLibrary.SavePlaylists();
                        AppController.Current.Toast("Playlist smart-reordered by BPM, Key & Energy");
                        AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name);
                    }),
                    () => ExportPlaylistDialog(pl),
                    () => { AppController.Current.ToggleEnhanced(pl.Id); AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name); },
                    enhOn,
                    () => { AppController.Current.ToggleCollectionSync(pl.Id, pl.Name, pl.Tracks); AppController.Current.Navigate(RouteKind.Playlist, pl.Id, pl.Name); },
                    syncOn,
                    coverFlightKey: PageMotion.CoverKey(CardKind.Playlist, pl.Id),
                    onEdit: () => TrackMetadataModals.ShowPlaylistDetailsDialog(Application.Current.MainWindow, pl, () => AppController.Current.RefreshCurrentRoute())));

                void RenderPlList(List<Track> recs)
                {
                    tracksHost.Children.Clear();
                    var table = RichTrackTable.Create(pl.Tracks.ToList(), ctx, new TrackTableOptions
                    {
                        ShowHeader = true,
                        HasPlays = true,
                        Reorderable = true,
                        PlaylistId = pl.Id,
                        OnReorder = newOrder =>
                        {
                            AppController.Current.LocalLibrary.ReorderLocalPlaylist(pl.Id, newOrder);
                            RenderPlList(recs);
                        },
                        OnRemoveIndices = indices =>
                        {
                            var removed = AppController.Current.LocalLibrary.RemoveTracksFromLocalPlaylist(pl.Id, indices);
                            RenderPlList(recs);
                            if (removed.Count > 0)
                            {
                                AppController.Current.Toast($"Removed {removed.Count} track(s)", undoAction: () =>
                                {
                                    AppController.Current.LocalLibrary.ReinsertTracksLocalPlaylist(pl.Id, removed);
                                    AppController.Current.RefreshCurrentRoute();
                                });
                            }
                        }
                    });
                    table.AttachStickyHeader(sv, pageHost);
                    tracksHost.Children.Add(table.Element);

                    if (enhOn && recs.Count > 0)
                    {
                        tracksHost.Children.Add(UiFactory.SectionTitle(I18n.Tr("Recommended additions")).ApplyMargin(0, 18, 0, 8));
                        foreach (var rec in recs.Take(6))
                        {
                            var rCopy = rec;
                            var wrap = new DockPanel();
                            var actBtns = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                            DockPanel.SetDock(actBtns, Dock.Right);
                            var addBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "+ Add" };
                            addBtn.Click += (_, ev) => { ev.Handled = true; AppController.Current.LocalLibrary.AddTracksToLocalPlaylist(pl.Id, [rCopy.Clone(recommended: false)]); recs.Remove(rCopy); RenderPlList(recs); };
                            var hideBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "−" };
                            hideBtn.Click += (_, ev) => { ev.Handled = true; AppController.Current.HideEnhancedTrack(pl.Id, rCopy.Id); recs.Remove(rCopy); RenderPlList(recs); };
                            actBtns.Children.Add(addBtn);
                            actBtns.Children.Add(hideBtn);
                            wrap.Children.Add(actBtns);
                            wrap.Children.Add(UiFactory.CreateTrackRow(rCopy, 0, recs, ctx, showBpmKey: true));
                            tracksHost.Children.Add(wrap);
                        }
                    }
                }
                RenderPlList([]);
                if (enhOn && pl.Tracks.Count > 0)
                {
                    _ = Task.Run(async () =>
                    {
                        var recs = await AppController.Current.GetEnhancedRecommendationsAsync(pl.Id, pl.Tracks);
                        await Application.Current.Dispatcher.InvokeAsync(() => RenderPlList(recs));
                    });
                }
            }
            root.Children.Add(tracksHost);
        }
        else if (route.Kind == RouteKind.Playlist && (route.Id == SpotifyApiClient.LikedSongsUri || route.Id.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase)))
        {
            bool isLikedCollection = route.Id == SpotifyApiClient.LikedSongsUri;
            root.Children.Add(tracksHost);
            tracksHost.Children.Add(ShimmerSurface.CreateSkeletonHeader());
            tracksHost.Children.Add(ShimmerSurface.CreateSkeletonRows(8));
            _ = Task.Run(async () =>
            {
                var tracks = isLikedCollection
                    ? await AppController.Current.SpotifyApi.GetLikedSongsAsync()
                    : await AppController.Current.SpotifyApi.GetPlaylistTracksAsync(route.Id);
                await Application.Current.Dispatcher.InvokeAsync(() =>
                {
                    tracksHost.Children.Clear();
                    var spMeta = !isLikedCollection ? AppController.Current.SpotifySession.Library.Playlists.FirstOrDefault(p => p.Id == route.Id) : null;
                    var title = isLikedCollection ? "Liked Songs · Spotify" : (!string.IsNullOrEmpty(spMeta?.Name) ? spMeta!.Name : (string.IsNullOrEmpty(route.Title) ? "Spotify Playlist" : route.Title));
                    var myId = AppController.Current.SpotifySession.ActiveAccount?.AccountId ?? "";
                    bool canEdit = !isLikedCollection && AppController.Current.IsSpotifyLoggedIn && spMeta != null
                        && (spMeta.Editable || spMeta.Owned || string.Equals(spMeta.OwnerId, myId, StringComparison.OrdinalIgnoreCase));
                    var ctx = new PlayContext { Kind = isLikedCollection ? "liked" : "playlist", Id = route.Id, Name = title };
                    bool enhOn = AppController.Current.IsEnhanced(route.Id);

                    void RenderSpotifyPlaylist(List<Track> recs)
                    {
                        tracksHost.Children.Clear();
                        bool syncOn = AppController.Current.IsCollectionSynced(route.Id);
                        tracksHost.Children.Add(UiFactory.BuildCollapsingHeader(
                            isLikedCollection ? "SPOTIFY · LIKED SONGS" : "SPOTIFY PLAYLIST",
                            title,
                            $"{tracks.Count} tracks",
                            spMeta?.Images.Count > 0 ? spMeta.Images : (tracks.FirstOrDefault()?.Album.Images ?? []),
                            () => AppController.Current.Player.PlayContext(tracks, -1, ctx),
                            () => TrackMetadataModals.ShowSmartReorderDialog(Application.Current.MainWindow, title, tracks.ToList(), reordered =>
                            {
                                AppController.Current.Player.PlayContext(reordered, 0, ctx);
                                AppController.Current.Toast("Playing with Smart Order");
                            }),
                            () => ExportPlaylistDialog(new Playlist { Name = title, Tracks = tracks }),
                            () => { AppController.Current.ToggleEnhanced(route.Id); AppController.Current.Navigate(RouteKind.Playlist, route.Id, title); },
                            enhOn,
                            () => { AppController.Current.ToggleCollectionSync(route.Id, title, tracks); RenderSpotifyPlaylist(recs); },
                            syncOn,
                            async () =>
                            {
                                AppController.Current.Toast($"Starting radio for {title}...");
                                var seed = isLikedCollection && tracks.Count > 0 ? tracks[0].Id : route.Id;
                                var radio = await AppController.Current.SpotifyApi.GetRadioTracksAsync(seed);
                                if (radio.Count > 0) AppController.Current.Player.PlayContext(radio, 0, new PlayContext { Kind = "radio", Id = route.Id, Name = $"{title} Radio" });
                            },
                            coverFlightKey: PageMotion.CoverKey(CardKind.Playlist, route.Id),
                            onEdit: canEdit && spMeta != null ? () => TrackMetadataModals.ShowPlaylistDetailsDialog(Application.Current.MainWindow, spMeta, () => AppController.Current.RefreshCurrentRoute()) : null));

                        var table = RichTrackTable.Create(tracks.ToList(), ctx, new TrackTableOptions
                        {
                            ShowHeader = true,
                            HasPlays = true,
                            Reorderable = canEdit,
                            PlaylistId = route.Id,
                            OnReorder = canEdit ? async newOrder =>
                            {
                                var oldOrder = tracks.ToList();
                                string? movedUid = null;
                                int newPos = -1;
                                for (int i = 0; i < Math.Min(oldOrder.Count, newOrder.Count); i++)
                                {
                                    if (oldOrder[i].Uid != newOrder[i].Uid)
                                    {
                                        // Find which item shifted significantly
                                        int nextIdx = newOrder.FindIndex(t => t.Uid == oldOrder[i].Uid);
                                        if (Math.Abs(nextIdx - i) > 1 || nextIdx == i + 1)
                                        {
                                            movedUid = newOrder[i].Uid;
                                            newPos = i;
                                            break;
                                        }
                                    }
                                }
                                if (string.IsNullOrEmpty(movedUid)) movedUid = newOrder.FirstOrDefault(t => oldOrder.IndexOf(t) != newOrder.IndexOf(t))?.Uid;
                                tracks.Clear();
                                tracks.AddRange(newOrder);
                                if (!string.IsNullOrEmpty(movedUid))
                                {
                                    int idx = tracks.FindIndex(t => t.Uid == movedUid);
                                    string moveType = idx <= 0 ? "BEFORE_FIRST_ITEM" : "AFTER_ITEM";
                                    string? fromUid = idx <= 0 ? null : tracks[idx - 1].Uid;
                                    await AppController.Current.SpotifyApi.MoveItemsInPlaylistAsync(route.Id, [movedUid], moveType, fromUid);
                                    AppController.Current.RuleSources.InvalidatePlaylist(route.Id);
                                }
                                await Application.Current.Dispatcher.InvokeAsync(() => RenderSpotifyPlaylist(recs));
                            } : null,
                            OnRemoveIndices = canEdit ? async indices =>
                            {
                                var orderedIdx = indices.Distinct().Where(i => i >= 0 && i < tracks.Count).OrderByDescending(i => i).ToList();
                                var uids = orderedIdx.Select(i => tracks[i].Uid).Where(u => !string.IsNullOrEmpty(u)).ToList();
                                var removedItems = orderedIdx.Select(i => (Index: i, Track: tracks[i])).OrderBy(x => x.Index).ToList();
                                if (uids.Count == 0) return;
                                foreach (var idx in orderedIdx) tracks.RemoveAt(idx);
                                RenderSpotifyPlaylist(recs);
                                if (await AppController.Current.SpotifyApi.RemoveFromPlaylistAsync(route.Id, uids))
                                {
                                    AppController.Current.RuleSources.InvalidatePlaylist(route.Id);
                                    AppController.Current.Toast($"Removed {removedItems.Count} track(s)", undoAction: async () =>
                                    {
                                        var uris = removedItems.Select(x => x.Track.Id).ToList();
                                        if (await AppController.Current.SpotifyApi.InsertIntoPlaylistAsync(route.Id, uris, "BOTTOM_OF_PLAYLIST", null))
                                            AppController.Current.RefreshCurrentRoute();
                                    });
                                }
                            } : null
                        });
                        table.AttachStickyHeader(sv, pageHost);
                        tracksHost.Children.Add(table.Element);

                        if (enhOn && recs.Count > 0)
                        {
                            tracksHost.Children.Add(UiFactory.SectionTitle(I18n.Tr("Recommended additions")).ApplyMargin(0, 18, 0, 8));
                            foreach (var rec in recs.Take(6))
                            {
                                var rCopy = rec;
                                var wrap = new DockPanel();
                                var actBtns = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                                DockPanel.SetDock(actBtns, Dock.Right);
                                var addBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "+ Add" };
                                addBtn.Click += async (_, ev) =>
                                {
                                    ev.Handled = true;
                                    if (isLikedCollection) AppController.Current.ToggleLike(rCopy.Clone(recommended: false));
                                    else await AppController.Current.SpotifyApi.AddToPlaylistAsync(route.Id, [rCopy.Id]);
                                    _ = AppController.Current.SpotifyApi.SendEnhanceSignalAsync(route.Id, "accept_recommendation", rCopy.Uid);
                                    tracks.Add(rCopy.Clone(recommended: false));
                                    recs.Remove(rCopy);
                                    RenderSpotifyPlaylist(recs);
                                };
                                var hideBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "−" };
                                hideBtn.Click += (_, ev) =>
                                {
                                    ev.Handled = true;
                                    AppController.Current.HideEnhancedTrack(route.Id, rCopy.Id);
                                    _ = AppController.Current.SpotifyApi.SendEnhanceSignalAsync(route.Id, "reject_recommendation", rCopy.Uid);
                                    recs.Remove(rCopy);
                                    RenderSpotifyPlaylist(recs);
                                };
                                actBtns.Children.Add(addBtn);
                                actBtns.Children.Add(hideBtn);
                                wrap.Children.Add(actBtns);
                                wrap.Children.Add(UiFactory.CreateTrackRow(rCopy, 0, recs, ctx, showBpmKey: true));
                                tracksHost.Children.Add(wrap);
                            }
                        }
                        if (tracks.Count == 0)
                            tracksHost.Children.Add(new TextBlock { Text = "No tracks returned from this Spotify collection.", Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 12, 0, 0) });
                    }
                    RenderSpotifyPlaylist([]);
                    if (enhOn && tracks.Count > 0)
                    {
                        _ = Task.Run(async () =>
                        {
                            var recs = await AppController.Current.GetEnhancedRecommendationsAsync(route.Id, tracks);
                            await Application.Current.Dispatcher.InvokeAsync(() => RenderSpotifyPlaylist(recs));
                        });
                    }
                });
            });
        }
        else if (route.Kind == RouteKind.Playlist)
        {
            root.Children.Add(tracksHost);
            tracksHost.Children.Add(ShimmerSurface.CreateSkeletonHeader());
            tracksHost.Children.Add(ShimmerSurface.CreateSkeletonRows(8));
            _ = Task.Run(async () =>
            {
                var pl = await AppController.Current.YtMusic.GetPlaylistAsync(route.Id);
                await Application.Current.Dispatcher.InvokeAsync(() =>
                {
                    tracksHost.Children.Clear();
                    if (pl == null || pl.Tracks.Count == 0)
                    {
                        tracksHost.Children.Add(UiFactory.BuildCollapsingHeader("PLAYLIST · YOUTUBE MUSIC", string.IsNullOrEmpty(route.Title) ? "Playlist" : route.Title, "0 tracks",
                            pl?.Images ?? [], () => { }));
                        tracksHost.Children.Add(new TextBlock
                        {
                            Text = "Could not load tracks for this playlist. Try another mix or search directly.",
                            Foreground = (Brush)Application.Current.Resources["FgSecondary"],
                            FontSize = 14,
                            Margin = new Thickness(0, 16, 0, 0)
                        });
                        return;
                    }
                    var title = string.IsNullOrWhiteSpace(pl.Name) || pl.Name == "Playlist" ? (string.IsNullOrWhiteSpace(route.Title) ? pl.Name : route.Title) : pl.Name;
                    var ctx = new PlayContext { Kind = "playlist", Id = pl.Id, Name = title };
                    void RenderYtmPlaylist()
                    {
                        tracksHost.Children.Clear();
                        bool syncOn = AppController.Current.IsCollectionSynced(pl.Id);
                        tracksHost.Children.Add(UiFactory.BuildCollapsingHeader("PLAYLIST · YOUTUBE MUSIC", title, $"{pl.OwnerName} · {pl.Tracks.Count} tracks".Trim(' ', '·'),
                            pl.Images.Count > 0 ? pl.Images : (pl.Tracks.FirstOrDefault()?.Album.Images ?? []),
                            () => AppController.Current.Player.PlayContext(pl.Tracks, 0, ctx),
                            () => TrackMetadataModals.ShowSmartReorderDialog(Application.Current.MainWindow, title, pl.Tracks.ToList(), reordered =>
                            {
                                AppController.Current.Player.PlayContext(reordered, 0, ctx);
                                AppController.Current.Toast("Playing with Smart Order");
                            }),
                            () => ExportPlaylistDialog(pl),
                            null, false,
                            () => { AppController.Current.ToggleCollectionSync(pl.Id, title, pl.Tracks); RenderYtmPlaylist(); },
                            syncOn,
                            async () =>
                            {
                                AppController.Current.Toast($"Starting radio for {title}...");
                                var radio = await AppController.Current.YtMusic.GetCollectionRadioAsync(pl.Id);
                                if (radio.Count > 0) AppController.Current.Player.PlayContext(radio, 0, new PlayContext { Kind = "radio", Id = pl.Id, Name = $"{title} Radio" });
                            },
                            coverFlightKey: PageMotion.CoverKey(CardKind.Playlist, route.Id)));
                        var table = RichTrackTable.Create(pl.Tracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                        table.AttachStickyHeader(sv, pageHost);
                        tracksHost.Children.Add(table.Element);
                        if (!string.IsNullOrEmpty(pl.ContinuationToken))
                        {
                            var moreBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Content = "Load more tracks", Margin = new Thickness(0, 16, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
                            moreBtn.Click += async (_, _) =>
                            {
                                moreBtn.IsEnabled = false;
                                moreBtn.Content = "Loading...";
                                await AppController.Current.YtMusic.GetPlaylistMoreAsync(pl);
                                await Application.Current.Dispatcher.InvokeAsync(RenderYtmPlaylist);
                            };
                            tracksHost.Children.Add(moreBtn);
                        }
                    }
                    RenderYtmPlaylist();
                });
            });
        }
        else if (route.Kind == RouteKind.Album)
        {
            root.Children.Add(tracksHost);
            tracksHost.Children.Add(ShimmerSurface.CreateSkeletonHeader());
            tracksHost.Children.Add(ShimmerSurface.CreateSkeletonRows(8));
            _ = Task.Run(async () =>
            {
                Album? alb;
                if (route.Id.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase))
                    alb = await AppController.Current.SpotifyApi.GetAlbumAsync(route.Id);
                else if (route.Id.StartsWith("ytm:", StringComparison.OrdinalIgnoreCase) || route.Id.StartsWith("MPRE", StringComparison.OrdinalIgnoreCase))
                    alb = await AppController.Current.YtMusic.GetAlbumAsync(route.Id) ?? await AppController.Current.MusicBrainz.GetAlbumAsync(route.Id);
                else
                    alb = await AppController.Current.MusicBrainz.GetAlbumAsync(route.Id) ?? await AppController.Current.YtMusic.GetAlbumAsync(route.Id);

                await Application.Current.Dispatcher.InvokeAsync(() =>
                {
                    tracksHost.Children.Clear();
                    if (alb == null)
                    {
                        tracksHost.Children.Add(UiFactory.BuildCollapsingHeader("ALBUM", string.IsNullOrEmpty(route.Title) ? "Album" : route.Title, "Unavailable", [], () => { }));
                        tracksHost.Children.Add(new TextBlock
                        {
                            Text = "Could not load album tracklist.",
                            Foreground = (Brush)Application.Current.Resources["FgSecondary"],
                            FontSize = 14,
                            Margin = new Thickness(0, 16, 0, 0)
                        });
                        return;
                    }
                    var ctx = new PlayContext { Kind = "album", Id = alb.Id, Name = alb.Name };
                    void RenderAlbum()
                    {
                        tracksHost.Children.Clear();
                        bool syncOn = AppController.Current.IsCollectionSynced(alb.Id);
                        tracksHost.Children.Add(UiFactory.BuildCollapsingHeader("ALBUM", alb.Name, $"{alb.ArtistLine} · {alb.FirstReleaseDate} · {alb.Tracks.Count} tracks".Trim(' ', '·'),
                            alb.Images.Count > 0 ? alb.Images : (alb.Tracks.FirstOrDefault()?.Album.Images ?? []),
                            () => AppController.Current.Player.PlayContext(alb.Tracks, 0, ctx),
                            null,
                            () => ExportPlaylistDialog(new Playlist { Name = alb.Name, Tracks = alb.Tracks }),
                            null, false,
                            () => { AppController.Current.ToggleCollectionSync(alb.Id, alb.Name, alb.Tracks); RenderAlbum(); },
                            syncOn,
                            async () =>
                            {
                                AppController.Current.Toast($"Starting radio for {alb.Name}...");
                                var radio = alb.Id.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn
                                    ? await AppController.Current.SpotifyApi.GetRadioTracksAsync(alb.Id)
                                    : await AppController.Current.YtMusic.GetCollectionRadioAsync(alb.Id);
                                if (radio.Count > 0) AppController.Current.Player.PlayContext(radio, 0, new PlayContext { Kind = "radio", Id = alb.Id, Name = $"{alb.Name} Radio" });
                            },
                            coverFlightKey: PageMotion.CoverKey(CardKind.Album, route.Id)));
                        if (alb.Id.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn)
                        {
                            bool isSaved = AppController.Current.SpotifySession.IsSavedAlbum(alb.Id);
                            var saveBtn = new Button
                            {
                                Style = (Style)Application.Current.Resources["PillSecondaryButton"],
                                Height = 32,
                                Margin = new Thickness(0, 0, 0, 14),
                                HorizontalAlignment = HorizontalAlignment.Left,
                                Content = isSaved ? "Saved in Library ✓" : "Save Album to Library"
                            };
                            saveBtn.Click += async (_, _) =>
                            {
                                bool next = !AppController.Current.SpotifySession.IsSavedAlbum(alb.Id);
                                saveBtn.IsEnabled = false;
                                if (await AppController.Current.SpotifyApi.SetAlbumSavedAsync(alb.Id, next))
                                {
                                    await AppController.Current.SpotifySession.ReloadLibraryAsync();
                                    saveBtn.Content = next ? "Saved in Library ✓" : "Save Album to Library";
                                    AppController.Current.Toast(next ? $"Saved {alb.Name}" : $"Removed {alb.Name}");
                                }
                                saveBtn.IsEnabled = true;
                            };
                            tracksHost.Children.Add(saveBtn);
                        }
                        var albTable = RichTrackTable.Create(alb.Tracks, ctx, new TrackTableOptions { ShowHeader = true, HasPlays = true });
                        albTable.AttachStickyHeader(sv, pageHost);
                        tracksHost.Children.Add(albTable.Element);
                        if (alb.Tracks.Count == 0)
                            tracksHost.Children.Add(new TextBlock { Text = "No playable tracks listed in this release.", Foreground = (Brush)Application.Current.Resources["FgSecondary"], Margin = new Thickness(0, 12, 0, 0) });
                    }
                    RenderAlbum();
                });
            });
        }

        return pageHost;
    }

    public static UIElement BuildArtistPage(string artistId, string fallbackTitle)
    {
            var root = new StackPanel();
            var loadingSkel = new StackPanel { Margin = new Thickness(44, 32, 44, 0) };
            loadingSkel.Children.Add(ShimmerSurface.CreateSkeletonHeader());
            loadingSkel.Children.Add(ShimmerSurface.CreateSkeletonCards(4));
            root.Children.Add(loadingSkel);

        _ = Task.Run(async () =>
        {
            var data = artistId.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase)
                ? await AppController.Current.SpotifyApi.GetArtistAsync(artistId)
                : await AppController.Current.YtMusic.GetArtistAsync(artistId);
            if (data != null)
            {
                if (string.IsNullOrEmpty(data.Artist.Bio))
                    data.Artist.Bio = await AppController.Current.MusicBrainz.GetWikipediaBioAsync(data.Artist.Name);
                if (data.MbGenres.Count == 0)
                {
                    var mbMatch = await AppController.Current.MusicBrainz.SearchArtistsAsync(data.Artist.Name, 1);
                    if (mbMatch.Count > 0)
                    {
                        var genres = await AppController.Current.MusicBrainz.GetArtistGenresAsync(mbMatch[0].Id, data.Artist.Name);
                        data.MbGenres = genres;
                    }
                }
            }

            await Application.Current.Dispatcher.InvokeAsync(() =>
            {
                root.Children.Clear();
                if (data == null)
                {
                    root.Children.Add(new TextBlock
                    {
                        Text = $"Could not load artist \"{fallbackTitle}\".",
                        Margin = new Thickness(44, 32, 44, 0),
                        FontSize = 15,
                        Foreground = (Brush)Application.Current.Resources["FgSecondary"]
                    });
                    return;
                }
                var ctx = new PlayContext { Kind = "artist", Id = data.Artist.Id, Name = data.Artist.Name };
                var heroImages = data.HeaderImage.Count > 0 ? data.HeaderImage : data.Artist.Images;

                // Full-bleed Artist Banner with GPU scroll parallax
                var banner = new Grid { Height = 290, ClipToBounds = true };
                var bgImg = UiFactory.LoadArt(heroImages, 1400);
                bgImg.Opacity = 0.45;
                var (_, _, bgParallax) = Motion.EnsureTransforms(bgImg);
                ScrollViewer? artSv = null;
                void OnArtistScroll(object? s, ScrollChangedEventArgs _)
                {
                    if (artSv == null) return;
                    double off = Math.Max(0.0, artSv.VerticalOffset);
                    bgParallax.Y = Math.Min(56.0, off * 0.34);
                    bgImg.Opacity = Math.Max(0.12, 0.45 - off * 0.0012);
                }
                banner.Loaded += (_, _) =>
                {
                    DependencyObject? cur = banner;
                    while (cur != null && cur is not ScrollViewer) cur = VisualTreeHelper.GetParent(cur);
                    if (cur is ScrollViewer sv && artSv == null)
                    {
                        artSv = sv;
                        artSv.ScrollChanged += OnArtistScroll;
                    }
                };
                banner.Unloaded += (_, _) =>
                {
                    if (artSv != null) { artSv.ScrollChanged -= OnArtistScroll; artSv = null; }
                };
                banner.Children.Add(bgImg);
                banner.Children.Add(new Border
                {
                    Background = new LinearGradientBrush(
                        Color.FromArgb(0, 8, 8, 10),
                        (Color)Application.Current.Resources["BgBaseColor"],
                        new Point(0.5, 0), new Point(0.5, 1))
                });
                var artRef = new ArtistRef { Id = data.Artist.Id, Name = data.Artist.Name };
                bool artIsAi = AppController.Current.ContentFilter.IsAiArtist(artRef);
                var filteredTop = AppController.Current.ContentFilter.ApplyFilterToList(data.TopTracks);

                var bInfo = new StackPanel { VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(44, 0, 44, 24) };
                var kindRow = new StackPanel { Orientation = Orientation.Horizontal };
                kindRow.Children.Add(new TextBlock
                {
                    Text = data.Verified || data.Artist.IsVerified ? "✓ VERIFIED ARTIST" : "ARTIST",
                    FontFamily = (FontFamily)Application.Current.Resources["FontMono"],
                    FontSize = 10.5,
                    FontWeight = FontWeights.Bold,
                    Foreground = (Brush)Application.Current.Resources["AccentBase"]
                });
                if (data.WorldRank > 0)
                {
                    kindRow.Children.Add(new Border
                    {
                        Padding = new Thickness(6, 1, 6, 1),
                        Margin = new Thickness(8, 0, 0, 0),
                        Child = new TextBlock { Text = $"#{data.WorldRank:N0} WORLD", FontSize = 9.5, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("FgPrimary")
                    }.Bg("BgOverlay").Radius("RadiusBadge"));
                }
                if (artIsAi && AppSettings.Current.AiFilter != "off")
                {
                    kindRow.Children.Add(new Border
                    {
                        Padding = new Thickness(5, 1, 5, 1),
                        Margin = new Thickness(8, 0, 0, 0),
                        Child = new TextBlock { Text = "AI ARTIST", FontSize = 9.5, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("AccentBase")
                    }.Bg("AccentTint12").Radius("RadiusBadge"));
                }
                bInfo.Children.Add(kindRow);
                bInfo.Children.Add(new TextBlock
                {
                    Text = data.Artist.Name,
                    FontFamily = (FontFamily)Application.Current.Resources["FontDisplay"],
                    FontSize = 60,
                    FontWeight = FontWeights.ExtraBold,
                    Foreground = (Brush)Application.Current.Resources["FgPrimary"]
                });
                var listenerTxt = data.Artist.MonthlyListeners > 0 ? $"{data.Artist.MonthlyListeners:N0} monthly listeners" : data.Subscribers;
                bInfo.Children.Add(UiFactory.MonoLabel($"{filteredTop.Count} TOP TRACKS · {data.Albums.Count + data.Singles.Count} RELEASES{(string.IsNullOrEmpty(listenerTxt) ? "" : " · " + listenerTxt)}"));
                banner.Children.Add(bInfo);
                root.Children.Add(banner);

                var body = new StackPanel { Margin = new Thickness(44, 20, 44, 48) };
                var actions = new WrapPanel { Margin = new Thickness(0, 0, 0, 26) };
                var playBtn = new Button
                {
                    Style = (Style)Application.Current.Resources["SolidPlayCircle"],
                    Margin = new Thickness(0, 0, 10, 6),
                    Content = new SvgIcon { IconName = "play", IconSize = 18, Width = 18, Height = 18, Tint = (Brush)Application.Current.Resources["AccentOnAccent"] }
                };
                playBtn.Click += (_, _) => AppController.Current.Player.PlayContext(filteredTop, 0, ctx);
                actions.Children.Add(playBtn);

                var shuffleBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 36, Margin = new Thickness(0, 0, 10, 6), Content = I18n.Tr("Shuffle") };
                shuffleBtn.Click += (_, _) => AppController.Current.Player.PlayContext(filteredTop.OrderBy(_ => Random.Shared.Next()).ToList(), 0, ctx);
                actions.Children.Add(shuffleBtn);

                var radioBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 36, Margin = new Thickness(0, 0, 10, 6), Content = I18n.Tr("Start Radio") };
                radioBtn.Click += async (_, _) =>
                {
                    AppController.Current.Toast($"Starting radio for {data.Artist.Name}...");
                    var radio = data.Artist.Id.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn
                        ? await AppController.Current.SpotifyApi.GetRadioTracksAsync(data.Artist.Id)
                        : await AppController.Current.YtMusic.GetCollectionRadioAsync(data.Artist.Id);
                    radio = AppController.Current.ContentFilter.ApplyFilterToList(radio);
                    if (radio.Count > 0) AppController.Current.Player.PlayContext(radio, 0, new PlayContext { Kind = "radio", Id = data.Artist.Id, Name = $"{data.Artist.Name} Radio" });
                };
                actions.Children.Add(radioBtn);

                bool following = data.Artist.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase) && AppController.Current.SpotifySession.IsFollowingArtist(data.Artist.Id);
                var followBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 36, Margin = new Thickness(0, 0, 10, 6), Content = I18n.Tr(following ? "Following" : "Follow") };
                followBtn.Click += async (_, _) =>
                {
                    bool next = !string.Equals((string)followBtn.Content, I18n.Tr("Following"), StringComparison.Ordinal);
                    if (data.Artist.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn)
                    {
                        followBtn.IsEnabled = false;
                        if (await AppController.Current.SpotifyApi.SetArtistFollowedAsync(data.Artist.Id, next))
                        {
                            followBtn.Content = I18n.Tr(next ? "Following" : "Follow");
                            _ = AppController.Current.SpotifySession.ReloadLibraryAsync();
                        }
                        followBtn.IsEnabled = true;
                    }
                    else
                        followBtn.Content = I18n.Tr(next ? "Following" : "Follow");
                };
                actions.Children.Add(followBtn);

                var blockBtn = new Button
                {
                    Style = (Style)Application.Current.Resources["GhostButton"],
                    Height = 36,
                    Margin = new Thickness(0, 0, 8, 6),
                    Content = AppController.Current.Player.BlacklistedArtistIds.Contains(data.Artist.Id) ? I18n.Tr("Unblock Artist") : I18n.Tr("Block Artist")
                };
                blockBtn.Click += (_, _) =>
                {
                    bool blocked = AppController.Current.Player.BlacklistedArtistIds.Contains(data.Artist.Id);
                    if (blocked)
                    {
                        AppController.Current.Player.UnblacklistArtist(data.Artist.Id);
                        blockBtn.Content = I18n.Tr("Block Artist");
                        AppController.Current.Toast($"Unblocked {data.Artist.Name}");
                    }
                    else
                    {
                        AppController.Current.Player.BlacklistArtist(data.Artist.Id);
                        blockBtn.Content = I18n.Tr("Unblock Artist");
                        AppController.Current.Toast($"Blocked {data.Artist.Name}");
                    }
                };
                actions.Children.Add(blockBtn);

                var moreBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 36, Margin = new Thickness(0, 0, 8, 6), Content = "⋯" };
                moreBtn.Click += (_, _) =>
                {
                    var cm = new ContextMenu();
                    var mSt = new MenuItem { Header = I18n.Tr("Create Station from Artist...") };
                    mSt.Click += (_, _) => RadioAndConcertsPages.ShowStationBuilderDialog(Application.Current.MainWindow, null, new StationSeed
                    {
                        Kind = StationSeedKind.Artist,
                        Id = data.Artist.Id,
                        Name = data.Artist.Name,
                        ImageUrl = MediaImage.Pick(data.Artist.Images, 200)?.Url ?? ""
                    });
                    var mAi = new MenuItem { Header = artIsAi ? "Not AI" : "Mark AI" };
                    mAi.Click += (_, _) =>
                    {
                        bool nextAi = !AppController.Current.ContentFilter.IsAiArtist(artRef);
                        AppController.Current.ContentFilter.SetCorrection(artRef, nextAi);
                        AppController.Current.Toast(nextAi ? $"Marked {data.Artist.Name} as AI artist" : $"Marked {data.Artist.Name} as human artist");
                        AppController.Current.RefreshCurrentRoute();
                    };
                    var mCopy = new MenuItem { Header = I18n.Tr("Copy Artist Link") };
                    mCopy.Click += (_, _) =>
                    {
                        var url = data.Artist.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase)
                            ? $"https://open.spotify.com/artist/{data.Artist.Id["spotify:artist:".Length..]}"
                            : $"https://music.youtube.com/channel/{data.Artist.Id}";
                        Clipboard.SetText(url);
                        AppController.Current.Toast(I18n.Tr("Link copied"));
                    };
                    cm.Items.Add(mSt);
                    cm.Items.Add(mAi);
                    cm.Items.Add(mCopy);
                    if (data.Concerts.Count > 0)
                    {
                        var mCon = new MenuItem { Header = I18n.Tr("All Concerts & Tour Dates...") };
                        mCon.Click += (_, _) => AppController.Current.Navigate(RouteKind.Artist, $"concerts:{data.Artist.Id}", data.Artist.Name);
                        cm.Items.Add(mCon);
                    }
                    cm.PlacementTarget = moreBtn;
                    cm.IsOpen = true;
                };
                actions.Children.Add(moreBtn);
                body.Children.Add(actions);

                // Artist Pick / Latest Release / Upcoming Pre-releases feature strip
                if (data.Pick?.Item != null || data.LatestRelease != null || data.Upcoming.Count > 0)
                {
                    var featWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 22) };
                    if (data.Pick?.Item != null)
                        featWrap.Children.Add(UiFactory.CreateMediaCard(data.Pick.Item, OpenCard, PlayCard));
                    if (data.LatestRelease != null)
                        featWrap.Children.Add(UiFactory.CreateMediaCard(new CardItem { Kind = CardKind.Album, Id = data.LatestRelease.Id, Title = $"Latest · {data.LatestRelease.Name}", Subtitle = data.LatestRelease.FirstReleaseDate, Images = data.LatestRelease.Images }, OpenCard, PlayCard));
                    foreach (var up in data.Upcoming.Take(2))
                        featWrap.Children.Add(UiFactory.CreateMediaCard(new CardItem { Kind = CardKind.Album, Id = up.Id, Title = $"Upcoming · {up.Title}", Subtitle = up.ReleaseDate, Images = up.Images }, OpenCard, PlayCard));
                    body.Children.Add(featWrap);
                }

                if (filteredTop.Count > 0)
                {
                    var hdr = UiFactory.SectionTitle(I18n.Tr("Popular"));
                    hdr.Margin = new Thickness(0, 0, 0, 12);
                    body.Children.Add(hdr);
                    body.Children.Add(RichTrackTable.Build(filteredTop.Take(10).ToList(), ctx, new TrackTableOptions { ShowHeader = false, HasPlays = true }));
                }

                if (data.Concerts.Count > 0)
                    body.Children.Add(RadioAndConcertsPages.BuildConcertsSection(data.Concerts, data.Artist.Id, data.Artist.Name));

                // Unified Discography Switcher (Popular / Albums / Singles & EPs / Compilations / Appears On)
                var discTabs = new List<(string Key, string Label, List<Album> Items)>
                {
                    ("albums", "Albums", data.Albums),
                    ("singles", "Singles & EPs", data.Singles),
                    ("compilations", "Compilations", data.Compilations),
                    ("appears", "Appears On", data.AppearsOn),
                    ("popular", "Popular Releases", data.Popular)
                }.Where(t => t.Items.Count > 0).ToList();

                if (discTabs.Count > 0)
                {
                    var discHdr = new DockPanel { Margin = new Thickness(0, 28, 0, 14) };
                    var discTools = new StackPanel { Orientation = Orientation.Horizontal };
                    DockPanel.SetDock(discTools, Dock.Right);
                    string activeDiscKey = discTabs[0].Key;
                    string discSort = "newest"; // newest | az
                    var sortBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 28, Content = "Sort: Newest", Margin = new Thickness(0, 0, 6, 0) };
                    discTools.Children.Add(sortBtn);
                    discHdr.Children.Add(discTools);
                    discHdr.Children.Add(UiFactory.SectionTitle(I18n.Tr("Discography")));
                    body.Children.Add(discHdr);

                    var tabButtonsRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
                    var discWrap = new WrapPanel();
                    var moreDiscHost = new StackPanel { Margin = new Thickness(0, 10, 0, 0) };

                    void RenderDiscography()
                    {
                        tabButtonsRow.Children.Clear();
                        discWrap.Children.Clear();
                        moreDiscHost.Children.Clear();

                        foreach (var (tk, tl, items) in discTabs)
                        {
                            var tkCopy = tk;
                            var tb = new Button { Height = 30, Margin = new Thickness(0, 0, 8, 6), Content = $"{tl} ({items.Count})" };
                            tb.SetResourceReference(FrameworkElement.StyleProperty, tk == activeDiscKey ? "PillPrimaryButton" : "PillSecondaryButton");
                            tb.Click += (_, _) => { activeDiscKey = tkCopy; RenderDiscography(); };
                            tabButtonsRow.Children.Add(tb);
                        }

                        var sel = discTabs.FirstOrDefault(t => t.Key == activeDiscKey);
                        IEnumerable<Album> list = sel.Items ?? [];
                        if (discSort == "az") list = list.OrderBy(a => a.Name, StringComparer.OrdinalIgnoreCase);

                        foreach (var a in list)
                        {
                            discWrap.Children.Add(UiFactory.CreateMediaCard(new CardItem
                            {
                                Kind = CardKind.Album,
                                Id = a.Id,
                                Title = a.Name,
                                Subtitle = string.IsNullOrEmpty(a.FirstReleaseDate) ? a.PrimaryType : a.FirstReleaseDate,
                                Images = a.Images
                            }, OpenCard, PlayCard));
                        }

                        if (data.Artist.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase) && sel.Key is "albums" or "singles" or "compilations" or "appears")
                        {
                            var spKind = sel.Key == "appears" ? "related" : sel.Key;
                            var moreSpBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = I18n.Tr("Load more releases"), HorizontalAlignment = HorizontalAlignment.Left };
                            moreSpBtn.Click += async (_, _) =>
                            {
                                moreSpBtn.IsEnabled = false;
                                var (more, total) = await AppController.Current.SpotifyApi.GetArtistReleasesAsync(data.Artist.Id, spKind, sel.Items!.Count, 50);
                                foreach (var m in more)
                                    if (sel.Items.All(x => x.Id != m.Id)) sel.Items.Add(m);
                                await Application.Current.Dispatcher.InvokeAsync(RenderDiscography);
                            };
                            moreDiscHost.Children.Add(moreSpBtn);
                        }
                        else if (sel.Key == "albums" && !string.IsNullOrEmpty(data.AlbumsBrowseId))
                        {
                            var moreYtBtn = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 32, Content = "View all →", HorizontalAlignment = HorizontalAlignment.Left };
                            moreYtBtn.Click += async (_, _) =>
                            {
                                moreYtBtn.IsEnabled = false;
                                var allAlbs = await AppController.Current.YtMusic.GetArtistReleasesAsync(data.AlbumsBrowseId, data.AlbumsBrowseParams, data.Artist.Name, data.Artist.Id);
                                if (allAlbs.Count > 0)
                                {
                                    sel.Items!.Clear();
                                    sel.Items.AddRange(allAlbs);
                                    await Application.Current.Dispatcher.InvokeAsync(RenderDiscography);
                                }
                            };
                            moreDiscHost.Children.Add(moreYtBtn);
                        }
                    }

                    sortBtn.Click += (_, _) =>
                    {
                        discSort = discSort == "newest" ? "az" : "newest";
                        sortBtn.Content = discSort == "az" ? "Sort: Name A–Z" : "Sort: Newest";
                        RenderDiscography();
                    };

                    RenderDiscography();
                    body.Children.Add(tabButtonsRow);
                    body.Children.Add(discWrap);
                    body.Children.Add(moreDiscHost);
                }

                if (data.FeaturedPlaylists.Count > 0)
                {
                    var hdr = UiFactory.SectionTitle("Featured Playlists");
                    hdr.Margin = new Thickness(0, 28, 0, 14);
                    body.Children.Add(hdr);
                    var wrap = new WrapPanel();
                    foreach (var fp in data.FeaturedPlaylists)
                        wrap.Children.Add(UiFactory.CreateMediaCard(fp, OpenCard, PlayCard));
                    body.Children.Add(wrap);
                }

                if (data.Similar.Count > 0)
                {
                    var hdr = UiFactory.SectionTitle("Similar Artists");
                    hdr.Margin = new Thickness(0, 28, 0, 14);
                    body.Children.Add(hdr);
                    var wrap = new WrapPanel();
                    foreach (var sim in data.Similar)
                    {
                        wrap.Children.Add(UiFactory.CreateMediaCard(new CardItem
                        {
                            Kind = CardKind.Artist,
                            Id = sim.Id,
                            Title = sim.Name,
                            Subtitle = "Artist",
                            Images = sim.Images
                        }, OpenCard, PlayCard));
                    }
                    body.Children.Add(wrap);
                }

                var finalBio = data.Artist.Bio;
                if (!string.IsNullOrEmpty(finalBio) || data.TopCities.Count > 0 || data.Gallery.Count > 0 || data.Links.Count > 0 || data.MbGenres.Count > 0)
                {
                    var hdr = UiFactory.SectionTitle("About");
                    hdr.Margin = new Thickness(0, 28, 0, 12);
                    body.Children.Add(hdr);

                    if (data.Gallery.Count > 0)
                    {
                        var gWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
                        foreach (var img in data.Gallery.Take(8))
                        {
                            var tile = new Border { Width = 140, Height = 94, Margin = new Thickness(0, 0, 8, 8), ClipToBounds = true, Child = UiFactory.LoadArt([img], 320) }.Radius("RadiusArt");
                            gWrap.Children.Add(tile);
                        }
                        body.Children.Add(gWrap);
                    }

                    if (data.MbGenres.Count > 0)
                    {
                        var grWrap = new WrapPanel { Margin = new Thickness(0, 0, 0, 12) };
                        foreach (var g in data.MbGenres.Take(10))
                            grWrap.Children.Add(new Border { Padding = new Thickness(10, 4, 10, 4), Margin = new Thickness(0, 0, 6, 6), Child = new TextBlock { Text = g, FontSize = 11 }.Font("FontMono").Fg("FgPrimary") }.Bg("BgRaised").Radius("RadiusBadge"));
                        body.Children.Add(grWrap);
                    }

                    if (!string.IsNullOrEmpty(finalBio))
                    {
                        body.Children.Add(new TextBlock
                        {
                            Text = finalBio,
                            FontSize = 14,
                            TextWrapping = TextWrapping.Wrap,
                            LineHeight = 22,
                            Foreground = (Brush)Application.Current.Resources["FgSecondary"],
                            MaxWidth = 760,
                            HorizontalAlignment = HorizontalAlignment.Left,
                            Margin = new Thickness(0, 0, 0, 14)
                        });
                    }

                    if (data.TopCities.Count > 0)
                    {
                        body.Children.Add(UiFactory.MonoLabel("TOP LISTENER CITIES").ApplyMargin(0, 4, 0, 6));
                        var cityGrid = new WrapPanel { Margin = new Thickness(0, 0, 0, 14) };
                        foreach (var city in data.TopCities.Take(5))
                            cityGrid.Children.Add(new Border { Padding = new Thickness(10, 6, 10, 6), Margin = new Thickness(0, 0, 8, 8), Child = new TextBlock { Text = $"{city.City}, {city.Country} · {city.Listeners:N0}".Trim(',', ' '), FontSize = 12 }.Font("FontMono").Fg("FgSecondary") }.Bg("BgRaised").Radius("RadiusSurface"));
                        body.Children.Add(cityGrid);
                    }

                    if (data.Links.Count > 0)
                    {
                        var lWrap = new WrapPanel();
                        foreach (var lnk in data.Links)
                        {
                            var lnkCopy = lnk;
                            var lb = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 28, Margin = new Thickness(0, 0, 8, 6), Content = lnkCopy.Kind };
                            lb.Click += (_, _) => { try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(lnkCopy.Url) { UseShellExecute = true }); } catch { } };
                            lWrap.Children.Add(lb);
                        }
                        body.Children.Add(lWrap);
                    }
                }
                root.Children.Add(body);
            });
        });

        return new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto }.EnableSmoothScroll();
    }

    private static void ExportPlaylistDialog(Playlist pl)
    {
        var dlg = new SaveFileDialog
        {
            FileName = pl.Name,
            Filter = "M3U8 Playlist|*.m3u8|CSV (Excel)|*.csv|XSPF|*.xspf|JSON|*.json"
        };
        if (dlg.ShowDialog() == true)
        {
            LocalLibraryService.ExportPlaylist(pl, dlg.FileName);
            AppController.Current.Toast($"Exported {pl.Name}");
        }
    }

    private static void ShowCustomizeHomeDialog(List<string> discoveredShelves)
    {
        var layout = AppController.Current.HomeLayout;
        foreach (var t in discoveredShelves)
        {
            if (!layout.ShelfOrder.Any(s => s.Equals(t, StringComparison.OrdinalIgnoreCase)))
                layout.ShelfOrder.Add(t);
        }

        var win = new Window
        {
            Title = "Customize Home — OmniTune",
            Width = 520,
            Height = 560,
            Owner = Application.Current.MainWindow,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = (Brush)Application.Current.Resources["BgBase"],
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        };

        var root = new StackPanel { Margin = new Thickness(24) };
        root.Children.Add(UiFactory.MonoLabel("HOME LAYOUT · REORDER, HIDE & UNPIN"));
        var listHost = new StackPanel { Margin = new Thickness(0, 14, 0, 14) };

        void RebuildRows()
        {
            listHost.Children.Clear();
            if (layout.Pinned.Count > 0)
            {
                listHost.Children.Add(new TextBlock { Text = "Pinned Items", FontWeight = FontWeights.Bold, FontSize = 14, Margin = new Thickness(0, 0, 0, 8) });
                foreach (var p in layout.Pinned.ToList())
                {
                    var dock = new DockPanel { Margin = new Thickness(0, 0, 0, 6) };
                    var unpin = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Content = "Unpin" };
                    DockPanel.SetDock(unpin, Dock.Right);
                    unpin.Click += (_, _) => { layout.Pinned.Remove(p); RebuildRows(); };
                    dock.Children.Add(unpin);
                    dock.Children.Add(new TextBlock { Text = p.Title, VerticalAlignment = VerticalAlignment.Center, Foreground = (Brush)Application.Current.Resources["FgSecondary"] });
                    listHost.Children.Add(dock);
                }
            }

            listHost.Children.Add(new TextBlock { Text = "Curated Shelves", FontWeight = FontWeights.Bold, FontSize = 14, Margin = new Thickness(0, 12, 0, 8) });
            for (int i = 0; i < layout.ShelfOrder.Count; i++)
            {
                int idx = i;
                var title = layout.ShelfOrder[i];
                bool hidden = layout.HiddenShelves.Contains(title, StringComparer.OrdinalIgnoreCase);

                var row = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };
                var btns = new StackPanel { Orientation = Orientation.Horizontal };
                DockPanel.SetDock(btns, Dock.Right);
                var up = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "↑", IsEnabled = idx > 0 };
                up.Click += (_, _) => { (layout.ShelfOrder[idx - 1], layout.ShelfOrder[idx]) = (layout.ShelfOrder[idx], layout.ShelfOrder[idx - 1]); RebuildRows(); };
                var dn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Height = 26, Padding = new Thickness(8, 0, 8, 0), Content = "↓", IsEnabled = idx < layout.ShelfOrder.Count - 1 };
                dn.Click += (_, _) => { (layout.ShelfOrder[idx + 1], layout.ShelfOrder[idx]) = (layout.ShelfOrder[idx], layout.ShelfOrder[idx + 1]); RebuildRows(); };
                var vis = new Button { Style = (Style)Application.Current.Resources["PillSecondaryButton"], Height = 26, Padding = new Thickness(10, 0, 10, 0), Margin = new Thickness(6, 0, 0, 0), Content = hidden ? "Hidden" : "Visible" };
                vis.Click += (_, _) =>
                {
                    if (hidden) layout.HiddenShelves.RemoveAll(s => s.Equals(title, StringComparison.OrdinalIgnoreCase));
                    else layout.HiddenShelves.Add(title);
                    RebuildRows();
                };
                btns.Children.Add(up);
                btns.Children.Add(dn);
                btns.Children.Add(vis);
                row.Children.Add(btns);
                row.Children.Add(new TextBlock { Text = title, VerticalAlignment = VerticalAlignment.Center, Foreground = (Brush)Application.Current.Resources[hidden ? "FgTertiary" : "FgPrimary"] });
                listHost.Children.Add(row);
            }
        }
        RebuildRows();
        root.Children.Add(new ScrollViewer { Height = 380, Content = listHost, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });

        var footer = new DockPanel { Margin = new Thickness(0, 12, 0, 0) };
        var resetBtn = new Button { Style = (Style)Application.Current.Resources["GhostButton"], Content = "Reset Defaults", HorizontalAlignment = HorizontalAlignment.Left };
        resetBtn.Click += (_, _) => { layout.HiddenShelves.Clear(); layout.ShelfOrder.Clear(); RebuildRows(); };
        var doneBtn = new Button { Style = (Style)Application.Current.Resources["PillPrimaryButton"], Content = "Save & Apply", HorizontalAlignment = HorizontalAlignment.Right };
        DockPanel.SetDock(doneBtn, Dock.Right);
        doneBtn.Click += (_, _) =>
        {
            AppController.Current.SaveHomeLayout();
            win.Close();
            AppController.Current.Navigate(RouteKind.Home);
        };
        footer.Children.Add(doneBtn);
        footer.Children.Add(resetBtn);
        root.Children.Add(footer);

        win.Content = root;
        win.ShowDialog();
    }
}

internal sealed class UniformGridCompat4Col : System.Windows.Controls.Primitives.UniformGrid
{
    public UniformGridCompat4Col() { Columns = 4; }
}
