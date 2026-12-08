using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using OmniTune.App.Controls;
using WpfBorder = System.Windows.Controls.Border;

namespace OmniTune.App.Theme;

/// <summary>
/// DynamicResource binding helpers so C#-constructed UI synchronizes live with Theme, Accent, Corner Radius, and Font changes.
/// </summary>
public static class UiBind
{
    public static T Bg<T>(this T el, string key) where T : FrameworkElement
    {
        if (el is WpfBorder) el.SetResourceReference(WpfBorder.BackgroundProperty, key);
        else if (el is Control) el.SetResourceReference(Control.BackgroundProperty, key);
        else el.SetResourceReference(Panel.BackgroundProperty, key);
        return el;
    }

    public static T Border<T>(this T el, string key) where T : FrameworkElement
    {
        if (el is WpfBorder) el.SetResourceReference(WpfBorder.BorderBrushProperty, key);
        else el.SetResourceReference(Control.BorderBrushProperty, key);
        return el;
    }

    public static WpfBorder Radius(this WpfBorder b, string key)
    {
        b.SetResourceReference(WpfBorder.CornerRadiusProperty, key);
        return b;
    }

    public static WpfBorder ClipRounded(this WpfBorder b, bool isCircle = false)
    {
        b.ClipToBounds = true;
        void UpdateClip()
        {
            double w = b.ActualWidth;
            double h = b.ActualHeight;
            if (w <= 0) w = b.Width;
            if (h <= 0) h = b.Height;
            if (double.IsNaN(w) || double.IsNaN(h) || w <= 0 || h <= 0) return;

            if (isCircle)
            {
                b.Clip = new EllipseGeometry(new Point(w * 0.5, h * 0.5), w * 0.5, h * 0.5);
            }
            else
            {
                double r = b.CornerRadius.TopLeft;
                b.Clip = r > 0.2
                    ? new RectangleGeometry(new Rect(0, 0, w, h), r, r)
                    : null;
            }
        }

        b.SizeChanged += (_, _) => UpdateClip();
        b.Loaded += (_, _) => UpdateClip();
        void OnThemeSync() => b.Dispatcher.InvokeAsync(UpdateClip);
        b.Loaded += (_, _) => ThemeManager.Instance.OnThemeChanged += OnThemeSync;
        b.Unloaded += (_, _) => ThemeManager.Instance.OnThemeChanged -= OnThemeSync;
        UpdateClip();
        return b;
    }

    public static T Fg<T>(this T el, string key) where T : FrameworkElement
    {
        if (el is TextBlock) el.SetResourceReference(TextBlock.ForegroundProperty, key);
        else el.SetResourceReference(Control.ForegroundProperty, key);
        return el;
    }

    public static T Font<T>(this T el, string key) where T : FrameworkElement
    {
        if (el is TextBlock) el.SetResourceReference(TextBlock.FontFamilyProperty, key);
        else el.SetResourceReference(Control.FontFamilyProperty, key);
        return el;
    }

    public static SvgIcon Tint(this SvgIcon icon, string key)
    {
        icon.SetResourceReference(SvgIcon.TintProperty, key);
        return icon;
    }

    public static TextBox Caret(this TextBox tb, string key)
    {
        tb.SetResourceReference(TextBox.CaretBrushProperty, key);
        return tb;
    }

    public static void TrySetForeground(Run r, string key)
    {
        if (Application.Current?.Resources[key] is Brush b)
            r.Foreground = b;
    }
}
