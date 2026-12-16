#pragma once
// The system clipboard's text, through a Win32 owner HWND. A test backend can replace the system clipboard.
#include <windows.h>

#include <functional>
#include <string>
#include <string_view>

namespace ot::ui {

class Window;

namespace clipboard {

std::wstring readText(HWND owner);
bool setText(HWND owner, std::wstring_view text);

// ShadeTube-style owner overloads (the text is read at once on Windows).
void setText(Window* owner, const std::wstring& text);
void readText(Window* owner, std::function<void(std::wstring text)> done);

// Tests: use the given callbacks instead of the system clipboard (clear with nullptr).
using ReadFn = std::function<std::wstring(HWND)>;
using WriteFn = std::function<bool(HWND, std::wstring_view)>;
void setBackendForTests(ReadFn read, WriteFn write);
void clearTestBackend();

} // namespace clipboard
} // namespace ot::ui
