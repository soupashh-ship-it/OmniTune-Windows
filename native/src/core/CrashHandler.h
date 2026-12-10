// Crash recovery parity with v0.2.1 CrashDumpService: SetUnhandledExceptionFilter + MiniDumpWriteDump into
// crashes/crash-native-<stamp>.dmp, an "unreported.txt" marker consumed on the next launch, and 5-dump retention.
#pragma once

#include <optional>
#include <string>

namespace ot::core {

class CrashHandler {
public:
    static void install();                          // idempotent
    static std::optional<std::string> consumeUnreported();   // deletes the marker once read
    static void prune(int keep = 5);
    static std::wstring unreportedMarkerPath();
};

} // namespace ot::core
