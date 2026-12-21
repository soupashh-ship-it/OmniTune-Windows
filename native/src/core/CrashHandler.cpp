#include "core/CrashHandler.h"

#include "core/AppPaths.h"
#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <vector>

namespace ot::core {

namespace {

bool g_installed = false;

struct DumpRequest {
    EXCEPTION_POINTERS* exceptionPointers = nullptr;
    DWORD crashingThreadId = 0;
    const wchar_t* kind = L"Native SEH crash";
};

void writeDumpImpl(const DumpRequest& req) {
    const auto& paths = AppPaths::get();
    std::error_code ec;
    fs::create_directories(paths.crashes, ec);

    const std::wstring stamp = isoLocalTimestamp();
    const fs::path dmp = paths.crashes / (L"crash-native-" + stamp + L".dmp");

    HANDLE file = ::CreateFileW(dmp.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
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

    const std::string marker = toUtf8(req.kind) + " (" + toUtf8(dmp.filename().wstring()) + ")";
    writeFileUtf8(CrashHandler::unreportedMarkerPath(), marker, /*withBom=*/false);
    Log::error("Crash", marker);
    Log::crashFlush();
    CrashHandler::prune();
}

DWORD WINAPI dumpThreadProc(LPVOID param) {
    if (param) writeDumpImpl(*static_cast<const DumpRequest*>(param));
    return 0;
}

void writeDumpOnDedicatedThread(EXCEPTION_POINTERS* exceptionPointers, const wchar_t* kind) {
    DumpRequest req{exceptionPointers, ::GetCurrentThreadId(), kind};
    // Stack-overflow-safe: run MiniDumpWriteDump on a fresh thread with its own stack.
    HANDLE hThread = ::CreateThread(nullptr, 256 * 1024, dumpThreadProc, &req, 0, nullptr);
    if (hThread) {
        ::WaitForSingleObject(hThread, 8000);
        ::CloseHandle(hThread);
    } else {
        writeDumpImpl(req);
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
    if (g_installed) return;
    g_installed = true;
    std::error_code ec;
    fs::create_directories(AppPaths::get().crashes, ec);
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
