using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Core.Models;

namespace OmniTune.App.Controls;

/// <summary>
/// Non-hit-testable cursor-following DragGhost preview card (1:1 ShadeTube DragGhost).
/// Supports single-track / multi-track stacked cards with count badge, or Explorer drop pills.
/// </summary>
public sealed class DragGhostOverlay : Window
{
    private const int GWL_EXSTYLE = -20;
    private const int WS_EX_TRANSPARENT = 0x00000020;
    private const int WS_EX_TOOLWINDOW = 0x00000080;
    private const int WS_EX_NOACTIVATE = 0x08000000;

    [DllImport("user32.dll")]
    private static extern int GetWindowLong(IntPtr hwnd, int index);
    [DllImport("user32.dll")]
    private static extern int SetWindowLong(IntPtr hwnd, int index, int newStyle);
    [DllImport("user32.dll")]
    private static extern bool GetCursorPos(out POINT lpPoint);

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT { public int X; public int Y; }

    private static DragGhostOverlay? _active;
    private readonly DispatcherTimer _followTimer;
    private double _dpiScaleX = 1.0, _dpiScaleY = 1.0;

    private DragGhostOverlay()
    {
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        AllowsTransparency = true;
        Background = Brushes.Transparent;
        ShowInTaskbar = false;
        ShowActivated = false;
        Topmost = true;
        IsHitTestVisible = false;
        SizeToContent = SizeToContent.WidthAndHeight;

        _followTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(16) };
        _followTimer.Tick += (_, _) => UpdateCursorPosition();

        SourceInitialized += (_, _) =>
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            int ex = GetWindowLong(hwnd, GWL_EXSTYLE);
            SetWindowLong(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
            var src = PresentationSource.FromVisual(this);
            if (src?.CompositionTarget != null)
            {
                _dpiScaleX = src.CompositionTarget.TransformToDevice.M11;
                _dpiScaleY = src.CompositionTarget.TransformToDevice.M22;
            }
        };
    }

    public static void ShowTracks(IReadOnlyList<Track> tracks)
    {
        if (tracks.Count == 0) return;
        HideCurrent();

        var first = tracks[0];
        var ghost = new DragGhostOverlay();

        var root = new Grid { Margin = new Thickness(8) };

        if (tracks.Count > 1)
        {
            // Stacked back cards (+8,+8 and +4,+4)
            for (int layer = 2; layer >= 1; layer--)
            {
                var back = new Border
                {
                    Width = 290, Height = 52,
                    Margin = new Thickness(layer * 4, layer * 4, 0, 0),
                    CornerRadius = (CornerRadius)Application.Current.Resources["RadiusMenu"],
                    Background = (Brush)Application.Current.Resources["BgElevated"],
                    BorderBrush = (Brush)Application.Current.Resources["HairDefault"],
                    BorderThickness = new Thickness(1),
                    HorizontalAlignment = HorizontalAlignment.Left,
                    VerticalAlignment = VerticalAlignment.Top
                };
                root.Children.Add(back);
            }
        }

        var front = new Border
        {
            MinWidth = 220, MaxWidth = 310, Height = 52,
            Padding = new Thickness(8, 8, 14, 8),
            CornerRadius = (CornerRadius)Application.Current.Resources["RadiusMenu"],
            Background = (Brush)Application.Current.Resources["BgElevated"],
            BorderBrush = (Brush)Application.Current.Resources["AccentBase"],
            BorderThickness = new Thickness(1),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Top,
            Effect = new System.Windows.Media.Effects.DropShadowEffect { BlurRadius = 24, ShadowDepth = 8, Opacity = 0.45, Color = Colors.Black }
        };

        var row = new DockPanel();
        var artGrid = new Grid { Width = 36, Height = 36, Margin = new Thickness(0, 0, 10, 0) };
        DockPanel.SetDock(artGrid, Dock.Left);

        var artBorder = new Border
        {
            Width = 36, Height = 36,
            CornerRadius = (CornerRadius)Application.Current.Resources["RadiusArt"],
            Background = (Brush)Application.Current.Resources["BgOverlay"],
            ClipToBounds = true
        };
        var img = new Image { Stretch = Stretch.UniformToFill };
        var url = MediaImage.Pick(first.Album.Images, 120)?.Url;
        if (!string.IsNullOrEmpty(url)) ImageLoader.SetImage(img, url, 120);
        artBorder.Child = img;
        artGrid.Children.Add(artBorder);

        if (tracks.Count > 1)
        {
            var badge = new Border
            {
                Background = (Brush)Application.Current.Resources["AccentBase"],
                BorderBrush = (Brush)Application.Current.Resources["BgElevated"],
                BorderThickness = new Thickness(1.5),
                CornerRadius = new CornerRadius(9),
                Padding = new Thickness(5, 1, 5, 1),
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Top,
                Margin = new Thickness(0, -4, -4, 0),
                Child = new TextBlock
                {
                    Text = tracks.Count.ToString(),
                    FontSize = 10, FontWeight = FontWeights.Bold,
                    Foreground = (Brush)Application.Current.Resources["AccentOnAccent"]
                }
            };
            artGrid.Children.Add(badge);
        }
        row.Children.Add(artGrid);

        var textCol = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        textCol.Children.Add(new TextBlock
        {
            Text = first.Name,
            FontSize = 13, FontWeight = FontWeights.SemiBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"],
            TextTrimming = TextTrimming.CharacterEllipsis
        });
        textCol.Children.Add(new TextBlock
        {
            Text = tracks.Count > 1 ? $"{first.ArtistLine} · +{tracks.Count - 1} more" : first.ArtistLine,
            FontSize = 11.5,
            Foreground = (Brush)Application.Current.Resources["FgSecondary"],
            TextTrimming = TextTrimming.CharacterEllipsis
        });
        row.Children.Add(textCol);
        front.Child = row;
        root.Children.Add(front);

        ghost.Content = root;
        _active = ghost;
        ghost.UpdateCursorPosition();
        ghost.Show();
        Motion.SlideFadeIn(root, -4, -4, 0.96, Motion.FastMs, MotionEase.Decelerate);
        ghost._followTimer.Start();
    }

    public static void ShowPill(string label, string iconName = "queue")
    {
        HideCurrent();
        var ghost = new DragGhostOverlay();
        var pill = new Border
        {
            Height = 32,
            Padding = new Thickness(12, 0, 14, 0),
            CornerRadius = new CornerRadius(16),
            Background = (Brush)Application.Current.Resources["BgElevated"],
            BorderBrush = (Brush)Application.Current.Resources["AccentBase"],
            BorderThickness = new Thickness(1),
            Effect = new System.Windows.Media.Effects.DropShadowEffect { BlurRadius = 18, ShadowDepth = 6, Opacity = 0.4, Color = Colors.Black }
        };
        var sp = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        sp.Children.Add(new SvgIcon { IconName = iconName, IconSize = 14, Width = 14, Height = 14, Margin = new Thickness(0, 0, 8, 0) }.Tint("AccentBase"));
        sp.Children.Add(new TextBlock { Text = label, FontSize = 12.5, FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center }.Fg("FgPrimary"));
        pill.Child = sp;

        ghost.Content = pill;
        _active = ghost;
        ghost.UpdateCursorPosition();
        ghost.Show();
        Motion.SlideFadeIn(pill, -4, -4, 0.96, Motion.FastMs, MotionEase.Decelerate);
        ghost._followTimer.Start();
    }

    public static void HideCurrent()
    {
        if (_active == null) return;
        try
        {
            _active._followTimer.Stop();
            _active.Close();
        }
        catch { }
        _active = null;
    }

    private void UpdateCursorPosition()
    {
        if (!GetCursorPos(out var pt)) return;
        Left = pt.X / Math.Max(0.5, _dpiScaleX) + 16;
        Top = pt.Y / Math.Max(0.5, _dpiScaleY) + 12;
    }
}
