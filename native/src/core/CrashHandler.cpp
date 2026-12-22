#include "core/CrashHandler.h"

#include "core/AppPaths.h"
#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

namespace ot::core {

namespace {

std::atomic<bool> g_installed{false};
std::atomic<bool> g_dumpInProgress{false};

constexpr size_t kPathBufChars = MAX_PATH * 2;
wchar_t g_crashesDir[kPathBufChars]{};
wchar_t g_markerPath[kPathBufChars]{};

struct DumpRequest {
    EXCEPTION_POINTERS* exceptionPointers = nullptr;
    DWORD crashingThreadId = 0;
    const wchar_t* kind = L"Native SEH crash";
};

DumpRequest g_dumpReq{};

void appendCharsW(wchar_t* dst, size_t cap, size_t& pos, const wchar_t* src) noexcept {
    while (*src && pos + 1 < cap) dst[pos++] = *src++;
    dst[pos] = L'\0';
}

void appendDigitsW(wchar_t* dst, size_t cap, size_t& pos, unsigned value, int width) noexcept {
    wchar_t tmp[16]{};
    for (int i = width - 1; i >= 0; --i) {
        tmp[i] = static_cast<wchar_t>(L'0' + (value % 10));
        value /= 10;
    }
    for (int i = 0; i < width && pos + 1 < cap; ++i) dst[pos++] = tmp[i];
    dst[pos] = L'\0';
}

void appendAscii(char* dst, size_t cap, size_t& pos, const wchar_t* src) noexcept {
    while (*src && pos + 1 < cap) {
        const wchar_t ch = *src++;
        dst[pos++] = (ch >= 0 && ch < 0x80) ? static_cast<char>(ch) : '?';
    }
    dst[pos] = '\0';
}

void appendAscii(char* dst, size_t cap, size_t& pos, const char* src) noexcept {
    while (*src && pos + 1 < cap) dst[pos++] = *src++;
    dst[pos] = '\0';
}

void writeDumpImpl(const DumpRequest& req) noexcept {
    if (g_crashesDir[0] == L'\0') return;
    ::CreateDirectoryW(g_crashesDir, nullptr);

    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t filename[128]{};
    size_t fnPos = 0;
    appendCharsW(filename, 128, fnPos, L"crash-native-");
    appendDigitsW(filename, 128, fnPos, st.wYear, 4);
    appendDigitsW(filename, 128, fnPos, st.wMonth, 2);
    appendDigitsW(filename, 128, fnPos, st.wDay, 2);
    appendCharsW(filename, 128, fnPos, L"-");
    appendDigitsW(filename, 128, fnPos, st.wHour, 2);
    appendDigitsW(filename, 128, fnPos, st.wMinute, 2);
    appendDigitsW(filename, 128, fnPos, st.wSecond, 2);
    appendCharsW(filename, 128, fnPos, L"-");
    appendDigitsW(filename, 128, fnPos, st.wMilliseconds, 3);
    appendCharsW(filename, 128, fnPos, L".dmp");

    wchar_t dmpPath[kPathBufChars]{};
    size_t dp = 0;
    appendCharsW(dmpPath, kPathBufChars, dp, g_crashesDir);
    if (dp > 0 && dmpPath[dp - 1] != L'\\' && dmpPath[dp - 1] != L'/') appendCharsW(dmpPath, kPathBufChars, dp, L"\\");
    appendCharsW(dmpPath, kPathBufChars, dp, filename);

    HANDLE file = ::CreateFileW(dmpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;

    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = req.crashingThreadId ? req.crashingThreadId : ::GetCurrentThreadId();
    info.ExceptionPointers = req.exceptionPointers;
    info.ClientPointers = FALSE;

    constexpr MINIDUMP_TYPE kType =
        static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory);
    ::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), file, kType,
                        req.exceptionPointers ? &info : nullptr, nullptr, nullptr);
    ::CloseHandle(file);

    // Zero heap allocations and zero mutex acquisitions inside the crash path.
    if (g_markerPath[0] != L'\0') {
        char marker[512]{};
        size_t mp = 0;
        appendAscii(marker, sizeof(marker), mp, req.kind ? req.kind : L"Native SEH crash");
        appendAscii(marker, sizeof(marker), mp, " (");
        appendAscii(marker, sizeof(marker), mp, filename);
        appendAscii(marker, sizeof(marker), mp, ")");
        HANDLE mf = ::CreateFileW(g_markerPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (mf != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            ::WriteFile(mf, marker, static_cast<DWORD>(mp), &written, nullptr);
            ::CloseHandle(mf);
        }
    }
}

DWORD WINAPI dumpThreadProc(LPVOID param) {
    if (param) writeDumpImpl(*static_cast<const DumpRequest*>(param));
    return 0;
}

void writeDumpOnDedicatedThread(EXCEPTION_POINTERS* exceptionPointers, const wchar_t* kind) noexcept {
    // Only one crash writes to static g_dumpReq; never pass stack pointers across a timed WaitForSingleObject.
    if (g_dumpInProgress.exchange(true, std::memory_order_acq_rel)) return;
    g_dumpReq.exceptionPointers = exceptionPointers;
    g_dumpReq.crashingThreadId = ::GetCurrentThreadId();
    g_dumpReq.kind = kind;
    // Stack-overflow-safe: run MiniDumpWriteDump on a fresh thread with its own stack.
    HANDLE hThread = ::CreateThread(nullptr, 256 * 1024, dumpThreadProc, &g_dumpReq, 0, nullptr);
    if (hThread) {
        ::WaitForSingleObject(hThread, 8000);
        ::CloseHandle(hThread);
    } else {
        writeDumpImpl(g_dumpReq);
    }
}

LONG WINAPI filter(EXCEPTION_POINTERS* exceptionPointers) {
    writeDumpOnDedicatedThread(exceptionPointers, L"Native SEH crash");
    return EXCEPTION_CONTINUE_SEARCH;   // still let WER produce its own dump
}

void __cdecl purecallHandler() {
    writeDumpOnDedicatedThread(nullptr, L"CRT purecall");
    std::abort();
}

void __cdecl invalidParamHandler(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
    writeDumpOnDedicatedThread(nullptr, L"CRT invalid_parameter");
    std::abort();
}

void terminateHandler() {
    writeDumpOnDedicatedThread(nullptr, L"std::terminate");
    std::abort();
}

void abortSignalHandler(int) {
    writeDumpOnDedicatedThread(nullptr, L"SIGABRT");
}

} // namespace

std::wstring CrashHandler::unreportedMarkerPath() {
    return (AppPaths::get().crashes / L"unreported.txt").wstring();
}

void CrashHandler::install() {
    if (g_installed.exchange(true, std::memory_order_acq_rel)) return;
    std::error_code ec;
    const fs::path crashes = AppPaths::get().crashes;
    fs::create_directories(crashes, ec);
    const std::wstring dir = crashes.wstring();
    const std::wstring marker = unreportedMarkerPath();
    if (dir.size() + 1 <= kPathBufChars) std::wmemcpy(g_crashesDir, dir.c_str(), dir.size() + 1);
    if (marker.size() + 1 <= kPathBufChars) std::wmemcpy(g_markerPath, marker.c_str(), marker.size() + 1);
    prune();
    ::SetUnhandledExceptionFilter(filter);
    ::_set_purecall_handler(purecallHandler);
    ::_set_invalid_parameter_handler(invalidParamHandler);
    std::set_terminate(terminateHandler);
    std::signal(SIGABRT, abortSignalHandler);
}

std::optional<std::string> CrashHandler::consumeUnreported() {
    const fs::path marker(unreportedMarkerPath());
    std::error_code ec;
    if (!fs::exists(marker, ec)) return std::nullopt;

    auto text = readFileUtf8(marker);
    fs::remove(marker, ec);
    if (!text || text->empty()) return std::string("Unexpected crash");
    return text;
}

void CrashHandler::prune(int keep) {
    const auto& paths = AppPaths::get();
    std::error_code ec;

    std::vector<fs::path> dumps;
    for (const auto& entry : fs::directory_iterator(paths.crashes, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto ext = entry.path().extension();
        if (ext == L".dmp" || ext == L".txt") {
            if (_wcsicmp(entry.path().filename().c_str(), L"unreported.txt") == 0) continue;
            dumps.push_back(entry.path());
        }
    }
    if (dumps.size() <= static_cast<size_t>(keep)) return;

    std::sort(dumps.begin(), dumps.end(), [](const fs::path& a, const fs::path& b) {
        std::error_code e1, e2;
        return fs::last_write_time(a, e1) > fs::last_write_time(b, e2);
    });
    for (size_t i = static_cast<size_t>(keep); i < dumps.size(); ++i) fs::remove(dumps[i], ec);
}

} // namespace ot::core
