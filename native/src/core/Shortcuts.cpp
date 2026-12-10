#include "core/Shortcuts.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <set>

namespace ot::core::shortcuts {

namespace {

constexpr int VkBack = 0x08;
constexpr int VkTab = 0x09;
constexpr int VkReturn = 0x0D;
constexpr int VkShift = 0x10;
constexpr int VkControl = 0x11;
constexpr int VkMenu = 0x12;
constexpr int VkEscape = 0x1B;
constexpr int VkSpace = 0x20;
constexpr int VkPrior = 0x21;
constexpr int VkNext = 0x22;
constexpr int VkEnd = 0x23;
constexpr int VkHome = 0x24;
constexpr int VkLeft = 0x25;
constexpr int VkUp = 0x26;
constexpr int VkRight = 0x27;
constexpr int VkDown = 0x28;
constexpr int VkInsert = 0x2D;
constexpr int VkDelete = 0x2E;
constexpr int VkLWin = 0x5B;
constexpr int VkRWin = 0x5C;
constexpr int VkApps = 0x5D;
constexpr int VkNumpad0 = 0x60;
constexpr int VkNumpad9 = 0x69;
constexpr int VkMultiply = 0x6A;
constexpr int VkAdd = 0x6B;
constexpr int VkSubtract = 0x6D;
constexpr int VkDecimal = 0x6E;
constexpr int VkDivide = 0x6F;
constexpr int VkF1 = 0x70;
constexpr int VkF10 = 0x79;
constexpr int VkF12 = 0x7B;
constexpr int VkF24 = 0x87;
constexpr int VkLShift = 0xA0;
constexpr int VkRMenu = 0xA5;
constexpr int VkBrowserBack = 0xA6;
constexpr int VkBrowserFavorites = 0xAB;
constexpr int VkVolumeMute = 0xAD;
constexpr int VkMediaNextTrack = 0xB0;
constexpr int VkLaunchMediaSelect = 0xB5;
constexpr int VkOem1 = 0xBA;
constexpr int VkOemPlus = 0xBB;
constexpr int VkOemComma = 0xBC;
constexpr int VkOemMinus = 0xBD;
constexpr int VkOemPeriod = 0xBE;
constexpr int VkOem2 = 0xBF;
constexpr int VkOem3 = 0xC0;
constexpr int VkOem4 = 0xDB;
constexpr int VkOem5 = 0xDC;
constexpr int VkOem6 = 0xDD;
constexpr int VkOem7 = 0xDE;

// Display order = the order of the Settings keyboard rows. Defaults are v0.2.1's, unchanged.
const std::vector<ShortcutAction> kActions = {
    // Playback
    {"play-pause", "Play / pause", ShortcutCategory::Playback, "Space", kGlobal | kMini},
    {"next", "Next song", ShortcutCategory::Playback, "Ctrl+Right", kGlobal | kMini},
    {"previous", "Previous song", ShortcutCategory::Playback, "Ctrl+Left", kGlobal | kMini},
    {"seek-forward", "Seek forward 5s", ShortcutCategory::Playback, "Right", kMini | kRepeat},
    {"seek-back", "Seek back 5s", ShortcutCategory::Playback, "Left", kMini | kRepeat},
    {"seek-forward-long", "Seek forward 10s", ShortcutCategory::Playback, "L", kRepeat},
    {"seek-back-long", "Seek back 10s", ShortcutCategory::Playback, "J", kRepeat},
    {"volume-up", "Volume up", ShortcutCategory::Playback, "Up", kGlobal | kMini | kRepeat},
    {"volume-down", "Volume down", ShortcutCategory::Playback, "Down", kGlobal | kMini | kRepeat},
    {"mute", "Mute", ShortcutCategory::Playback, "Ctrl+M", kMini},
    {"like", "Like current song", ShortcutCategory::Playback, "Ctrl+L", kGlobal | kMini},
    {"shuffle", "Shuffle", ShortcutCategory::Playback, "S", kMini},
    {"smart-shuffle", "Smart shuffle", ShortcutCategory::Playback, "Shift+S", kNoFlags},
    {"repeat", "Repeat mode", ShortcutCategory::Playback, "R", kMini},
    {"speed-up", "Faster playback", ShortcutCategory::Playback, "Shift+.", kMini},
    {"speed-down", "Slower playback", ShortcutCategory::Playback, "Shift+,", kMini},
    {"speed-normal", "Normal speed", ShortcutCategory::Playback, "Shift+N", kMini},
    {"preview", "Preview song", ShortcutCategory::Playback, "", kNoFlags},

    // Navigation
    {"command-palette", "Command palette", ShortcutCategory::Navigation, "Ctrl+K", kInText},
    {"search", "Search", ShortcutCategory::Navigation, "Ctrl+F", kInText},
    {"go-back", "Back", ShortcutCategory::Navigation, "Alt+Left", kNoFlags},
    {"go-forward", "Forward", ShortcutCategory::Navigation, "Alt+Right", kNoFlags},
    {"go-home", "Home", ShortcutCategory::Navigation, "Alt+Home", kNoFlags},
    {"go-library", "Library", ShortcutCategory::Navigation, "Ctrl+Shift+B", kNoFlags},
    {"go-liked", "Liked Songs", ShortcutCategory::Navigation, "Ctrl+Shift+H", kNoFlags},
    {"go-downloads", "Downloads", ShortcutCategory::Navigation, "Ctrl+Shift+D", kNoFlags},
    {"go-local", "Local files", ShortcutCategory::Navigation, "Ctrl+Shift+O", kNoFlags},
    {"go-radio", "Radio", ShortcutCategory::Navigation, "Ctrl+Shift+R", kNoFlags},
    {"go-stats", "Stats", ShortcutCategory::Navigation, "Ctrl+Shift+Y", kNoFlags},
    {"go-new-releases", "New releases", ShortcutCategory::Navigation, "Ctrl+Shift+N", kNoFlags},
    {"settings", "Settings", ShortcutCategory::Navigation, "Ctrl+,", kNoFlags},
    {"import-playlist", "Import playlist", ShortcutCategory::Navigation, "Ctrl+I", kNoFlags},
    {"recognize-song", "Recognize song", ShortcutCategory::Navigation, "Ctrl+Shift+S", kNoFlags},

    // View
    {"now-playing", "Now playing", ShortcutCategory::View, "F11", kMini},
    {"toggle-sidebar", "Show or hide sidebar", ShortcutCategory::View, "Ctrl+B", kNoFlags},
    {"sidebar-more", "More sidebar items", ShortcutCategory::View, "", kNoFlags},
    {"queue", "Queue", ShortcutCategory::View, "Q", kNoFlags},
    {"friend-activity", "Friend Activity", ShortcutCategory::View, "Ctrl+Shift+A", kNoFlags},
    {"listen-together", "Listen Together", ShortcutCategory::View, "Ctrl+Shift+J", kNoFlags},
    {"lyrics-fullscreen", "Full-screen lyrics", ShortcutCategory::View, "Ctrl+Shift+L", kNoFlags},
    {"lyrics-earlier", "Lyrics earlier", ShortcutCategory::View, "[", kRepeat},
    {"lyrics-later", "Lyrics later", ShortcutCategory::View, "]", kRepeat},
    {"mini-player", "Mini player", ShortcutCategory::View, "Ctrl+Shift+M", kGlobal | kMini},
    {"show-window", "Show or hide OmniTune", ShortcutCategory::View, "", kGlobalOnly},
    {"toggle-theme", "Switch light or dark theme", ShortcutCategory::View, "Ctrl+Shift+T", kNoFlags},
    {"zoom-in", "Zoom in", ShortcutCategory::View, "Ctrl+=", kInText | kRepeat},
    {"zoom-out", "Zoom out", ShortcutCategory::View, "Ctrl+-", kInText | kRepeat},
    {"zoom-reset", "Actual size", ShortcutCategory::View, "Ctrl+0", kInText},
    {"compact-lists", "Compact song lists", ShortcutCategory::View, "Ctrl+Shift+C", kNoFlags},
    {"mini-strip", "Mini player: Strip", ShortcutCategory::View, "1", kMini},
    {"mini-square", "Mini player: Square", ShortcutCategory::View, "2", kMini},
    {"mini-wide", "Mini player: Wide", ShortcutCategory::View, "3", kMini},
    {"mini-on-top", "Mini player: Always on top", ShortcutCategory::View, "T", kMini},
    {"video-mode", "Music video mode", ShortcutCategory::View, "W", kMini},
    {"video-window", "Pop-out video window", ShortcutCategory::View, "Shift+W", kMini},
    {"visualizer", "Visualizer", ShortcutCategory::View, "V", kNoFlags},
};

std::string toUpper(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

bool startsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::string keyName(unsigned vk, bool display) {
    switch (vk) {
        case VkSpace: return "Space";
        case VkReturn: return "Enter";
        case VkTab: return "Tab";
        case VkEscape: return "Esc";
        case VkBack: return "Backspace";
        case VkDelete: return display ? "Del" : "Delete";
        case VkInsert: return display ? "Ins" : "Insert";
        case VkHome: return "Home";
        case VkEnd: return "End";
        case VkPrior: return display ? "PgUp" : "PageUp";
        case VkNext: return display ? "PgDn" : "PageDown";
        case VkLeft: return display ? "\u2190" : "Left";
        case VkRight: return display ? "\u2192" : "Right";
        case VkUp: return display ? "\u2191" : "Up";
        case VkDown: return display ? "\u2193" : "Down";
        case VkOemPlus: return "=";
        case VkOemMinus: return "-";
        case VkOemComma: return ",";
        case VkOemPeriod: return ".";
        case VkOem2: return "/";
        case VkOem1: return ";";
        case VkOem7: return "'";
        case VkOem4: return "[";
        case VkOem6: return "]";
        case VkOem5: return "\\";
        case VkOem3: return "`";
        case VkAdd: return "Num+";
        case VkSubtract: return "Num-";
        case VkMultiply: return "Num*";
        case VkDivide: return "Num/";
        case VkDecimal: return "Num.";
        default: break;
    }
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    if (vk >= VkF1 && vk <= VkF24) return "F" + std::to_string(vk - VkF1 + 1);
    if (vk >= VkNumpad0 && vk <= VkNumpad9) return "Num" + std::to_string(vk - VkNumpad0);

    const unsigned ch = ::MapVirtualKeyW(vk, 2) & 0xFFFF;
    if (ch >= 0x21 && ch < 0x7F) {
        char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (c != '+') return std::string(1, c);
    }
    char buf[16];
    std::snprintf(buf, sizeof buf, "VK_%02X", vk);
    return buf;
}

unsigned parseKeyToken(std::string_view token) {
    if (token.empty()) return 0;
    const std::string upper = toUpper(token);

    const std::pair<std::string_view, unsigned> table[] = {
        {"SPACE", VkSpace},       {"ENTER", VkReturn},     {"RETURN", VkReturn},   {"TAB", VkTab},
        {"ESC", VkEscape},        {"ESCAPE", VkEscape},    {"BACKSPACE", VkBack},  {"BACK", VkBack},
        {"DEL", VkDelete},        {"DELETE", VkDelete},    {"INS", VkInsert},      {"INSERT", VkInsert},
        {"HOME", VkHome},         {"END", VkEnd},          {"PGUP", VkPrior},      {"PAGEUP", VkPrior},
        {"PGDN", VkNext},         {"PAGEDOWN", VkNext},    {"LEFT", VkLeft},       {"RIGHT", VkRight},
        {"UP", VkUp},             {"DOWN", VkDown},        {"PLUS", VkOemPlus},    {"=", VkOemPlus},
        {"MINUS", VkOemMinus},    {"-", VkOemMinus},       {",", VkOemComma},      {".", VkOemPeriod},
        {"/", VkOem2},            {";", VkOem1},           {"'", VkOem7},          {"[", VkOem4},
        {"]", VkOem6},            {"\\", VkOem5},          {"`", VkOem3},          {"NUM+", VkAdd},
        {"NUM-", VkSubtract},     {"NUM*", VkMultiply},    {"NUM/", VkDivide},     {"NUM.", VkDecimal},
    };
    for (const auto& [name, vk] : table) {
        if (upper == name) return vk;
    }

    if (upper.size() == 1) {
        const char c = upper[0];
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) return static_cast<unsigned>(c);
    }
    if (upper.size() >= 2 && upper.size() <= 3 && upper[0] == 'F' && std::isdigit(static_cast<unsigned char>(upper[1]))) {
        const int fn = std::atoi(upper.c_str() + 1);
        if (fn >= 1 && fn <= 24) return static_cast<unsigned>(VkF1 + fn - 1);
    }
    if (upper.size() == 4 && startsWith(upper, "NUM") && upper[3] >= '0' && upper[3] <= '9')
        return static_cast<unsigned>(VkNumpad0 + (upper[3] - '0'));
    if (startsWith(upper, "VK_") && upper.size() > 3) {
        const unsigned value = static_cast<unsigned>(std::strtoul(upper.c_str() + 3, nullptr, 16));
        if (value != 0) return value;
    }
    return 0;
}

std::string formatCombo(unsigned mods, unsigned vk, bool display) {
    if (vk == 0) return {};
    std::string out;
    if (mods & kModControl) out += "Ctrl+";
    if (mods & kModAlt) out += "Alt+";
    if (mods & kModShift) out += "Shift+";
    if (mods & kModWin) out += "Win+";
    out += keyName(vk, display);
    return out;
}

const ShortcutAction* lookup(std::string_view id) { return find(id); }

void setOverride(Bindings& overrides, const ShortcutAction& action, bool global, const std::string& formatted) {
    const std::string key = settingsKey(action.id, global);
    if (formatted == defaultBinding(action, global))
        overrides.erase(key);
    else
        overrides[key] = formatted;
}

} // namespace

const std::vector<ShortcutAction>& actions() { return kActions; }

const ShortcutAction* find(std::string_view id) {
    if (id.empty()) return nullptr;
    for (const auto& action : kActions) {
        if (action.id.size() == id.size() && _stricmp(std::string(action.id).c_str(), std::string(id).c_str()) == 0)
            return &action;
    }
    return nullptr;
}

unsigned resolveVirtualKey(unsigned vk, unsigned scanCode) {
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return vk;
    switch (vk) {
        case VkSpace: case VkReturn: case VkTab: case VkEscape: case VkBack: case VkDelete: case VkInsert:
        case VkHome: case VkEnd: case VkPrior: case VkNext: case VkLeft: case VkRight: case VkUp: case VkDown:
        case VkOem1: case VkOemPlus: case VkOemComma: case VkOemMinus: case VkOemPeriod: case VkOem2:
        case VkOem3: case VkOem4: case VkOem5: case VkOem6: case VkOem7:
        case VkAdd: case VkSubtract: case VkMultiply: case VkDivide: case VkDecimal:
            return vk;
        default: break;
    }
    if (vk >= VkF1 && vk <= VkF24) return vk;

    const HKL layout = ::GetKeyboardLayout(0);
    if (scanCode == 0) scanCode = ::MapVirtualKeyExW(vk, 0 /* MAPVK_VK_TO_VSC */, layout);

    wchar_t buf[4]{};
    BYTE state[256]{};
    const int rc = ::ToUnicodeEx(vk, scanCode, state, buf, 4, 0, layout);
    if (rc > 0) {
        const wchar_t upper = static_cast<wchar_t>(std::towupper(static_cast<wint_t>(buf[0])));
        if ((upper >= L'0' && upper <= L'9') || (upper >= L'A' && upper <= L'Z'))
            return static_cast<unsigned>(upper);
        switch (upper) {
            case L'=': return VkOemPlus;
            case L'-': return VkOemMinus;
            case L',': return VkOemComma;
            case L'.': return VkOemPeriod;
            case L'/': return VkOem2;
            case L';': return VkOem1;
            case L'\'': return VkOem7;
            case L'[': return VkOem4;
            case L']': return VkOem6;
            case L'\\': return VkOem5;
            case L'`': return VkOem3;
            default: break;
        }
    }
    return vk;
}

ShortcutCombo parse(std::string_view text) {
    ShortcutCombo combo{};
    if (trim(text).empty()) return combo;

    unsigned mods = 0;
    std::string_view rest = trim(text);
    while (!rest.empty()) {
        const auto plus = rest.find('+');
        if (plus == std::string_view::npos || plus == 0) break;
        const std::string_view mod = trim(rest.substr(0, plus));
        if (_stricmp(std::string(mod).c_str(), "Ctrl") == 0 || _stricmp(std::string(mod).c_str(), "Control") == 0)
            mods |= kModControl;
        else if (_stricmp(std::string(mod).c_str(), "Alt") == 0)
            mods |= kModAlt;
        else if (_stricmp(std::string(mod).c_str(), "Shift") == 0)
            mods |= kModShift;
        else if (_stricmp(std::string(mod).c_str(), "Win") == 0)
            mods |= kModWin;
        else
            break;
        rest = trim(rest.substr(plus + 1));
    }

    const unsigned vk = parseKeyToken(trim(rest));
    if (vk == 0) return ShortcutCombo{};
    combo.modifiers = mods;
    combo.vk = vk;
    return combo;
}

std::string format(const ShortcutCombo& combo) { return formatCombo(combo.modifiers, combo.vk, false); }

std::string display(std::string_view text) {
    const ShortcutCombo combo = parse(text);
    if (!combo.valid()) return {};
    return formatCombo(combo.modifiers, combo.vk, true);
}

ShortcutProblem check(const ShortcutCombo& combo, bool global) {
    if (!combo.valid()) return ShortcutProblem::Reserved;

    const unsigned m = combo.modifiers;
    const unsigned k = combo.vk;

    if (k == VkTab || k == VkEscape || k == VkReturn || k == VkApps) return ShortcutProblem::Reserved;
    if (m == kModAlt && k == 0x73 /* F4 */) return ShortcutProblem::Reserved;
    if (k == VkF10 && (m == 0 || m == kModShift)) return ShortcutProblem::Reserved;

    if ((k >= VkMediaNextTrack && k <= VkLaunchMediaSelect) || (k >= VkVolumeMute && k <= VkVolumeMute + 2) ||
        (k >= VkBrowserBack && k <= VkBrowserFavorites))
        return ShortcutProblem::MediaKey;

    if (!global && (m & kModWin) != 0) return ShortcutProblem::WinKey;

    if (global) {
        const bool hasMod = (m & (kModControl | kModAlt | kModWin)) != 0;
        const bool isFn = k >= VkF1 && k <= VkF12;
        if (!hasMod && !isFn) return ShortcutProblem::NeedsModifier;
    }
    return ShortcutProblem::None;
}

std::string problemText(ShortcutProblem problem) {
    switch (problem) {
        case ShortcutProblem::Reserved: return "Windows uses that key";
        case ShortcutProblem::NeedsModifier: return "Global shortcuts need Ctrl, Alt or Win (or F1\u2013F12)";
        case ShortcutProblem::WinKey: return "Win key only works for global shortcuts";
        case ShortcutProblem::MediaKey: return "Media keys already work everywhere";
        default: return {};
    }
}

std::string defaultBinding(const ShortcutAction& action, bool global) {
    return global ? std::string() : std::string(action.defaultKey);
}

std::string settingsKey(std::string_view id, bool global) {
    return global ? "global:" + std::string(id) : std::string(id);
}

std::string getBinding(const Bindings* overrides, std::string_view id, bool global) {
    const ShortcutAction* action = lookup(id);
    if (!action) return {};
    if (global && !action->supportsGlobal()) return {};
    if (!global && !action->supportsInApp()) return {};

    if (overrides) {
        const auto it = overrides->find(settingsKey(id, global));
        if (it != overrides->end()) {
            const ShortcutCombo combo = parse(it->second);
            return combo.valid() ? format(combo) : std::string();
        }
    }
    return defaultBinding(*action, global);
}

bool isDefault(const Bindings* overrides, std::string_view id, bool global) {
    const ShortcutAction* action = lookup(id);
    if (!action) return true;
    return getBinding(overrides, id, global) == defaultBinding(*action, global);
}

std::string actionFor(const Bindings* overrides, const ShortcutCombo& combo, bool global, bool inText) {
    if (!combo.valid()) return {};
    const std::string canonical = format(combo);
    for (const auto& action : kActions) {
        if (global && !action.supportsGlobal()) continue;
        if (!global && !action.supportsInApp()) continue;
        if (!global && inText && !action.worksInText()) continue;
        if (getBinding(overrides, action.id, global) == canonical) return std::string(action.id);
    }
    return {};
}

std::string fallback(const ShortcutCombo& combo) {
    if (!combo.valid()) return {};
    if (combo.modifiers == kModControl && combo.vk == static_cast<unsigned>(VkAdd)) return "zoom-in";
    if (combo.modifiers == kModControl && combo.vk == static_cast<unsigned>(VkSubtract)) return "zoom-out";
    if (combo.modifiers == kModControl && combo.vk == static_cast<unsigned>(VkNumpad0)) return "zoom-reset";
    return {};
}

std::vector<std::string> assign(Bindings& overrides, std::string_view id, bool global, std::string_view comboText) {
    std::vector<std::string> displaced;
    const ShortcutAction* action = lookup(id);
    if (!action) return displaced;
    if (global && !action->supportsGlobal()) return displaced;
    if (!global && !action->supportsInApp()) return displaced;

    const ShortcutCombo combo = parse(comboText);
    if (combo.valid() && check(combo, global) != ShortcutProblem::None) return displaced;

    const std::string target = combo.valid() ? format(combo) : std::string();
    if (!target.empty()) {
        for (const auto& other : kActions) {
            if (other.id == action->id) continue;
            if (global && !other.supportsGlobal()) continue;
            if (!global && !other.supportsInApp()) continue;
            if (getBinding(&overrides, other.id, global) == target) {
                setOverride(overrides, other, global, std::string());
                displaced.emplace_back(other.id);
            }
        }
    }
    setOverride(overrides, *action, global, target);
    return displaced;
}

std::vector<std::string> reset(Bindings& overrides, std::string_view id, bool global) {
    const ShortcutAction* action = lookup(id);
    if (!action) return {};
    return assign(overrides, id, global, defaultBinding(*action, global));
}

void resetAll(Bindings& overrides) { overrides.clear(); }

void normalize(Bindings& overrides) {
    Bindings clean;
    std::set<std::string> seenInApp;
    std::set<std::string> seenGlobal;

    // Custom overrides first; defaults come later unless stolen.
    for (const auto& [key, raw] : overrides) {
        const bool global = startsWith(key, "global:");
        const std::string id = global ? key.substr(7) : key;
        const ShortcutAction* action = lookup(id);
        if (!action) continue;
        if (global && !action->supportsGlobal()) continue;
        if (!global && !action->supportsInApp()) continue;

        if (raw.empty()) {
            if (!defaultBinding(*action, global).empty()) clean[settingsKey(action->id, global)] = "";
            continue;
        }

        const ShortcutCombo combo = parse(raw);
        if (!combo.valid() || check(combo, global) != ShortcutProblem::None) continue;

        const std::string formatted = format(combo);
        auto& seen = global ? seenGlobal : seenInApp;
        if (!seen.insert(formatted).second) continue;

        if (formatted != defaultBinding(*action, global)) clean[settingsKey(action->id, global)] = formatted;
    }

    // Unbind defaults that collide with a claimed combo or with each other.
    for (const bool global : {false, true}) {
        auto& seen = global ? seenGlobal : seenInApp;
        for (const auto& action : kActions) {
            if (global && !action.supportsGlobal()) continue;
            if (!global && !action.supportsInApp()) continue;
            const std::string key = settingsKey(action.id, global);
            if (clean.count(key)) continue;
            const std::string def = defaultBinding(action, global);
            if (def.empty()) continue;
            if (!seen.insert(def).second) clean[key] = "";
        }
    }

    overrides = std::move(clean);
}

} // namespace ot::core::shortcuts
