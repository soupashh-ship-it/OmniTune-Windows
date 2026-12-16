#pragma once
// Win32 names the widget API speaks in (virtual-key codes, cursors, screen rectangles).
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdint>

using UINT = unsigned int;
using LPCWSTR = const wchar_t*;
inline constexpr UINT VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_PRIOR = 0x21, VK_NEXT = 0x22,
                      VK_HOME = 0x24, VK_END = 0x23, VK_APPS = 0x5D, VK_F10 = 0x79;
inline const LPCWSTR IDC_ARROW = reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(32512));
inline const LPCWSTR IDC_HAND = reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(32649));
inline const LPCWSTR IDC_SIZENS = reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(32645));
using LONG = long;
inline constexpr int WMSZ_LEFT = 1, WMSZ_RIGHT = 2, WMSZ_TOP = 3, WMSZ_TOPLEFT = 4, WMSZ_TOPRIGHT = 5, WMSZ_BOTTOM = 6,
                     WMSZ_BOTTOMLEFT = 7, WMSZ_BOTTOMRIGHT = 8;
struct POINT {
    long x, y;
};
struct RECT {
    long left, top, right, bottom;
};
#endif
