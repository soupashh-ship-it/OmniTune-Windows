#pragma once
// Phone remote control auth & rate limiting: DPAPI-protected pairing secret and paired device tokens (remote.dat),
// SHA-256 constant-time verification, User-Agent device naming, and exponential-backoff auth throttling.
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::remote {

std::string randomToken(std::size_t bytes);
std::string base64Url(const uint8_t* data, std::size_t size);
std::string sha256Hex(std::string_view data);
bool constantTimeEquals(std::string_view a, std::string_view b);
std::string deviceNameFromUserAgent(std::string_view userAgent);

struct Device {
    std::string id;          // 16 hex chars: public handle for UI/revoke
    std::string name;        // parsed from User-Agent at pair time
    std::string tokenHash;   // sha256Hex(token)
    int64_t pairedAt = 0;    // unix seconds
    int64_t lastSeen = 0;    // unix seconds
};

class DeviceStore {
public:
    explicit DeviceStore(std::filesystem::path file = {});
    ~DeviceStore();

    void setPath(std::filesystem::path file);
    const std::filesystem::path& path() const noexcept { return _file; }

    void load();
    bool save();

    std::string pairingSecret() const;
    void rotateSecret();

    // D8-14: 8-character human-readable pairing code (XXXX-XXXX, Crockford-style unambiguous alphabet) with TTL.
    static std::string generatePairingCode();
    static std::string normalizePairingCode(std::string_view raw);
    std::string pairingCode(int64_t nowUnix, int64_t ttlSec = 600);
    std::string rotatePairingCode(int64_t nowUnix, int64_t ttlSec = 600);
    int64_t pairingCodeExpiresAt() const;
    bool verifyPairingCode(std::string_view code, int64_t nowUnix) const;

    struct Paired {
        Device device;
        std::string token;   // given to phone once on POST /api/pair
    };

    std::optional<Paired> pair(std::string_view secretOrCode, std::string name, int64_t nowUnix);
    std::optional<Device> authenticate(std::string_view token, int64_t nowUnix);
    std::vector<Device> devices() const;
    bool revoke(std::string_view id);
    void saveIfDirty(int64_t nowUnix, int minIntervalSec);

    static constexpr std::size_t kMaxDevices = 16;

private:
    bool saveLocked();

    std::filesystem::path _file;
    mutable std::mutex _mutex;
    std::string _secret;
    std::string _pairingCode;
    int64_t _pairingCodeExpiresAt = 0;
    std::vector<Device> _devices;
    bool _seenDirty = false;
    int64_t _savedAt = 0;
};

// Bad-credential rate limiter per peer IP with exponential backoff.
class Throttle {
public:
    struct Config {
        int maxFailures = 8;
        int64_t windowMs = 60'000;
        int64_t blockMs = 30'000;
        int64_t maxBlockMs = 15 * 60'000;
    };

    Throttle() = default;
    explicit Throttle(Config c) : _cfg(c) {}

    bool blocked(const std::string& peer, int64_t nowMs, int64_t* retryAfterMs = nullptr) const;
    void failure(const std::string& peer, int64_t nowMs);
    void success(const std::string& peer);

private:
    struct Entry {
        int failures = 0;
        int64_t windowStart = 0;
        int64_t blockedUntil = 0;
        int blocks = 0;
    };

    Config _cfg;
    std::unordered_map<std::string, Entry> _peers;
};

} // namespace ot::remote
