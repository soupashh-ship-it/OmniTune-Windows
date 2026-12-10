using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.App.Views;

public static class UiFactory
{
    public static string FormatDuration(int ms)
    {
        if (ms <= 0) return "0:00";
        var ts = TimeSpan.FromMilliseconds(ms);
        return ts.TotalHours >= 1 ? $"{(int)ts.TotalHours}:{ts.Minutes:D2}:{ts.Seconds:D2}" : $"{ts.Minutes}:{ts.Seconds:D2}";
    }

    public static TextBlock MonoLabel(string text) => new TextBlock
    {
        Text = text.ToUpperInvariant(),
        FontSize = 10,
        FontWeight = FontWeights.Medium
    }.Font("FontMono").Fg("FgTertiary");

    public static TextBlock SectionTitle(string text) => new TextBlock
    {
        Text = I18n.Tr(text),
        FontSize = 20,
        FontWeight = FontWeights.Bold
    }.Font("FontDisplay").Fg("FgPrimary");

    public static Image LoadArt(IReadOnlyList<MediaImage>? images, int minW = 250) =>
        ImageLoader.CreateImage(images, minW, Stretch.UniformToFill);

    private static void AttachCardMotionAndPlay(
        Border card,
        Border hoverLayer,
        Border artLiftTarget,
        Border edgeRing,
        Button? playBtn)
    {
        var (cardScale, _, _) = Motion.EnsureTransforms(card);
        var (_, _, artTrans) = Motion.EnsureTransforms(artLiftTarget);
        ScaleTransform? playScale = null;
        TranslateTransform? playTrans = null;
        if (playBtn != null)
        {
            (playScale, _, playTrans) = Motion.EnsureTransforms(playBtn);
            playBtn.Visibility = Visibility.Visible;
            playBtn.Opacity = 0.0;
            playBtn.IsHitTestVisible = false;
            playTrans.Y = 8.0;
            playScale.ScaleX = playScale.ScaleY = 0.90;
        }

        card.MouseEnter += (_, _) =>
        {
            Motion.AnimateOpacity(hoverLayer, 1.0, Motion.FastMs, MotionEase.Decelerate);
            Motion.AnimateOpacity(edgeRing, 1.0, Motion.FastMs, MotionEase.Decelerate);
            Motion.AnimateProperty(artTrans, TranslateTransform.YProperty, -2.5, Motion.FastMs, MotionEase.Decelerate);
            if (playBtn != null && playTrans != null && playScale != null)
            {
                playBtn.IsHitTestVisible = true;
                Motion.AnimateOpacity(playBtn, 1.0, 150.0, MotionEase.Decelerate);
                Motion.AnimateProperty(playTrans, TranslateTransform.YProperty, 0.0, 150.0, MotionEase.Decelerate);
                Motion.AnimateProperty(playScale, ScaleTransform.ScaleXProperty, 1.0, 150.0, MotionEase.Decelerate);
                Motion.AnimateProperty(playScale, ScaleTransform.ScaleYProperty, 1.0, 150.0, MotionEase.Decelerate);
            }
        };

        card.MouseLeave += (_, _) =>
        {
            Motion.AnimateOpacity(hoverLayer, 0.0, Motion.FastMs, MotionEase.Standard);
            Motion.AnimateOpacity(edgeRing, 0.0, Motion.FastMs, MotionEase.Standard);
            Motion.AnimateProperty(artTrans, TranslateTransform.YProperty, 0.0, Motion.FastMs, MotionEase.Standard);
            Motion.AnimateProperty(cardScale, ScaleTransform.ScaleXProperty, 1.0, 140.0, MotionEase.Decelerate);
            Motion.AnimateProperty(cardScale, ScaleTransform.ScaleYProperty, 1.0, 140.0, MotionEase.Decelerate);
            if (playBtn != null && playTrans != null && playScale != null)
            {
                playBtn.IsHitTestVisible = false;
                Motion.AnimateOpacity(playBtn, 0.0, Motion.FastMs, MotionEase.Accelerate);
                Motion.AnimateProperty(playTrans, TranslateTransform.YProperty, 6.0, Motion.FastMs, MotionEase.Accelerate);
                Motion.AnimateProperty(playScale, ScaleTransform.ScaleXProperty, 0.90, Motion.FastMs, MotionEase.Accelerate);
                Motion.AnimateProperty(playScale, ScaleTransform.ScaleYProperty, 0.90, Motion.FastMs, MotionEase.Accelerate);
            }
        };

        card.MouseLeftButtonDown += (_, _) =>
        {
            Motion.AnimateProperty(artTrans, TranslateTransform.YProperty, 0.0, 80.0, MotionEase.Accelerate);
            Motion.AnimateProperty(cardScale, ScaleTransform.ScaleXProperty, 0.985, 80.0, MotionEase.Accelerate);
            Motion.AnimateProperty(cardScale, ScaleTransform.ScaleYProperty, 0.985, 80.0, MotionEase.Accelerate);
        };

        card.MouseLeftButtonUp += (_, _) =>
        {
            Motion.AnimateProperty(artTrans, TranslateTransform.YProperty, card.IsMouseOver ? -2.5 : 0.0, 150.0, MotionEase.Decelerate);
            Motion.AnimateProperty(cardScale, ScaleTransform.ScaleXProperty, 1.0, 150.0, MotionEase.Decelerate);
            Motion.AnimateProperty(cardScale, ScaleTransform.ScaleYProperty, 1.0, 150.0, MotionEase.Decelerate);
        };
    }

    public static Border CreateMediaCard(CardItem item, Action<CardItem>? onClick, Action<CardItem>? onPlay)
    {
        bool isArtist = item.Kind == CardKind.Artist;
        var card = new Border
        {
            Width = 176,
            Margin = new Thickness(0, 0, 14, 14),
            Background = Brushes.Transparent,
            Cursor = Cursors.Hand,
            Focusable = true,
            FocusVisualStyle = FocusScopeHelper.CreateAccentFocusVisualStyle(8, -2)
        }.Radius("RadiusSurface");

        var cardGrid = new Grid();
        var hoverLayer = new Border
        {
            Opacity = 0.0,
            IsHitTestVisible = false
        }.Bg("OverlayHover").Radius("RadiusSurface");
        cardGrid.Children.Add(hoverLayer);

        card.GotKeyboardFocus += (_, _) => Motion.AnimateOpacity(hoverLayer, 1.0, Motion.FastMs);
        card.LostKeyboardFocus += (_, _) => { if (!card.IsMouseOver) Motion.AnimateOpacity(hoverLayer, 0.0, Motion.FastMs); };
        card.KeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter || e.Key == Key.Space)
            {
                if (Keyboard.Modifiers.HasFlag(ModifierKeys.Control) && onPlay != null) onPlay(item);
                else onClick?.Invoke(item);
                e.Handled = true;
            }
            else if (e.Key == Key.Apps || (e.Key == Key.F10 && Keyboard.Modifiers.HasFlag(ModifierKeys.Shift)))
            {
                if (card.ContextMenu != null)
                {
                    card.ContextMenu.PlacementTarget = card;
                    card.ContextMenu.IsOpen = true;
                    e.Handled = true;
                }
            }
        };

        var stack = new StackPanel { Margin = new Thickness(10) };
        var artWrap = new Grid { Width = 156, Height = 156 };

        var artBorder = new Border
        {
            Width = 156,
            Height = 156,
            ClipToBounds = true,
            Child = LoadArt(item.Images, 300)
        }.Bg("BgRaised");
        if (isArtist) artBorder.CornerRadius = new CornerRadius(9999);
        else artBorder.Radius("RadiusArt");
        artBorder.ClipRounded(isArtist);
        if (item.Kind is CardKind.Album or CardKind.Playlist or CardKind.Artist && !string.IsNullOrEmpty(item.Id))
            PageMotion.MatchReverseTarget(artBorder, PageMotion.CoverKey(item.Kind, item.Id), isArtist);
        artWrap.Children.Add(artBorder);

        var edgeRing = new Border
        {
            Width = 156,
            Height = 156,
            BorderThickness = new Thickness(1.2),
            Opacity = 0.0,
            IsHitTestVisible = false
        };
        if (isArtist)
        {
            edgeRing.CornerRadius = new CornerRadius(9999);
            edgeRing.Border("AccentBase");
        }
        else
        {
            edgeRing.Radius("RadiusArt").Border("HairStrong");
        }
        artWrap.Children.Add(edgeRing);

        var playBtn = new Button
        {
            Width = 44,
            Height = 44,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 10, 10),
            Content = new SvgIcon { IconName = "play", IconSize = 16, Width = 16, Height = 16 }.Tint("AccentOnAccent")
        };
        playBtn.SetResourceReference(FrameworkElement.StyleProperty, "SolidPlayCircle");
        playBtn.Click += (_, e) => { e.Handled = true; onPlay?.Invoke(item); };
        artWrap.Children.Add(playBtn);

        stack.Children.Add(artWrap);
        stack.Children.Add(new TextBlock
        {
            Text = item.Title,
            FontWeight = FontWeights.SemiBold,
            FontSize = 14,
            TextTrimming = TextTrimming.CharacterEllipsis,
            TextAlignment = isArtist ? TextAlignment.Center : TextAlignment.Left,
            Margin = new Thickness(0, 10, 0, 2)
        }.Font("FontDisplay").Fg("FgPrimary"));
        stack.Children.Add(new TextBlock
        {
            Text = isArtist && string.IsNullOrWhiteSpace(item.Subtitle) ? "Artist" : item.Subtitle,
            FontSize = 12,
            TextTrimming = TextTrimming.CharacterEllipsis,
            TextAlignment = isArtist ? TextAlignment.Center : TextAlignment.Left
        }.Font("FontDisplay").Fg("FgSecondary"));

        cardGrid.Children.Add(stack);
        card.Child = cardGrid;

        AttachCardMotionAndPlay(card, hoverLayer, artBorder, edgeRing, playBtn);

        bool canHoldPreview = item.Track != null
            || (item.Kind is CardKind.Album or CardKind.Playlist or CardKind.Artist && !string.IsNullOrEmpty(item.Id));

        if (canHoldPreview)
        {
            DispatcherTimer? cHold = null;
            bool cPrev = false;
            card.MouseLeftButtonDown += (_, _) =>
            {
                cPrev = false;
                if (AppSettings.Current.PreviewMode != "hold") return;
                cHold?.Stop();
                cHold = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(350) };
                cHold.Tick += async (_, _) =>
                {
                    cHold.Stop();
                    cPrev = true;
                    if (item.Track != null)
                    {
                        await AppController.Current.Player.StartPreviewAsync(item.Track);
                    }
                    else
                    {
                        AppController.Current.Player.BeginCollectionPreviewLoading(item.Title);
                        var picked = await AppController.Current.ResolveCardPreviewTrackAsync(item);
                        if (!cPrev) return;
                        if (picked != null)
                            await AppController.Current.Player.StartPreviewAsync(picked, item.Title);
                        else
                        {
                            AppController.Current.Player.StopPreview();
                            AppController.Current.Toast(I18n.Tr("Şarkı yok"));
                        }
                    }
                };
                cHold.Start();
            };
            card.MouseLeave += (_, _) =>
            {
                cHold?.Stop();
                if (cPrev) { cPrev = false; AppController.Current.Player.StopPreview(); }
            };
            card.MouseLeftButtonUp += (_, _) =>
            {
                cHold?.Stop();
                if (cPrev)
                {
                    cPrev = false;
                    AppController.Current.Player.StopPreview();
                    return;
                }
                if (item.Kind is CardKind.Album or CardKind.Playlist or CardKind.Artist && !string.IsNullOrEmpty(item.Id))
                    PageMotion.ArmCover(artBorder, PageMotion.CoverKey(item.Kind, item.Id), isArtist);
                onClick?.Invoke(item);
            };
        }
        else
        {
            card.MouseLeftButtonUp += (_, _) =>
            {
                if (item.Kind is CardKind.Album or CardKind.Playlist or CardKind.Artist && !string.IsNullOrEmpty(item.Id))
                    PageMotion.ArmCover(artBorder, PageMotion.CoverKey(item.Kind, item.Id), isArtist);
                onClick?.Invoke(item);
            };
        }

        // Right-click ContextMenu
        var cardCm = new ContextMenu();
        var miOpen = new MenuItem { Header = I18n.Tr("Open") };
        miOpen.Click += (_, _) => onClick?.Invoke(item);
        cardCm.Items.Add(miOpen);
        if (onPlay != null)
        {
            var miPlay = new MenuItem { Header = I18n.Tr("Play") };
            miPlay.Click += (_, _) => onPlay(item);
            cardCm.Items.Add(miPlay);
        }
        bool pinned = AppController.Current.IsPinnedToHome(item.Id);
        var miPin = new MenuItem { Header = I18n.Tr(pinned ? "Unpin from Home" : "Pin to Home") };
        miPin.Click += (_, _) => AppController.Current.TogglePinToHome(item);
        cardCm.Items.Add(miPin);
        var miCopy = new MenuItem { Header = "Copy Reference / ID" };
        miCopy.Click += (_, _) =>
        {
            var url = item.Kind switch
            {
                CardKind.Track when !string.IsNullOrEmpty(item.Track?.VideoId) => $"https://music.youtube.com/watch?v={item.Track.VideoId}",
                CardKind.Playlist when item.Id.StartsWith("ytm:playlist:", StringComparison.OrdinalIgnoreCase) => $"https://music.youtube.com/playlist?list={item.Id["ytm:playlist:".Length..].TrimStart('V', 'L')}",
                CardKind.Artist when !item.Id.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase) => $"https://music.youtube.com/channel/{item.Id}",
                _ => item.Id
            };
            Clipboard.SetText(url);
            AppController.Current.Toast("Copied link to clipboard");
        };
        cardCm.Items.Add(miCopy);
        if (item.Kind is CardKind.Album or CardKind.Artist or CardKind.Playlist && !item.Id.StartsWith("local:", StringComparison.OrdinalIgnoreCase))
        {
            var miRadio = new MenuItem { Header = "Start Radio" };
            miRadio.Click += async (_, _) =>
            {
                AppController.Current.Toast($"Starting radio for {item.Title}...");
                var recs = item.Id.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn
                    ? await AppController.Current.SpotifyApi.GetRadioTracksAsync(item.Id)
                    : await AppController.Current.YtMusic.GetCollectionRadioAsync(item.Id);
                if (recs.Count > 0)
                    AppController.Current.Player.PlayContext(recs, 0, new PlayContext { Kind = "radio", Id = item.Id, Name = $"{item.Title} Radio" });
                else
                    AppController.Current.Toast($"No radio stations found for {item.Title}");
            };
            cardCm.Items.Add(miRadio);
        }
        card.ContextMenu = cardCm;

        return card;
    }

    public static Border CreateListRowCard(CardItem item, Action<CardItem>? onClick, Action<CardItem>? onPlay)
    {
        var row = new Border
        {
            Height = 56,
            Margin = new Thickness(0, 0, 0, 4),
            Background = Brushes.Transparent,
            Cursor = Cursors.Hand
        }.Radius("RadiusSurface");

        var grid = new Grid();
        var hoverBg = new Border { Opacity = 0.0, IsHitTestVisible = false }.Bg("OverlayHover").Radius("RadiusSurface");
        grid.Children.Add(hoverBg);

        var dp = new DockPanel { Margin = new Thickness(12, 0, 12, 0) };
        var art = new Border
        {
            Width = 40,
            Height = 40,
            ClipToBounds = true,
            VerticalAlignment = VerticalAlignment.Center,
            Child = LoadArt(item.Images, 120)
        }.Bg("BgRaised");
        if (item.Kind == CardKind.Artist) art.CornerRadius = new CornerRadius(20);
        else art.Radius("RadiusArt");
        art.ClipRounded(item.Kind == CardKind.Artist);
        DockPanel.SetDock(art, Dock.Left);
        dp.Children.Add(art);

        if (onPlay != null)
        {
            var playBtn = new Button
            {
                Height = 32,
                Padding = new Thickness(12, 0, 12, 0),
                Content = "Play",
                VerticalAlignment = VerticalAlignment.Center
            };
            playBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
            DockPanel.SetDock(playBtn, Dock.Right);
            playBtn.Click += (_, e) => { e.Handled = true; onPlay(item); };
            dp.Children.Add(playBtn);
        }

        var sp = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(14, 0, 12, 0) };
        sp.Children.Add(new TextBlock { Text = item.Title, FontWeight = FontWeights.SemiBold, FontSize = 14, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgPrimary"));
        sp.Children.Add(new TextBlock { Text = item.Subtitle, FontSize = 12, TextTrimming = TextTrimming.CharacterEllipsis }.Font("FontDisplay").Fg("FgSecondary"));
        dp.Children.Add(sp);
        grid.Children.Add(dp);
        row.Child = grid;

        row.MouseEnter += (_, _) => Motion.AnimateOpacity(hoverBg, 1.0, Motion.FastMs, MotionEase.Decelerate);
        row.MouseLeave += (_, _) => Motion.AnimateOpacity(hoverBg, 0.0, Motion.FastMs, MotionEase.Standard);
        row.MouseLeftButtonUp += (_, _) =>
        {
            if (item.Kind is CardKind.Album or CardKind.Playlist or CardKind.Artist && !string.IsNullOrEmpty(item.Id))
                PageMotion.ArmCover(art, PageMotion.CoverKey(item.Kind, item.Id), item.Kind == CardKind.Artist);
            onClick?.Invoke(item);
        };
        return row;
    }

    public static Border CreateTrackRow(
        Track track,
        int index,
        List<Track> contextList,
        PlayContext playContext,
        bool showBpmKey = false)
    {
        bool compact = AppSettings.Current.CompactLists;
        var row = new Border
        {
            Height = compact ? 44 : 56,
            Background = Brushes.Transparent,
            Cursor = Cursors.Hand,
            Opacity = AppController.Current.Player.ShouldSkip(track) ? 0.38 : 1.0
        }.Radius("RadiusSurface");

        var rootGrid = new Grid();
        var hoverBg = new Border { Opacity = 0.0, IsHitTestVisible = false }.Bg("OverlayHover").Radius("RadiusSurface");
        rootGrid.Children.Add(hoverBg);

        var grid = new Grid { Margin = new Thickness(12, 0, 12, 0) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(36) });  // # / EQ
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(48) });  // Art
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(2, GridUnitType.Star) }); // Title/Artist
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1.2, GridUnitType.Star) }); // Album
        if (showBpmKey)
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(95) }); // BPM/Key
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(38) }); // Like
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(64) }); // Duration

        var numHost = new Grid { VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        var numTxt = new TextBlock
        {
            Text = (index + 1).ToString(),
            FontSize = 12,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        }.Font("FontMono").Fg("FgTertiary");
        var eqBars = new EqualizerBars { Visibility = Visibility.Collapsed };
        numHost.Children.Add(numTxt);
        numHost.Children.Add(eqBars);
        Grid.SetColumn(numHost, 0);
        grid.Children.Add(numHost);

        var art = new Border
        {
            Width = compact ? 32 : 40,
            Height = compact ? 32 : 40,
            ClipToBounds = true,
            Child = LoadArt(track.Album.Images, 120)
        }.Bg("BgRaised").Radius("RadiusArt").ClipRounded(false);
        Grid.SetColumn(art, 1);
        grid.Children.Add(art);

        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 12, 0) };
        var titleRow = new StackPanel { Orientation = Orientation.Horizontal };
        var titleTb = new TextBlock
        {
            Text = track.Name,
            FontWeight = FontWeights.SemiBold,
            FontSize = 14,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgPrimary");
        titleRow.Children.Add(titleTb);

        if (track.Recommended)
        {
            titleRow.Children.Add(new Border
            {
                Padding = new Thickness(5, 1, 5, 1),
                Margin = new Thickness(6, 0, 0, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Child = new TextBlock { Text = "RECOMMENDED", FontSize = 9, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("AccentBase")
            }.Bg("AccentTint12").Radius("RadiusBadge"));
        }
        if (track.ExplicitContent)
        {
            titleRow.Children.Add(new Border
            {
                Padding = new Thickness(4, 1, 4, 1),
                Margin = new Thickness(6, 0, 0, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Child = new TextBlock { Text = "E", FontSize = 9, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("FgSecondary")
            }.Bg("BgElevated").Radius("RadiusBadge"));
        }
        if (AppController.Current.ContentFilter.ShouldMarkTrack(track))
        {
            track.IsAiArtist = true;
            titleRow.Children.Add(new Border
            {
                Padding = new Thickness(4, 1, 4, 1),
                Margin = new Thickness(6, 0, 0, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Child = new TextBlock { Text = "AI", FontSize = 9, FontWeight = FontWeights.Bold }.Font("FontMono").Fg("AccentBase")
            }.Bg("AccentTint12").Radius("RadiusBadge"));
        }
        info.Children.Add(titleRow);
        info.Children.Add(new TextBlock
        {
            Text = track.ArtistLine,
            FontSize = 12,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgSecondary"));
        Grid.SetColumn(info, 2);
        grid.Children.Add(info);

        var albumTxt = new TextBlock
        {
            Text = track.Album.Name,
            FontSize = 13,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 0, 12, 0)
        }.Font("FontDisplay").Fg("FgSecondary");
        Grid.SetColumn(albumTxt, 3);
        grid.Children.Add(albumTxt);

        int colOffset = 4;
        if (showBpmKey)
        {
            var keyText = AppSettings.Current.KeyNotation == "musical" ? track.MusicalKey : track.CamelotKey;
            var bpmTxt = new TextBlock
            {
                Text = track.Bpm.HasValue ? $"{track.Bpm:0} · {keyText ?? "-"}" : "-",
                FontSize = 11,
                VerticalAlignment = VerticalAlignment.Center
            }.Font("FontMono").Fg("FgTertiary");
            Grid.SetColumn(bpmTxt, colOffset++);
            grid.Children.Add(bpmTxt);
        }

        var heartIcon = new SvgIcon
        {
            IconName = AppController.Current.IsTrackLiked(track) ? "heart-filled" : "heart",
            IconSize = 16,
            Width = 16,
            Height = 16
        }.Tint(AppController.Current.IsTrackLiked(track) ? "AccentBase" : "FgTertiary");

        var heartBtn = new Button
        {
            Width = 32,
            Height = 32,
            Padding = new Thickness(0),
            Content = heartIcon
        };
        heartBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        heartBtn.Click += (_, e) =>
        {
            e.Handled = true;
            AppController.Current.ToggleLike(track);
            bool liked = AppController.Current.IsTrackLiked(track);
            heartIcon.IconName = liked ? "heart-filled" : "heart";
            heartIcon.Tint(liked ? "AccentBase" : "FgTertiary");
            Motion.PulseHeart(heartIcon, liked);
        };
        Grid.SetColumn(heartBtn, colOffset++);
        grid.Children.Add(heartBtn);

        var durTxt = new TextBlock
        {
            Text = FormatDuration(track.DurationMs),
            FontSize = 12,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Center
        }.Font("FontMono").Fg("FgSecondary");
        Grid.SetColumn(durTxt, colOffset);
        grid.Children.Add(durTxt);

        void SyncActiveState()
        {
            var p = AppController.Current.Player;
            bool isActive = p.CurrentTrack != null && p.CurrentTrack.Id == track.Id;
            bool isPlaying = isActive && p.Status == PlaybackStatus.Playing;
            numTxt.Visibility = isActive ? Visibility.Collapsed : Visibility.Visible;
            eqBars.Visibility = isActive ? Visibility.Visible : Visibility.Collapsed;
            eqBars.IsPlaying = isPlaying;
            titleTb.Fg(isActive ? "AccentBase" : "FgPrimary");
        }
        void OnPlayerUpdate() => row.Dispatcher.InvokeAsync(SyncActiveState);
        void OnTrackUpdate(Track? _) => row.Dispatcher.InvokeAsync(SyncActiveState);
        SyncActiveState();
        row.Loaded += (_, _) =>
        {
            AppController.Current.Player.OnChanged += OnPlayerUpdate;
            AppController.Current.Player.OnTrackChanged += OnTrackUpdate;
            SyncActiveState();
        };
        row.Unloaded += (_, _) =>
        {
            AppController.Current.Player.OnChanged -= OnPlayerUpdate;
            AppController.Current.Player.OnTrackChanged -= OnTrackUpdate;
        };

        rootGrid.Children.Add(grid);
        row.Child = rootGrid;

        row.MouseEnter += (_, _) => Motion.AnimateOpacity(hoverBg, 1.0, Motion.FastMs, MotionEase.Decelerate);

        DispatcherTimer? holdTimer = null;
        bool pressedOnRow = false;
        bool previewTriggered = false;
        bool dragged = false;
        Point dragStart = default;

        row.MouseLeave += (_, _) =>
        {
            Motion.AnimateOpacity(hoverBg, 0.0, Motion.FastMs, MotionEase.Standard);
            pressedOnRow = false;
            holdTimer?.Stop();
            if (previewTriggered || AppController.Current.Player.IsPreviewing)
            {
                previewTriggered = false;
                AppController.Current.Player.StopPreview();
            }
        };
        row.MouseLeftButtonDown += (_, e) =>
        {
            pressedOnRow = true;
            previewTriggered = false;
            dragged = false;
            dragStart = e.GetPosition(row);
            if (AppSettings.Current.PreviewMode != "hold") return;
            holdTimer?.Stop();
            holdTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(380) };
            holdTimer.Tick += async (_, _) =>
            {
                holdTimer.Stop();
                previewTriggered = true;
                await AppController.Current.Player.StartPreviewAsync(track);
            };
            holdTimer.Start();
        };
        row.MouseMove += (_, e) =>
        {
            if (!pressedOnRow || e.LeftButton != MouseButtonState.Pressed || dragged) return;
            var pos = e.GetPosition(row);
            if (Math.Abs(pos.X - dragStart.X) > 14 || Math.Abs(pos.Y - dragStart.Y) > 14)
            {
                dragged = true;
                holdTimer?.Stop();
                if (previewTriggered) AppController.Current.Player.StopPreview();
                DragGhostOverlay.ShowTracks([track]);
                try
                {
                    DragDrop.DoDragDrop(row, new DataObject("OmniTuneTrack", track), DragDropEffects.Copy);
                }
                finally
                {
                    DragGhostOverlay.HideCurrent();
                }
            }
        };
        row.MouseLeftButtonUp += (_, _) =>
        {
            pressedOnRow = false;
            holdTimer?.Stop();
            if (dragged) return;
            if (previewTriggered)
            {
                AppController.Current.Player.StopPreview();
                return;
            }
            AppController.Current.Player.PlayContext(contextList, index, playContext);
        };

        // Lazily populate rich context menu only when user right-clicks (zero overhead on load)
        var lazyMenu = new ContextMenu();
        row.ContextMenu = lazyMenu;
        row.ContextMenuOpening += (_, _) =>
        {
            if (lazyMenu.Items.Count == 0)
            {
                var built = BuildTrackContextMenu(track);
                var items = new List<object>();
                foreach (var it in built.Items) items.Add(it);
                built.Items.Clear();
                foreach (var it in items) lazyMenu.Items.Add(it);
            }
        };
        return row;
    }

    public static ContextMenu BuildTrackContextMenu(Track track)
    {
        var cm = new ContextMenu();

        void AddItem(string header, Action act)
        {
            var mi = new MenuItem { Header = header };
            mi.Click += (_, _) => act();
            cm.Items.Add(mi);
        }

        AddItem(I18n.Tr("Play Next"), () => { AppController.Current.Player.PlayNext(track); AppController.Current.Toast(I18n.Tr("Sıradaki olarak eklendi")); });
        AddItem(I18n.Tr("Add to Queue"), () => { AppController.Current.Player.Enqueue([track]); AppController.Current.Toast(I18n.Tr("Sıraya eklendi")); });
        AddItem(I18n.Tr("Start Track Radio"), async () =>
        {
            var recs = AppController.Current.IsSpotifyLoggedIn && track.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase)
                ? await AppController.Current.SpotifyApi.GetRadioTracksAsync(track.Id)
                : await AppController.Current.YouTube.GetRadioRecommendationsAsync(track, default);
            if (recs.Count == 0 && track.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase))
                recs = await AppController.Current.YouTube.GetRadioRecommendationsAsync(track, default);
            if (recs.Count > 0)
            {
                if (recs.All(r => r.Id != track.Id)) recs.Insert(0, track);
                AppController.Current.Player.PlayContext(recs, 0, new PlayContext { Kind = "radio", Id = track.Id, Name = $"{track.Name} Radio" });
            }
        });
        cm.Items.Add(new Separator());
        AddItem(AppController.Current.IsTrackLiked(track) ? "Remove from Liked Songs" : "Save to Liked Songs", () => AppController.Current.ToggleLike(track));
        AddItem("Download Offline (with Tags & .lrc)", () => { AppController.Current.Downloads.QueueDownload(track); AppController.Current.Toast($"Downloading {track.Name}..."); });
        if (AppController.Current.Downloads.Collections.Count > 0)
        {
            var addDlCol = new MenuItem { Header = "Download to Folder" };
            foreach (var col in AppController.Current.Downloads.Collections)
            {
                var sub = new MenuItem { Header = col.Name };
                sub.Click += (_, _) => { AppController.Current.Downloads.QueueDownload(track, col.Id); AppController.Current.Toast($"Added '{track.Name}' to folder '{col.Name}'"); };
                addDlCol.Items.Add(sub);
            }
            cm.Items.Add(addDlCol);
        }
        if (AppController.Current.DownloadSync.IsWanted(track.Id))
            AddItem("Exclude from Offline Sync", () => { AppController.Current.DownloadSync.ExcludeTrack(track); AppController.Current.Toast($"Excluded '{track.Name}' from sync"); });

        var addPl = new MenuItem { Header = "Add to Local Playlist" };
        foreach (var pl in AppController.Current.LocalLibrary.LocalPlaylists)
        {
            var sub = new MenuItem { Header = pl.Name };
            sub.Click += (_, _) =>
            {
                AppController.Current.LocalLibrary.AddTracksToLocalPlaylist(pl.Id, [track]);
                AppController.Current.Toast($"Added to {pl.Name}");
            };
            addPl.Items.Add(sub);
        }
        var newPlItem = new MenuItem { Header = "+ Create New Playlist..." };
        newPlItem.Click += (_, _) =>
        {
            AppController.Current.LocalLibrary.CreateLocalPlaylist(track.Name, [track]);
            AppController.Current.Toast($"Created playlist '{track.Name}'");
        };
        addPl.Items.Add(newPlItem);
        cm.Items.Add(addPl);

        if (AppController.Current.IsSpotifyLoggedIn && track.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase))
        {
            var addSp = new MenuItem { Header = "Add to Spotify Playlist" };
            var myId = AppController.Current.SpotifySession.ActiveAccount?.AccountId ?? "";
            foreach (var sp in AppController.Current.SpotifySession.Library.Playlists.Where(p => string.IsNullOrEmpty(p.OwnerId) || string.IsNullOrEmpty(myId) || string.Equals(p.OwnerId, myId, StringComparison.OrdinalIgnoreCase)))
            {
                var sub = new MenuItem { Header = sp.Name };
                sub.Click += async (_, _) =>
                {
                    bool ok = await AppController.Current.SpotifyApi.AddToPlaylistAsync(sp.Id, [track.Id]);
                    AppController.Current.Toast(ok ? $"Added to {sp.Name}" : $"Could not add to {sp.Name}");
                };
                addSp.Items.Add(sub);
            }
            var newSp = new MenuItem { Header = "+ Create Spotify Playlist..." };
            newSp.Click += async (_, _) =>
            {
                var uri = await AppController.Current.SpotifyApi.CreatePlaylistAsync(track.Name);
                if (!string.IsNullOrEmpty(uri))
                {
                    await AppController.Current.SpotifyApi.AddToPlaylistAsync(uri, [track.Id]);
                    _ = AppController.Current.SpotifySession.ReloadLibraryAsync();
                    AppController.Current.Toast($"Created Spotify playlist '{track.Name}'");
                }
            };
            addSp.Items.Add(newSp);
            cm.Items.Add(addSp);
        }

        cm.Items.Add(new Separator());
        if (!string.IsNullOrEmpty(track.LocalPath))
            AddItem("Edit Tags & Cover...", () => ExtraFeatures.ShowTagEditorDialog(Application.Current.MainWindow, [track]));
        AddItem(I18n.Tr("Preview 20s"), () => _ = AppController.Current.Player.StartPreviewAsync(track));
        var primaryArtist = track.Artists.FirstOrDefault(a => !string.IsNullOrWhiteSpace(a.Name));
        if (primaryArtist != null)
        {
            var verdict = AppController.Current.ContentFilter.CheckArtist(primaryArtist);
            bool isAi = OmniTune.Services.Social.ContentFilterService.IsCertain(verdict);
            AddItem(isAi ? $"Mark '{primaryArtist.Name}' as Not AI" : $"Mark '{primaryArtist.Name}' as AI", () =>
            {
                AppController.Current.ContentFilter.SetCorrection(primaryArtist, !isAi);
                track.IsAiArtist = !isAi;
                AppController.Current.Toast(!isAi
                    ? $"Marked {primaryArtist.Name} as AI-generated"
                    : $"Marked {primaryArtist.Name} as human artist");
                AppController.Current.RefreshCurrentRoute();
            });
            if (verdict is OmniTune.Services.Social.AiVerdict.MarkedAi or OmniTune.Services.Social.AiVerdict.MarkedNotAi)
            {
                AddItem($"Clear AI override ({primaryArtist.Name})", () =>
                {
                    AppController.Current.ContentFilter.SetCorrection(primaryArtist, null);
                    AppController.Current.ContentFilter.AnnotateTrack(track);
                    AppController.Current.RefreshCurrentRoute();
                });
            }
        }
        AddItem(I18n.Tr("Credits..."), () => TrackMetadataModals.ShowCreditsModal(Application.Current.MainWindow, track));
        AddItem(I18n.Tr("Song Info..."), () => TrackMetadataModals.ShowSongInfoModal(Application.Current.MainWindow, track));
        AddItem(I18n.Tr("Create Station from Song..."), () =>
            RadioAndConcertsPages.ShowStationBuilderDialog(Application.Current.MainWindow, null, new StationSeed
            {
                Kind = StationSeedKind.Track,
                Id = track.Id,
                Name = track.Name,
                ArtistName = track.ArtistLine
            }));
        bool snoozed = AppController.Current.Player.IsSnoozed(track, out _);
        AddItem(snoozed ? I18n.Tr("Unsnooze") : I18n.Tr("Snooze for 30 Days"), () =>
        {
            if (snoozed)
            {
                AppController.Current.Player.UnsnoozeTrack(track.Id);
                AppController.Current.Toast($"Unsnoozed {track.Name}");
            }
            else
            {
                AppController.Current.Player.SnoozeTrack30Days(track);
                AppController.Current.Toast($"Snoozed {track.Name} for 30 days");
            }
            AppController.Current.RefreshCurrentRoute();
        });
        AddItem(I18n.Tr("Block Song"), () => { AppController.Current.Player.BlacklistTrack(track.Id); AppController.Current.Toast($"Blocked {track.Name}"); });
        return cm;
    }

    public static UIElement BuildCollapsingHeader(string kindLabel, string title, string subtitle, IReadOnlyList<MediaImage>? cover,
        Action onPlayAll, Action? onSmartReorder = null, Action? onExport = null,
        Action? onEnhance = null, bool isEnhanced = false,
        Action? onOfflineSync = null, bool isOfflineSynced = false,
        Action? onRadio = null, string? coverFlightKey = null, Action? onEdit = null)
    {
        var wrap = new Border
        {
            Padding = new Thickness(0, 0, 0, 24),
            BorderThickness = new Thickness(0, 0, 0, 1),
            Margin = new Thickness(0, 0, 0, 20)
        }.Border("HairSubtle");

        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(232) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var coverBox = new Border
        {
            Width = 232,
            Height = 232,
            ClipToBounds = true,
            Child = LoadArt(cover, 500)
        }.Bg("BgRaised").Radius("RadiusArt").ClipRounded(false);
        if (!string.IsNullOrEmpty(coverFlightKey))
            PageMotion.RegisterTarget(coverBox, coverFlightKey, isCircle: false);

        var (_, _, coverParallax) = Motion.EnsureTransforms(coverBox);
        ScrollViewer? hookedSv = null;
        void OnHeaderScroll(object? s, ScrollChangedEventArgs _)
        {
            if (hookedSv == null) return;
            double off = Math.Max(0.0, hookedSv.VerticalOffset);
            coverParallax.Y = Math.Min(34.0, off * 0.24);
            coverBox.Opacity = 1.0 - Math.Clamp(off / 260.0, 0.0, 0.45);
        }
        wrap.Loaded += (_, _) =>
        {
            DependencyObject? cur = wrap;
            while (cur != null && cur is not ScrollViewer)
                cur = VisualTreeHelper.GetParent(cur);
            if (cur is ScrollViewer sv && hookedSv == null)
            {
                hookedSv = sv;
                hookedSv.ScrollChanged += OnHeaderScroll;
            }
        };
        wrap.Unloaded += (_, _) =>
        {
            if (hookedSv != null)
            {
                hookedSv.ScrollChanged -= OnHeaderScroll;
                hookedSv = null;
            }
        };

        Grid.SetColumn(coverBox, 0);
        grid.Children.Add(coverBox);

        var right = new StackPanel { VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(32, 0, 0, 0) };
        right.Children.Add(MonoLabel(kindLabel));
        right.Children.Add(new TextBlock
        {
            Text = title,
            FontSize = 48,
            FontWeight = FontWeights.ExtraBold,
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(0, 6, 0, 8)
        }.Font("FontDisplay").Fg("FgPrimary"));
        right.Children.Add(new TextBlock
        {
            Text = subtitle,
            FontSize = 14,
            Margin = new Thickness(0, 0, 0, 20)
        }.Font("FontDisplay").Fg("FgSecondary"));

        var actions = new StackPanel { Orientation = Orientation.Horizontal };
        var playBtn = new Button { Content = "Play", Margin = new Thickness(0, 0, 12, 0) };
        playBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillPrimaryButton");
        playBtn.Click += (_, _) => onPlayAll();
        actions.Children.Add(playBtn);

        if (onEnhance != null)
        {
            var enhBtn = new Button { Content = isEnhanced ? "Enhanced" : "Enhance", Margin = new Thickness(0, 0, 12, 0) };
            enhBtn.SetResourceReference(FrameworkElement.StyleProperty, isEnhanced ? "PillPrimaryButton" : "PillSecondaryButton");
            enhBtn.Click += (_, _) => onEnhance();
            actions.Children.Add(enhBtn);
        }
        if (onRadio != null)
        {
            var radBtn = new Button { Content = "Radio", Margin = new Thickness(0, 0, 12, 0) };
            radBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            radBtn.Click += (_, _) => onRadio();
            actions.Children.Add(radBtn);
        }
        if (onOfflineSync != null)
        {
            var syncBtn = new Button { Content = isOfflineSynced ? "Offline Synced" : "Make Offline", Margin = new Thickness(0, 0, 12, 0) };
            syncBtn.SetResourceReference(FrameworkElement.StyleProperty, isOfflineSynced ? "PillPrimaryButton" : "PillSecondaryButton");
            syncBtn.Click += (_, _) => onOfflineSync();
            actions.Children.Add(syncBtn);
        }
        if (onSmartReorder != null)
        {
            var smartBtn = new Button { Content = "Smart Reorder", Margin = new Thickness(0, 0, 12, 0) };
            smartBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            smartBtn.Click += (_, _) => onSmartReorder();
            actions.Children.Add(smartBtn);
        }
        if (onExport != null)
        {
            var expBtn = new Button { Content = "Export", Margin = new Thickness(0, 0, onEdit != null ? 12 : 0, 0) };
            expBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            expBtn.Click += (_, _) => onExport();
            actions.Children.Add(expBtn);
        }
        if (onEdit != null)
        {
            var editBtn = new Button { Content = I18n.Tr("Edit Details...") };
            editBtn.SetResourceReference(FrameworkElement.StyleProperty, "PillSecondaryButton");
            editBtn.Click += (_, _) => onEdit();
            actions.Children.Add(editBtn);
        }

        right.Children.Add(actions);
        Grid.SetColumn(right, 1);
        grid.Children.Add(right);
        wrap.Child = grid;
        return wrap;
    }

    public static Border CreateSpecialCard(
        string title,
        string subtitle,
        string iconName,
        bool accentTile,
        Action onClick,
        Action? onPlay = null)
    {
        var card = new Border
        {
            Width = 176,
            Margin = new Thickness(0, 0, 14, 14),
            Background = Brushes.Transparent,
            Cursor = Cursors.Hand,
            Focusable = true,
            FocusVisualStyle = FocusScopeHelper.CreateAccentFocusVisualStyle(8, -2)
        }.Radius("RadiusSurface");

        var cardGrid = new Grid();
        var hoverLayer = new Border { Opacity = 0.0, IsHitTestVisible = false }.Bg("OverlayHover").Radius("RadiusSurface");
        cardGrid.Children.Add(hoverLayer);

        card.GotKeyboardFocus += (_, _) => Motion.AnimateOpacity(hoverLayer, 1.0, Motion.FastMs);
        card.LostKeyboardFocus += (_, _) => { if (!card.IsMouseOver) Motion.AnimateOpacity(hoverLayer, 0.0, Motion.FastMs); };
        card.KeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter || e.Key == Key.Space)
            {
                if (Keyboard.Modifiers.HasFlag(ModifierKeys.Control) && onPlay != null) onPlay();
                else onClick?.Invoke();
                e.Handled = true;
            }
        };

        var stack = new StackPanel { Margin = new Thickness(10) };
        var artWrap = new Grid { Width = 156, Height = 156 };
        var artBorder = new Border
        {
            Width = 156,
            Height = 156,
            BorderThickness = new Thickness(accentTile ? 0 : 1),
            Child = new SvgIcon
            {
                IconName = iconName,
                IconSize = 24,
                Width = 30,
                Height = 30
            }.Tint(accentTile ? "AccentOnAccent" : "FgTertiary")
        }.Bg(accentTile ? "AccentBase" : "BgRaised").Border("HairSubtle").Radius("RadiusArt");
        artWrap.Children.Add(artBorder);

        var edgeRing = new Border
        {
            Width = 156,
            Height = 156,
            BorderThickness = new Thickness(1.2),
            Opacity = 0.0,
            IsHitTestVisible = false
        }.Border("HairStrong").Radius("RadiusArt");
        artWrap.Children.Add(edgeRing);

        Button? playBtn = null;
        if (onPlay != null)
        {
            playBtn = new Button
            {
                Width = 44,
                Height = 44,
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Bottom,
                Margin = new Thickness(0, 0, 10, 10),
                Content = new SvgIcon { IconName = "play", IconSize = 16, Width = 16, Height = 16 }.Tint("AccentOnAccent")
            };
            playBtn.SetResourceReference(FrameworkElement.StyleProperty, "SolidPlayCircle");
            playBtn.Click += (_, e) => { e.Handled = true; onPlay(); };
            artWrap.Children.Add(playBtn);
        }

        stack.Children.Add(artWrap);
        stack.Children.Add(new TextBlock
        {
            Text = title,
            FontWeight = FontWeights.SemiBold,
            FontSize = 14,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 10, 0, 2)
        }.Font("FontDisplay").Fg("FgPrimary"));
        stack.Children.Add(new TextBlock
        {
            Text = subtitle,
            FontSize = 12,
            TextTrimming = TextTrimming.CharacterEllipsis
        }.Font("FontDisplay").Fg("FgSecondary"));

        cardGrid.Children.Add(stack);
        card.Child = cardGrid;

        AttachCardMotionAndPlay(card, hoverLayer, artBorder, edgeRing, playBtn);
        card.MouseLeftButtonUp += (_, _) => onClick();
        return card;
    }

    public static UIElement CreateHorizontalShelf(
        string title,
        string? metaLabel,
        string? actionLabel,
        Action? onAction,
        IReadOnlyList<UIElement> cards)
    {
        var section = new StackPanel { Margin = new Thickness(0, 6, 0, 22), ClipToBounds = false };

        var hdrRow = new DockPanel();
        var leftHdr = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Bottom };
        leftHdr.Children.Add(SectionTitle(title));
        if (!string.IsNullOrWhiteSpace(metaLabel))
        {
            leftHdr.Children.Add(new TextBlock
            {
                Text = metaLabel.ToUpperInvariant(),
                FontSize = 10.5,
                VerticalAlignment = VerticalAlignment.Bottom,
                Margin = new Thickness(12, 0, 0, 2)
            }.Font("FontMono").Fg("FgTertiary"));
        }
        hdrRow.Children.Add(leftHdr);

        if (!string.IsNullOrWhiteSpace(actionLabel) && onAction != null)
        {
            var act = new TextBlock
            {
                Text = actionLabel,
                FontSize = 12.5,
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Bottom,
                Cursor = Cursors.Hand
            }.Font("FontDisplay").Fg("FgSecondary");
            DockPanel.SetDock(act, Dock.Right);
            act.MouseEnter += (_, _) => act.Fg("FgPrimary");
            act.MouseLeave += (_, _) => act.Fg("FgSecondary");
            act.MouseLeftButtonUp += (_, _) => onAction();
            hdrRow.Children.Add(act);
        }
        section.Children.Add(hdrRow);

        section.Children.Add(new Border
        {
            Height = 1,
            Margin = new Thickness(0, 8, 0, 12),
            SnapsToDevicePixels = true
        }.Bg("HairSubtle"));

        var carouselGrid = new Grid { ClipToBounds = false };
        var strip = new StackPanel { Orientation = Orientation.Horizontal };
        foreach (var card in cards) strip.Children.Add(card);

        var sv = new ScrollViewer
        {
            Content = strip,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Hidden,
            VerticalScrollBarVisibility = ScrollBarVisibility.Disabled,
            PanningMode = PanningMode.HorizontalOnly,
            Focusable = false
        };
        carouselGrid.Children.Add(sv);

        static Border BuildArrowButton(string iconName, HorizontalAlignment align, Thickness margin)
        {
            return new Border
            {
                Width = 36,
                Height = 36,
                CornerRadius = new CornerRadius(18),
                BorderThickness = new Thickness(1),
                HorizontalAlignment = align,
                VerticalAlignment = VerticalAlignment.Top,
                Margin = margin,
                Cursor = Cursors.Hand,
                Opacity = 0,
                IsHitTestVisible = false,
                Effect = new System.Windows.Media.Effects.DropShadowEffect
                {
                    Color = Colors.Black,
                    BlurRadius = 12,
                    ShadowDepth = 2,
                    Opacity = 0.55
                },
                Child = new SvgIcon
                {
                    IconName = iconName,
                    IconSize = 16,
                    Width = 16,
                    Height = 16
                }.Tint("FgPrimary")
            }.Bg("BgElevated").Border("HairStrong");
        }

        var leftArrow = BuildArrowButton("chevron-left", HorizontalAlignment.Left, new Thickness(-18, 70, 0, 0));
        var rightArrow = BuildArrowButton("chevron-right", HorizontalAlignment.Right, new Thickness(0, 70, -18, 0));
        carouselGrid.Children.Add(leftArrow);
        carouselGrid.Children.Add(rightArrow);

        bool shelfHovered = false;
        double lastLeftOpacity = -1;
        double lastRightOpacity = -1;
        int lastMaskState = -1;

        static LinearGradientBrush CreateEdgeMask(bool left, bool right)
        {
            var stops = new GradientStopCollection
            {
                new GradientStop(Color.FromArgb((byte)(left ? 0 : 255), 0, 0, 0), 0.0),
                new GradientStop(Colors.Black, left ? 0.045 : 0.0),
                new GradientStop(Colors.Black, right ? 0.955 : 1.0),
                new GradientStop(Color.FromArgb((byte)(right ? 0 : 255), 0, 0, 0), 1.0)
            };
            var b = new LinearGradientBrush(stops, new Point(0, 0.5), new Point(1, 0.5));
            b.Freeze();
            return b;
        }
        var maskLeft = CreateEdgeMask(true, false);
        var maskRight = CreateEdgeMask(false, true);
        var maskBoth = CreateEdgeMask(true, true);

        void AnimateButtonOpacity(Border btn, double toOpacity, bool interactive, ref double lastOpacity)
        {
            btn.IsHitTestVisible = interactive;
            if (Math.Abs(lastOpacity - toOpacity) < 0.001) return;
            lastOpacity = toOpacity;
            Motion.AnimateOpacity(btn, toOpacity, 140.0, MotionEase.Decelerate);
        }

        void UpdateArrowsAndFade()
        {
            double max = sv.ScrollableWidth;
            double off = sv.HorizontalOffset;
            double vw = sv.ViewportWidth;
            bool canLeft = off > 1.0;
            bool canRight = max > 1.0 && off < max - 1.0;

            double leftTarget = canLeft ? (shelfHovered ? 1.0 : 0.48) : 0.0;
            double rightTarget = canRight ? (shelfHovered ? 1.0 : 0.48) : 0.0;
            AnimateButtonOpacity(leftArrow, leftTarget, canLeft, ref lastLeftOpacity);
            AnimateButtonOpacity(rightArrow, rightTarget, canRight, ref lastRightOpacity);

            int nextMask = (vw <= 48 || (!canLeft && !canRight)) ? 0
                : (canLeft && canRight) ? 3
                : canLeft ? 1 : 2;
            if (nextMask != lastMaskState)
            {
                lastMaskState = nextMask;
                sv.OpacityMask = nextMask switch
                {
                    1 => maskLeft,
                    2 => maskRight,
                    3 => maskBoth,
                    _ => null
                };
            }
        }

        void PageScroll(int dir)
        {
            const double cardStep = 190.0;
            double viewW = sv.ViewportWidth > 0 ? sv.ViewportWidth : 800.0;
            int cols = Math.Max(1, (int)Math.Floor((viewW + 14.0) / cardStep));
            double basePos = Motion.CurrentHorizontalTarget(sv);
            double next = Math.Round(basePos / cardStep + dir * cols) * cardStep;
            Motion.GlideHorizontalTo(sv, next, ScrollFeel.Glide);
        }

        void SetupArrowInteraction(Border btn, int dir)
        {
            var (sc, _, _) = Motion.EnsureTransforms(btn);
            btn.MouseEnter += (_, _) =>
            {
                btn.Bg("BgOverlay").Border("FgSecondary");
                Motion.AnimateProperty(sc, ScaleTransform.ScaleXProperty, 1.06, Motion.FastMs, MotionEase.Decelerate);
                Motion.AnimateProperty(sc, ScaleTransform.ScaleYProperty, 1.06, Motion.FastMs, MotionEase.Decelerate);
            };
            btn.MouseLeave += (_, _) =>
            {
                btn.Bg("BgElevated").Border("HairStrong");
                Motion.AnimateProperty(sc, ScaleTransform.ScaleXProperty, 1.0, Motion.FastMs, MotionEase.Standard);
                Motion.AnimateProperty(sc, ScaleTransform.ScaleYProperty, 1.0, Motion.FastMs, MotionEase.Standard);
            };
            btn.MouseLeftButtonUp += (_, e) =>
            {
                e.Handled = true;
                PageScroll(dir);
            };
        }

        SetupArrowInteraction(leftArrow, -1);
        SetupArrowInteraction(rightArrow, 1);

        sv.ScrollChanged += (_, _) => UpdateArrowsAndFade();
        sv.SizeChanged += (_, _) => UpdateArrowsAndFade();
        sv.Loaded += (_, _) => UpdateArrowsAndFade();

        sv.PreviewMouseWheel += (sender, e) =>
        {
            if (Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))
            {
                e.Handled = true;
                Motion.WheelHorizontal(sv, e.Delta);
                return;
            }
            e.Handled = true;
            var bubble = new MouseWheelEventArgs(e.MouseDevice, e.Timestamp, e.Delta)
            {
                RoutedEvent = UIElement.MouseWheelEvent,
                Source = sender
            };
            if (VisualTreeHelper.GetParent(sv) is UIElement parent)
                parent.RaiseEvent(bubble);
        };

        carouselGrid.MouseEnter += (_, _) => { shelfHovered = true; UpdateArrowsAndFade(); };
        carouselGrid.MouseLeave += (_, _) => { shelfHovered = false; UpdateArrowsAndFade(); };

        section.Children.Add(carouselGrid);
        return section;
    }
}
