#include "core/CrashHandler.h"

#include "core/AppPaths.h"
#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <vector>

namespace ot::core {

namespace {

bool g_installed = false;

void writeDump(EXCEPTION_POINTERS* exceptionPointers, const wchar_t* kind) {
    const auto& paths = AppPaths::get();
    std::error_code ec;
    fs::create_directories(paths.crashes, ec);

    const std::wstring stamp = isoLocalTimestamp();
    const fs::path dmp = paths.crashes / (L"crash-native-" + stamp + L".dmp");

    HANDLE file = ::CreateFileW(dmp.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;

    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = ::GetCurrentThreadId();
    info.ExceptionPointers = exceptionPointers;
    info.ClientPointers = FALSE;

    constexpr MINIDUMP_TYPE kType =
        static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory);
    ::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), file, kType,
                        exceptionPointers ? &info : nullptr, nullptr, nullptr);
    ::CloseHandle(file);

    const std::string marker = toUtf8(kind) + " (" + toUtf8(dmp.filename().wstring()) + ")";
    writeFileUtf8(CrashHandler::unreportedMarkerPath(), marker, /*withBom=*/false);
    Log::error("Crash", marker);
    CrashHandler::prune();
}

LONG WINAPI filter(EXCEPTION_POINTERS* exceptionPointers) {
    writeDump(exceptionPointers, L"Native SEH crash");
    return EXCEPTION_CONTINUE_SEARCH;   // still let WER produce its own dump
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
