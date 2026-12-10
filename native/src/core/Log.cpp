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

void write(LogLevel level, std::string_view category, std::string_view message) {
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    char line[2048];
    const char* tag = level == LogLevel::Info ? "INF" : level == LogLevel::Warn ? "WRN" : "ERR";
    const int n = std::snprintf(line, sizeof line, "[%02u:%02u:%02u.%03u] [%s] [%.*s] %.*s\r\n", st.wHour, st.wMinute,
                                st.wSecond, st.wMilliseconds, tag, static_cast<int>(category.size()), category.data(),
                                static_cast<int>(message.size()), message.data());
    if (n <= 0) return;

    std::lock_guard<std::mutex> guard(g_lock);
    const fs::path path = AppPaths::get().logs / logFileName();
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    HANDLE h = ::CreateFileW(path.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    ::WriteFile(h, line, static_cast<DWORD>(n > static_cast<int>(sizeof line) ? sizeof line : n), &written, nullptr);
    ::CloseHandle(h);
}

} // namespace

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

std::wstring Log::currentLogPath() {
    return (AppPaths::get().logs / logFileName()).wstring();
}

} // namespace ot::core
