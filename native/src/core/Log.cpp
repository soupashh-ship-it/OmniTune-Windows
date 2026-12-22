#include "core/Log.h"

#include "core/AppPaths.h"
#include "core/Util.h"

#include <windows.h>

#include <cstdio>
#include <mutex>
#include <string>

namespace ot::core {

namespace {

std::mutex g_lock;

std::wstring logFileName() {
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t buf[32];
    std::swprintf(buf, 32, L"omnitune-%04u%02u%02u.log", st.wYear, st.wMonth, st.wDay);
    return buf;
}

void rotateIfNeededLocked(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return;
    const auto sz = fs::file_size(path, ec);
    if (ec || sz < Log::kMaxLogBytes) return;
    const fs::path rotated = path.wstring() + L".1";
    ::MoveFileExW(path.wstring().c_str(), rotated.wstring().c_str(), MOVEFILE_REPLACE_EXISTING);
}

void write(LogLevel level, std::string_view category, std::string_view message) {
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    char line[2048];
    const char* tag = level == LogLevel::Debug ? "DBG"
                    : level == LogLevel::Info  ? "INF"
                    : level == LogLevel::Warn  ? "WRN"
                                               : "ERR";
    const int catLen = static_cast<int>((std::min<std::size_t>)(category.size(), 128));
    const int msgLen = static_cast<int>((std::min<std::size_t>)(message.size(), sizeof(line) - 64));
    const int n = std::snprintf(line, sizeof line, "[%02u:%02u:%02u.%03u] [%s] [%.*s] %.*s\r\n", st.wHour, st.wMinute,
                                st.wSecond, st.wMilliseconds, tag, catLen, category.data(),
                                msgLen, message.data());
    if (n <= 0) return;
    DWORD toWrite = static_cast<DWORD>(n);
    if (n >= static_cast<int>(sizeof line)) {
        line[sizeof line - 3] = '\r';
        line[sizeof line - 2] = '\n';
        line[sizeof line - 1] = '\0';
        toWrite = static_cast<DWORD>(sizeof line - 1);
    }

    std::lock_guard<std::mutex> guard(g_lock);
    const fs::path path = AppPaths::get().logs / logFileName();
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    rotateIfNeededLocked(path);
    HANDLE h = ::CreateFileW(path.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    ::WriteFile(h, line, toWrite, &written, nullptr);
    ::CloseHandle(h);
}

} // namespace

void Log::debug(std::string_view category, std::string_view message) { write(LogLevel::Debug, category, message); }
void Log::info(std::string_view category, std::string_view message) { write(LogLevel::Info, category, message); }
void Log::warn(std::string_view category, std::string_view message) { write(LogLevel::Warn, category, message); }
void Log::error(std::string_view category, std::string_view message) { write(LogLevel::Error, category, message); }

void Log::error(std::string_view category, std::string_view message, std::string_view detail) {
    std::string combined(message);
    if (!detail.empty()) {
        combined += ": ";
        combined += detail;
    }
    write(LogLevel::Error, category, combined);
}

void Log::crashFlush() {
    std::unique_lock<std::mutex> guard(g_lock, std::try_to_lock);
    if (!guard.owns_lock()) return;
    const fs::path path = AppPaths::get().logs / logFileName();
    HANDLE h = ::CreateFileW(path.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        ::FlushFileBuffers(h);
        ::CloseHandle(h);
    }
}

std::wstring Log::currentLogPath() {
    return (AppPaths::get().logs / logFileName()).wstring();
}

} // namespace ot::core
