#include "ui/Clipboard.h"

#include "ui/Platform.h"
#include "ui/Window.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace ot::ui::clipboard {

namespace {

ReadFn g_testRead;
WriteFn g_testWrite;

HWND ownerHwnd(Window* owner) { return owner ? owner->hwnd() : nullptr; }

} // namespace

std::wstring detail::decodeBoundedText(const wchar_t* buffer, std::size_t byteLength, std::size_t maxChars) {
    if (!buffer || byteLength < sizeof(wchar_t)) return {};
    const std::size_t available = byteLength / sizeof(wchar_t);
    std::size_t scanLength = available;
    if (maxChars > 0 && maxChars < available) scanLength = maxChars + 1;
    const wchar_t* end = buffer + scanLength;
    const wchar_t* terminator = std::find(buffer, end, L'\0');
    if (terminator != end) {
        const std::size_t length = static_cast<std::size_t>(terminator - buffer);
        return std::wstring(buffer, maxChars > 0 ? (std::min)(length, maxChars) : length);
    }
    if (maxChars > 0 && available >= maxChars) return std::wstring(buffer, maxChars);
    return {};
}

std::wstring readText(HWND owner, std::size_t maxChars) {
    if (g_testRead) return g_testRead(owner);
    if (!::OpenClipboard(owner)) return {};
    std::wstring result;
    if (HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(::GlobalLock(data))) {
            result = detail::decodeBoundedText(text, static_cast<std::size_t>(::GlobalSize(data)), maxChars);
            ::GlobalUnlock(data);
        }
    }
    ::CloseClipboard();
    return result;
}

bool setText(HWND owner, std::wstring_view text) {
    if (g_testWrite) return g_testWrite(owner, text);
    if (text.size() > (SIZE_MAX / sizeof(wchar_t)) - 1) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    void* dst = ::GlobalLock(mem);
    if (!dst) {
        ::GlobalFree(mem);
        return false;
    }
    if (!text.empty()) std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
    static_cast<wchar_t*>(dst)[text.size()] = L'\0';
    ::GlobalUnlock(mem);
    if (!::OpenClipboard(owner)) {
        ::GlobalFree(mem);
        return false;
    }
    const bool ok = ::EmptyClipboard() && ::SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    if (!ok) ::GlobalFree(mem);
    ::CloseClipboard();
    return ok;
}

void setText(Window* owner, const std::wstring& text) { (void)setText(ownerHwnd(owner), text); }

void readText(Window* owner, std::function<void(std::wstring text)> done) {
    const std::wstring text = readText(ownerHwnd(owner));
    if (done) done(text);
}

void readText(Window* owner, std::size_t maxChars, std::function<void(std::wstring text)> done) {
    const std::wstring text = readText(ownerHwnd(owner), maxChars);
    if (done) done(text);
}

void setBackendForTests(ReadFn read, WriteFn write) {
    g_testRead = std::move(read);
    g_testWrite = std::move(write);
}

void clearTestBackend() {
    g_testRead = {};
    g_testWrite = {};
}

} // namespace ot::ui::clipboard
