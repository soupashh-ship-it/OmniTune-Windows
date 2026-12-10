using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace OmniTune.App.Controls;

/// <summary>
/// Manages keyboard-only focus rings, modal overlay focus trapping (FocusScope),
/// and save/restore focus stacks matching ShadeTube Window::pushOverlay / paintFocusRing.
/// </summary>
public static class FocusScopeHelper
{
    private static readonly Stack<(FrameworkElement Overlay, IInputElement? SavedFocus)> ModalStack = new();
    private static bool _keyboardActive;
    private static bool _installed;

    public static bool IsKeyboardFocusVisible => _keyboardActive;

    public static void Install(Window mainWindow)
    {
        if (_installed || mainWindow == null) return;
        _installed = true;

        mainWindow.PreviewKeyDown += (_, e) =>
        {
            if (e.Key is Key.Tab or Key.Up or Key.Down or Key.Left or Key.Right
                or Key.PageUp or Key.PageDown or Key.Home or Key.End or Key.Enter or Key.Space)
            {
                _keyboardActive = true;
            }
        };
        mainWindow.PreviewMouseDown += (_, _) => _keyboardActive = false;
    }

    public static Style CreateAccentFocusVisualStyle(double cornerRadius = 8, double inset = -2)
    {
        var style = new Style(typeof(Control));
        var template = new ControlTemplate(typeof(Control));
        var factory = new FrameworkElementFactory(typeof(Border));
        factory.SetValue(FrameworkElement.MarginProperty, new Thickness(inset));
        factory.SetValue(Border.CornerRadiusProperty, new CornerRadius(cornerRadius));
        factory.SetValue(Border.BorderThicknessProperty, new Thickness(2));
        factory.SetResourceReference(Border.BorderBrushProperty, "AccentBase");
        factory.SetValue(UIElement.IsHitTestVisibleProperty, false);
        template.VisualTree = factory;
        style.Setters.Add(new Setter(Control.TemplateProperty, template));
        return style;
    }

    public static void PushModal(FrameworkElement overlay, IInputElement? initialFocus = null)
    {
        if (overlay == null) return;
        var saved = Keyboard.FocusedElement;
        ModalStack.Push((overlay, saved));
        KeyboardNavigation.SetTabNavigation(overlay, KeyboardNavigationMode.Cycle);
        KeyboardNavigation.SetDirectionalNavigation(overlay, KeyboardNavigationMode.Cycle);
        overlay.Dispatcher.InvokeAsync(() =>
        {
            if (initialFocus != null)
                Keyboard.Focus(initialFocus);
            else
                overlay.MoveFocus(new TraversalRequest(FocusNavigationDirection.First));
        }, System.Windows.Threading.DispatcherPriority.Input);
    }

    public static void PopModal(FrameworkElement overlay)
    {
        IInputElement? restore = null;
        while (ModalStack.Count > 0)
        {
            var top = ModalStack.Pop();
            if (ReferenceEquals(top.Overlay, overlay))
            {
                restore = top.SavedFocus;
                break;
            }
        }
        if (restore is DependencyObject d && PresentationSource.FromVisual((Visual)d) != null)
        {
            overlay.Dispatcher.InvokeAsync(() => Keyboard.Focus(restore), System.Windows.Threading.DispatcherPriority.Input);
        }
    }
}
