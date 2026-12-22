// Application shell input events, mini-player actions, and context-menu target DTOs.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace ot::ui {

enum class ShellInputKind { PointerDown, PointerUp, PointerMove, PointerLeave, Wheel, Character, Key };
enum class ShellKey { Other, Search, Like, Undo, Enter, Escape, Tab, Up, Down, Left, Right, PageUp, PageDown, Home, End };
enum class MiniPlayerAction { None, TogglePlayback, ToggleLike, Close, Seek };

struct MiniPlayerSize {
    int widthDip = 380;
    int heightDip = 56;
};

struct ShellInput {
    ShellInputKind kind = ShellInputKind::Key;
    float x = 0.0f;
    float y = 0.0f;
    wchar_t character = 0;
    ShellKey key = ShellKey::Other;
    bool shiftPressed = false;
    int wheelDelta = 0;
    bool controlPressed = false;
    UINT virtualKey = 0;          // WM_KEYDOWN / WM_SYSKEYDOWN virtual-key code
    bool altPressed = false;
    bool repeat = false;
    int mouseButton = 0;          // 0 left, 1 right, 2 middle
};

struct CardMenuTarget {
    std::string id;
    std::string kind; // "song", "video", "album", "artist", "playlist"
    std::wstring title;
    std::wstring subtitle;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;
    bool playable = true;
};

} // namespace ot::ui
