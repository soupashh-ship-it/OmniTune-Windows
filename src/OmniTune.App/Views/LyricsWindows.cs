using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using Microsoft.Win32;
using OmniTune.App.Theme;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Services.Lyrics;
using IOPath = System.IO.Path;

namespace OmniTune.App.Views;

public static class LyricsUi
{
    private static Brush ResBrush(string k) => (Brush)Application.Current.Resources[k];
    private static FontFamily ResFont(string k) => (FontFamily)Application.Current.Resources[k];
    private static Style ResStyle(string k) => (Style)Application.Current.Resources[k];

    public static long CurrentLyricsClockMs(Track? tr, LyricsData? lyr)
    {
        var p = AppController.Current.Player;
        long songMs = LyricsStore.SongTime(p.PositionMs, AppController.Current.CurrentSponsorSegments);
        return songMs + (lyr?.OffsetMs ?? (tr != null ? LyricsStore.Instance.GetOffsetMs(tr.Id) : 0)) + 150;
    }

    public static void SeekToLyricsTime(LyricsData? lyr, long lineTimeMs)
    {
        long targetSong = Math.Max(0, lineTimeMs - (lyr?.OffsetMs ?? 0));
        long mediaMs = LyricsStore.MediaTime(targetSong, AppController.Current.CurrentSponsorSegments);
        AppController.Current.Player.Seek(mediaMs);
    }

    /// <summary>
    /// Builds a lyric line visual supporting duet alignment, word-by-word karaoke runs, background vocals, romanization & translation.
    /// </summary>
    public static StackPanel BuildLyricLineElement(
        LyricLine line,
        bool isDuet,
        bool wordSynced,
        string? translation,
        double baseFontSize,
        bool centeredByDefault,
        Action onSeek)
    {
        var hAlign = centeredByDefault ? HorizontalAlignment.Center : line.Voice switch
        {
            LyricVoice.Two => HorizontalAlignment.Right,
            LyricVoice.Both => HorizontalAlignment.Center,
            _ => HorizontalAlignment.Left
        };
        var tAlign = centeredByDefault ? TextAlignment.Center : line.Voice switch
        {
            LyricVoice.Two => TextAlignment.Right,
            LyricVoice.Both => TextAlignment.Center,
            _ => TextAlignment.Left
        };

        var sp = new StackPanel
        {
            Margin = new Thickness(0, 10, 0, 10),
            Cursor = Cursors.Hand,
            Tag = line,
            HorizontalAlignment = hAlign
        };

        var mainTb = new TextBlock
        {
            FontFamily = ResFont("FontDisplay"),
            FontSize = baseFontSize,
            FontWeight = FontWeights.Bold,
            Foreground = ResBrush("FgTertiary"),
            TextWrapping = TextWrapping.Wrap,
            TextAlignment = tAlign
        };
        double anchorX = centeredByDefault || line.Voice == LyricVoice.Both ? 0.5
            : line.Voice == LyricVoice.Two ? 1.0 : 0.0;
        var (tbSc, _, _) = Motion.EnsureTransforms(mainTb, centerOrigin: false);
        mainTb.RenderTransformOrigin = new Point(anchorX, 0.5);
        tbSc.ScaleX = tbSc.ScaleY = 1.0;
        sp.Opacity = 0.55;

        if (wordSynced && line.Words.Count > 0)
        {
            foreach (var w in line.Words)
                mainTb.Inlines.Add(new Run(w.Text) { Tag = w });
        }
        else
        {
            mainTb.Text = string.IsNullOrWhiteSpace(line.Text) ? "♪" : line.Text;
        }
        sp.Children.Add(mainTb);

        if (!string.IsNullOrWhiteSpace(line.BackgroundText))
        {
            sp.Children.Add(new TextBlock
            {
                Text = $"({line.BackgroundText})",
                FontSize = Math.Max(12, baseFontSize * 0.56),
                FontStyle = FontStyles.Italic,
                Foreground = ResBrush("FgTertiary"),
                TextWrapping = TextWrapping.Wrap,
                TextAlignment = tAlign,
                Margin = new Thickness(0, 2, 0, 0)
            });
        }

        if (!string.IsNullOrWhiteSpace(line.Romanization))
        {
            sp.Children.Add(new TextBlock
            {
                Text = line.Romanization,
                FontSize = Math.Max(13, baseFontSize * 0.52),
                Foreground = ResBrush("FgSecondary"),
                TextWrapping = TextWrapping.Wrap,
                TextAlignment = tAlign,
                Margin = new Thickness(0, 3, 0, 0)
            });
        }

        if (!string.IsNullOrWhiteSpace(translation))
        {
            sp.Children.Add(new TextBlock
            {
                Text = translation,
                FontSize = Math.Max(13, baseFontSize * 0.52),
                Foreground = ResBrush("AccentBase"),
                Opacity = 0.88,
                TextWrapping = TextWrapping.Wrap,
                TextAlignment = tAlign,
                Margin = new Thickness(0, 3, 0, 0)
            });
        }

        sp.MouseLeftButtonUp += (_, _) => onSeek();
        return sp;
    }

    private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<StackPanel, int[]> LyricStateMap = new();

    public static int UpdateLyricsHighlight(
        StackPanel container,
        LyricsData lyr,
        long clockMs,
        double activeFontSize,
        double inactiveFontSize,
        ref int lastScrolledIndex,
        ScrollViewer? scroller = null)
    {
        if (!lyr.Synced || container.Children.Count == 0) return -1;
        int activeIdx = -1;
        for (int i = 0; i < lyr.Lines.Count; i++)
        {
            if (lyr.Lines[i].TimeMs <= clockMs) activeIdx = i;
            else break;
        }

        var st = LyricStateMap.GetValue(container, _ => [-99]);
        bool lineChanged = st[0] != activeIdx;
        if (lineChanged) st[0] = activeIdx;

        // Avoid Word-Timing inner-loop unless word synced or line transitioned
        if (!lineChanged && !lyr.HasWordTiming)
            return activeIdx;

        var fgPrimary = ResBrush("FgPrimary");
        var fgSecondary = ResBrush("FgSecondary");
        var fgTertiary = ResBrush("FgTertiary");
        var accent = ResBrush("AccentBase");

        double activeScale = Math.Clamp(activeFontSize / Math.Max(12.0, inactiveFontSize), 1.0, 1.24);

        for (int i = 0; i < container.Children.Count && i < lyr.Lines.Count; i++)
        {
            if (container.Children[i] is not StackPanel sp || sp.Children[0] is not TextBlock tb) continue;
            bool isActive = i == activeIdx;
            bool isPast = i < activeIdx;

            if (lineChanged)
            {
                tb.FontWeight = isActive ? FontWeights.ExtraBold : FontWeights.Medium;
                double targetScale = isActive ? activeScale : 1.0;
                double targetOpacity = isActive ? 1.0 : (isPast ? 0.52 : 0.62);
                var (tbSc, _, _) = Motion.EnsureTransforms(tb, centerOrigin: false);

                if (Motion.IsReduced)
                {
                    tbSc.BeginAnimation(ScaleTransform.ScaleXProperty, null);
                    tbSc.BeginAnimation(ScaleTransform.ScaleYProperty, null);
                    sp.BeginAnimation(UIElement.OpacityProperty, null);
                    tbSc.ScaleX = tbSc.ScaleY = targetScale;
                    sp.Opacity = targetOpacity;
                }
                else
                {
                    if (Math.Abs(tbSc.ScaleX - targetScale) > 0.005)
                    {
                        Motion.AnimateProperty(tbSc, ScaleTransform.ScaleXProperty, targetScale, Motion.MediumMs, MotionEase.Standard);
                        Motion.AnimateProperty(tbSc, ScaleTransform.ScaleYProperty, targetScale, Motion.MediumMs, MotionEase.Standard);
                    }
                    if (Math.Abs(sp.Opacity - targetOpacity) > 0.01)
                        Motion.AnimateOpacity(sp, targetOpacity, Motion.MediumMs, MotionEase.Standard);
                }
            }

            if (lyr.HasWordTiming && tb.Inlines.Count > 0 && isActive)
            {
                var accColor = ThemeManager.Instance.CurrentAccent.Base;
                var priCol = ThemeManager.Instance.CurrentPalette.FgPrimary;
                var secCol = ThemeManager.Instance.CurrentPalette.FgTertiary;
                var skAcc = Color.FromArgb(accColor.A, accColor.R, accColor.G, accColor.B);
                var skPri = Color.FromArgb(priCol.A, priCol.R, priCol.G, priCol.B);
                var skMut = Color.FromArgb(secCol.A, secCol.R, secCol.G, secCol.B);

                foreach (var inline in tb.Inlines)
                {
                    if (inline is Run r && r.Tag is LyricWord w)
                    {
                        if (clockMs < w.StartMs)
                        {
                            r.Foreground = fgTertiary;
                        }
                        else if (w.EndMs > w.StartMs && clockMs <= w.EndMs + 40)
                        {
                            double p = Math.Clamp((double)(clockMs - w.StartMs) / Math.Max(50.0, w.EndMs - w.StartMs), 0.0, 1.0);
                            double feather = 0.16;
                            double edgeStart = Math.Max(0.0, p - feather * 0.5);
                            double edgeEnd = Math.Min(1.0, p + feather * 0.5);
                            var grad = new LinearGradientBrush
                            {
                                StartPoint = new Point(0, 0.5),
                                EndPoint = new Point(1, 0.5),
                                GradientStops =
                                [
                                    new GradientStop(skAcc, 0.0),
                                    new GradientStop(skPri, edgeStart),
                                    new GradientStop(skMut, Math.Max(edgeStart + 0.01, edgeEnd)),
                                    new GradientStop(skMut, 1.0)
                                ]
                            };
                            r.Foreground = grad;
                        }
                        else
                        {
                            r.Foreground = fgPrimary;
                        }
                    }
                }
            }
            else if (lineChanged)
            {
                var lineColor = isActive ? fgPrimary : isPast ? fgSecondary : fgTertiary;
                tb.Foreground = lineColor;
                foreach (var inline in tb.Inlines)
                    if (inline is Run r) r.Foreground = isPast ? fgSecondary : fgTertiary;
            }

            if (isActive && activeIdx != lastScrolledIndex)
            {
                lastScrolledIndex = activeIdx;
                if (scroller != null && sp.IsLoaded && scroller.ViewportHeight > 20)
                {
                    try
                    {
                        double relY = sp.TransformToAncestor(scroller).Transform(new Point(0, 0)).Y;
                        double targetY = scroller.VerticalOffset + relY - Math.Max(40.0, scroller.ViewportHeight * 0.36) + sp.ActualHeight * 0.5;
                        Motion.GlideTo(scroller, targetY, ScrollFeel.Follow);
                    }
                    catch { sp.BringIntoView(); }
                }
                else
                {
                    sp.BringIntoView();
                }
            }
        }
        return activeIdx;
    }

    // ---- 1. "Wrong Lyrics?" Picker Window (ShadeTube LyricsPicker.cpp) -------------------------------------

    public static void ShowLyricsPicker(Window? owner, Track track)
    {
        var win = new Window
        {
            Title = $"Wrong Lyrics? — {track.Name}",
            Width = 660,
            Height = 600,
            Owner = owner,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = ResBrush("BgBase"),
            Foreground = ResBrush("FgPrimary")
        };

        var root = new Grid { Margin = new Thickness(24) };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var hdr = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
        var curSrc = AppController.Current.ActiveLyrics?.Source;
        hdr.Children.Add(UiFactory.MonoLabel(string.IsNullOrEmpty(curSrc) ? "CHOOSE LYRICS SOURCE" : $"CURRENT · {LyricsWordSources.SourceLabel(curSrc)}"));
        hdr.Children.Add(new TextBlock
        {
            Text = $"{track.Name} — {track.ArtistLine}",
            FontSize = 18,
            FontWeight = FontWeights.Bold,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 4, 0, 0)
        });
        root.Children.Add(hdr);
        Grid.SetRow(hdr, 0);

        var searchRow = new DockPanel { Margin = new Thickness(0, 0, 0, 12) };
        var searchBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 36, Content = "Search", Margin = new Thickness(8, 0, 0, 0) };
        DockPanel.SetDock(searchBtn, Dock.Right);
        var cleanTitle = LyricsWordSources.FoldTitle(track.Name, true);
        var box = new TextBox
        {
            Style = ResStyle("EditorialTextBox"),
            Height = 36,
            Text = $"{track.ArtistLine} {cleanTitle}".Trim()
        };
        searchRow.Children.Add(searchBtn);
        searchRow.Children.Add(box);
        root.Children.Add(searchRow);
        Grid.SetRow(searchRow, 1);

        var resultsHost = new StackPanel();
        var scroll = new ScrollViewer
        {
            Content = resultsHost,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            BorderBrush = ResBrush("HairDefault"),
            BorderThickness = new Thickness(1)
        };
        root.Children.Add(scroll);
        Grid.SetRow(scroll, 2);

        var btnRow = new WrapPanel { Margin = new Thickness(0, 14, 0, 0) };
        Grid.SetRow(btnRow, 3);
        root.Children.Add(btnRow);

        void ApplyChoice(LyricsChoice choice, string msg)
        {
            LyricsStore.Instance.SetChoice(track.Id, choice);
            LyricsStore.Instance.SetOffsetMs(track.Id, 0);
            AppController.Current.Toast(msg);
            _ = AppController.Current.ReloadCurrentLyricsAsync();
            win.Close();
        }

        if (track.Id.StartsWith("spotify:track:", StringComparison.OrdinalIgnoreCase) && AppController.Current.IsSpotifyLoggedIn)
        {
            var spBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Spotify Lyrics", Margin = new Thickness(0, 0, 8, 6) };
            spBtn.Click += (_, _) => ApplyChoice(new LyricsChoice { Kind = LyricsChoiceKind.Spotify }, "Using Spotify lyrics");
            btnRow.Children.Add(spBtn);
        }

        var fileBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Load .lrc / .txt...", Margin = new Thickness(0, 0, 8, 6) };
        fileBtn.Click += (_, _) =>
        {
            var dlg = new OpenFileDialog { Filter = "Lyrics files (*.lrc;*.txt)|*.lrc;*.txt|All files (*.*)|*.*" };
            if (dlg.ShowDialog(win) == true)
            {
                var stored = LyricsStore.Instance.ImportFile(track.Id, dlg.FileName);
                if (string.IsNullOrEmpty(stored))
                {
                    AppController.Current.Toast("No usable lyrics found in selected file", isError: true);
                    return;
                }
                ApplyChoice(new LyricsChoice { Kind = LyricsChoiceKind.File, File = stored }, "Loaded lyrics from file");
            }
        };
        btnRow.Children.Add(fileBtn);

        var syncBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Sync Manually...", Margin = new Thickness(0, 0, 8, 6) };
        syncBtn.Click += (_, _) =>
        {
            var cur = AppController.Current.ActiveLyrics;
            win.Close();
            ShowLyricsSync(owner, track, cur);
        };
        btnRow.Children.Add(syncBtn);

        var noneBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "No Lyrics", Margin = new Thickness(0, 0, 8, 6) };
        noneBtn.Click += (_, _) => ApplyChoice(new LyricsChoice { Kind = LyricsChoiceKind.None }, "Lyrics hidden for this track");
        btnRow.Children.Add(noneBtn);

        var autoBtn = new Button { Style = ResStyle("GhostButton"), Height = 34, Content = "Reset to Auto", Margin = new Thickness(0, 0, 8, 6) };
        autoBtn.Click += (_, _) => ApplyChoice(new LyricsChoice { Kind = LyricsChoiceKind.Auto }, "Lyrics source reset to automatic");
        btnRow.Children.Add(autoBtn);

        CancellationTokenSource? cts = null;
        async Task RunQueryAsync(string q)
        {
            cts?.Cancel();
            cts = new CancellationTokenSource();
            var ct = cts.Token;
            resultsHost.Children.Clear();
            resultsHost.Children.Add(new TextBlock { Text = "Searching BetterLyrics, Apple Music, KuGou, NetEase & LRCLIB...", Margin = new Thickness(14), Foreground = ResBrush("FgSecondary") });
            var hits = await AppController.Current.Lyrics.SearchPickerHitsAsync(track, q, ct);
            if (ct.IsCancellationRequested) return;
            await win.Dispatcher.InvokeAsync(() =>
            {
                resultsHost.Children.Clear();
                if (hits.Count == 0)
                {
                    resultsHost.Children.Add(new TextBlock { Text = "No lyrics results matched this query.", Margin = new Thickness(14), Foreground = ResBrush("FgSecondary") });
                    return;
                }
                int songSec = track.DurationMs > 0 ? track.DurationMs / 1000 : 0;
                foreach (var h in hits)
                {
                    var card = new Border
                    {
                        Padding = new Thickness(12, 10, 12, 10),
                        BorderBrush = ResBrush("HairSubtle"),
                        BorderThickness = new Thickness(0, 0, 0, 1),
                        Cursor = Cursors.Hand,
                        Background = Brushes.Transparent
                    };
                    var dp = new DockPanel();
                    var kind = h.Instrumental ? "INSTRUMENTAL" : h.Lyrics.HasWordTiming ? "WORD-BY-WORD" : h.Synced ? "SYNCED" : "PLAIN";
                    var badge = new Border
                    {
                        CornerRadius = new CornerRadius(4),
                        BorderBrush = h.Synced ? ResBrush("AccentBase") : ResBrush("HairDefault"),
                        BorderThickness = new Thickness(1),
                        Padding = new Thickness(8, 3, 8, 3),
                        VerticalAlignment = VerticalAlignment.Top
                    };
                    badge.Child = new TextBlock
                    {
                        Text = kind,
                        FontFamily = ResFont("FontMono"),
                        FontSize = 10,
                        Foreground = h.Synced ? ResBrush("AccentBase") : ResBrush("FgTertiary")
                    };
                    DockPanel.SetDock(badge, Dock.Right);
                    dp.Children.Add(badge);

                    var info = new StackPanel();
                    info.Children.Add(new TextBlock
                    {
                        Text = string.IsNullOrEmpty(h.Artist) ? h.Title : $"{h.Title} — {h.Artist}",
                        FontWeight = FontWeights.SemiBold,
                        FontSize = 13.5,
                        TextTrimming = TextTrimming.CharacterEllipsis
                    });
                    var metaParts = new List<string> { LyricsWordSources.SourceDisplayName(h.Lyrics.Source) };
                    if (!string.IsNullOrEmpty(h.Album)) metaParts.Add(h.Album);
                    if (h.DurationSec > 0)
                    {
                        metaParts.Add(TimeSpan.FromSeconds(h.DurationSec).ToString(@"mm\:ss"));
                        if (songSec > 0)
                        {
                            int diff = h.DurationSec - songSec;
                            metaParts.Add(Math.Abs(diff) <= 1 ? "same length" : $"{diff:+0;-0}s");
                        }
                    }
                    info.Children.Add(new TextBlock { Text = string.Join(" · ", metaParts), FontSize = 11.5, Foreground = ResBrush("FgSecondary"), Margin = new Thickness(0, 2, 0, 0) });
                    var preview = LyricsWordSources.PreviewText(h.Lyrics, 2);
                    if (!string.IsNullOrEmpty(preview))
                        info.Children.Add(new TextBlock { Text = preview, FontSize = 11.5, Foreground = ResBrush("FgTertiary"), TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 3, 0, 0) });
                    dp.Children.Add(info);
                    card.Child = dp;
                    card.MouseEnter += (_, _) => card.Background = ResBrush("OverlayHover");
                    card.MouseLeave += (_, _) => card.Background = Brushes.Transparent;
                    card.MouseLeftButtonUp += (_, _) =>
                    {
                        if (h.Id > 0)
                        {
                            LyricsStore.RememberRecord(h);
                            ApplyChoice(new LyricsChoice { Kind = LyricsChoiceKind.Lrclib, LrclibId = h.Id }, $"Using LRCLIB lyrics for {track.Name}");
                        }
                        else
                        {
                            LyricsStore.RememberSourcePick(track.Id, h);
                            ApplyChoice(new LyricsChoice { Kind = LyricsChoiceKind.Source, Source = h.Lyrics.Source }, $"Using {LyricsWordSources.SourceDisplayName(h.Lyrics.Source)} lyrics");
                        }
                    };
                    resultsHost.Children.Add(card);
                }
            });
        }

        searchBtn.Click += (_, _) => _ = RunQueryAsync(box.Text);
        box.KeyDown += (_, e) => { if (e.Key == Key.Enter) _ = RunQueryAsync(box.Text); };
        win.Closed += (_, _) => cts?.Cancel();
        _ = RunQueryAsync(box.Text);
        win.ShowDialog();
    }

    // ---- 2. Interactive 2-Step Lyrics Sync Studio + LRCLIB Publish (ShadeTube LyricsSync.cpp) --------------

    public static void ShowLyricsSync(Window? owner, Track track, LyricsData? existing)
    {
        var win = new Window
        {
            Title = $"Lyrics Synchronizer — {track.Name}",
            Width = 720,
            Height = 620,
            Owner = owner,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = ResBrush("BgBase"),
            Foreground = ResBrush("FgPrimary")
        };

        float savedSpeed = AppController.Current.Player.Speed;
        var workingLines = (existing?.Lines ?? []).Select(l => new LyricLine
        {
            TimeMs = l.TimeMs >= 0 ? l.TimeMs : -1,
            Text = l.Text
        }).ToList();
        if (workingLines.Count == 0)
            workingLines.Add(new LyricLine { TimeMs = -1, Text = "" });

        int cursor = 0;
        int activeStep = existing != null && existing.Lines.Count > 0 ? 1 : 0; // 0=edit, 1=sync, 2=preview
        const int maxUndo = 200;
        var undoStack = new List<(List<LyricLine> Lines, int Cursor)>();

        void PushUndo()
        {
            undoStack.Add((workingLines.Select(l => new LyricLine { TimeMs = l.TimeMs, EndMs = l.EndMs, Text = l.Text }).ToList(), cursor));
            if (undoStack.Count > maxUndo) undoStack.RemoveAt(0);
        }

        var root = new Grid { Margin = new Thickness(24) };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var tabBar = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 14) };
        var step1Btn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "1. Edit Text", Margin = new Thickness(0, 0, 8, 0) };
        var step2Btn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "2. Sync Timing", Margin = new Thickness(0, 0, 8, 0) };
        var step3Btn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "3. Preview" };
        tabBar.Children.Add(step1Btn);
        tabBar.Children.Add(step2Btn);
        tabBar.Children.Add(step3Btn);
        Grid.SetRow(tabBar, 0);
        root.Children.Add(tabBar);

        var bodyHost = new Grid();
        Grid.SetRow(bodyHost, 1);
        root.Children.Add(bodyHost);

        var footerBar = new DockPanel { Margin = new Thickness(0, 14, 0, 0) };
        Grid.SetRow(footerBar, 2);
        root.Children.Add(footerBar);

        // Step 1 UI
        var editorBox = new TextBox
        {
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            Background = ResBrush("BgSurface"),
            Foreground = ResBrush("FgPrimary"),
            BorderBrush = ResBrush("HairDefault"),
            Padding = new Thickness(12),
            FontSize = 14,
            Text = string.Join(Environment.NewLine, workingLines.Select(l => l.Text))
        };

        // Step 2 UI
        var step2Grid = new Grid();
        step2Grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        step2Grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });

        var ctrlBar = new WrapPanel { Margin = new Thickness(0, 0, 0, 10) };
        var playBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 30, Content = "Play / Pause", Margin = new Thickness(0, 0, 6, 4) };
        var backBtn = new Button { Style = ResStyle("GhostButton"), Height = 30, Content = "−5s", Margin = new Thickness(0, 0, 4, 4) };
        var fwdBtn = new Button { Style = ResStyle("GhostButton"), Height = 30, Content = "+5s", Margin = new Thickness(0, 0, 8, 4) };
        var tapBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 30, Content = "Tap Line (Space / T)", Margin = new Thickness(0, 0, 6, 4) };
        var nudgeBackBtn = new Button { Style = ResStyle("GhostButton"), Height = 30, Content = "−0.1s", Margin = new Thickness(0, 0, 4, 4) };
        var nudgeFwdBtn = new Button { Style = ResStyle("GhostButton"), Height = 30, Content = "+0.1s", Margin = new Thickness(0, 0, 6, 4) };
        var clearStampBtn = new Button { Style = ResStyle("GhostButton"), Height = 30, Content = "Clear Stamp", Margin = new Thickness(0, 0, 6, 4) };
        var undoBtn = new Button { Style = ResStyle("GhostButton"), Height = 30, Content = "Undo (Ctrl+Z)", Margin = new Thickness(0, 0, 6, 4) };
        var speedBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 30, Content = "1.0× Speed", Margin = new Thickness(0, 0, 0, 4) };
        ctrlBar.Children.Add(playBtn);
        ctrlBar.Children.Add(backBtn);
        ctrlBar.Children.Add(fwdBtn);
        ctrlBar.Children.Add(tapBtn);
        ctrlBar.Children.Add(nudgeBackBtn);
        ctrlBar.Children.Add(nudgeFwdBtn);
        ctrlBar.Children.Add(clearStampBtn);
        ctrlBar.Children.Add(undoBtn);
        ctrlBar.Children.Add(speedBtn);
        Grid.SetRow(ctrlBar, 0);
        step2Grid.Children.Add(ctrlBar);

        var rowsStack = new StackPanel();
        var rowsScroll = new ScrollViewer
        {
            Content = rowsStack,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            BorderBrush = ResBrush("HairDefault"),
            BorderThickness = new Thickness(1)
        }.EnableSmoothScroll();
        Grid.SetRow(rowsScroll, 1);
        step2Grid.Children.Add(rowsScroll);

        // Step 3 Preview UI
        var previewStack = new StackPanel { Margin = new Thickness(24, 18, 24, 60) };
        var previewScroll = new ScrollViewer
        {
            Content = previewStack,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            BorderBrush = ResBrush("HairDefault"),
            BorderThickness = new Thickness(1)
        }.EnableSmoothScroll();

        static List<LyricLine> InterpolateUnstamped(List<LyricLine> lines)
        {
            var res = lines.Select(l => new LyricLine { TimeMs = l.TimeMs, EndMs = l.EndMs, Text = l.Text }).ToList();
            int n = res.Count;
            int prevStamped = -1;
            for (int i = 0; i <= n; i++)
            {
                bool stamped = i < n && res[i].TimeMs >= 0;
                if (!stamped && i < n) continue;

                int gapStart = prevStamped + 1;
                int gapEnd = i - 1;
                if (gapStart <= gapEnd)
                {
                    if (prevStamped >= 0 && i < n)
                    {
                        long from = res[prevStamped].TimeMs;
                        long to = res[i].TimeMs;
                        int count = (i - prevStamped);
                        for (int k = gapStart; k <= gapEnd; k++)
                            res[k].TimeMs = from + (to - from) * (k - prevStamped) / count;
                    }
                    else if (i < n)
                    {
                        long to = res[i].TimeMs;
                        for (int k = gapEnd; k >= gapStart; k--)
                            res[k].TimeMs = Math.Max(0, to - (gapEnd - k + 1) * 1800L);
                    }
                    else if (prevStamped >= 0)
                    {
                        long from = res[prevStamped].TimeMs;
                        for (int k = gapStart; k <= gapEnd; k++)
                            res[k].TimeMs = from + (k - prevStamped) * 2000L;
                    }
                }
                prevStamped = i;
            }
            return res;
        }

        void SyncLinesFromEditor()
        {
            var newTexts = editorBox.Text.Split(["\r\n", "\n"], StringSplitOptions.None)
                .Select(s => Regex.Replace(s.Trim(), @"^\[[^\]]+\]", "").Trim())
                .ToList();
            while (newTexts.Count > 0 && string.IsNullOrEmpty(newTexts[^1])) newTexts.RemoveAt(newTexts.Count - 1);

            // LCS alignment to preserve timestamps when lines are edited/inserted/deleted
            int m = workingLines.Count, n = newTexts.Count;
            var dp = new int[m + 1, n + 1];
            for (int i = m - 1; i >= 0; i--)
                for (int j = n - 1; j >= 0; j--)
                    dp[i, j] = string.Equals(workingLines[i].Text, newTexts[j], StringComparison.Ordinal)
                        ? dp[i + 1, j + 1] + 1
                        : Math.Max(dp[i + 1, j], dp[i, j + 1]);

            var preserved = new long[n];
            Array.Fill(preserved, -1L);
            int ci = 0, cj = 0;
            while (ci < m && cj < n)
            {
                if (string.Equals(workingLines[ci].Text, newTexts[cj], StringComparison.Ordinal))
                {
                    preserved[cj] = workingLines[ci].TimeMs;
                    ci++; cj++;
                }
                else if (dp[ci + 1, cj] >= dp[ci, cj + 1]) ci++;
                else cj++;
            }

            var rebuilt = new List<LyricLine>(n);
            for (int i = 0; i < n; i++)
                rebuilt.Add(new LyricLine { TimeMs = preserved[i], Text = newTexts[i] });
            workingLines = rebuilt;
            cursor = Math.Clamp(cursor, 0, Math.Max(0, workingLines.Count - 1));
        }

        void RenderStep2Rows()
        {
            rowsStack.Children.Clear();
            for (int i = 0; i < workingLines.Count; i++)
            {
                int idx = i;
                var l = workingLines[i];
                bool sel = i == cursor;
                var b = new Border
                {
                    Padding = new Thickness(12, 7, 12, 7),
                    Background = sel ? ResBrush("AccentTint12") : Brushes.Transparent,
                    BorderBrush = sel ? ResBrush("AccentBase") : Brushes.Transparent,
                    BorderThickness = new Thickness(2, 0, 0, 0),
                    Cursor = Cursors.Hand
                };
                var dp = new DockPanel();
                var ts = l.TimeMs >= 0
                    ? $"{l.TimeMs / 60000:D2}:{l.TimeMs / 1000 % 60:D2}.{l.TimeMs % 1000 / 10:D2}"
                    : "--:--.--";
                var tsTxt = new TextBlock
                {
                    Text = ts,
                    FontFamily = ResFont("FontMono"),
                    FontSize = 12,
                    Width = 76,
                    Foreground = l.TimeMs >= 0 ? ResBrush("AccentBase") : ResBrush("FgTertiary"),
                    VerticalAlignment = VerticalAlignment.Center
                };
                DockPanel.SetDock(tsTxt, Dock.Left);
                dp.Children.Add(tsTxt);
                dp.Children.Add(new TextBlock
                {
                    Text = string.IsNullOrEmpty(l.Text) ? "♪ (Instrumental gap)" : l.Text,
                    FontSize = 14,
                    FontWeight = sel ? FontWeights.Bold : FontWeights.Normal,
                    Foreground = string.IsNullOrEmpty(l.Text) ? ResBrush("FgTertiary") : ResBrush("FgPrimary"),
                    TextWrapping = TextWrapping.Wrap
                });
                b.Child = dp;
                b.MouseLeftButtonUp += (_, _) =>
                {
                    cursor = idx;
                    if (l.TimeMs >= 0) AppController.Current.Player.Seek(LyricsStore.MediaTime(l.TimeMs, AppController.Current.CurrentSponsorSegments));
                    RenderStep2Rows();
                };
                rowsStack.Children.Add(b);
            }
        }

        int previewLastScroll = -1;
        LyricsData BuildWorkingLyrics()
        {
            if (activeStep == 0) SyncLinesFromEditor();
            var finalLines = InterpolateUnstamped(workingLines);
            bool anyStamped = workingLines.Any(l => l.TimeMs >= 0);
            return new LyricsData
            {
                Source = LyricsWordSources.SourceUserFile,
                Synced = anyStamped,
                Lines = anyStamped ? finalLines.OrderBy(l => l.TimeMs).ToList() : workingLines,
                PlainText = string.Join(Environment.NewLine, workingLines.Select(l => l.Text))
            };
        }

        void RenderPreview()
        {
            previewStack.Children.Clear();
            previewLastScroll = -1;
            var built = BuildWorkingLyrics();
            foreach (var l in built.Lines)
            {
                var captured = l;
                previewStack.Children.Add(BuildLyricLineElement(
                    captured, false, false, null, 22, true,
                    () => { if (captured.TimeMs >= 0) SeekToLyricsTime(built, captured.TimeMs); }));
            }
        }

        void SwitchStep(int nextStep)
        {
            if (activeStep == 0 && nextStep != 0) SyncLinesFromEditor();
            activeStep = nextStep;
            bodyHost.Children.Clear();
            bodyHost.Children.Add(activeStep switch { 1 => step2Grid, 2 => previewScroll, _ => editorBox });
            step1Btn.FontWeight = activeStep == 0 ? FontWeights.Bold : FontWeights.Normal;
            step2Btn.FontWeight = activeStep == 1 ? FontWeights.Bold : FontWeights.Normal;
            step3Btn.FontWeight = activeStep == 2 ? FontWeights.Bold : FontWeights.Normal;
            if (activeStep == 1) RenderStep2Rows();
            else if (activeStep == 2) RenderPreview();
        }

        var previewTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(90) };
        previewTimer.Tick += (_, _) =>
        {
            if (activeStep != 2) return;
            var built = BuildWorkingLyrics();
            long clk = LyricsStore.SongTime(AppController.Current.Player.PositionMs, AppController.Current.CurrentSponsorSegments);
            UpdateLyricsHighlight(previewStack, built, clk, 24, 18, ref previewLastScroll, previewScroll);
        };
        previewTimer.Start();

        void TapCurrentLine()
        {
            if (cursor < 0 || cursor >= workingLines.Count) return;
            PushUndo();
            long songMs = LyricsStore.SongTime(AppController.Current.Player.PositionMs, AppController.Current.CurrentSponsorSegments);
            workingLines[cursor].TimeMs = Math.Max(0, songMs);
            if (cursor + 1 < workingLines.Count) cursor++;
            RenderStep2Rows();
            if (cursor < rowsStack.Children.Count && rowsStack.Children[cursor] is FrameworkElement fe) fe.BringIntoView();
        }

        void PopUndo()
        {
            if (undoStack.Count == 0) return;
            var (snap, prevCursor) = undoStack[^1];
            undoStack.RemoveAt(undoStack.Count - 1);
            workingLines = snap;
            cursor = Math.Clamp(prevCursor, 0, Math.Max(0, workingLines.Count - 1));
            RenderStep2Rows();
        }

        step1Btn.Click += (_, _) => SwitchStep(0);
        step2Btn.Click += (_, _) => SwitchStep(1);
        step3Btn.Click += (_, _) => SwitchStep(2);
        playBtn.Click += (_, _) => AppController.Current.Player.TogglePause();
        backBtn.Click += (_, _) => AppController.Current.Player.Seek(Math.Max(0, AppController.Current.Player.PositionMs - 5000));
        fwdBtn.Click += (_, _) => AppController.Current.Player.Seek(AppController.Current.Player.PositionMs + 5000);
        tapBtn.Click += (_, _) => TapCurrentLine();
        undoBtn.Click += (_, _) => PopUndo();
        nudgeBackBtn.Click += (_, _) =>
        {
            if (cursor >= 0 && cursor < workingLines.Count && workingLines[cursor].TimeMs >= 0)
            {
                PushUndo();
                workingLines[cursor].TimeMs = Math.Max(0, workingLines[cursor].TimeMs - 100);
                RenderStep2Rows();
            }
        };
        nudgeFwdBtn.Click += (_, _) =>
        {
            if (cursor >= 0 && cursor < workingLines.Count && workingLines[cursor].TimeMs >= 0)
            {
                PushUndo();
                workingLines[cursor].TimeMs += 100;
                RenderStep2Rows();
            }
        };
        clearStampBtn.Click += (_, _) =>
        {
            if (cursor >= 0 && cursor < workingLines.Count)
            {
                PushUndo();
                workingLines[cursor].TimeMs = -1;
                RenderStep2Rows();
            }
        };
        float[] speeds = [0.5f, 0.75f, 1.0f];
        int speedIdx = 2;
        speedBtn.Click += (_, _) =>
        {
            speedIdx = (speedIdx + 1) % speeds.Length;
            AppController.Current.Player.Speed = speeds[speedIdx];
            speedBtn.Content = $"{speeds[speedIdx]:0.##}× Speed";
        };

        win.PreviewKeyDown += (_, e) =>
        {
            if (activeStep != 1) return;
            if (e.Key == Key.Z && Keyboard.Modifiers.HasFlag(ModifierKeys.Control)) { PopUndo(); e.Handled = true; }
            else if (e.Key is Key.Space or Key.T or Key.Enter) { TapCurrentLine(); e.Handled = true; }
            else if (e.Key == Key.Back && cursor > 0) { PushUndo(); cursor--; workingLines[cursor].TimeMs = -1; RenderStep2Rows(); e.Handled = true; }
            else if (e.Key == Key.Up && cursor > 0) { cursor--; RenderStep2Rows(); e.Handled = true; }
            else if (e.Key == Key.Down && cursor + 1 < workingLines.Count) { cursor++; RenderStep2Rows(); e.Handled = true; }
        };

        var expPlaceholder = ""; _ = expPlaceholder;

        var saveBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 34, Content = "Save for Song", Margin = new Thickness(0, 0, 8, 0) };
        saveBtn.Click += (_, _) =>
        {
            var built = BuildWorkingLyrics();
            var lrc = LyricsService.ExportToLrc(built, track.Name, track.ArtistLine, track.Album.Name);
            var fileName = LyricsStore.Instance.StoreText(track.Id, lrc);
            if (!string.IsNullOrEmpty(fileName))
            {
                LyricsStore.Instance.SetChoice(track.Id, new LyricsChoice { Kind = LyricsChoiceKind.File, File = fileName });
                LyricsStore.Instance.SetOffsetMs(track.Id, 0);
                _ = AppController.Current.ReloadCurrentLyricsAsync();
                AppController.Current.Toast("Saved synced lyrics for this track");
                win.Close();
            }
            else AppController.Current.Toast("Add at least two usable lyric lines first", isError: true);
        };

        var expBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Export .lrc...", Margin = new Thickness(0, 0, 8, 0) };
        expBtn.Click += (_, _) =>
        {
            var dlg = new SaveFileDialog { FileName = $"{track.ArtistLine} - {track.Name}.lrc", Filter = "LRC File|*.lrc|Text|*.txt" };
            if (dlg.ShowDialog(win) == true)
            {
                var lrc = LyricsService.ExportToLrc(BuildWorkingLyrics(), track.Name, track.ArtistLine, track.Album.Name);
                File.WriteAllText(dlg.FileName, lrc);
                AppController.Current.Toast("Exported .lrc file");
            }
        };

        var pubBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Publish to LRCLIB" };
        pubBtn.Click += async (_, _) =>
        {
            var built = BuildWorkingLyrics();
            if (!LyricsWordSources.IsPlausible(built))
            {
                AppController.Current.Toast("Add more lines before publishing", isError: true);
                return;
            }
            pubBtn.IsEnabled = false;
            pubBtn.Content = "Solving PoW & Publishing...";
            var res = await LrclibPublisher.PublishAsync(track, built);
            pubBtn.IsEnabled = true;
            pubBtn.Content = "Publish to LRCLIB";
            AppController.Current.Toast(res.Message, !res.Success);
        };

        var leftBtns = new StackPanel { Orientation = Orientation.Horizontal };
        leftBtns.Children.Add(saveBtn);
        leftBtns.Children.Add(expBtn);
        leftBtns.Children.Add(pubBtn);
        footerBar.Children.Add(leftBtns);

        win.Closed += (_, _) => { previewTimer.Stop(); AppController.Current.Player.Speed = savedSpeed; };
        win.Content = root;
        SwitchStep(activeStep);
        win.ShowDialog();
    }

    // ---- 3. Full Lyric Share Card Designer (ShadeTube LyricsShare.cpp) -------------------------------------

    public static void ShowLyricsShareCard(Window? owner, Track track, LyricsData? lyr, int activeLineIdx, TranslationResult? translation)
    {
        var win = new Window
        {
            Title = $"Share Lyrics Card — {track.Name}",
            Width = 920,
            Height = 620,
            Owner = owner,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = ResBrush("BgBase"),
            Foreground = ResBrush("FgPrimary")
        };

        var allLines = lyr?.Lines.Select(l => l.Text).Where(t => !string.IsNullOrWhiteSpace(t)).ToList()
            ?? [track.Name];
        int selA = Math.Clamp(activeLineIdx >= 0 ? activeLineIdx : 0, 0, Math.Max(0, allLines.Count - 1));
        int selB = Math.Min(allLines.Count - 1, selA + 2);
        string styleMode = "gradient"; // gradient | blurred | dark | light
        string ratioMode = "square";   // square | wide | story
        bool centered = false;
        bool includeTrans = translation != null && translation.Lines.Count == (lyr?.Lines.Count ?? 0);

        var grid = new Grid { Margin = new Thickness(24) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(320) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(24) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var leftCol = new DockPanel();
        var hdrLbl = UiFactory.MonoLabel("SELECT LINES (UP TO 6)");
        hdrLbl.Margin = new Thickness(0, 0, 0, 8);
        DockPanel.SetDock(hdrLbl, Dock.Top);
        leftCol.Children.Add(hdrLbl);

        var lineStack = new StackPanel();
        var lineScroll = new ScrollViewer { Content = lineStack, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        leftCol.Children.Add(lineScroll);
        Grid.SetColumn(leftCol, 0);
        grid.Children.Add(leftCol);

        var rightCol = new DockPanel();
        var controls = new WrapPanel { Margin = new Thickness(0, 0, 0, 12) };
        DockPanel.SetDock(controls, Dock.Top);
        rightCol.Children.Add(controls);

        var footer = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 14, 0, 0) };
        DockPanel.SetDock(footer, Dock.Bottom);
        rightCol.Children.Add(footer);

        var previewHost = new Border { Background = ResBrush("BgSurface"), CornerRadius = new CornerRadius(8), Padding = new Thickness(16), Child = new Grid() };
        rightCol.Children.Add(previewHost);
        Grid.SetColumn(rightCol, 2);
        grid.Children.Add(rightCol);

        Border BuildCardVisual(double width, double height)
        {
            Brush cardBg = styleMode switch
            {
                "light" => new SolidColorBrush(Color.FromRgb(244, 244, 246)),
                "dark" => new SolidColorBrush(Color.FromRgb(18, 18, 22)),
                "blurred" => new SolidColorBrush(Color.FromRgb(28, 24, 34)),
                _ => new LinearGradientBrush(Color.FromRgb(42, 34, 72), Color.FromRgb(18, 16, 26), 45)
            };
            var fg = styleMode == "light" ? Brushes.Black : Brushes.White;
            var fgSub = styleMode == "light" ? new SolidColorBrush(Color.FromArgb(180, 0, 0, 0)) : new SolidColorBrush(Color.FromArgb(190, 255, 255, 255));
            var accentBrush = ResBrush("AccentBase");

            var cardGrid = new Grid();
            if (styleMode == "blurred")
            {
                var bgImg = UiFactory.LoadArt(track.Album.Images, 600);
                bgImg.Stretch = Stretch.UniformToFill;
                bgImg.Opacity = 0.45;
                bgImg.Effect = new BlurEffect { Radius = 40 };
                cardGrid.Children.Add(bgImg);
            }

            var content = new DockPanel { Margin = new Thickness(width * 0.065) };
            var hdrDock = new DockPanel { HorizontalAlignment = centered ? HorizontalAlignment.Center : HorizontalAlignment.Left };
            DockPanel.SetDock(hdrDock, Dock.Top);
            var thumb = UiFactory.LoadArt(track.Album.Images, 120);
            thumb.Width = thumb.Height = 52;
            var thumbBorder = new Border { Width = 52, Height = 52, CornerRadius = new CornerRadius(4), ClipToBounds = true, Margin = new Thickness(0, 0, 14, 0), Child = thumb };
            DockPanel.SetDock(thumbBorder, Dock.Left);
            hdrDock.Children.Add(thumbBorder);
            var hMeta = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            hMeta.Children.Add(new TextBlock { Text = track.Name, FontWeight = FontWeights.Bold, FontSize = 17, Foreground = fg, TextTrimming = TextTrimming.CharacterEllipsis });
            hMeta.Children.Add(new TextBlock { Text = track.ArtistLine, FontSize = 13.5, Foreground = fgSub, TextTrimming = TextTrimming.CharacterEllipsis });
            hdrDock.Children.Add(hMeta);
            content.Children.Add(hdrDock);

            var brand = new TextBlock
            {
                Text = "OMNITUNE · LYRICS",
                FontFamily = ResFont("FontMono"),
                FontSize = 11.5,
                FontWeight = FontWeights.Bold,
                Foreground = fgSub,
                HorizontalAlignment = centered ? HorizontalAlignment.Center : HorizontalAlignment.Left,
                Margin = new Thickness(0, 12, 0, 0)
            };
            DockPanel.SetDock(brand, Dock.Bottom);
            content.Children.Add(brand);

            var quotes = new StackPanel
            {
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(centered ? 0 : 12, 20, 0, 12)
            };
            for (int i = selA; i <= selB && i < allLines.Count; i++)
            {
                quotes.Children.Add(new TextBlock
                {
                    Text = allLines[i],
                    FontFamily = ResFont("FontDisplay"),
                    FontSize = Math.Clamp(height / Math.Max(10, (selB - selA + 1) * 5), 18, 30),
                    FontWeight = FontWeights.ExtraBold,
                    Foreground = fg,
                    TextWrapping = TextWrapping.Wrap,
                    TextAlignment = centered ? TextAlignment.Center : TextAlignment.Left,
                    Margin = new Thickness(0, 0, 0, 6)
                });
                if (includeTrans && translation != null && i < translation.Lines.Count && !string.IsNullOrWhiteSpace(translation.Lines[i]))
                {
                    quotes.Children.Add(new TextBlock
                    {
                        Text = translation.Lines[i],
                        FontSize = 14,
                        Foreground = fgSub,
                        TextWrapping = TextWrapping.Wrap,
                        TextAlignment = centered ? TextAlignment.Center : TextAlignment.Left,
                        Margin = new Thickness(0, 0, 0, 8)
                    });
                }
            }
            var quoteWrap = new DockPanel();
            if (!centered)
            {
                var bar = new Border { Width = 3, Background = accentBrush, CornerRadius = new CornerRadius(2), Margin = new Thickness(0, 4, 0, 4) };
                DockPanel.SetDock(bar, Dock.Left);
                quoteWrap.Children.Add(bar);
            }
            quoteWrap.Children.Add(quotes);
            content.Children.Add(quoteWrap);

            cardGrid.Children.Add(content);
            return new Border
            {
                Width = width,
                Height = height,
                Background = cardBg,
                CornerRadius = new CornerRadius(14),
                ClipToBounds = true,
                Child = cardGrid
            };
        }

        void RefreshUi()
        {
            lineStack.Children.Clear();
            for (int i = 0; i < allLines.Count; i++)
            {
                int idx = i;
                bool sel = idx >= selA && idx <= selB;
                var b = new Border
                {
                    Padding = new Thickness(10, 6, 10, 6),
                    Margin = new Thickness(0, 0, 0, 2),
                    Background = sel ? ResBrush("AccentTint12") : Brushes.Transparent,
                    CornerRadius = new CornerRadius(4),
                    Cursor = Cursors.Hand
                };
                b.Child = new TextBlock
                {
                    Text = allLines[i],
                    Foreground = sel ? ResBrush("FgPrimary") : ResBrush("FgSecondary"),
                    TextWrapping = TextWrapping.Wrap,
                    FontSize = 13
                };
                b.MouseLeftButtonUp += (_, _) =>
                {
                    if (Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))
                    {
                        selA = Math.Min(selA, idx);
                        selB = Math.Min(Math.Max(selA, idx), selA + 5);
                    }
                    else
                    {
                        selA = idx;
                        selB = Math.Min(allLines.Count - 1, idx + 2);
                    }
                    RefreshUi();
                };
                lineStack.Children.Add(b);
            }

            double cw = ratioMode == "wide" ? 500 : ratioMode == "story" ? 260 : 390;
            double ch = ratioMode == "wide" ? 282 : ratioMode == "story" ? 440 : 390;
            previewHost.Child = new Viewbox { Stretch = Stretch.Uniform, Child = BuildCardVisual(cw, ch) };
        }

        void AddChoiceBtn(string label, Action act)
        {
            var btn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 28, Content = label, Margin = new Thickness(0, 0, 6, 6) };
            btn.Click += (_, _) => { act(); RefreshUi(); };
            controls.Children.Add(btn);
        }

        AddChoiceBtn("Gradient", () => styleMode = "gradient");
        AddChoiceBtn("Blurred", () => styleMode = "blurred");
        AddChoiceBtn("Dark", () => styleMode = "dark");
        AddChoiceBtn("Light", () => styleMode = "light");
        AddChoiceBtn("1:1 Square", () => ratioMode = "square");
        AddChoiceBtn("16:9 Wide", () => ratioMode = "wide");
        AddChoiceBtn("9:16 Story", () => ratioMode = "story");
        AddChoiceBtn("Align", () => centered = !centered);
        if (translation != null) AddChoiceBtn("Translation", () => includeTrans = !includeTrans);

        BitmapSource RenderExportBitmap()
        {
            int w = ratioMode == "wide" ? 1920 : 1080;
            int h = ratioMode == "wide" ? 1080 : ratioMode == "story" ? 1920 : 1080;
            var card = BuildCardVisual(w / 2.0, h / 2.0);
            card.Measure(new Size(w / 2.0, h / 2.0));
            card.Arrange(new Rect(0, 0, w / 2.0, h / 2.0));
            var rtb = new RenderTargetBitmap(w, h, 192, 192, PixelFormats.Pbgra32);
            rtb.Render(card);
            return rtb;
        }

        var copyBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 34, Content = "Copy PNG", Margin = new Thickness(0, 0, 8, 0) };
        copyBtn.Click += (_, _) =>
        {
            Clipboard.SetImage(RenderExportBitmap());
            AppController.Current.Toast("Copied lyric card image to clipboard");
        };
        var saveBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 34, Content = "Save PNG..." };
        saveBtn.Click += (_, _) =>
        {
            var dlg = new SaveFileDialog { FileName = $"{track.Name} - Lyric Card.png", Filter = "PNG Image|*.png" };
            if (dlg.ShowDialog(win) == true)
            {
                var enc = new PngBitmapEncoder();
                enc.Frames.Add(BitmapFrame.Create(RenderExportBitmap()));
                using var fs = File.Create(dlg.FileName);
                enc.Save(fs);
                AppController.Current.Toast("Exported lyric card PNG");
            }
        };
        footer.Children.Add(copyBtn);
        footer.Children.Add(saveBtn);

        win.Content = grid;
        RefreshUi();
        win.ShowDialog();
    }

    // ---- 4. Fullscreen Distraction-Free Lyrics Window (ShadeTube LyricsFullscreen.cpp) --------------------

    private static Window? _fullscreenWin;

    public static void ToggleLyricsFullscreen(Window? owner)
    {
        if (_fullscreenWin != null)
        {
            _fullscreenWin.Close();
            return;
        }
        var tr = AppController.Current.Player.CurrentTrack;
        if (tr == null) return;
        if (tr.IsRadio) { AppController.Current.Toast("Lyrics are not shown on live radio streams"); return; }
        if (tr.IsPodcast) { AppController.Current.Toast("Podcast episodes show notes instead of lyrics"); return; }

        var win = new Window
        {
            Title = $"Lyrics — {tr.Name}",
            WindowStyle = WindowStyle.None,
            WindowState = WindowState.Maximized,
            Background = ResBrush("BgBase"),
            Foreground = ResBrush("FgPrimary"),
            Owner = owner
        };
        _fullscreenWin = win;

        var root = new Grid();
        var backdrop = new Controls.CoverBackdropControl();
        backdrop.SetCoverUrl(MediaImage.Pick(tr.Album.Images, 400)?.Url);
        backdrop.SetPlaying(AppController.Current.Player.Status == Audio.PlaybackStatus.Playing);
        root.Children.Add(backdrop);
        Action onFsPlayerChanged = () => win.Dispatcher.InvokeAsync(() =>
        {
            var cur = AppController.Current.Player;
            backdrop.SetCoverUrl(MediaImage.Pick(cur.CurrentTrack?.Album.Images, 400)?.Url);
            backdrop.SetPlaying(cur.Status == Audio.PlaybackStatus.Playing);
        });
        AppController.Current.Player.OnChanged += onFsPlayerChanged;
        win.Closed += (_, _) => AppController.Current.Player.OnChanged -= onFsPlayerChanged;

        var layout = new Grid { Margin = new Thickness(48, 24, 48, 32) };
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        layout.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });

        var topHud = new DockPanel { Margin = new Thickness(0, 0, 0, 18) };
        Grid.SetRow(topHud, 0);
        var titleBlock = new StackPanel();
        var titleTxt = new TextBlock { Text = tr.Name, FontFamily = ResFont("FontDisplay"), FontSize = 20, FontWeight = FontWeights.ExtraBold };
        var artistTxt = new TextBlock { Text = tr.ArtistLine, FontSize = 13, Foreground = ResBrush("FgSecondary") };
        titleBlock.Children.Add(titleTxt);
        titleBlock.Children.Add(artistTxt);
        DockPanel.SetDock(titleBlock, Dock.Left);
        topHud.Children.Add(titleBlock);

        var hudBtns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        var offMinus = new Button { Style = ResStyle("GhostButton"), Height = 32, Content = "−0.2s" };
        var offLabel = new Button { Style = ResStyle("GhostButton"), Height = 32, Content = "0.0s", FontFamily = ResFont("FontMono") };
        var offPlus = new Button { Style = ResStyle("GhostButton"), Height = 32, Content = "+0.2s", Margin = new Thickness(0, 0, 10, 0) };
        var transBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "Translate", Margin = new Thickness(0, 0, 8, 0) };
        var romBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "Romanize", Margin = new Thickness(0, 0, 8, 0) };
        var pickBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "Wrong Lyrics?", Margin = new Thickness(0, 0, 8, 0) };
        var shareBtn = new Button { Style = ResStyle("PillSecondaryButton"), Height = 32, Content = "Share Card", Margin = new Thickness(0, 0, 8, 0) };
        var closeBtn = new Button { Style = ResStyle("PillPrimaryButton"), Height = 32, Content = "Close (Esc)" };
        hudBtns.Children.Add(offMinus);
        hudBtns.Children.Add(offLabel);
        hudBtns.Children.Add(offPlus);
        hudBtns.Children.Add(transBtn);
        hudBtns.Children.Add(romBtn);
        hudBtns.Children.Add(pickBtn);
        hudBtns.Children.Add(shareBtn);
        hudBtns.Children.Add(closeBtn);
        topHud.Children.Add(hudBtns);
        layout.Children.Add(topHud);

        var linesStack = new StackPanel { MaxWidth = 860, HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 24, 0, 80) };
        var scroll = new ScrollViewer { Content = linesStack, VerticalScrollBarVisibility = ScrollBarVisibility.Hidden }.EnableSmoothScroll();
        Grid.SetRow(scroll, 1);
        layout.Children.Add(scroll);
        root.Children.Add(layout);

        int lastScrollIdx = -1;
        TranslationResult? curTrans = AppController.Current.ActiveLyricsTranslation;
        void RebuildLines()
        {
            linesStack.Children.Clear();
            lastScrollIdx = -1;
            var curTr = AppController.Current.Player.CurrentTrack;
            var lyr = AppController.Current.ActiveLyrics;
            titleTxt.Text = curTr?.Name ?? "";
            artistTxt.Text = curTr?.ArtistLine ?? "";
            offLabel.Content = lyr != null ? $"{lyr.OffsetMs / 1000.0:+0.0;-0.0;0.0}s" : "0.0s";
            curTrans = AppController.Current.ActiveLyricsTranslation;

            if (lyr == null)
            {
                linesStack.Children.Add(new TextBlock { Text = "No lyrics found for this track.", FontSize = 28, Foreground = ResBrush("FgTertiary"), Margin = new Thickness(0, 80, 0, 0) });
                return;
            }
            if (lyr.Instrumental)
            {
                linesStack.Children.Add(new TextBlock { Text = "♪ Instrumental ♪", FontSize = 38, FontWeight = FontWeights.Bold, Foreground = ResBrush("AccentBase"), Margin = new Thickness(0, 80, 0, 0) });
                return;
            }

            bool isDuet = lyr.IsDuet;
            bool showTrans = AppSettings.Current.LyricsTranslate && curTrans != null && !curTrans.SameLanguage;
            for (int i = 0; i < lyr.Lines.Count; i++)
            {
                var line = lyr.Lines[i];
                var trLine = showTrans && i < curTrans!.Lines.Count ? curTrans.Lines[i] : null;
                linesStack.Children.Add(BuildLyricLineElement(
                    line,
                    isDuet,
                    lyr.HasWordTiming,
                    trLine,
                    30,
                    !isDuet,
                    () => SeekToLyricsTime(lyr, line.TimeMs)));
            }
        }

        void Nudge(int delta)
        {
            var curTr = AppController.Current.Player.CurrentTrack;
            var lyr = AppController.Current.ActiveLyrics;
            if (curTr == null || lyr == null) return;
            lyr.OffsetMs = delta == 0 ? LyricsStore.Instance.SetOffsetMs(curTr.Id, 0) : LyricsStore.Instance.SetOffsetMs(curTr.Id, lyr.OffsetMs + delta);
            offLabel.Content = $"{lyr.OffsetMs / 1000.0:+0.0;-0.0;0.0}s";
        }

        offMinus.Click += (_, _) => Nudge(-200);
        offLabel.Click += (_, _) => Nudge(0);
        offPlus.Click += (_, _) => Nudge(+200);
        transBtn.Click += async (_, _) =>
        {
            AppSettings.Current.LyricsTranslate = !AppSettings.Current.LyricsTranslate;
            AppSettings.Current.MarkDirty();
            await AppController.Current.EnsureTranslationAsync();
            RebuildLines();
        };
        romBtn.Click += (_, _) =>
        {
            AppSettings.Current.LyricsRomanize = !AppSettings.Current.LyricsRomanize;
            AppSettings.Current.MarkDirty();
            _ = AppController.Current.ReloadCurrentLyricsAsync();
        };
        pickBtn.Click += (_, _) => { if (AppController.Current.Player.CurrentTrack is Track ct) ShowLyricsPicker(win, ct); };
        shareBtn.Click += (_, _) =>
        {
            if (AppController.Current.Player.CurrentTrack is Track ct)
                ShowLyricsShareCard(win, ct, AppController.Current.ActiveLyrics, Math.Max(0, lastScrollIdx), AppController.Current.ActiveLyricsTranslation);
        };
        closeBtn.Click += (_, _) => win.Close();

        double lastMouseMoveMs = FrameClock.RealNowMs;
        bool hudDimmed = false;
        win.MouseMove += (_, _) =>
        {
            lastMouseMoveMs = FrameClock.RealNowMs;
            if (hudDimmed)
            {
                hudDimmed = false;
                Motion.AnimateOpacity(topHud, 1.0, Motion.FastMs, MotionEase.Decelerate);
            }
        };
        win.KeyDown += (_, e) => { if (e.Key is Key.Escape or Key.F11) win.Close(); };

        bool closed = false;
        Func<double, bool> frameTick = nowMs =>
        {
            if (closed) return false;
            var curTr = AppController.Current.Player.CurrentTrack;
            var lyr = AppController.Current.ActiveLyrics;
            if (lyr != null)
                UpdateLyricsHighlight(linesStack, lyr, CurrentLyricsClockMs(curTr, lyr), 40, 30, ref lastScrollIdx, scroll);
            if (!hudDimmed && nowMs - lastMouseMoveMs > 2500.0)
            {
                hudDimmed = true;
                Motion.AnimateOpacity(topHud, 0.08, Motion.SlowMs, MotionEase.Standard);
            }
            return true;
        };
        FrameClock.Subscribe(frameTick);

        Action onUpdated = () => win.Dispatcher.InvokeAsync(RebuildLines);
        AppController.Current.OnLyricsUpdated += onUpdated;
        win.Closed += (_, _) =>
        {
            closed = true;
            FrameClock.Unsubscribe(frameTick);
            AppController.Current.OnLyricsUpdated -= onUpdated;
            _fullscreenWin = null;
        };

        win.Content = root;
        RebuildLines();
        win.Show();
    }
}
