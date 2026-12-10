using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio.Video;
using OmniTune.Core;

namespace OmniTune.App.Views;

/// <summary>
/// Hardware/bitmap VSync video viewport layered over cover art (Inline inside NowPlaying OR Window inside VideoPopupWindow).
/// Registers/unregisters visibility automatically so decoding allocates zero CPU/RAM when hidden.
/// </summary>
public sealed class VideoViewControl : Grid
{
    public enum ViewStyle { Inline, Window }

    private readonly ViewStyle _style;
    private readonly Image _videoImage;
    private readonly Border _notePill;
    private readonly TextBlock _noteTxt;
    private readonly StackPanel _hoverActions;
    private WriteableBitmap? _bitmap;
    private Func<double, bool>? _frameSub;
    private bool _hasBitmapFrame;

    public bool HasPicture => _hasBitmapFrame && _videoImage.Opacity >= 0.99;

    public event Action? PopOutClicked;
    public event Action<FrameworkElement>? MoreClicked;

    public VideoViewControl(ViewStyle style = ViewStyle.Inline)
    {
        _style = style;
        Background = Brushes.Transparent;
        ClipToBounds = true;

        _videoImage = new Image
        {
            Stretch = style == ViewStyle.Inline ? Stretch.UniformToFill : Stretch.Uniform,
            Opacity = 0.0,
            IsHitTestVisible = false
        };
        RenderOptions.SetBitmapScalingMode(_videoImage, BitmapScalingMode.HighQuality);
        Children.Add(_videoImage);

        _noteTxt = new TextBlock
        {
            FontSize = 10,
            FontWeight = FontWeights.SemiBold
        }.Font("FontMono").Fg("FgPrimary");
        _notePill = new Border
        {
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(12),
            Padding = new Thickness(8, 4, 8, 4),
            Visibility = Visibility.Collapsed,
            IsHitTestVisible = false,
            Child = _noteTxt
        }.Bg("ScrimHeavyBrush").Radius("RadiusBadge");
        Children.Add(_notePill);

        _hoverActions = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(10),
            Opacity = 0.0
        };

        var btnMore = new Button
        {
            Width = 32,
            Height = 32,
            Padding = new Thickness(0),
            Margin = new Thickness(0, 0, 6, 0),
            ToolTip = I18n.Tr("Video options"),
            Content = new SvgIcon { IconName = "more", IconSize = 16, Width = 16, Height = 16 }.Tint("FgPrimary")
        };
        btnMore.SetResourceReference(StyleProperty, "OutlinePlayCircle");
        btnMore.Click += (_, e) => { e.Handled = true; MoreClicked?.Invoke(btnMore); };
        _hoverActions.Children.Add(btnMore);

        if (style == ViewStyle.Inline)
        {
            var btnPop = new Button
            {
                Width = 32,
                Height = 32,
                Padding = new Thickness(0),
                ToolTip = I18n.Tr("Pop out video window"),
                Content = new SvgIcon { IconName = "maximize", IconSize = 14, Width = 14, Height = 14 }.Tint("FgPrimary")
            };
            btnPop.SetResourceReference(StyleProperty, "OutlinePlayCircle");
            btnPop.Click += (_, e) => { e.Handled = true; PopOutClicked?.Invoke(); };
            _hoverActions.Children.Add(btnPop);
            Children.Add(_hoverActions);

            MouseEnter += (_, _) =>
            {
                if (AppController.Current.VideoMode.IsOn)
                    Motion.AnimateOpacity(_hoverActions, 1.0, Motion.FastMs, MotionEase.Decelerate);
            };
            MouseLeave += (_, _) => Motion.AnimateOpacity(_hoverActions, 0.0, Motion.FastMs, MotionEase.Standard);
            MouseLeftButtonDown += (_, e) =>
            {
                if (e.ClickCount == 2 && AppController.Current.VideoMode.IsOn)
                {
                    e.Handled = true;
                    PopOutClicked?.Invoke();
                }
            };
        }

        IsVisibleChanged += (_, _) => UpdateSubscription();
        Loaded += (_, _) => { UpdateSubscription(); RefreshStatus(); };
        Unloaded += (_, _) => StopSubscription();
        AppController.Current.VideoMode.OnStateChanged += OnVideoStateChanged;
    }

    private void OnVideoStateChanged()
    {
        Dispatcher.BeginInvoke(() =>
        {
            RefreshStatus();
            UpdateSubscription();
        });
    }

    private void RefreshStatus()
    {
        var vm = AppController.Current.VideoMode;
        if (!vm.IsOn || !vm.IsOffered)
        {
            _hasBitmapFrame = false;
            _videoImage.Opacity = 0.0;
            _notePill.Visibility = Visibility.Collapsed;
            return;
        }

        if (!string.IsNullOrEmpty(vm.StatusNote) && vm.Phase != VideoPhase.Ready)
        {
            _noteTxt.Text = I18n.Tr(vm.StatusNote);
            _notePill.Visibility = Visibility.Visible;
        }
        else
        {
            _notePill.Visibility = Visibility.Collapsed;
        }
    }

    private void UpdateSubscription()
    {
        var vm = AppController.Current.VideoMode;
        bool shouldRun = IsLoaded && IsVisible && vm.IsOn && vm.IsOffered;
        if (shouldRun)
        {
            vm.RegisterView(this);
            if (_frameSub == null)
            {
                _frameSub = OnVSyncTick;
                FrameClock.Subscribe(_frameSub);
            }
        }
        else
        {
            StopSubscription();
        }
    }

    private void StopSubscription()
    {
        AppController.Current.VideoMode.UnregisterView(this);
        if (_frameSub != null)
        {
            FrameClock.Unsubscribe(_frameSub);
            _frameSub = null;
        }
    }

    private bool OnVSyncTick(double _)
    {
        var vm = AppController.Current.VideoMode;
        if (!IsLoaded || !IsVisible || !vm.IsOn)
        {
            _frameSub = null;
            return false;
        }

        vm.PollFrame(out VideoFrameData? frame, out double targetOpacity);
        if (frame != null)
        {
            if (_bitmap == null || _bitmap.PixelWidth != frame.Width || _bitmap.PixelHeight != frame.Height)
            {
                _bitmap = new WriteableBitmap(frame.Width, frame.Height, 96, 96, PixelFormats.Bgr32, null);
                _videoImage.Source = _bitmap;
            }
            _bitmap.WritePixels(
                new Int32Rect(0, 0, frame.Width, frame.Height),
                frame.BgraPixels,
                frame.Width * 4,
                0);
            _hasBitmapFrame = true;
            _notePill.Visibility = Visibility.Collapsed;
        }

        if (Math.Abs(_videoImage.Opacity - targetOpacity) > 0.01)
            Motion.AnimateOpacity(_videoImage, targetOpacity, 160.0, MotionEase.Decelerate);

        return true;
    }
}
