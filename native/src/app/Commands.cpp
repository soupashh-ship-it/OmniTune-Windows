// What the keyboard shortcuts do: action handlers, key dispatch, global hotkeys, startup. See Commands.h.
#include "app/Commands.h"

#include "app/Autostart.h"
#include "core/AppPaths.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "ui/TextBox.h"
#include "ui/Window.h"

#include <limits>
#include <set>
#include <unordered_map>

namespace ot::app::commands {

namespace {

std::unordered_map<std::string, std::function<bool()>>& handlers() {
    static std::unordered_map<std::string, std::function<bool()>> h;
    return h;
}

bool g_hasExplicitOverrides = false;
shortcuts::Overrides g_overrides;
uint64_t g_loadedSettingsRevision = (std::numeric_limits<uint64_t>::max)();

HWND g_hotkeyWnd = nullptr;
std::set<int> g_registered;
std::set<std::string> g_failed;
std::function<void(std::string_view)> g_logHook;

shortcuts::Overrides overridesFromSettings(const core::Settings& s) {
    shortcuts::Overrides out;
    if (const auto sc = s.raw().find("shortcuts"); sc != s.raw().end() && sc->is_object()) {
        for (auto it = sc->begin(); it != sc->end(); ++it) {
            if (it.value().is_string()) out[it.key()] = it.value().get<std::string>();
        }
    }
    return out;
}

void unregisterAll() {
    for (int id : g_registered) ::UnregisterHotKey(g_hotkeyWnd, id);
    g_registered.clear();
}

void warnHotkey(std::string_view msg) {
    core::Log::warn("shortcuts", msg);
    if (g_logHook) g_logHook(msg);
}

} // namespace

void saveOverridesToSettings(core::Settings& s, const shortcuts::Overrides& ov) {
    nlohmann::json obj = nlohmann::json::object();
    for (const auto& [k, v] : ov) obj[k] = v;
    s.set("shortcuts", std::move(obj));
    g_loadedSettingsRevision = s.revision();
}

const shortcuts::Overrides& overrides() {
    if (!g_hasExplicitOverrides) {
        const auto& s = core::Settings::get();
        if (g_loadedSettingsRevision != s.revision()) {
            g_overrides = overridesFromSettings(s);
            g_loadedSettingsRevision = s.revision();
        }
    }
    return g_overrides;
}

void setOverrides(shortcuts::Overrides o) {
    g_overrides = std::move(o);
    g_hasExplicitOverrides = true;
}

void clearOverridesForTests() {
    g_hasExplicitOverrides = false;
    g_overrides.clear();
    g_loadedSettingsRevision = (std::numeric_limits<uint64_t>::max)();
}

bool run(std::string_view id) {
    if (auto it = handlers().find(std::string(id)); it != handlers().end() && it->second) {
        const auto fn = it->second;   // may replace the handler table while running
        return fn();
    }
    return false;
}

void setHandler(std::string_view id, std::function<bool()> fn) { handlers()[std::string(id)] = std::move(fn); }
void clearHandlers() { handlers().clear(); }

bool dispatchKey(const ui::KeyEvent& e, Scope scope, bool inTextField, bool modalOverlay) {
    if (shortcuts::isModifierKey(e.vk)) return false;
    if (modalOverlay && !inTextField) return false;
    shortcuts::Combo c;
    c.vk = e.vk;
    c.ctrl = e.ctrl;
    c.alt = e.alt;
    c.shift = e.shift;
    c.win = ::GetKeyState(VK_LWIN) < 0 || ::GetKeyState(VK_RWIN) < 0;
    const auto& ov = overrides();
    std::string id = shortcuts::actionFor(ov, c, false);
    if (id.empty())   // the keypad's + / - / 0 and the layout's "+" key act as Plus / Minus / 0 (zoom), unless bound
        if (const auto alt = shortcuts::fallback(c)) id = shortcuts::actionFor(ov, *alt, false);
    const auto* a = id.empty() ? nullptr : shortcuts::find(id);
    if (!a) return false;
    if (scope == Scope::Mini && !(a->flags & shortcuts::kMini)) return false;
    if (inTextField && !(a->flags & shortcuts::kInText)) return false;
    if (modalOverlay && !(a->flags & shortcuts::kInText)) return false;
    if (e.repeat && !(a->flags & shortcuts::kRepeat)) return true;   // held down: once is enough
    return run(id);
}

bool dispatchKey(const ui::KeyEvent& e, Scope scope, const ui::Window& window, bool extraInTextField) {
    const auto* f = window.focusedWidget();
    const bool widgetInText = f && dynamic_cast<const ui::TextBox*>(f) != nullptr;
    return dispatchKey(e, scope, extraInTextField || widgetInText, window.hasModal());
}

std::wstring shortcutHint(std::string_view id) {
    return shortcuts::display(shortcuts::binding(overrides(), id, false));
}

UINT globalHotkeyModifiers(const shortcuts::Combo& c, unsigned flags) {
    UINT mods = (c.ctrl ? MOD_CONTROL : 0) | (c.alt ? MOD_ALT : 0) | (c.shift ? MOD_SHIFT : 0) | (c.win ? MOD_WIN : 0);
    if (!(flags & shortcuts::kRepeat)) mods |= MOD_NOREPEAT;
    return mods;
}

void setHotkeyLogHookForTests(std::function<void(std::string_view)> hook) { g_logHook = std::move(hook); }

void initGlobalHotkeys(HWND hwnd) {
    g_hotkeyWnd = hwnd;
    applyGlobalHotkeys();
}

void applyGlobalHotkeys() {
    if (!g_hotkeyWnd) return;
    unregisterAll();
    g_failed.clear();
    const auto& o = overrides();
    const auto list = shortcuts::actions();
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& a = list[i];
        if (!(a.flags & shortcuts::kGlobal)) continue;
        const shortcuts::Combo c = shortcuts::binding(o, a.id, true);
        if (c.empty() || shortcuts::check(c, true) != shortcuts::Problem::None) continue;
        const UINT mods = globalHotkeyModifiers(c, a.flags);
        const int id = kHotkeyBase + static_cast<int>(i);
        if (::RegisterHotKey(g_hotkeyWnd, id, mods, c.vk)) {
            g_registered.insert(id);
        } else {
            const DWORD err = ::GetLastError();
            g_failed.insert(a.id);
            const std::string msg = "global hotkey " + shortcuts::format(c) + " for " + a.id +
                                    " not registered (error " + std::to_string(static_cast<unsigned long>(err)) + ")";
            warnHotkey(msg);
        }
    }
    if (!g_registered.empty())
        core::Log::info("shortcuts", std::to_string(g_registered.size()) + " global hotkey(s) registered");
}

bool globalHotkeyFailed(std::string_view id) { return g_failed.count(std::string(id)) > 0; }

bool globalHotkeysAvailable() { return true; }

bool handleHotkey(WPARAM wp) {
    const int id = static_cast<int>(wp);
    if (!g_registered.count(id)) return false;
    const auto list = shortcuts::actions();
    const size_t i = static_cast<size_t>(id - kHotkeyBase);
    if (i < list.size()) {
        core::Log::info("shortcuts", std::string("global hotkey: ") + list[i].id);
        run(list[i].id);
    }
    return true;
}

void shutdownGlobalHotkeys() {
    unregisterAll();
    g_hotkeyWnd = nullptr;
    g_failed.clear();
}

void shutdown() {
    shutdownGlobalHotkeys();
    clearHandlers();
}

std::filesystem::path autostartExe() {
    std::error_code ec;
    auto envEmpty = [](const wchar_t* name) {
        wchar_t buf[8]{};
        return ::GetEnvironmentVariableW(name, buf, 8) == 0 && ::GetLastError() == ERROR_ENVVAR_NOT_FOUND;
    };
    if (!core::AppPaths::isSandboxDataDir() && envEmpty(L"OMNITUNE_UNINSTALL_KEY") &&
        envEmpty(L"OMNITUNE_INSTALL_DIR")) {
        wchar_t buf[MAX_PATH]{};
        DWORD bytes = sizeof(buf);
        if (::RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\OmniTune",
                           L"InstallLocation", RRF_RT_REG_SZ, nullptr, buf, &bytes) == ERROR_SUCCESS) {
            const size_t len = wcsnlen(buf, MAX_PATH);
            if (len > 0) {
                const std::filesystem::path exe = std::filesystem::path(std::wstring(buf, len)) / L"OmniTune.exe";
                if (std::filesystem::exists(exe, ec)) return exe;
            }
        }
    }
    std::wstring exe(MAX_PATH, L'\0');
    while (exe.size() <= 32768) {
        const DWORD n = ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (n == 0) return {};
        if (n < exe.size()) {
            exe.resize(n);
            return std::filesystem::path(exe);
        }
        exe.resize(exe.size() * 2);
    }
    return {};
}

void initSystemFeatures() {
    g_hasExplicitOverrides = false;
    auto& s = core::Settings::get();
    shortcuts::Overrides ov = overridesFromSettings(s);
    if (shortcuts::normalize(ov)) {
        core::Log::info("shortcuts", "invalid or duplicate key bindings dropped");
        saveOverridesToSettings(s, ov);
        g_overrides = ov;
        g_loadedSettingsRevision = s.revision();
        applyGlobalHotkeys();
    } else {
        g_overrides = std::move(ov);
        g_loadedSettingsRevision = s.revision();
    }
    // Keep the Run value on the exe that should start (moved portable copy, a new install): cheap registry reads.
    if (autostart::allowed()) autostart::sync(s.flag("startWithWindows"), autostartExe());
}

} // namespace ot::app::commands
