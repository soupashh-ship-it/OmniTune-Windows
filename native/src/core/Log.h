// AppLogger parity: "%LOCALAPPDATA%\\OmniTune\\logs\\omnitune-YYYYMMDD.log" with "[HH:mm:ss.fff] [LVL] [Cat] msg".
#pragma once

#include <string>
#include <string_view>

namespace ot::core {

enum class LogLevel { Info, Warn, Error };

class Log {
public:
    static void info(std::string_view category, std::string_view message);
    static void warn(std::string_view category, std::string_view message);
    static void error(std::string_view category, std::string_view message);
    static void error(std::string_view category, std::string_view message, std::string_view detail);

    // Path of today's log file (created lazily on the first write).
    static std::wstring currentLogPath();
};

} // namespace ot::core
