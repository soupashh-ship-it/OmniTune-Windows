// AppLogger parity: "%LOCALAPPDATA%\\OmniTune\\logs\\omnitune-YYYYMMDD.log" with "[HH:mm:ss.fff] [LVL] [Cat] msg".
#pragma once

#include <string>
#include <string_view>

namespace ot::core {

enum class LogLevel { Debug, Info, Warn, Error };

class Log {
public:
    static constexpr uint64_t kMaxLogBytes = 2u * 1024u * 1024u; // 2 MB rolling rotation

    static void debug(std::string_view category, std::string_view message);
    static void info(std::string_view category, std::string_view message);
    static void warn(std::string_view category, std::string_view message);
    static void error(std::string_view category, std::string_view message);
    static void error(std::string_view category, std::string_view message, std::string_view detail);

    // Best-effort crash-safe flush (lock-free / try_lock) before process termination.
    static void crashFlush();

    // Path of today's log file (created lazily on the first write).
    static std::wstring currentLogPath();
};

} // namespace ot::core
