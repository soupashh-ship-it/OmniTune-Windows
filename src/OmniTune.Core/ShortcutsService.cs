using System.Runtime.InteropServices;

namespace OmniTune.Core;

public enum ShortcutCategory
{
    Playback,
    Navigation,
    View,
    Global
}

[Flags]
public enum ShortcutFlags
{
    None = 0,
    Global = 1 << 0,
    GlobalOnly = 1 << 1,
    Mini = 1 << 2,
    InText = 1 << 3,
    Repeat = 1 << 4
}

public enum ShortcutProblem
{
    None = 0,
    Reserved,
    NeedsModifier,
    WinKey,
    MediaKey
}

public readonly record struct ShortcutCombo(uint Modifiers, uint Vk)
{
    public bool IsValid => Vk != 0;
}

public sealed record ShortcutAction(
    string Id,
    string Label,
    ShortcutCategory Category,
    string DefaultKey,
    ShortcutFlags Flags = ShortcutFlags.None)
{
    public bool SupportsGlobal => Flags.HasFlag(ShortcutFlags.Global) || Flags.HasFlag(ShortcutFlags.GlobalOnly);
    public bool IsGlobalOnly => Flags.HasFlag(ShortcutFlags.GlobalOnly);
    public bool SupportsInApp => !IsGlobalOnly;
    public bool WorksInMini => Flags.HasFlag(ShortcutFlags.Mini);
    public bool WorksInText => Flags.HasFlag(ShortcutFlags.InText);
    public bool Repeats => Flags.HasFlag(ShortcutFlags.Repeat);
}

public static class ShortcutsService
{
    public const uint ModAlt = 0x0001;
    public const uint ModControl = 0x0002;
    public const uint ModShift = 0x0004;
    public const uint ModWin = 0x0008;
    public const uint ModNoRepeat = 0x4000;

    public const int VkBack = 0x08;
    public const int VkTab = 0x09;
    public const int VkReturn = 0x0D;
    public const int VkShift = 0x10;
    public const int VkControl = 0x11;
    public const int VkMenu = 0x12;
    public const int VkEscape = 0x1B;
    public const int VkSpace = 0x20;
    public const int VkPrior = 0x21;
    public const int VkNext = 0x22;
    public const int VkEnd = 0x23;
    public const int VkHome = 0x24;
    public const int VkLeft = 0x25;
    public const int VkUp = 0x26;
    public const int VkRight = 0x27;
    public const int VkDown = 0x28;
    public const int VkInsert = 0x2D;
    public const int VkDelete = 0x2E;
    public const int VkLWin = 0x5B;
    public const int VkRWin = 0x5C;
    public const int VkApps = 0x5D;
    public const int VkNumpad0 = 0x60;
    public const int VkNumpad9 = 0x69;
    public const int VkMultiply = 0x6A;
    public const int VkAdd = 0x6B;
    public const int VkSubtract = 0x6D;
    public const int VkDecimal = 0x6E;
    public const int VkDivide = 0x6F;
    public const int VkF1 = 0x70;
    public const int VkF10 = 0x79;
    public const int VkF12 = 0x7B;
    public const int VkF24 = 0x87;
    public const int VkLShift = 0xA0;
    public const int VkRMenu = 0xA5;
    public const int VkBrowserBack = 0xA6;
    public const int VkBrowserFavorites = 0xAB;
    public const int VkBrowserHome = 0xAC;
    public const int VkVolumeMute = 0xAD;
    public const int VkMediaNextTrack = 0xB0;
    public const int VkMediaPrevTrack = 0xB1;
    public const int VkMediaStop = 0xB2;
    public const int VkMediaPlayPause = 0xB3;
    public const int VkLaunchMediaSelect = 0xB5;
    public const int VkOem1 = 0xBA;
    public const int VkOemPlus = 0xBB;
    public const int VkOemComma = 0xBC;
    public const int VkOemMinus = 0xBD;
    public const int VkOemPeriod = 0xBE;
    public const int VkOem2 = 0xBF;
    public const int VkOem3 = 0xC0;
    public const int VkOem4 = 0xDB;
    public const int VkOem5 = 0xDC;
    public const int VkOem6 = 0xDD;
    public const int VkOem7 = 0xDE;

    [DllImport("user32.dll")]
    private static extern uint MapVirtualKeyW(uint uCode, uint uMapType);

    [DllImport("user32.dll")]
    private static extern uint MapVirtualKeyExW(uint uCode, uint uMapType, IntPtr dwhkl);

    [DllImport("user32.dll")]
    private static extern IntPtr GetKeyboardLayout(uint idThread);

    [DllImport("user32.dll")]
    private static extern int ToUnicodeEx(uint wVirtKey, uint wScanCode, byte[] lpKeyState, [Out] char[] pwszBuff, int cchBuff, uint wFlags, IntPtr dwhkl);

    public static uint ResolveVirtualKey(uint vk, uint scanCode = 0)
    {
        if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return vk;
        if (vk is >= VkF1 and <= VkF24 or VkSpace or VkReturn or VkTab or VkEscape or VkBack or VkDelete or VkInsert
            or VkHome or VkEnd or VkPrior or VkNext or VkLeft or VkRight or VkUp or VkDown
            or VkOem1 or VkOemPlus or VkOemComma or VkOemMinus or VkOemPeriod or VkOem2 or VkOem3
            or VkOem4 or VkOem5 or VkOem6 or VkOem7 or VkAdd or VkSubtract or VkMultiply or VkDivide or VkDecimal)
            return vk;

        try
        {
            var hkl = GetKeyboardLayout(0);
            if (scanCode == 0) scanCode = MapVirtualKeyExW(vk, 0 /* MAPVK_VK_TO_VSC */, hkl);
            var buf = new char[4];
            var state = new byte[256];
            int rc = ToUnicodeEx(vk, scanCode, state, buf, buf.Length, 0, hkl);
            if (rc > 0)
            {
                char ch = char.ToUpperInvariant(buf[0]);
                if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z'))
                    return ch;
                uint mapped = ch switch
                {
                    '=' => (uint)VkOemPlus,
                    '-' => (uint)VkOemMinus,
                    ',' => (uint)VkOemComma,
                    '.' => (uint)VkOemPeriod,
                    '/' => (uint)VkOem2,
                    ';' => (uint)VkOem1,
                    '\'' => (uint)VkOem7,
                    '[' => (uint)VkOem4,
                    ']' => (uint)VkOem6,
                    '\\' => (uint)VkOem5,
                    '`' => (uint)VkOem3,
                    _ => 0u
                };
                if (mapped != 0) return mapped;
            }
        }
        catch { }
        return vk;
    }

    private static readonly ShortcutAction[] AllActions =
    [
        // Playback
        new("play-pause",        "Play / pause",                ShortcutCategory.Playback, "Space",            ShortcutFlags.Global | ShortcutFlags.Mini),
        new("next",              "Next song",                   ShortcutCategory.Playback, "Ctrl+Right",       ShortcutFlags.Global | ShortcutFlags.Mini),
        new("previous",          "Previous song",               ShortcutCategory.Playback, "Ctrl+Left",        ShortcutFlags.Global | ShortcutFlags.Mini),
        new("seek-forward",      "Seek forward 5s",             ShortcutCategory.Playback, "Right",            ShortcutFlags.Mini | ShortcutFlags.Repeat),
        new("seek-back",         "Seek back 5s",                ShortcutCategory.Playback, "Left",             ShortcutFlags.Mini | ShortcutFlags.Repeat),
        new("seek-forward-long", "Seek forward 10s",            ShortcutCategory.Playback, "L",                ShortcutFlags.Repeat),
        new("seek-back-long",    "Seek back 10s",               ShortcutCategory.Playback, "J",                ShortcutFlags.Repeat),
        new("volume-up",         "Volume up",                   ShortcutCategory.Playback, "Up",               ShortcutFlags.Global | ShortcutFlags.Mini | ShortcutFlags.Repeat),
        new("volume-down",       "Volume down",                 ShortcutCategory.Playback, "Down",             ShortcutFlags.Global | ShortcutFlags.Mini | ShortcutFlags.Repeat),
        new("mute",              "Mute",                        ShortcutCategory.Playback, "Ctrl+M",           ShortcutFlags.Mini),
        new("like",              "Like current song",           ShortcutCategory.Playback, "Ctrl+L",           ShortcutFlags.Global | ShortcutFlags.Mini),
        new("shuffle",           "Shuffle",                     ShortcutCategory.Playback, "S",                ShortcutFlags.Mini),
        new("smart-shuffle",     "Smart shuffle",               ShortcutCategory.Playback, "Shift+S"),
        new("repeat",            "Repeat mode",                 ShortcutCategory.Playback, "R",                ShortcutFlags.Mini),
        new("speed-up",          "Faster playback",             ShortcutCategory.Playback, "Shift+.",          ShortcutFlags.Mini),
        new("speed-down",        "Slower playback",             ShortcutCategory.Playback, "Shift+,",          ShortcutFlags.Mini),
        new("speed-normal",      "Normal speed",                ShortcutCategory.Playback, "Shift+N",          ShortcutFlags.Mini),
        new("preview",           "Preview song",                ShortcutCategory.Playback, "",                 ShortcutFlags.None),

        // Navigation
        new("command-palette",   "Command palette",             ShortcutCategory.Navigation, "Ctrl+K",         ShortcutFlags.InText),
        new("search",            "Search",                      ShortcutCategory.Navigation, "Ctrl+F",         ShortcutFlags.InText),
        new("go-back",           "Back",                        ShortcutCategory.Navigation, "Alt+Left"),
        new("go-forward",        "Forward",                     ShortcutCategory.Navigation, "Alt+Right"),
        new("go-home",           "Home",                        ShortcutCategory.Navigation, "Alt+Home"),
        new("go-library",        "Library",                     ShortcutCategory.Navigation, "Ctrl+Shift+B"),
        new("go-liked",          "Liked Songs",                 ShortcutCategory.Navigation, "Ctrl+Shift+H"),
        new("go-downloads",      "Downloads",                   ShortcutCategory.Navigation, "Ctrl+Shift+D"),
        new("go-local",          "Local files",                 ShortcutCategory.Navigation, "Ctrl+Shift+O"),
        new("go-radio",          "Radio",                       ShortcutCategory.Navigation, "Ctrl+Shift+R"),
        new("go-stats",          "Stats",                       ShortcutCategory.Navigation, "Ctrl+Shift+Y"),
        new("go-new-releases",   "New releases",                ShortcutCategory.Navigation, "Ctrl+Shift+N"),
        new("settings",          "Settings",                    ShortcutCategory.Navigation, "Ctrl+,"),
        new("import-playlist",   "Import playlist",             ShortcutCategory.Navigation, "Ctrl+I"),
        new("recognize-song",    "Recognize song",              ShortcutCategory.Navigation, "Ctrl+Shift+S"),

        // View
        new("now-playing",       "Now playing",                 ShortcutCategory.View, "F11",                  ShortcutFlags.Mini),
        new("toggle-sidebar",    "Show or hide sidebar",        ShortcutCategory.View, "Ctrl+B"),
        new("sidebar-more",      "More sidebar items",          ShortcutCategory.View, ""),
        new("queue",             "Queue",                       ShortcutCategory.View, "Q"),
        new("friend-activity",   "Friend Activity",             ShortcutCategory.View, "Ctrl+Shift+A"),
        new("listen-together",   "Listen Together",             ShortcutCategory.View, "Ctrl+Shift+J"),
        new("lyrics-fullscreen", "Full-screen lyrics",          ShortcutCategory.View, "Ctrl+Shift+L"),
        new("lyrics-earlier",    "Lyrics earlier",              ShortcutCategory.View, "[",                    ShortcutFlags.Repeat),
        new("lyrics-later",      "Lyrics later",                ShortcutCategory.View, "]",                    ShortcutFlags.Repeat),
        new("mini-player",       "Mini player",                 ShortcutCategory.View, "Ctrl+Shift+M",         ShortcutFlags.Global | ShortcutFlags.Mini),
        new("show-window",       "Show or hide OmniTune",       ShortcutCategory.View, "",                     ShortcutFlags.GlobalOnly),
        new("toggle-theme",      "Switch light or dark theme",  ShortcutCategory.View, "Ctrl+Shift+T"),
        new("zoom-in",           "Zoom in",                     ShortcutCategory.View, "Ctrl+=",               ShortcutFlags.InText | ShortcutFlags.Repeat),
        new("zoom-out",          "Zoom out",                    ShortcutCategory.View, "Ctrl+-",               ShortcutFlags.InText | ShortcutFlags.Repeat),
        new("zoom-reset",        "Actual size",                 ShortcutCategory.View, "Ctrl+0",               ShortcutFlags.InText),
        new("compact-lists",     "Compact song lists",          ShortcutCategory.View, "Ctrl+Shift+C"),
        new("mini-strip",        "Mini player: Strip",          ShortcutCategory.View, "1",                    ShortcutFlags.Mini),
        new("mini-square",       "Mini player: Square",         ShortcutCategory.View, "2",                    ShortcutFlags.Mini),
        new("mini-wide",         "Mini player: Wide",           ShortcutCategory.View, "3",                    ShortcutFlags.Mini),
        new("mini-on-top",       "Mini player: Always on top",  ShortcutCategory.View, "T",                    ShortcutFlags.Mini),
        new("video-mode",        "Music video mode",            ShortcutCategory.View, "W",                    ShortcutFlags.Mini),
        new("video-window",      "Pop-out video window",        ShortcutCategory.View, "Shift+W",              ShortcutFlags.Mini),
        new("visualizer",        "Visualizer",                  ShortcutCategory.View, "V"),
    ];

    private static readonly Dictionary<string, ShortcutAction> ById =
        AllActions.ToDictionary(a => a.Id, StringComparer.OrdinalIgnoreCase);

    public static IReadOnlyList<ShortcutAction> Actions => AllActions;

    public static ShortcutAction? Find(string? id)
        => string.IsNullOrEmpty(id) ? null : (ById.TryGetValue(id, out var a) ? a : null);

    public static string SettingsKey(string id, bool global) => global ? $"global:{id}" : id;

    public static bool IsModifierVk(uint vk)
        => vk is VkShift or VkControl or VkMenu or VkLWin or VkRWin
            || (vk >= VkLShift && vk <= VkRMenu);

    private static string KeyName(uint vk, bool display)
    {
        switch (vk)
        {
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
        }

        if (vk >= '0' && vk <= '9') return ((char)vk).ToString();
        if (vk >= 'A' && vk <= 'Z') return ((char)vk).ToString();
        if (vk >= VkF1 && vk <= VkF24) return $"F{vk - VkF1 + 1}";
        if (vk >= VkNumpad0 && vk <= VkNumpad9) return $"Num{vk - VkNumpad0}";

        uint ch = MapVirtualKeyW(vk, 2) & 0xFFFF;
        if (ch >= 0x21 && ch < 0x7F)
        {
            char c = char.ToUpperInvariant((char)ch);
            if (c != '+') return c.ToString();
        }
        return $"VK_{vk:X2}";
    }

    private static uint ParseKeyToken(string token)
    {
        if (string.IsNullOrEmpty(token)) return 0;
        string upper = token.ToUpperInvariant();

        switch (upper)
        {
            case "SPACE": return VkSpace;
            case "ENTER":
            case "RETURN": return VkReturn;
            case "TAB": return VkTab;
            case "ESC":
            case "ESCAPE": return VkEscape;
            case "BACKSPACE":
            case "BACK": return VkBack;
            case "DEL":
            case "DELETE": return VkDelete;
            case "INS":
            case "INSERT": return VkInsert;
            case "HOME": return VkHome;
            case "END": return VkEnd;
            case "PGUP":
            case "PAGEUP": return VkPrior;
            case "PGDN":
            case "PAGEDOWN": return VkNext;
            case "LEFT": return VkLeft;
            case "RIGHT": return VkRight;
            case "UP": return VkUp;
            case "DOWN": return VkDown;
            case "PLUS":
            case "=": return VkOemPlus;
            case "MINUS":
            case "-": return VkOemMinus;
            case ",": return VkOemComma;
            case ".": return VkOemPeriod;
            case "/": return VkOem2;
            case ";": return VkOem1;
            case "'": return VkOem7;
            case "[": return VkOem4;
            case "]": return VkOem6;
            case "\\": return VkOem5;
            case "`": return VkOem3;
            case "NUM+": return VkAdd;
            case "NUM-": return VkSubtract;
            case "NUM*": return VkMultiply;
            case "NUM/": return VkDivide;
            case "NUM.": return VkDecimal;
        }

        if (upper.Length == 1)
        {
            char c = upper[0];
            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))
                return c;
        }

        if (upper.StartsWith('F') && upper.Length is >= 2 and <= 3 &&
            int.TryParse(upper.AsSpan(1), out int fn) && fn is >= 1 and <= 24)
        {
            return (uint)(VkF1 + fn - 1);
        }

        if (upper.StartsWith("NUM", StringComparison.Ordinal) && upper.Length == 4 &&
            upper[3] is >= '0' and <= '9')
        {
            return (uint)(VkNumpad0 + (upper[3] - '0'));
        }

        if (upper.StartsWith("VK_", StringComparison.Ordinal) && upper.Length > 3 &&
            uint.TryParse(upper.AsSpan(3), System.Globalization.NumberStyles.HexNumber, null, out uint vkHex))
        {
            return vkHex;
        }

        return 0;
    }

    public static ShortcutCombo Parse(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return default;

        uint mods = 0;
        ReadOnlySpan<char> rest = text.AsSpan().Trim();
        while (!rest.IsEmpty)
        {
            int plus = rest.IndexOf('+');
            if (plus <= 0) break;
            var mod = rest[..plus].Trim();
            if (mod.Equals("Ctrl", StringComparison.OrdinalIgnoreCase) || mod.Equals("Control", StringComparison.OrdinalIgnoreCase))
                mods |= ModControl;
            else if (mod.Equals("Alt", StringComparison.OrdinalIgnoreCase))
                mods |= ModAlt;
            else if (mod.Equals("Shift", StringComparison.OrdinalIgnoreCase))
                mods |= ModShift;
            else if (mod.Equals("Win", StringComparison.OrdinalIgnoreCase))
                mods |= ModWin;
            else
                break;
            rest = rest[(plus + 1)..].TrimStart();
        }

        uint vk = ParseKeyToken(rest.Trim().ToString());
        return vk == 0 ? default : new ShortcutCombo(mods, vk);
    }

    public static string Format(ShortcutCombo combo)
    {
        if (!combo.IsValid) return "";
        var parts = new List<string>(5);
        if ((combo.Modifiers & ModControl) != 0) parts.Add("Ctrl");
        if ((combo.Modifiers & ModAlt) != 0) parts.Add("Alt");
        if ((combo.Modifiers & ModShift) != 0) parts.Add("Shift");
        if ((combo.Modifiers & ModWin) != 0) parts.Add("Win");
        parts.Add(KeyName(combo.Vk, display: false));
        return string.Join('+', parts);
    }

    public static string Display(string? text)
    {
        var c = Parse(text);
        if (!c.IsValid) return "";
        var parts = new List<string>(5);
        if ((c.Modifiers & ModControl) != 0) parts.Add("Ctrl");
        if ((c.Modifiers & ModAlt) != 0) parts.Add("Alt");
        if ((c.Modifiers & ModShift) != 0) parts.Add("Shift");
        if ((c.Modifiers & ModWin) != 0) parts.Add("Win");
        parts.Add(KeyName(c.Vk, display: true));
        return string.Join('+', parts);
    }

    public static ShortcutProblem Check(ShortcutCombo combo, bool global)
    {
        if (!combo.IsValid) return ShortcutProblem.Reserved;

        uint m = combo.Modifiers;
        uint k = combo.Vk;

        if (k is VkTab or VkEscape or VkReturn or VkApps)
            return ShortcutProblem.Reserved;
        if (m == ModAlt && k == 0x73 /* VK_F4 */)
            return ShortcutProblem.Reserved;
        if (k == VkF10 && (m == 0 || m == ModShift))
            return ShortcutProblem.Reserved;

        if ((k >= VkMediaNextTrack && k <= VkLaunchMediaSelect) ||
            (k >= VkVolumeMute && k <= VkVolumeMute + 2) ||
            (k >= VkBrowserBack && k <= VkBrowserFavorites))
            return ShortcutProblem.MediaKey;

        if (!global && (m & ModWin) != 0)
            return ShortcutProblem.WinKey;

        if (global)
        {
            bool hasMod = (m & (ModControl | ModAlt | ModWin)) != 0;
            bool isFn = k >= VkF1 && k <= VkF12;
            if (!hasMod && !isFn) return ShortcutProblem.NeedsModifier;
        }

        return ShortcutProblem.None;
    }

    public static string ProblemText(ShortcutProblem p) => p switch
    {
        ShortcutProblem.Reserved => "Windows uses that key",
        ShortcutProblem.NeedsModifier => "Global shortcuts need Ctrl, Alt or Win (or F1\u2013F12)",
        ShortcutProblem.WinKey => "Win key only works for global shortcuts",
        ShortcutProblem.MediaKey => "Media keys already work everywhere",
        _ => ""
    };

    public static string DefaultBinding(ShortcutAction a, bool global)
        => global ? "" : a.DefaultKey;

    public static string GetBinding(Dictionary<string, string>? overrides, string id, bool global = false)
    {
        var a = Find(id);
        if (a == null) return "";
        if (global && !a.SupportsGlobal) return "";
        if (!global && !a.SupportsInApp) return "";

        var key = SettingsKey(id, global);
        if (overrides != null && overrides.TryGetValue(key, out var custom))
        {
            var c = Parse(custom);
            return c.IsValid ? Format(c) : "";
        }

        return DefaultBinding(a, global);
    }

    public static bool IsDefault(Dictionary<string, string>? overrides, string id, bool global = false)
    {
        var a = Find(id);
        if (a == null) return true;
        return string.Equals(GetBinding(overrides, id, global), DefaultBinding(a, global), StringComparison.Ordinal);
    }

    public static string? ActionFor(Dictionary<string, string>? overrides, ShortcutCombo combo, bool global, bool inText = false)
    {
        if (!combo.IsValid) return null;
        string canonical = Format(combo);
        foreach (var a in AllActions)
        {
            if (global && !a.SupportsGlobal) continue;
            if (!global && !a.SupportsInApp) continue;
            if (!global && inText && !a.WorksInText) continue;

            if (string.Equals(GetBinding(overrides, a.Id, global), canonical, StringComparison.Ordinal))
                return a.Id;
        }
        return null;
    }

    public static string? Fallback(ShortcutCombo combo)
    {
        if (!combo.IsValid) return null;
        if (combo.Modifiers == ModControl && combo.Vk == VkAdd) return "zoom-in";
        if (combo.Modifiers == ModControl && combo.Vk == VkSubtract) return "zoom-out";
        if (combo.Modifiers == ModControl && combo.Vk == VkNumpad0) return "zoom-reset";
        return null;
    }

    private static void SetOverride(Dictionary<string, string> overrides, ShortcutAction a, bool global, string formatted)
    {
        var key = SettingsKey(a.Id, global);
        if (string.Equals(formatted, DefaultBinding(a, global), StringComparison.Ordinal))
            overrides.Remove(key);
        else
            overrides[key] = formatted;
    }

    public static List<string> Assign(Dictionary<string, string> overrides, string id, bool global, string comboText)
    {
        var displaced = new List<string>();
        var a = Find(id);
        if (a == null) return displaced;
        if (global && !a.SupportsGlobal) return displaced;
        if (!global && !a.SupportsInApp) return displaced;

        var c = Parse(comboText);
        if (c.IsValid && Check(c, global) != ShortcutProblem.None)
            return displaced;

        string target = c.IsValid ? Format(c) : "";
        if (!string.IsNullOrEmpty(target))
        {
            foreach (var other in AllActions)
            {
                if (other.Id == a.Id) continue;
                if (global && !other.SupportsGlobal) continue;
                if (!global && !other.SupportsInApp) continue;

                if (string.Equals(GetBinding(overrides, other.Id, global), target, StringComparison.Ordinal))
                {
                    SetOverride(overrides, other, global, "");
                    displaced.Add(other.Id);
                }
            }
        }

        SetOverride(overrides, a, global, target);
        return displaced;
    }

    public static List<string> Reset(Dictionary<string, string> overrides, string id, bool global)
    {
        var a = Find(id);
        if (a == null) return [];
        return Assign(overrides, id, global, DefaultBinding(a, global));
    }

    public static void ResetAll(Dictionary<string, string> overrides)
    {
        overrides.Clear();
    }

    public static void Normalize(Dictionary<string, string> overrides)
    {
        var clean = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var seenInApp = new HashSet<string>(StringComparer.Ordinal);
        var seenGlobal = new HashSet<string>(StringComparer.Ordinal);

        // Process custom overrides first; defaults come later unless stolen.
        foreach (var (key, raw) in overrides)
        {
            bool global = key.StartsWith("global:", StringComparison.Ordinal);
            string id = global ? key["global:".Length..] : key;
            var a = Find(id);
            if (a == null) continue;
            if (global && !a.SupportsGlobal) continue;
            if (!global && !a.SupportsInApp) continue;

            if (string.IsNullOrEmpty(raw))
            {
                if (!string.IsNullOrEmpty(DefaultBinding(a, global)))
                    clean[SettingsKey(a.Id, global)] = "";
                continue;
            }

            var c = Parse(raw);
            if (!c.IsValid || Check(c, global) != ShortcutProblem.None) continue;

            string f = Format(c);
            var seen = global ? seenGlobal : seenInApp;
            if (!seen.Add(f)) continue;

            if (!string.Equals(f, DefaultBinding(a, global), StringComparison.Ordinal))
                clean[SettingsKey(a.Id, global)] = f;
        }

        // Unbind defaults that conflict with any claimed combo or with each other.
        foreach (bool global in new[] { false, true })
        {
            var seen = global ? seenGlobal : seenInApp;
            foreach (var a in AllActions)
            {
                if (global && !a.SupportsGlobal) continue;
                if (!global && !a.SupportsInApp) continue;
                var k = SettingsKey(a.Id, global);
                if (clean.ContainsKey(k)) continue;
                var def = DefaultBinding(a, global);
                if (string.IsNullOrEmpty(def)) continue;
                if (!seen.Add(def))
                    clean[k] = "";
            }
        }

        overrides.Clear();
        foreach (var (k, v) in clean)
            overrides[k] = v;
    }
}
