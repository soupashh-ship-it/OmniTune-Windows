// Keyboard shortcuts: 1:1 port of v0.2.1 src/OmniTune.Core/ShortcutsService.cs. Same action ids, labels,
// categories, default keys and flags, so settings.json shortcut overrides ("id" and "global:id") keep working.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

enum class ShortcutCategory { Playback, Navigation, View, Global };

// Bit values match ShortcutFlags (None/Global/GlobalOnly/Mini/InText/Repeat).
enum ShortcutFlags : unsigned {
    kNoFlags = 0,
    kGlobal = 1u << 0,
    kGlobalOnly = 1u << 1,
    kMini = 1u << 2,
    kInText = 1u << 3,
    kRepeat = 1u << 4,
};

struct ShortcutAction {
    std::string_view id;
    std::string_view label;
    ShortcutCategory category;
    std::string_view defaultKey;
    unsigned flags = kNoFlags;

    bool supportsGlobal() const { return (flags & (kGlobal | kGlobalOnly)) != 0; }
    bool isGlobalOnly() const { return (flags & kGlobalOnly) != 0; }
    bool supportsInApp() const { return !isGlobalOnly(); }
    bool worksInMini() const { return (flags & kMini) != 0; }
    bool worksInText() const { return (flags & kInText) != 0; }
    bool repeats() const { return (flags & kRepeat) != 0; }
};

inline constexpr unsigned kModAlt = 0x0001;
inline constexpr unsigned kModControl = 0x0002;
inline constexpr unsigned kModShift = 0x0004;
inline constexpr unsigned kModWin = 0x0008;
inline constexpr unsigned kModNoRepeat = 0x4000;

struct ShortcutCombo {
    unsigned modifiers = 0;
    unsigned vk = 0;
    bool valid() const { return vk != 0; }
};

enum class ShortcutProblem { None, Reserved, NeedsModifier, WinKey, MediaKey };

using Bindings = std::map<std::string, std::string>;   // settings.json "shortcuts"

namespace shortcuts {

const std::vector<ShortcutAction>& actions();
const ShortcutAction* find(std::string_view id);

// Layout-aware virtual key resolution (GetKeyboardLayout + MapVirtualKeyExW + ToUnicodeEx).
unsigned resolveVirtualKey(unsigned vk, unsigned scanCode = 0);

ShortcutCombo parse(std::string_view text);
std::string format(const ShortcutCombo& combo);
std::string display(std::string_view text);
ShortcutProblem check(const ShortcutCombo& combo, bool global);
std::string problemText(ShortcutProblem problem);

std::string defaultBinding(const ShortcutAction& action, bool global);
std::string getBinding(const Bindings* overrides, std::string_view id, bool global = false);
bool isDefault(const Bindings* overrides, std::string_view id, bool global = false);

std::string settingsKey(std::string_view id, bool global);
std::string actionFor(const Bindings* overrides, const ShortcutCombo& combo, bool global, bool inText = false);
std::string fallback(const ShortcutCombo& combo);

// Assigning a combo steals it from whatever held it; returns the displaced action ids.
std::vector<std::string> assign(Bindings& overrides, std::string_view id, bool global, std::string_view comboText);
std::vector<std::string> reset(Bindings& overrides, std::string_view id, bool global);
void resetAll(Bindings& overrides);

// Drops invalid/duplicate overrides and unbinds defaults that collide. Built-in defaults must survive with zero
// collisions (v0.2.1 asserts exactly this).
void normalize(Bindings& overrides);

} // namespace shortcuts
} // namespace ot::core
