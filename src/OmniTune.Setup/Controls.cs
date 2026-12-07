using System;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace OmniTune.Setup;

/// <summary>
/// Animated sine-wave progress bar with a Platinum vertical pill playhead, matching ShadeTube/OmniTune aesthetic.
/// </summary>
public sealed class WavyProgressBar : FrameworkElement
{
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private double _target;
    private double _shown;
    private double _lastSec;

    public bool IsAnimating { get; set; } = true;

    public WavyProgressBar()
    {
        Height = 20;
        Loaded += (_, _) =>
        {
            _lastSec = _clock.Elapsed.TotalSeconds;
            CompositionTarget.Rendering += OnRenderFrame;
        };
        Unloaded += (_, _) => CompositionTarget.Rendering -= OnRenderFrame;
    }

    public void SetProgress(double value, bool snap = false)
    {
        _target = Math.Clamp(value, 0, 1);
        if (snap) _shown = _target;
        InvalidateVisual();
    }

    public double CurrentShown => _shown;

    private void OnRenderFrame(object? sender, EventArgs e)
    {
        if (!IsAnimating || !IsVisible) return;
        double now = _clock.Elapsed.TotalSeconds;
        double dt = Math.Clamp(now - _lastSec, 0.0, 0.05);
        _lastSec = now;
        _shown += (_target - _shown) * (1.0 - Math.Exp(-dt * 9.0));
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        double w = ActualWidth;
        double h = ActualHeight;
        if (w <= 4 || h <= 0) return;

        double cy = h * 0.5;
        double splitX = Math.Clamp(_shown, 0, 1) * w;
        double gap = 4.5;

        // Remaining straight track
        double restStart = Math.Min(w, splitX + gap);
        if (restStart < w)
        {
            var restPen = new Pen(new SolidColorBrush(SetupTheme.HairStrong), 1.75)
            {
                StartLineCap = PenLineCap.Round,
                EndLineCap = PenLineCap.Round
            };
            dc.DrawLine(restPen, new Point(restStart, cy), new Point(w, cy));
        }

        // Completed flowing sine wave
        double waveEnd = Math.Max(0, splitX - gap * 0.6);
        if (waveEnd > 2.0)
        {
            double phase = IsAnimating ? _clock.Elapsed.TotalSeconds * 4.2 : 0.8;
            double amp = 2.6;
            double freq = 0.24; // radians per dip
            var geo = new StreamGeometry();
            using (var ctx = geo.Open())
            {
                ctx.BeginFigure(new Point(0, cy + Math.Sin(phase) * amp), false, false);
                for (double x = 2; x <= waveEnd; x += 2.0)
                    ctx.LineTo(new Point(x, cy + Math.Sin(x * freq - phase) * amp), true, true);
                ctx.LineTo(new Point(waveEnd, cy + Math.Sin(waveEnd * freq - phase) * amp), true, true);
            }
            geo.Freeze();
            var wavePen = new Pen(SetupTheme.BrushAccent, 1.9)
            {
                StartLineCap = PenLineCap.Round,
                EndLineCap = PenLineCap.Round,
                LineJoin = PenLineJoin.Round
            };
            dc.DrawGeometry(null, wavePen, geo);
        }

        // Vertical pill playhead bar
        dc.DrawRoundedRectangle(SetupTheme.BrushAccent, null, new Rect(splitX - 2.0, cy - 8.0, 4.0, 16.0), 2.0, 2.0);
    }
}

/// <summary>
/// Step status glyph: Platinum circle + dark checkmark when done, smooth spinning arc when active, hairline ring when pending.
/// </summary>
public sealed class StepBadge : FrameworkElement
{
    public enum BadgeState { Pending, Active, Done }

    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private BadgeState _state = BadgeState.Pending;

    public bool IsAnimating { get; set; } = true;

    public StepBadge()
    {
        Width = 22;
        Height = 22;
        Loaded += (_, _) => CompositionTarget.Rendering += OnRenderFrame;
        Unloaded += (_, _) => CompositionTarget.Rendering -= OnRenderFrame;
    }

    public BadgeState State
    {
        get => _state;
        set
        {
            if (_state != value)
            {
                _state = value;
                InvalidateVisual();
            }
        }
    }

    private void OnRenderFrame(object? sender, EventArgs e)
    {
        if (IsAnimating && IsVisible && _state == BadgeState.Active)
            InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        var center = new Point(Width * 0.5, Height * 0.5);
        if (_state == BadgeState.Done)
        {
            dc.DrawEllipse(SetupTheme.BrushAccent, null, center, 10, 10);
            var pen = new Pen(SetupTheme.BrushOnAccent, 1.8)
            {
                StartLineCap = PenLineCap.Round,
                EndLineCap = PenLineCap.Round,
                LineJoin = PenLineJoin.Round
            };
            var geo = new StreamGeometry();
            using (var ctx = geo.Open())
            {
                ctx.BeginFigure(new Point(center.X - 4.0, center.Y + 0.3), false, false);
                ctx.LineTo(new Point(center.X - 1.0, center.Y + 3.5), true, true);
                ctx.LineTo(new Point(center.X + 4.5, center.Y - 3.0), true, true);
            }
            geo.Freeze();
            dc.DrawGeometry(null, pen, geo);
        }
        else if (_state == BadgeState.Active)
        {
            dc.DrawEllipse(null, new Pen(new SolidColorBrush(SetupTheme.HairDefault), 1.5), center, 9.5, 9.5);
            double startDeg = IsAnimating ? ((_clock.Elapsed.TotalSeconds * 400.0) % 360.0) : 20.0;
            double sweepDeg = 105.0;
            double a0 = startDeg * Math.PI / 180.0;
            double a1 = (startDeg + sweepDeg) * Math.PI / 180.0;
            var p0 = new Point(center.X + Math.Cos(a0) * 9.5, center.Y + Math.Sin(a0) * 9.5);
            var p1 = new Point(center.X + Math.Cos(a1) * 9.5, center.Y + Math.Sin(a1) * 9.5);
            var geo = new StreamGeometry();
            using (var ctx = geo.Open())
            {
                ctx.BeginFigure(p0, false, false);
                ctx.ArcTo(p1, new Size(9.5, 9.5), 0, false, SweepDirection.Clockwise, true, true);
            }
            geo.Freeze();
            var arcPen = new Pen(SetupTheme.BrushAccent, 1.8) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round };
            dc.DrawGeometry(null, arcPen, geo);
        }
        else
        {
            dc.DrawEllipse(null, new Pen(new SolidColorBrush(SetupTheme.HairDefault), 1.25), center, 9.5, 9.5);
        }
    }
}

/// <summary>
/// Full clickable option row with animated Platinum pill switch.
/// </summary>
public sealed class OptionToggleRow : Border
{
    private readonly FrameworkElement _switchCanvas;
    private readonly Border _track;
    private readonly Border _thumb;
    private bool _isOn;
    private double _animT;
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private double _lastSec;

    public event Action<bool>? Changed;

    public bool IsOn
    {
        get => _isOn;
        set
        {
            if (_isOn == value) return;
            _isOn = value;
            Changed?.Invoke(_isOn);
        }
    }

    public void SetSilent(bool value)
    {
        _isOn = value;
        _animT = value ? 1.0 : 0.0;
        UpdateVisuals();
    }

    public OptionToggleRow(string title, string? description, bool initialValue, bool isLast = false)
    {
        _isOn = initialValue;
        _animT = initialValue ? 1.0 : 0.0;
        Cursor = Cursors.Hand;
        Background = Brushes.Transparent;
        BorderBrush = isLast ? Brushes.Transparent : SetupTheme.BrushHairSubtle;
        BorderThickness = isLast ? new Thickness(0) : new Thickness(0, 0, 0, 1);
        Padding = string.IsNullOrEmpty(description) ? new Thickness(0, 7, 0, 7) : new Thickness(0, 10, 0, 10);

        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var textStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 16, 0) };
        textStack.Children.Add(new TextBlock
        {
            Text = title,
            FontFamily = SetupTheme.FontDisplay,
            FontSize = 13.5,
            FontWeight = FontWeights.Medium,
            Foreground = SetupTheme.BrushFgPrimary
        });
        if (!string.IsNullOrEmpty(description))
        {
            textStack.Children.Add(new TextBlock
            {
                Text = description,
                FontFamily = SetupTheme.FontDisplay,
                FontSize = 12,
                Foreground = SetupTheme.BrushFgSecondary,
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 3, 0, 0)
            });
        }
        Grid.SetColumn(textStack, 0);
        grid.Children.Add(textStack);

        _track = new Border
        {
            Width = 40,
            Height = 22,
            CornerRadius = new CornerRadius(11),
            BorderThickness = new Thickness(1)
        };
        _thumb = new Border
        {
            Width = 16,
            Height = 16,
            CornerRadius = new CornerRadius(8),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center
        };
        _track.Child = _thumb;

        _switchCanvas = _track;
        _switchCanvas.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(_switchCanvas, 1);
        grid.Children.Add(_switchCanvas);

        Child = grid;
        UpdateVisuals();

        MouseLeftButtonUp += (_, _) => IsOn = !IsOn;
        Loaded += (_, _) =>
        {
            _lastSec = _clock.Elapsed.TotalSeconds;
            CompositionTarget.Rendering += OnRenderTick;
        };
        Unloaded += (_, _) => CompositionTarget.Rendering -= OnRenderTick;
    }

    private void OnRenderTick(object? sender, EventArgs e)
    {
        double now = _clock.Elapsed.TotalSeconds;
        double dt = Math.Clamp(now - _lastSec, 0, 0.05);
        _lastSec = now;
        double target = _isOn ? 1.0 : 0.0;
        if (Math.Abs(_animT - target) > 0.002)
        {
            _animT += (target - _animT) * (1.0 - Math.Exp(-dt * 18.0));
            UpdateVisuals();
        }
        else if (_animT != target)
        {
            _animT = target;
            UpdateVisuals();
        }
    }

    private void UpdateVisuals()
    {
        Color offTrack = Color.FromRgb(0x23, 0x23, 0x2A);
        Color offBorder = Color.FromRgb(0x3B, 0x3B, 0x45);
        Color offThumb = Color.FromRgb(0x8E, 0x8E, 0x95);

        _track.Background = new SolidColorBrush(SetupTheme.LerpColor(offTrack, SetupTheme.Accent, _animT));
        _track.BorderBrush = new SolidColorBrush(SetupTheme.LerpColor(offBorder, SetupTheme.Accent, _animT));
        _thumb.Background = new SolidColorBrush(SetupTheme.LerpColor(offThumb, SetupTheme.OnAccent, _animT));
        _thumb.Margin = new Thickness(2.0 + _animT * 18.0, 0, 0, 0);
    }
}
