// shortcuts_test: checks for app/Shortcuts (keyboard shortcuts, palette matcher), app/Commands (dispatch, scope
// gating, modal overlay gating, repeat swallowing, global hotkeys, failure tracking/log hook), and app/Autostart.
#include "app/Autostart.h"
#include "app/Commands.h"
#include "app/Shortcuts.h"
#include "core/I18n.h"
#include "core/Settings.h"
#include "ui/Popups.h"
#include "ui/TextBox.h"
#include "ui/Window.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

using namespace ot::app;
using shortcuts::Combo;

static int g_failures = 0;
#define CHECK(cond)                                                                                                \
    do {                                                                                                           \
        if (!(cond)) {                                                                                             \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                          \
            ++g_failures;                                                                                          \
        }                                                                                                          \
    } while (0)

static Combo combo(UINT vk, bool ctrl = false, bool alt = false, bool shift = false, bool win = false) {
    return Combo{vk, ctrl, alt, shift, win};
}

static std::wstring env(const wchar_t* name) {
    wchar_t buf[512];
    const DWORD n = ::GetEnvironmentVariableW(name, buf, 512);
    return n > 0 && n < 512 ? std::wstring(buf, n) : std::wstring();
}

static void testCombos() {
    std::printf("combos\n");
    const char* texts[] = {"Space",        "Ctrl+Right",  "Ctrl+Alt+Shift+Win+K", "Alt+Left",  "Ctrl+Comma",
                           "F11",          "Shift+F24",   "Num5",                 "Ctrl+Plus", "Ctrl+Shift+Oem4",
                           "Alt+Home",     "PageDown",    "Ctrl+0",               "Delete",    "MediaPlayPause",
                           "Ctrl+NumAdd",  "Win+Oem102",  "Ctrl+Minus",           "Ctrl+Period"};
    for (const char* t : texts) {
        const auto c = shortcuts::parse(t);
        CHECK(c.has_value());
        if (c) CHECK(shortcuts::format(*c) == t);
    }
    // Aliases, case and spaces normalize to the canonical order.
    CHECK(shortcuts::parse("shift + ctrl + k") == combo('K', true, false, true));
    CHECK(shortcuts::format(*shortcuts::parse("control+windows+alt+escape")) == "Ctrl+Alt+Win+Esc");
    CHECK(shortcuts::parse("pgup") == combo(VK_PRIOR));
    CHECK(shortcuts::parse("return") == combo(VK_RETURN));
    // Empty = unbound; garbage = nullopt.
    CHECK(shortcuts::parse("")->empty());
    CHECK(shortcuts::parse("   ")->empty());
    for (const char* bad : {"Ctrl+", "+K", "Ctrl++", "Hyper+K", "K+Ctrl", "F25", "F0", "Num10", "Ctrl+Ö", "Space+Ctrl"})
        CHECK(!shortcuts::parse(bad).has_value());
    CHECK(shortcuts::format(Combo{}).empty());
    // Display: never empty for a bound key; arrows as glyphs; localized modifier/key names.
    CHECK(shortcuts::display(combo(VK_RIGHT, true)) == L"Ctrl+→");
    CHECK(shortcuts::display(combo(VK_SPACE)) == L"Boşluk");
    CHECK(!shortcuts::display(combo('K', true, false, true)).empty());
    CHECK(!shortcuts::display(combo(VK_OEM_COMMA, true)).empty());
    CHECK(shortcuts::display(Combo{}).empty());
    CHECK(shortcuts::isModifierKey(VK_LSHIFT) && shortcuts::isModifierKey(VK_MENU) && !shortcuts::isModifierKey('A'));
    CHECK(shortcuts::isModifierKey(VK_LWIN) && shortcuts::isModifierKey(VK_RCONTROL));
    // Category names (Turkish raw before catalog load).
    CHECK(std::wstring(shortcuts::categoryName(shortcuts::Category::Playback)) == L"Oynatma");
    CHECK(std::wstring(shortcuts::categoryName(shortcuts::Category::Navigation)) == L"Gezinme");
    CHECK(std::wstring(shortcuts::categoryName(shortcuts::Category::View)) == L"Görünüm ve pencere");
}

static void testDefaults() {
    std::printf("defaults\n");
    std::set<std::string> ids, combos;
    for (const auto& a : shortcuts::actions()) {
        CHECK(ids.insert(a.id).second);   // unique ids
        CHECK(shortcuts::find(a.id) == &a);
        CHECK(a.name() != nullptr && a.name()[0] != L'\0');
        CHECK(a.icon != nullptr && a.icon[0] != '\0');
        const auto c = shortcuts::parse(a.defaultCombo);
        CHECK(c.has_value());
        if (!c || c->empty()) continue;
        CHECK(!(a.flags & shortcuts::kGlobalOnly));   // global-only actions have no in-app key
        CHECK(shortcuts::check(*c, false) == shortcuts::Problem::None);
        CHECK(combos.insert(shortcuts::format(*c)).second);   // no two actions share a default
    }
    CHECK(shortcuts::find("nope") == nullptr);
    // Numeric flag bits preserved.
    static_assert(shortcuts::kGlobal == 1 && shortcuts::kGlobalOnly == 2 && shortcuts::kMini == 4 &&
                  shortcuts::kInText == 8 && shortcuts::kRepeat == 16);

    // ST defaults + OT-only actions (go-new-releases, friend-activity, listen-together) reconciled cleanly.
    const shortcuts::Overrides none;
    CHECK(shortcuts::actionFor(none, combo(VK_SPACE), false) == "play-pause");
    CHECK(shortcuts::actionFor(none, combo(VK_RIGHT), false) == "seek-forward");
    CHECK(shortcuts::actionFor(none, combo(VK_RIGHT, true), false) == "next");
    CHECK(shortcuts::actionFor(none, combo(VK_LEFT, false, true), false) == "go-back");
    CHECK(shortcuts::actionFor(none, combo(VK_UP, true), false) == "volume-up");
    CHECK(shortcuts::actionFor(none, combo('F', true), false) == "search");
    CHECK(shortcuts::actionFor(none, combo('L', true), false) == "like");
    CHECK(shortcuts::actionFor(none, combo('S', true), false) == "shuffle");
    CHECK(shortcuts::actionFor(none, combo('R', true), false) == "repeat");
    CHECK(shortcuts::actionFor(none, combo(VK_F11), false) == "now-playing");
    CHECK(shortcuts::actionFor(none, combo('K', true), false) == "command-palette");
    CHECK(shortcuts::actionFor(none, combo('B', true), false) == "toggle-sidebar");
    CHECK(shortcuts::actionFor(none, combo(VK_UP), false).empty());   // plain arrows up/down stay list navigation

    // OT-only actions exist with non-colliding defaults.
    CHECK(shortcuts::find("go-new-releases") != nullptr);
    CHECK(shortcuts::find("friend-activity") != nullptr);
    CHECK(shortcuts::find("listen-together") != nullptr);
    CHECK(shortcuts::format(shortcuts::defaultBinding("go-new-releases", false)) == "Ctrl+Shift+N");
    CHECK(shortcuts::format(shortcuts::defaultBinding("friend-activity", false)) == "Ctrl+Shift+A");
    CHECK(shortcuts::format(shortcuts::defaultBinding("listen-together", false)) == "Ctrl+Shift+J");
    CHECK(shortcuts::actionFor(none, combo('N', true, false, true), false) == "go-new-releases");
    CHECK(shortcuts::actionFor(none, combo('A', true, false, true), false) == "friend-activity");
    CHECK(shortcuts::actionFor(none, combo('J', true, false, true), false) == "listen-together");

    // No global defaults.
    for (const auto& a : shortcuts::actions()) CHECK(shortcuts::binding(none, a.id, true).empty());
}

static void testBindings() {
    std::printf("bindings\n");
    shortcuts::Overrides o;
    // Rebind next to Ctrl+N: stored, default gone.
    auto d = shortcuts::assign(o, "next", combo('N', true), false);
    CHECK(d.empty());
    CHECK(o["next"] == "Ctrl+N");
    CHECK(shortcuts::actionFor(o, combo('N', true), false) == "next");
    CHECK(shortcuts::actionFor(o, combo(VK_RIGHT, true), false).empty());
    CHECK(!shortcuts::isDefault(o, "next", false));
    // Invalid stored override falls back to default (ST binding() semantics).
    o["previous"] = "Bogus+Key";
    CHECK(shortcuts::binding(o, "previous", false) == combo(VK_LEFT, true));
    o.erase("previous");
    // Taking a combo another action holds by default: that one loses it (explicit "").
    d = shortcuts::assign(o, "mute", combo(VK_SPACE), false);
    CHECK(d.size() == 1 && d[0] == "play-pause");
    CHECK(o.count("play-pause") && o["play-pause"].empty());
    CHECK(shortcuts::binding(o, "play-pause", false).empty());
    CHECK(shortcuts::actionFor(o, combo(VK_SPACE), false) == "mute");
    // Reset play-pause: Space back, mute loses it.
    d = shortcuts::reset(o, "play-pause", false);
    CHECK(d.size() == 1 && d[0] == "mute");
    CHECK(!o.count("play-pause"));
    CHECK(shortcuts::actionFor(o, combo(VK_SPACE), false) == "play-pause");
    CHECK(shortcuts::binding(o, "mute", false).empty());
    // Assigning an action its own default removes the entry.
    shortcuts::assign(o, "next", combo(VK_RIGHT, true), false);
    CHECK(!o.count("next"));
    // Unbind.
    shortcuts::assign(o, "search", Combo{}, false);
    CHECK(o["search"].empty() && shortcuts::actionFor(o, combo('F', true), false).empty());
    // Global scope is separate: the same combo may be in-app and global for different actions.
    d = shortcuts::assign(o, "play-pause", combo('P', true, true), true);
    CHECK(d.empty());
    CHECK(o["global:play-pause"] == "Ctrl+Alt+P");
    CHECK(shortcuts::actionFor(o, combo('P', true, true), true) == "play-pause");
    CHECK(shortcuts::actionFor(o, combo('P', true, true), false).empty());
    d = shortcuts::assign(o, "next", combo('P', true, true), true);
    CHECK(d.size() == 1 && d[0] == "play-pause");
    CHECK(o["global:play-pause"].empty());
    // Global lookups see only kGlobal actions; show-window is global only.
    shortcuts::assign(o, "show-window", combo('S', true, true), true);
    CHECK(shortcuts::actionFor(o, combo('S', true, true), true) == "show-window");
    CHECK(shortcuts::binding(o, "show-window", false).empty());
    CHECK(shortcuts::binding(o, "search", true).empty());   // no global binding for a non-global action
    // resetAll.
    shortcuts::resetAll(o);
    CHECK(o.empty());

    // normalize: unknown ids, invalid combos, global entries of non-global actions, in-app entries of global-only
    // ones and duplicates within a scope go.
    shortcuts::Overrides emptyClean;
    CHECK(!shortcuts::normalize(emptyClean));
    shortcuts::Overrides h{{"bogus", "Ctrl+B"},           {"next", "Ctrl+Nope"},       {"global:search", "Ctrl+Alt+F"},
                           {"show-window", "Ctrl+W"},     {"mute", "Ctrl+L"},          {"global:mute", "Ctrl+Alt+M"},
                           {"volume-up", "Ctrl+Shift+U"}};
    CHECK(shortcuts::normalize(h));
    CHECK(!h.count("bogus") && !h.count("next") && !h.count("global:search") && !h.count("show-window"));
    CHECK(h["global:mute"] == "Ctrl+Alt+M" && h["volume-up"] == "Ctrl+Shift+U");
    // "mute" -> Ctrl+L collides with like's default: the first in table order (mute) keeps it.
    CHECK(h["mute"] == "Ctrl+L");
    CHECK(h.count("like") && h["like"].empty());
    CHECK(!shortcuts::normalize(h));   // idempotent
}

static void testCheck() {
    std::printf("check\n");
    using P = shortcuts::Problem;
    CHECK(shortcuts::check(combo(VK_TAB), false) == P::Reserved);
    CHECK(shortcuts::check(combo(VK_ESCAPE, true), false) == P::Reserved);
    CHECK(shortcuts::check(combo(VK_RETURN), false) == P::Reserved);
    CHECK(shortcuts::check(combo(VK_RETURN, true), false) == P::None);
    CHECK(shortcuts::check(combo(VK_F4, false, true), false) == P::Reserved);
    CHECK(shortcuts::check(combo(VK_F4), false) == P::None);
    CHECK(shortcuts::check(combo(VK_F10, false, false, true), false) == P::Reserved);
    CHECK(shortcuts::check(combo(VK_APPS), false) == P::Reserved);
    CHECK(shortcuts::check(combo(VK_CONTROL, true), false) == P::Reserved);
    CHECK(shortcuts::check(combo('K', false, false, false, true), false) == P::WinKey);
    CHECK(shortcuts::check(combo('K', false, false, false, true), true) == P::None);
    CHECK(shortcuts::check(combo('K'), true) == P::NeedsModifier);
    CHECK(shortcuts::check(combo('K', false, false, true), true) == P::NeedsModifier);
    CHECK(shortcuts::check(combo(VK_F9), true) == P::None);
    CHECK(shortcuts::check(combo(VK_SPACE, true, true), true) == P::None);
    CHECK(shortcuts::check(combo(VK_MEDIA_PLAY_PAUSE), false) == P::MediaKey);
    CHECK(shortcuts::check(combo(VK_VOLUME_UP, true), true) == P::MediaKey);
    CHECK(shortcuts::check(combo(VK_BROWSER_BACK), false) == P::MediaKey);
    CHECK(shortcuts::check(Combo{}, true) == P::None);
}

static int score(const wchar_t* q, const wchar_t* t) { return shortcuts::fuzzyScore(shortcuts::fold(q), shortcuts::fold(t)); }

static void testFuzzy() {
    std::printf("fuzzy\n");
    // Folding: Turkish dotted / dotless i, accents and case.
    CHECK(shortcuts::fold(L"İSTATİSTİKLER") == shortcuts::fold(L"istatistikler"));
    CHECK(shortcuts::fold(L"IŞIK") == shortcuts::fold(L"ışık"));
    CHECK(shortcuts::fold(L"ışık") == L"isik");
    CHECK(shortcuts::fold(L"Çalma Sırası") == L"calma sirasi");
    CHECK(score(L"istatistik", L"İstatistikler") > 0);
    CHECK(score(L"ISTATISTIK", L"İstatistikler") > 0);
    CHECK(score(L"sarki", L"Sonraki şarkı") > 0);
    // Ranking tiers.
    const int exact = score(L"radyo", L"Radyo");
    const int prefix = score(L"rad", L"Radyo");
    const int wordStart = score(L"dosya", L"Yerel dosyalar");
    const int substring = score(L"osya", L"Yerel dosyalar");
    const int subseq = score(L"yds", L"Yerel dosyalar");
    CHECK(exact > prefix && prefix > wordStart && wordStart > substring && substring > subseq && subseq > 0);
    // Shorter prefix matches first; unrelated text doesn't match.
    CHECK(score(L"yerel", L"Yerel dosyalar") > score(L"yerel", L"Yerel müzik klasörleri"));
    CHECK(score(L"xyz", L"Yerel dosyalar") == -1);
    CHECK(score(L"dosyalarx", L"Yerel dosyalar") == -1);
    // Multi-word: every word must match, in any order; the query as typed at the start ranks higher.
    CHECK(score(L"ses ac", L"Sesi aç") > 0);
    CHECK(score(L"kapat ses", L"Sesi kapat / aç") > 0);
    CHECK(score(L"ses zzz", L"Sesi kapat / aç") == -1);
    CHECK(score(L"yerel d", L"Yerel dosyalar") > score(L"yerel d", L"Dosyalar yerel"));
    CHECK(score(L"", L"anything") == 0);
    CHECK(score(L"   ", L"anything") == 0);
}

static void testZoom() {
    std::printf("zoom\n");
    const shortcuts::Overrides none;
    CHECK(shortcuts::actionFor(none, combo(VK_OEM_PLUS, true), false) == "zoom-in");
    CHECK(shortcuts::actionFor(none, combo(VK_OEM_MINUS, true), false) == "zoom-out");
    CHECK(shortcuts::actionFor(none, combo('0', true), false) == "zoom-reset");
    CHECK(shortcuts::find("zoom-in")->flags & shortcuts::kInText);   // also while the search box has focus
    CHECK(shortcuts::display(combo(VK_OEM_PLUS, true)).size() > 5);    // "Ctrl+=" / "Ctrl++", never "Ctrl+Plus"
    CHECK(shortcuts::display(combo(VK_OEM_PLUS, true)).find(L"Plus") == std::wstring::npos);
    // The numeric keypad, on any layout.
    auto fb = [](const Combo& c, HKL layout) { return shortcuts::fallback(c, layout).value_or(Combo{}); };
    // Layouts loaded here join the session's input switcher: the ones the user didn't have are unloaded again below.
    auto loaded = [] {
        std::vector<HKL> list(static_cast<size_t>(std::max(0, ::GetKeyboardLayoutList(0, nullptr))));
        list.resize(static_cast<size_t>(::GetKeyboardLayoutList(static_cast<int>(list.size()), list.data())));
        return std::set<HKL>(list.begin(), list.end());
    };
    const std::set<HKL> before = loaded();
    const HKL us = ::LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL);
    const HKL trq = ::LoadKeyboardLayoutW(L"0000041F", KLF_NOTELLSHELL);
    const HKL de = ::LoadKeyboardLayoutW(L"00000407", KLF_NOTELLSHELL);
    CHECK(us && trq && de);
    CHECK(fb(combo(VK_ADD, true), us) == combo(VK_OEM_PLUS, true));
    CHECK(fb(combo(VK_SUBTRACT, true), trq) == combo(VK_OEM_MINUS, true));
    CHECK(fb(combo(VK_NUMPAD0, true), de) == combo('0', true));
    // By the character: Turkish Q types "+" with Shift+4 (it has no Plus key), US with Shift+"=".
    CHECK(fb(combo('4', true, false, true), trq) == combo(VK_OEM_PLUS, true));
    CHECK(fb(combo(VK_OEM_PLUS, true, false, true), us) == combo(VK_OEM_PLUS, true));
    CHECK(fb(combo('0', true, false, true), de) == combo(VK_OEM_PLUS, true));   // "=" on a German layout
    CHECK(fb(combo(VK_OEM_MINUS, true), trq).empty());                         // already the combo itself
    CHECK(fb(combo('4', true), trq).empty());                                   // "4": nothing to stand in for
    CHECK(fb(combo('K', true), us).empty());
    CHECK(fb(combo(VK_CONTROL, true), us).empty());
    CHECK(!shortcuts::fallback(combo(VK_SPACE), us).has_value());
    for (HKL h : loaded())
        if (!before.count(h)) ::UnloadKeyboardLayout(h);
    CHECK(loaded() == before);
    // A key bound itself keeps its own action (dispatch asks fallback() only for unbound presses).
    shortcuts::Overrides o;
    shortcuts::assign(o, "mute", combo(VK_ADD, true), false);
    CHECK(shortcuts::actionFor(o, combo(VK_ADD, true), false) == "mute");
}

static void testCommandsAndHotkeys() {
    std::printf("commands\n");
    commands::setOverrides({});

    int playCount = 0, seekCount = 0, paletteCount = 0, zoomCount = 0, nextCount = 0;
    commands::setHandler("play-pause", [&] { ++playCount; return true; });
    commands::setHandler("seek-forward", [&] { ++seekCount; return true; });
    commands::setHandler("command-palette", [&] { ++paletteCount; return true; });
    commands::setHandler("zoom-in", [&] { ++zoomCount; return true; });
    commands::setHandler("next", [&] { ++nextCount; return true; });

    // Modifier keys alone don't dispatch.
    ot::ui::KeyEvent mod{VK_LCONTROL, true, false, false, false};
    CHECK(!commands::dispatchKey(mod, commands::Scope::Main, false));

    // Non-kRepeat action swallows key repeats; kRepeat action runs on repeat.
    ot::ui::KeyEvent space{VK_SPACE, false, false, false, false};
    CHECK(commands::dispatchKey(space, commands::Scope::Main, false));
    CHECK(playCount == 1);
    space.repeat = true;
    CHECK(commands::dispatchKey(space, commands::Scope::Main, false));
    CHECK(playCount == 1);   // swallowed, not re-run!

    // Win32 native-message decoding preserves repeat semantics through the actual app dispatcher.
    ot::ui::Window nativeBridge;
    const auto dispatchNative = [&](UINT message, UINT vk, LPARAM lParam) {
        return nativeBridge.dispatchNativeKeyboardMessage(message, vk, lParam, false, false, false,
            [&](const ot::ui::KeyEvent& event) {
                return commands::dispatchKey(event, commands::Scope::Main, nativeBridge);
            });
    };
    const int playBeforeNative = playCount;
    CHECK(dispatchNative(WM_KEYDOWN, VK_SPACE, 0));
    CHECK(playCount == playBeforeNative + 1);
    CHECK(dispatchNative(WM_KEYDOWN, VK_SPACE, static_cast<LPARAM>(uint64_t{1} << 30)));
    CHECK(playCount == playBeforeNative + 1);   // non-kRepeat action is swallowed from WM_KEYDOWN repeats

    ot::ui::KeyEvent right{VK_RIGHT, false, false, false, true};
    CHECK(commands::dispatchKey(right, commands::Scope::Main, false));
    CHECK(commands::dispatchKey(right, commands::Scope::Main, false));
    CHECK(seekCount == 2);
    const int seekBeforeNative = seekCount;
    CHECK(dispatchNative(WM_KEYDOWN, VK_RIGHT, 0));
    CHECK(dispatchNative(WM_KEYDOWN, VK_RIGHT, static_cast<LPARAM>(uint64_t{1} << 30)));
    CHECK(seekCount == seekBeforeNative + 2);   // kRepeat action runs for both native messages

    // Scope::Mini gates out non-kMini actions (command-palette has kInText, not kMini).
    ot::ui::KeyEvent ctrlK{'K', true, false, false, false};
    CHECK(!commands::dispatchKey(ctrlK, commands::Scope::Mini, false));
    CHECK(paletteCount == 0);
    space.repeat = false;
    CHECK(commands::dispatchKey(space, commands::Scope::Mini, false));
    CHECK(playCount == playBeforeNative + 2);

    // fallback() in dispatchKey: Ctrl+NumAdd triggers zoom-in even inside text field (kInText).
    ot::ui::KeyEvent numAdd{VK_ADD, true, false, false, false};
    CHECK(commands::dispatchKey(numAdd, commands::Scope::Main, true));
    CHECK(zoomCount == 1);

    // ot::ui::Window modal overlay + TextBox integration.
    ot::ui::Window win;
    auto root = std::make_unique<ot::ui::Widget>();
    auto* box = root->add<ot::ui::TextBox>(ot::ui::TextBox::Look::Field);
    win.setRoot(std::move(root));
    win.setFocus(box);
    // Focused TextBox: Space is passed through (false), Ctrl+K runs (true).
    CHECK(!commands::dispatchKey(space, commands::Scope::Main, win));
    CHECK(commands::dispatchKey(ctrlK, commands::Scope::Main, win));
    CHECK(paletteCount == 1);
    // Modal dialog (no focused TextBox): blocks background shortcuts even for Ctrl+K and Space.
    ot::ui::Dialog::open(&win, L"Confirm", L"Body");
    CHECK(win.hasModal());
    CHECK(!commands::dispatchKey(space, commands::Scope::Main, win));
    CHECK(!commands::dispatchKey(ctrlK, commands::Scope::Main, win));
    CHECK(playCount == playBeforeNative + 2 && paletteCount == 1);

    // shortcutHint() reflects active overrides.
    CHECK(commands::shortcutHint("play-pause") == L"Boşluk");

    // MOD_NOREPEAT rule: applied unless action has kRepeat.
    const auto* playAct = shortcuts::find("play-pause");
    const auto* volAct = shortcuts::find("volume-up");
    CHECK(playAct && (commands::globalHotkeyModifiers(combo('P', true, true), playAct->flags) & MOD_NOREPEAT) != 0);
    CHECK(volAct && (commands::globalHotkeyModifiers(combo('U', true, true), volAct->flags) & MOD_NOREPEAT) == 0);

    // Global hotkey registration: ID = kHotkeyBase + index, handleHotkey() routing, failure tracking & log hook.
    static_assert(commands::kHotkeyBase == 0x200);
    HWND msgWnd = ::CreateWindowExW(0, L"Message", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(msgWnd != nullptr);
    if (msgWnd) {
        // Reserve Ctrl+Alt+Shift+F19 on msgWnd with ID 1 to force a deterministic collision.
        const bool reservedOk = ::RegisterHotKey(msgWnd, 1, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F19) != FALSE;
        shortcuts::Overrides ov;
        // Bind "next" (table index 1) to Ctrl+Alt+Shift+F20 (should succeed) and "play-pause" (index 0) to
        // Ctrl+Alt+Shift+F19 (should fail and log).
        ov["global:next"] = "Ctrl+Alt+Shift+F20";
        if (reservedOk) ov["global:play-pause"] = "Ctrl+Alt+Shift+F19";
        commands::setOverrides(ov);

        std::vector<std::string> logs;
        commands::setHotkeyLogHookForTests([&](std::string_view msg) { logs.emplace_back(msg); });
        commands::initGlobalHotkeys(msgWnd);

        // Verify handleHotkey routes ID = kHotkeyBase + index for "next" (index 1).
        size_t nextIndex = 0;
        const auto list = shortcuts::actions();
        for (size_t i = 0; i < list.size(); ++i)
            if (std::string_view(list[i].id) == "next") nextIndex = i;
        CHECK(commands::handleHotkey(static_cast<WPARAM>(commands::kHotkeyBase + nextIndex)));
        CHECK(nextCount == 1);
        CHECK(!commands::handleHotkey(static_cast<WPARAM>(0x7FFF)));   // unknown ID

        if (reservedOk) {
            CHECK(commands::globalHotkeyFailed("play-pause"));
            CHECK(!commands::globalHotkeyFailed("next"));
            CHECK(!logs.empty());
            if (!logs.empty()) {
                CHECK(logs[0].find("global hotkey Ctrl+Alt+Shift+F19 for play-pause not registered (error ") == 0);
            }
            ::UnregisterHotKey(msgWnd, 1);
        }

        commands::shutdown();
        CHECK(!commands::handleHotkey(static_cast<WPARAM>(commands::kHotkeyBase + nextIndex)));
        CHECK(!commands::run("next"));   // handlers cleared by shutdown()
        commands::setHotkeyLogHookForTests({});
        ::DestroyWindow(msgWnd);
    }

    commands::clearOverridesForTests();
    commands::clearHandlers();
}

static void testAutostart() {
    std::printf("autostart\n");
    const std::filesystem::path exe = L"C:\\Program Files\\My Apps\\OmniTune.exe";
    const std::wstring cmd = autostart::commandFor(exe);
    CHECK(cmd == L"\"C:\\Program Files\\My Apps\\OmniTune.exe\" --autostart");
    auto p = autostart::parseCommand(cmd);
    CHECK(p && p->exe == exe && p->autostartFlag);
    p = autostart::parseCommand(L"C:\\Tools\\OmniTune.exe --AUTOSTART --other");
    CHECK(p && p->exe == L"C:\\Tools\\OmniTune.exe" && p->autostartFlag);
    p = autostart::parseCommand(L"  \"C:\\x\\OmniTune.exe\"");
    CHECK(p && p->exe == L"C:\\x\\OmniTune.exe" && !p->autostartFlag);
    p = autostart::parseCommand(L"\"C:\\x\\OmniTune.exe\" --autostarted");
    CHECK(p && !p->autostartFlag);
    CHECK(!autostart::parseCommand(L"   ").has_value());

    // A sandbox profile without a test key: nothing may be touched (the real Run value is never read or written).
    const std::wstring savedData = env(L"OMNITUNE_DATA_DIR"), savedKey = env(L"OMNITUNE_RUN_KEY");
    ::SetEnvironmentVariableW(L"OMNITUNE_RUN_KEY", nullptr);
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", L"C:\\nowhere\\profile");
    CHECK(!autostart::allowed());
    CHECK(!autostart::read().has_value());
    CHECK(!autostart::write(exe));
    CHECK(!autostart::sync(true, exe));
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", nullptr);
    ::SetEnvironmentVariableW(L"OMNITUNE_INSTALL_DIR", L"C:\\nowhere\\install");
    CHECK(!autostart::allowed());
    ::SetEnvironmentVariableW(L"OMNITUNE_INSTALL_DIR", nullptr);

    // A test key under HKCU.
    const std::wstring testRoot = L"Software\\OmniTuneTest\\Autostart" + std::to_wstring(::GetCurrentProcessId());
    ::SetEnvironmentVariableW(L"OMNITUNE_RUN_KEY", (testRoot + L"\\Run").c_str());
    CHECK(autostart::allowed());
    CHECK(autostart::runKey() == testRoot + L"\\Run");
    CHECK(autostart::approvedKey() == testRoot + L"\\Run\\StartupApproved");
    CHECK(!autostart::read().has_value());
    CHECK(autostart::sync(true, exe));
    CHECK(autostart::read() == cmd);
    // Moved exe: sync rewrites; same exe: no change.
    const std::filesystem::path moved = L"D:\\Portable\\OmniTune.exe";
    CHECK(autostart::sync(true, moved));
    CHECK(autostart::read() == autostart::commandFor(moved));
    CHECK(autostart::sync(true, moved));
    // Windows' startup-apps switch: 03 = disabled by the user, cleared when turned on here.
    CHECK(!autostart::disabledByWindows());
    const BYTE disabled[12] = {3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(::RegSetKeyValueW(HKEY_CURRENT_USER, autostart::approvedKey().c_str(), L"OmniTune", REG_BINARY, disabled,
                            sizeof disabled) == ERROR_SUCCESS);
    CHECK(autostart::disabledByWindows());
    autostart::clearWindowsDisabled();
    CHECK(!autostart::disabledByWindows());
    const BYTE enabled[12] = {2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    ::RegSetKeyValueW(HKEY_CURRENT_USER, autostart::approvedKey().c_str(), L"OmniTune", REG_BINARY, enabled,
                      sizeof enabled);
    CHECK(!autostart::disabledByWindows());
    // Off: the value goes.
    CHECK(!autostart::sync(false, moved));
    CHECK(!autostart::read().has_value());
    CHECK(autostart::remove());   // nothing left: still fine
    // A malformed override never becomes the hive root or the real key.
    ::SetEnvironmentVariableW(L"OMNITUNE_RUN_KEY", L"NoSeparator");
    CHECK(autostart::runKey() == L"Software\\OmniTune\\InvalidRunKeyOverride");
    ::RegDeleteTreeW(HKEY_CURRENT_USER, testRoot.c_str());
    ::RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\OmniTune\\InvalidRunKeyOverride");
    ::RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\OmniTuneTest");

    ::SetEnvironmentVariableW(L"OMNITUNE_RUN_KEY", savedKey.empty() ? nullptr : savedKey.c_str());
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", savedData.empty() ? nullptr : savedData.c_str());
}

static void testInitSystemFeatures() {
    std::printf("initSystemFeatures\n");
    const std::wstring savedKey = env(L"OMNITUNE_RUN_KEY");
    const std::wstring testRoot = L"Software\\OmniTuneTest\\SysFeat" + std::to_wstring(::GetCurrentProcessId());
    ::SetEnvironmentVariableW(L"OMNITUNE_RUN_KEY", (testRoot + L"\\Run").c_str());

    auto& settings = ot::core::Settings::get();
    settings.set("shortcuts", nlohmann::json{{"bogus", "Ctrl+B"}, {"mute", "Ctrl+L"}});
    settings.set("startWithWindows", true);

    commands::initSystemFeatures();

    // Invalid entry dropped, collision resolved in table order (mute keeps Ctrl+L, like unbound).
    const auto sc = settings.raw().at("shortcuts");
    CHECK(!sc.contains("bogus"));
    CHECK(sc.at("mute") == "Ctrl+L");
    CHECK(sc.at("like") == "");
    // Run value synced to autostartExe().
    const auto runVal = autostart::read();
    CHECK(runVal.has_value() && *runVal == autostart::commandFor(commands::autostartExe()));

    settings.set("startWithWindows", false);
    commands::initSystemFeatures();
    CHECK(!autostart::read().has_value());

    ::RegDeleteTreeW(HKEY_CURRENT_USER, testRoot.c_str());
    ::RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\OmniTuneTest");
    ::SetEnvironmentVariableW(L"OMNITUNE_RUN_KEY", savedKey.empty() ? nullptr : savedKey.c_str());
}

int main() {
    ::SetConsoleOutputCP(CP_UTF8);
    const std::wstring savedData = env(L"OMNITUNE_DATA_DIR");
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() / (L"ot-shortcuts-test-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(tempDir, ec);
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", tempDir.wstring().c_str());

    testCombos();
    testDefaults();
    testBindings();
    testCheck();
    testFuzzy();
    testZoom();
    testCommandsAndHotkeys();
    testAutostart();
    testInitSystemFeatures();

    {
        std::printf("localization\n");
        const auto i18nDir = tempDir / "i18n";
        std::filesystem::create_directories(i18nDir, ec);
        {
            std::ofstream out(i18nDir / "en.json", std::ios::binary | std::ios::trunc);
            out << R"({"Oynat / Duraklat":"Play / Pause","Oynatma":"Playback","Boşluk":"Space"})";
        }
        auto& i18n = ot::core::I18n::get();
        i18n.load("en", tempDir);
        CHECK(std::wstring(shortcuts::find("play-pause")->name()) == L"Play / Pause");
        CHECK(std::wstring(shortcuts::categoryName(shortcuts::Category::Playback)) == L"Playback");
        CHECK(shortcuts::display(combo(VK_SPACE)) == L"Space");

        i18n.load("tr", tempDir);
        CHECK(std::wstring(shortcuts::find("play-pause")->name()) == L"Oynat / Duraklat");
        CHECK(std::wstring(shortcuts::categoryName(shortcuts::Category::Playback)) == L"Oynatma");
        CHECK(shortcuts::display(combo(VK_SPACE)) == L"Boşluk");
    }

    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", savedData.empty() ? nullptr : savedData.c_str());
    std::filesystem::remove_all(tempDir, ec);
    if (g_failures) {
        std::printf("\n%d check(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("\nall shortcuts checks passed\n");
    return 0;
}
