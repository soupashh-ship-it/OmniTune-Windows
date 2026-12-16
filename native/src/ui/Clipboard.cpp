#include "ui/Clipboard.h"

#include "ui/Platform.h"
#include "ui/Window.h"

#include <cstring>
#include <utility>

namespace ot::ui::clipboard {

namespace {

ReadFn g_testRead;
WriteFn g_testWrite;

HWND ownerHwnd(Window* owner) { return owner ? owner->hwnd() : nullptr; }

} // namespace

std::wstring readText(HWND owner) {
    if (g_testRead) return g_testRead(owner);
    if (!::OpenClipboard(owner)) return {};
    std::wstring result;
    if (HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(::GlobalLock(data))) {
            result = text;
            ::GlobalUnlock(data);
        }
    }
    ::CloseClipboard();
    return result;
}

bool setText(HWND owner, std::wstring_view text) {
    if (g_testWrite) return g_testWrite(owner, text);
    if (!::OpenClipboard(owner)) return false;
    ::EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        ::CloseClipboard();
        return false;
    }
    if (void* dst = ::GlobalLock(mem)) {
        if (!text.empty()) std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
        static_cast<wchar_t*>(dst)[text.size()] = L'\0';
        ::GlobalUnlock(mem);
    }
    const bool ok = ::SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    if (!ok) ::GlobalFree(mem);
    ::CloseClipboard();
    return ok;
}

void setText(Window* owner, const std::wstring& text) { (void)setText(ownerHwnd(owner), text); }

void readText(Window* owner, std::function<void(std::wstring text)> done) {
    const std::wstring text = readText(ownerHwnd(owner));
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
