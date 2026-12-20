// Single-instance mutex & validated WM_COPYDATA CLI handoff (Wave 2A, D1-17).
//
// Scopes the mutex & window class suffix by a FNV-1a hash of the active profile directory when OMNITUNE_DATA_DIR is set,
// so isolated QA / --perf / --screenshot runs never collide with a user's live OmniTune process.
#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct InstanceCommand {
    std::string openLink;       // validated https:// or omnitune:// URL only
    bool play = false;
    bool mini = false;
    bool focus = true;
    uint32_t restartAfterPid = 0;
};

struct InstancePacketHeader {
    uint32_t magic = 0x4F544931u;   // "OTI1"
    uint16_t version = 1;
    uint16_t flags = 0;             // bit0=play, bit1=mini, bit2=focus
    uint32_t restartAfterPid = 0;
    uint32_t linkByteLen = 0;
};

class SingleInstance {
public:
    static constexpr size_t kMaxPacketBytes = 2048;
    static constexpr size_t kMaxLinkBytes = 1024;
    static constexpr ULONG_PTR kCopyDataTag = 0x4F54554EULL; // "OTUN"

    // Pure helpers (unit-tested with valid and hostile payloads).
    static std::wstring mutexNameForProfile(std::wstring_view customProfileDir);
    static bool isAllowedOpenLink(std::string_view url);
    static std::vector<uint8_t> serialize(const InstanceCommand& cmd);
    static std::optional<InstanceCommand> deserialize(const void* data, size_t size);

    // Win32 mutex acquisition.
    explicit SingleInstance(std::wstring_view customProfileDir = {});
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    bool isPrimary() const { return primary_; }
    const std::wstring& mutexName() const { return mutexName_; }

    // Finds the primary instance window (matching class + title prefix or profile tag) and sends WM_COPYDATA.
    static bool forwardCommand(HWND target, const InstanceCommand& cmd);
    static HWND findExistingWindow(std::wstring_view windowClass, std::wstring_view profileTag);

private:
    std::wstring mutexName_;
    HANDLE mutex_ = nullptr;
    bool primary_ = true;
};

} // namespace ot::core
