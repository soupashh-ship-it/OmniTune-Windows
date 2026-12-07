using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using OmniTune.App.Theme;
using SkiaSharp;
using SkiaSharp.Views.Desktop;
using SkiaSharp.Views.WPF;

namespace OmniTune.App.Controls;

/// <summary>
/// Practical horizontal volume bar matching WaveSeekBar's signature Platinum/Accent style:
/// dynamic mute/speaker button + smooth click-and-drag track + mouse wheel + mono percentage readout.
/// </summary>
public sealed class VolumeBar : UserControl
{
    private readonly Button _muteBtn;
    private readonly SvgIcon _muteIcon;
    private readonly VolumeTrack _track;
    private readonly TextBlock _pctText;

    public float Value { get; private set; } = 0.7f;
    public bool Muted { get; private set; }
    private float _preMuteValue = 0.7f;
    private bool _hovering;

    public event Action<float>? OnValueChanged;

    public VolumeBar()
    {
        Height = 32;
        VerticalAlignment = VerticalAlignment.Center;
        Background = Brushes.Transparent;

        var row = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        _muteIcon = new SvgIcon
        {
            IconName = "volume-3",
            IconSize = 16,
            Width = 15,
            Height = 15
        };

        _muteBtn = new Button
        {
            Width = 28,
            Height = 28,
            Padding = new Thickness(0),
            Content = _muteIcon,
            ToolTip = "Mute / Unmute (M)"
        };
        _muteBtn.SetResourceReference(StyleProperty, "GhostButton");
        _muteBtn.Click += (_, _) => ToggleMute();

        _track = new VolumeTrack(this)
        {
            Width = 78,
            Height = 26,
            Margin = new Thickness(2, 0, 4, 0),
            VerticalAlignment = VerticalAlignment.Center
        };

        _pctText = new TextBlock
        {
            Width = 30,
            Text = "70%",
            FontSize = 10.5,
            TextAlignment = TextAlignment.Right,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false
        };
        _pctText.SetResourceReference(TextBlock.FontFamilyProperty, "FontMono");
        _pctText.SetResourceReference(TextBlock.ForegroundProperty, "FgTertiary");

        row.Children.Add(_muteBtn);
        row.Children.Add(_track);
        row.Children.Add(_pctText);
        Content = row;

        MouseEnter += (_, _) => { _hovering = true; UpdateReadoutBrush(); };
        MouseLeave += (_, _) => { _hovering = false; UpdateReadoutBrush(); };
        MouseWheel += (_, e) =>
        {
            SetValue(Value + (e.Delta > 0 ? 0.04f : -0.04f), notify: true);
            e.Handled = true;
        };

        void OnThemeOrAccent() => Dispatcher.InvokeAsync(() =>
        {
            _track.InvalidateVisual();
            UpdateSpeakerIcon();
            UpdateReadoutBrush();
        });

        Loaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged += OnThemeOrAccent;
            ThemeManager.Instance.OnAccentChanged += OnThemeOrAccent;
        };
        Unloaded += (_, _) =>
        {
            ThemeManager.Instance.OnThemeChanged -= OnThemeOrAccent;
            ThemeManager.Instance.OnAccentChanged -= OnThemeOrAccent;
        };
    }

    public void SetValue(float v, bool notify = false)
    {
        Value = Math.Clamp(v, 0f, 1f);
        if (Value > 0.005f) _preMuteValue = Value;
        Muted = Value <= 0.001f;

        int pct = (int)Math.Round(Value * 100);
        _pctText.Text = Muted ? "0%" : $"{pct}%";
        ToolTip = Muted ? "Muted (Click speaker to unmute)" : $"Volume: {pct}%";
        _track.ToolTip = ToolTip;

        UpdateSpeakerIcon();
        UpdateReadoutBrush();
        _track.InvalidateVisual();

        if (notify) OnValueChanged?.Invoke(Value);
    }

    public void ToggleMute()
    {
        if (Muted)
            SetValue(_preMuteValue > 0.05f ? _preMuteValue : 0.5f, notify: true);
        else
        {
            _preMuteValue = Value > 0.05f ? Value : _preMuteValue;
            SetValue(0f, notify: true);
        }
    }

    private void UpdateSpeakerIcon()
    {
        _muteIcon.IconName = Muted || Value <= 0.001f ? "mute"
            : Value < 0.34f ? "volume-1"
            : Value < 0.67f ? "volume-2"
            : "volume-3";

        if (Muted)
            _muteIcon.SetResourceReference(SvgIcon.TintProperty, "FgTertiary");
        else
            _muteIcon.Tint = null; // Default FgPrimary from SvgIcon
    }

    private void UpdateReadoutBrush()
    {
        if (_hovering || _track.IsDragging)
            _pctText.SetResourceReference(TextBlock.ForegroundProperty, "FgPrimary");
        else
            _pctText.SetResourceReference(TextBlock.ForegroundProperty, "FgTertiary");
    }

    private sealed class VolumeTrack : SKElement
    {
        private readonly VolumeBar _owner;
        private bool _hover;
        private float _hoverT;
        private long _lastTickMs;
        private readonly DispatcherTimer _hoverTimer;
        public bool IsDragging { get; private set; }

        public VolumeTrack(VolumeBar owner)
        {
            _owner = owner;
            Cursor = Cursors.Hand;
            _hoverTimer = new DispatcherTimer(DispatcherPriority.Render)
            {
                Interval = TimeSpan.FromMilliseconds(16)
            };
            _hoverTimer.Tick += OnHoverTick;

            MouseEnter += (_, _) => { _hover = true; _owner.UpdateReadoutBrush(); StartHoverAnim(); };
            MouseLeave += (_, _) => { _hover = false; _owner.UpdateReadoutBrush(); StartHoverAnim(); };
            MouseLeftButtonDown += OnDown;
            MouseMove += OnMove;
            MouseLeftButtonUp += OnUp;
            Unloaded += (_, _) => _hoverTimer.Stop();
        }

        private void StartHoverAnim()
        {
            float target = (_hover || IsDragging) ? 1f : 0f;
            if (Motion.IsReduced)
            {
                _hoverT = target;
                _hoverTimer.Stop();
                InvalidateVisual();
                return;
            }
            if (!_hoverTimer.IsEnabled)
            {
                _lastTickMs = Environment.TickCount64;
                _hoverTimer.Start();
            }
        }

        private void OnHoverTick(object? sender, EventArgs e)
        {
            long now = Environment.TickCount64;
            float dt = Math.Clamp((now - _lastTickMs) / 1000f, 0.004f, 0.05f);
            _lastTickMs = now;

            float target = (_hover || IsDragging) ? 1f : 0f;
            float step = dt / 0.12f;
            if (_hoverT < target) _hoverT = Math.Min(target, _hoverT + step);
            else if (_hoverT > target) _hoverT = Math.Max(target, _hoverT - step);

            InvalidateVisual();
            if (Math.Abs(_hoverT - target) <= 0.004f)
                _hoverTimer.Stop();
        }

        private float FracFromX(double x)
        {
            double padX = 6.0;
            double trackW = Math.Max(1.0, ActualWidth - padX * 2.0);
            return Math.Clamp((float)((x - padX) / trackW), 0f, 1f);
        }

        private void OnDown(object sender, MouseButtonEventArgs e)
        {
            IsDragging = true;
            CaptureMouse();
            _owner.SetValue(FracFromX(e.GetPosition(this).X), notify: true);
            _owner.UpdateReadoutBrush();
            StartHoverAnim();
            InvalidateVisual();
        }

        private void OnMove(object sender, MouseEventArgs e)
        {
            if (!IsDragging) return;
            _owner.SetValue(FracFromX(e.GetPosition(this).X), notify: true);
        }

        private void OnUp(object sender, MouseButtonEventArgs e)
        {
            if (!IsDragging) return;
            IsDragging = false;
            ReleaseMouseCapture();
            _owner.UpdateReadoutBrush();
            StartHoverAnim();
            InvalidateVisual();
        }

        protected override void OnPaintSurface(SKPaintSurfaceEventArgs e)
        {
            var canvas = e.Surface.Canvas;
            canvas.Clear(SKColors.Transparent);

            int w = e.Info.Width;
            int h = e.Info.Height;
            if (w <= 12 || h <= 0) return;

            float cy = h * 0.5f;
            float padX = 6f;
            float trackW = Math.Max(1f, w - padX * 2f);

            var p = ThemeManager.Instance.CurrentPalette;
            var acc = ThemeManager.Instance.CurrentAccent;
            float ht = Motion.IsReduced ? ((_hover || IsDragging) ? 1f : 0f) : _hoverT;
            float trackH = 2.2f + 1.4f * ht;
            float frac = Math.Clamp(_owner.Value, 0f, 1f);
            float fillEnd = padX + frac * trackW;

            // Background track
            using var bgPaint = new SKPaint
            {
                Color = new SKColor(p.FgPrimary.R, p.FgPrimary.G, p.FgPrimary.B, 42),
                StrokeWidth = trackH,
                StrokeCap = SKStrokeCap.Round,
                IsAntialias = true
            };
            canvas.DrawLine(padX, cy, padX + trackW, cy, bgPaint);

            // Active fill
            var activeColor = _owner.Muted
                ? new SKColor(p.FgTertiary.R, p.FgTertiary.G, p.FgTertiary.B, 255)
                : new SKColor(acc.Base.R, acc.Base.G, acc.Base.B, 255);

            if (fillEnd > padX + 0.5f)
            {
                using var fillPaint = new SKPaint
                {
                    Color = activeColor,
                    StrokeWidth = trackH,
                    StrokeCap = SKStrokeCap.Round,
                    IsAntialias = true
                };
                canvas.DrawLine(padX, cy, fillEnd, cy, fillPaint);
            }

            // Signature thumb matching WaveSeekBar with animated halo
            using var thumbPaint = new SKPaint
            {
                Color = activeColor,
                IsAntialias = true
            };
            if (ht > 0.05f)
            {
                using var haloPaint = new SKPaint
                {
                    Color = new SKColor(activeColor.Red, activeColor.Green, activeColor.Blue, (byte)(46 * ht)),
                    IsAntialias = true
                };
                canvas.DrawCircle(fillEnd, cy, 4f + 4f * ht, haloPaint);
            }
            if (ht > 0.55f)
            {
                canvas.DrawCircle(fillEnd, cy, 3.6f + 1.4f * ht, thumbPaint);
            }
            else
            {
                float pillW = 3f + 2f * ht;
                float pillH = 11f - 1.5f * ht;
                canvas.DrawRoundRect(fillEnd - pillW * 0.5f, cy - pillH * 0.5f, pillW, pillH, pillW * 0.5f, pillW * 0.5f, thumbPaint);
            }
        }
    }
}
