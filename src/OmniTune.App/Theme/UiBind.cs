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
