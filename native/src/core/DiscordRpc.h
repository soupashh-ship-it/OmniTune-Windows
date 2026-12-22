#pragma once
// Discord Rich Presence (D9-07) & PrivateSession Gating (D1-05):
// - Strict 17-20 digit App ID validation
// - Discord IPC binary frame codec (op + uint32 length + UTF-8 JSON)
// - Windows named-pipe transport (\\.\pipe\discord-ipc-0..9)
// - Automatic CLEAR_ACTIVITY when PrivateSession is active or RPC is disabled

#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

enum class DiscordIpcOp : uint32_t {
    Handshake = 0,
    Frame = 1,
    Close = 2,
    Ping = 3,
    Pong = 4,
};

struct DiscordPresence {
    std::string title;
    std::string artist;
    std::string album;
    bool playing = false;
    int64_t positionMs = 0;
    int64_t durationMs = 0;
    int64_t nowUnixSec = 0;
};

// Strict Discord Application ID validation (17..20 ASCII decimal digits).
bool isValidDiscordAppId(std::string_view appId);

// Binary IPC frame encoder / decoder (little-endian uint32 op, uint32 len, JSON payload).
std::vector<uint8_t> encodeDiscordIpcFrame(DiscordIpcOp op, std::string_view jsonPayload);
std::optional<std::pair<DiscordIpcOp, std::string>> decodeDiscordIpcFrame(std::span<const uint8_t> bytes);

// Builds SET_ACTIVITY or CLEAR_ACTIVITY JSON command payloads.
std::string buildDiscordSetActivityJson(const DiscordPresence& presence,
                                        uint32_t pid,
                                        std::string_view nonce);
std::string buildDiscordClearActivityJson(uint32_t pid, std::string_view nonce);

class DiscordRpcClient {
public:
    DiscordRpcClient() = default;
    ~DiscordRpcClient();
    DiscordRpcClient(const DiscordRpcClient&) = delete;
    DiscordRpcClient& operator=(const DiscordRpcClient&) = delete;

    void setEnabled(bool enabled);
    bool setAppId(std::string_view appId);
    bool enabled() const;
    std::string appId() const;

    // Connects to \\.\pipe\discord-ipc-0..9 if needed and updates or clears presence.
    // Returns true if IPC write succeeded or cleanly skipped when disabled/private.
    bool updatePresence(const DiscordPresence& presence, bool privateSessionActive = false);
    bool clearPresence();
    void disconnect();

private:
    bool ensureConnectedLocked();
    bool writeFrameLocked(DiscordIpcOp op, std::string_view payload);
    void drainPipeLocked();

    mutable std::mutex _mutex;
    bool _enabled = false;
    std::string _appId;
    void* _pipe = nullptr; // HANDLE (INVALID_HANDLE_VALUE stored as nullptr)
    uint64_t _nonce = 1;
};

} // namespace ot::core
