#pragma once
// What the keyboard shortcuts do (app side of app/Shortcuts): the handlers of the actions, the key dispatch of the
// main window and the mini player, the global hotkeys (RegisterHotKey on the main window) and the startup work of
// the system features (binding cleanup, the "Start with Windows" Run value). UI thread only.
#include "app/Shortcuts.h"
#include "ui/Widget.h"

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ot::core {
class Settings;
}

namespace ot::ui {
class Window;
}

namespace ot::app::commands {

enum class Scope { Main, Mini };

inline constexpr int kHotkeyBase = 0x200;   // + index in shortcuts::actions()

// Runs an action now. False when it can't do anything at the moment, so the key press may still go elsewhere.
bool run(std::string_view id);
// App-provided handlers for what only App / main.cpp can do. Override built-ins; cleared by clearHandlers() / shutdown().
void setHandler(std::string_view id, std::function<bool()> fn);
void clearHandlers();

// A key press no widget took. `inTextField`: a text field has focus, only kInText actions run.
// `modalOverlay`: a modal overlay is open on the host window; non-kInText shortcuts are blocked.
// Auto-repeat runs only kRepeat actions (the others swallow it, so holding Ctrl+L doesn't flip the heart 20 times).
bool dispatchKey(const ui::KeyEvent& e, Scope scope, bool inTextField, bool modalOverlay = false);
// Convenience overload integrating directly with ot::ui::Window (modal overlay + focused TextBox detection).
bool dispatchKey(const ui::KeyEvent& e, Scope scope, const ui::Window& window, bool extraInTextField = false);

// ---- Overrides cache / Settings sync ---------------------------------------------------------------------------------
// Active shortcut overrides (normally synchronized from Settings::get()). Tests may call setOverrides() directly.
const shortcuts::Overrides& overrides();
void setOverrides(shortcuts::Overrides o);
void saveOverridesToSettings(core::Settings& s, const shortcuts::Overrides& ov);
void clearOverridesForTests();

// ---- Global hotkeys (Settings "shortcuts" "global:<id>") -------------------------------------------------------------
void initGlobalHotkeys(HWND hwnd);   // main window exists
// Re-registers every global binding (after a change in Settings). A combo another app already holds fails:
// globalHotkeyFailed() tells which.
void applyGlobalHotkeys();
bool globalHotkeyFailed(std::string_view id);
bool globalHotkeysAvailable();
bool handleHotkey(WPARAM id);        // WM_HOTKEY; true when it was one of ours
void shutdownGlobalHotkeys();
void shutdown();                     // unregisters all global hotkeys and clears handlers
UINT globalHotkeyModifiers(const shortcuts::Combo& c, unsigned flags);
void setHotkeyLogHookForTests(std::function<void(std::string_view)> hook);

// The in-app key combo bound to an action, as menus show it right-aligned ("Ctrl+L"); "" when unbound.
std::wstring shortcutHint(std::string_view id);
// A tooltip that names the action's key after its label, as menus do ("Next   Ctrl+→"): the Window looks the key up
// when the tooltip shows (ui::Window::setTooltipHintResolver), so a rebound key shows at once and an unbound action
// shows the label alone.
inline std::wstring keyTip(std::wstring label, std::string_view id) {
    label += L"\t@";
    label.append(id.begin(), id.end());
    return label;
}

// ---- System features -------------------------------------------------------------------------------------------------
// App startup: drops invalid / duplicate bindings and keeps the Run value in line with Settings::startWithWindows.
void initSystemFeatures();
// The exe Windows should start at sign-in: the installed copy when there is one, else the running exe.
std::filesystem::path autostartExe();

} // namespace ot::app::commands
