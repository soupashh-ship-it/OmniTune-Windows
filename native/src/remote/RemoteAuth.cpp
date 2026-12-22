#include "remote/RemoteAuth.h"

#include "core/Log.h"
#include "core/Secret.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace ot::remote {

using nlohmann::json;

namespace {

constexpr const char* kTag = "Remote";
constexpr std::size_t kSecretBytes = 16;   // 128 bits -> 22 base64url chars
constexpr std::size_t kTokenBytes = 32;    // 256 bits -> 43 base64url chars

void wipe(std::string& s) {
    if (!s.empty()) ::SecureZeroMemory(s.data(), s.size());
    s.clear();
}

bool fillRandom(uint8_t* dst, std::size_t len) {
    return BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, dst, static_cast<ULONG>(len), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

bool computeSha256(std::string_view data, uint8_t (&digest)[32]) {
    return BCRYPT_SUCCESS(::BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                                       reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                                       static_cast<ULONG>(data.size()), digest, sizeof(digest)));
}

std::string hexId(std::size_t bytes) {
    std::vector<uint8_t> buf(bytes);
    if (!fillRandom(buf.data(), buf.size())) return {};
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes * 2);
    for (uint8_t v : buf) {
        out.push_back(kDigits[v >> 4]);
        out.push_back(kDigits[v & 0xF]);
    }
    return out;
}

bool contains(std::string_view s, std::string_view part) {
    return s.find(part) != std::string_view::npos;
}

} // namespace

std::string base64Url(const uint8_t* data, std::size_t size) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve((size * 4 + 2) / 3);
    std::size_t i = 0;
    for (; i + 3 <= size; i += 3) {
        const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8) | uint32_t{data[i + 2]};
        out.push_back(kAlphabet[(v >> 18) & 63]);
        out.push_back(kAlphabet[(v >> 12) & 63]);
        out.push_back(kAlphabet[(v >> 6) & 63]);
        out.push_back(kAlphabet[v & 63]);
    }
    if (size - i == 1) {
        const uint32_t v = uint32_t{data[i]} << 16;
        out.push_back(kAlphabet[(v >> 18) & 63]);
        out.push_back(kAlphabet[(v >> 12) & 63]);
    } else if (size - i == 2) {
        const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8);
        out.push_back(kAlphabet[(v >> 18) & 63]);
        out.push_back(kAlphabet[(v >> 12) & 63]);
        out.push_back(kAlphabet[(v >> 6) & 63]);
    }
    return out;
}

std::string randomToken(std::size_t bytes) {
    std::vector<uint8_t> buf(bytes);
    if (!fillRandom(buf.data(), buf.size())) throw std::runtime_error("BCryptGenRandom failed");
    std::string token = base64Url(buf.data(), buf.size());
    ::SecureZeroMemory(buf.data(), buf.size());
    return token;
}

std::string sha256Hex(std::string_view data) {
    uint8_t digest[32]{};
    if (!computeSha256(data, digest)) return {};
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint8_t v : digest) {
        out.push_back(kDigits[v >> 4]);
        out.push_back(kDigits[v & 0xF]);
    }
    return out;
}

bool constantTimeEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    volatile unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff = static_cast<unsigned char>(diff | static_cast<unsigned char>(a[i] ^ b[i]));
    }
    return diff == 0;
}

std::string deviceNameFromUserAgent(std::string_view ua) {
    std::string os;
    if (contains(ua, "iPhone")) os = "iPhone";
    else if (contains(ua, "iPad")) os = "iPad";
    else if (contains(ua, "iPod")) os = "iPod";
    else if (contains(ua, "Android")) os = "Android";
    else if (contains(ua, "CrOS")) os = "ChromeOS";
    else if (contains(ua, "Macintosh") || contains(ua, "Mac OS X")) os = "Mac";
    else if (contains(ua, "Windows")) os = "Windows";
    else if (contains(ua, "Linux")) os = "Linux";

    std::string browser;
    if (contains(ua, "EdgiOS/") || contains(ua, "EdgA/") || contains(ua, "Edg/")) browser = "Edge";
    else if (contains(ua, "SamsungBrowser/")) browser = "Samsung Internet";
    else if (contains(ua, "OPR/") || contains(ua, "OPT/") || contains(ua, "OPiOS/")) browser = "Opera";
    else if (contains(ua, "YaBrowser/")) browser = "Yandex";
    else if (contains(ua, "DuckDuckGo/")) browser = "DuckDuckGo";
    else if (contains(ua, "FxiOS/") || contains(ua, "Firefox/")) browser = "Firefox";
    else if (contains(ua, "CriOS/") || contains(ua, "Chrome/")) browser = "Chrome";
    else if (contains(ua, "Safari/") && contains(ua, "Version/")) browser = "Safari";
    else if (!os.empty() && (os == "iPhone" || os == "iPad") && contains(ua, "AppleWebKit/")) browser = "Safari";

    std::string name = os;
    if (!browser.empty()) name += (name.empty() ? "" : " \xC2\xB7 ") + browser;
    return name;
}

DeviceStore::DeviceStore(std::filesystem::path file) : _file(std::move(file)) {}

DeviceStore::~DeviceStore() {
    std::scoped_lock lock(_mutex);
    wipe(_secret);
    wipe(_pairingCode);
    for (auto& d : _devices) wipe(d.tokenHash);
    _devices.clear();
}

void DeviceStore::setPath(std::filesystem::path file) {
    std::scoped_lock lock(_mutex);
    _file = std::move(file);
    wipe(_secret);
    _devices.clear();
    _seenDirty = false;
}

void DeviceStore::load() {
    std::scoped_lock lock(_mutex);
    wipe(_secret);
    _devices.clear();
    _seenDirty = false;

    if (!_file.empty()) {
        std::error_code ec;
        const bool exists = std::filesystem::exists(_file, ec);
        if (exists) {
            auto plain = ot::core::Secret::read(_file);
            if (plain) {
                const json j = json::parse(*plain, nullptr, false);
                wipe(*plain);
                if (j.is_object()) {
                    _secret = j.value("secret", std::string{});
                    if (const auto d = j.find("devices"); d != j.end() && d->is_array()) {
                        for (const auto& e : *d) {
                            if (!e.is_object()) continue;
                            Device dev;
                            dev.id = e.value("id", std::string{});
                            dev.name = e.value("name", std::string{});
                            dev.tokenHash = e.value("hash", std::string{});
                            dev.pairedAt = e.value("paired", int64_t{0});
                            dev.lastSeen = e.value("seen", int64_t{0});
                            if (dev.id.size() == 16 && dev.tokenHash.size() == 64 &&
                                _devices.size() < kMaxDevices) {
                                _devices.push_back(std::move(dev));
                            }
                        }
                    }
                } else {
                    (void)ot::core::backupCorrupt(_file);
                    ot::core::Log::warn(kTag, "remote.dat JSON was unreadable; regenerated secret");
                }
            } else {
                (void)ot::core::backupCorrupt(_file);
                ot::core::Log::warn(kTag, "remote.dat could not be unprotected; regenerated secret");
            }
        }
    }

    if (_secret.size() < 22) {
        _secret = randomToken(kSecretBytes);
        (void)saveLocked();
    }
    ot::core::Log::info(kTag, std::to_string(_devices.size()) + " paired device(s)");
}

bool DeviceStore::save() {
    std::scoped_lock lock(_mutex);
    return saveLocked();
}

bool DeviceStore::saveLocked() {
    if (_file.empty()) return false;
    json devs = json::array();
    for (const auto& d : _devices) {
        devs.push_back({
            {"id", d.id},
            {"name", d.name},
            {"hash", d.tokenHash},
            {"paired", d.pairedAt},
            {"seen", d.lastSeen},
        });
    }
    const json root = {{"v", 1}, {"secret", _secret}, {"devices", std::move(devs)}};
    std::string plain = root.dump(-1, ' ', false, json::error_handler_t::replace);
    const bool ok = ot::core::Secret::write(_file, plain);
    wipe(plain);
    if (!ok) {
        ot::core::Log::warn(kTag, "Could not save remote.dat");
        return false;
    }
    _seenDirty = false;
    return true;
}

std::string DeviceStore::pairingSecret() const {
    std::scoped_lock lock(_mutex);
    return _secret;
}

void DeviceStore::rotateSecret() {
    std::scoped_lock lock(_mutex);
    std::string old = std::exchange(_secret, randomToken(kSecretBytes));
    wipe(old);
    wipe(_pairingCode);
    _pairingCodeExpiresAt = 0;
    (void)saveLocked();
    ot::core::Log::info(kTag, "Pairing secret rotated");
}

std::string DeviceStore::generatePairingCode() {
    // Unambiguous Crockford-style alphabet (32 chars -> 5 bits per char, 40 bits entropy across 8 chars).
    static constexpr char kAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    uint8_t bytes[8]{};
    if (!fillRandom(bytes, sizeof(bytes))) return {};
    std::string out;
    out.reserve(9);
    for (int i = 0; i < 8; ++i) {
        if (i == 4) out.push_back('-');
        out.push_back(kAlphabet[bytes[i] & 31]);
    }
    ::SecureZeroMemory(bytes, sizeof(bytes));
    return out;
}

std::string DeviceStore::normalizePairingCode(std::string_view raw) {
    std::string out;
    out.reserve(8);
    for (char c : raw) {
        if (c == '-' || c == ' ' || c == '\t') continue;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        // Normalize visually ambiguous input characters (0->O/skipped, 1->I/L skipped) strictly:
        if ((c >= '2' && c <= '9') || (c >= 'A' && c <= 'Z' && c != 'I' && c != 'O')) {
            out.push_back(c);
        } else {
            return {};
        }
    }
    if (out.size() != 8) return {};
    return out;
}

std::string DeviceStore::pairingCode(int64_t nowUnix, int64_t ttlSec) {
    std::scoped_lock lock(_mutex);
    if (_pairingCode.empty() || nowUnix >= _pairingCodeExpiresAt) {
        _pairingCode = generatePairingCode();
        _pairingCodeExpiresAt = nowUnix + (std::max<int64_t>)(30, ttlSec);
    }
    return _pairingCode;
}

std::string DeviceStore::rotatePairingCode(int64_t nowUnix, int64_t ttlSec) {
    std::scoped_lock lock(_mutex);
    wipe(_pairingCode);
    _pairingCode = generatePairingCode();
    _pairingCodeExpiresAt = nowUnix + (std::max<int64_t>)(30, ttlSec);
    return _pairingCode;
}

int64_t DeviceStore::pairingCodeExpiresAt() const {
    std::scoped_lock lock(_mutex);
    return _pairingCodeExpiresAt;
}

bool DeviceStore::verifyPairingCode(std::string_view code, int64_t nowUnix) const {
    const std::string normInput = normalizePairingCode(code);
    if (normInput.empty()) return false;
    std::scoped_lock lock(_mutex);
    if (_pairingCode.empty() || nowUnix >= _pairingCodeExpiresAt) return false;
    const std::string normStored = normalizePairingCode(_pairingCode);
    return !normStored.empty() && constantTimeEquals(normInput, normStored);
}

std::optional<DeviceStore::Paired> DeviceStore::pair(std::string_view secretOrCode, std::string name, int64_t nowUnix) {
    std::scoped_lock lock(_mutex);
    bool authorized = !_secret.empty() && constantTimeEquals(secretOrCode, _secret);
    bool usedPairingCode = false;
    if (!authorized && !_pairingCode.empty() && nowUnix < _pairingCodeExpiresAt) {
        const std::string normIn = normalizePairingCode(secretOrCode);
        const std::string normStored = normalizePairingCode(_pairingCode);
        if (!normIn.empty() && !normStored.empty() && constantTimeEquals(normIn, normStored)) {
            authorized = true;
            usedPairingCode = true;
        }
    }
    if (!authorized) return std::nullopt;
    Paired p;
    p.token = randomToken(kTokenBytes);
    p.device.id = hexId(8);
    p.device.name = name.substr(0, (std::min<std::size_t>)(name.size(), 80));
    p.device.tokenHash = sha256Hex(p.token);
    if (p.device.id.empty() || p.device.tokenHash.empty()) {
        wipe(p.token);
        return std::nullopt;
    }
    if (usedPairingCode) {
        wipe(_pairingCode);
        _pairingCodeExpiresAt = 0;
    }
    p.device.pairedAt = nowUnix;
    p.device.lastSeen = nowUnix;
    if (_devices.size() >= kMaxDevices) {
        auto oldest = std::min_element(_devices.begin(), _devices.end(),
                                       [](const Device& a, const Device& b) { return a.lastSeen < b.lastSeen; });
        _devices.erase(oldest);
    }
    _devices.push_back(p.device);
    (void)saveLocked();
    return p;
}

std::optional<Device> DeviceStore::authenticate(std::string_view token, int64_t nowUnix) {
    if (token.empty() || token.size() > 128) return std::nullopt;
    const std::string hash = sha256Hex(token);
    if (hash.empty()) return std::nullopt;
    std::scoped_lock lock(_mutex);
    Device* found = nullptr;
    for (auto& d : _devices) {
        if (constantTimeEquals(hash, d.tokenHash) && !found) found = &d;
    }
    if (!found) return std::nullopt;
    if (nowUnix - found->lastSeen >= 30) {
        found->lastSeen = nowUnix;
        _seenDirty = true;
    }
    return *found;
}

std::vector<Device> DeviceStore::devices() const {
    std::scoped_lock lock(_mutex);
    std::vector<Device> out = _devices;
    std::stable_sort(out.begin(), out.end(), [](const Device& a, const Device& b) { return a.lastSeen > b.lastSeen; });
    return out;
}

bool DeviceStore::revoke(std::string_view id) {
    std::scoped_lock lock(_mutex);
    const auto it = std::find_if(_devices.begin(), _devices.end(), [&](const Device& d) { return d.id == id; });
    if (it == _devices.end()) return false;
    _devices.erase(it);
    (void)saveLocked();
    return true;
}

void DeviceStore::saveIfDirty(int64_t nowUnix, int minIntervalSec) {
    std::scoped_lock lock(_mutex);
    if (!_seenDirty || nowUnix - _savedAt < minIntervalSec) return;
    _savedAt = nowUnix;
    (void)saveLocked();
}

bool Throttle::blocked(const std::string& peer, int64_t nowMs, int64_t* retryAfterMs) const {
    const auto it = _peers.find(peer);
    if (it == _peers.end() || nowMs >= it->second.blockedUntil) return false;
    if (retryAfterMs) *retryAfterMs = it->second.blockedUntil - nowMs;
    return true;
}

void Throttle::failure(const std::string& peer, int64_t nowMs) {
    if (_peers.size() > 1024) {
        for (auto it = _peers.begin(); it != _peers.end();) {
            if (nowMs >= it->second.blockedUntil && nowMs - it->second.windowStart > _cfg.windowMs)
                it = _peers.erase(it);
            else
                ++it;
        }
        while (_peers.size() >= 2048) {
            auto victim = _peers.begin();
            for (auto it = _peers.begin(); it != _peers.end(); ++it) {
                if (it->second.blockedUntil < victim->second.blockedUntil) victim = it;
            }
            _peers.erase(victim);
        }
    }
    Entry& e = _peers[peer];
    if (nowMs - e.windowStart > _cfg.windowMs) {
        e.windowStart = nowMs;
        e.failures = 0;
    }
    if (++e.failures >= _cfg.maxFailures) {
        int64_t block = _cfg.blockMs;
        for (int i = 0; i < e.blocks && block < _cfg.maxBlockMs; ++i) block *= 2;
        e.blockedUntil = nowMs + (std::min)(block, _cfg.maxBlockMs);
        ++e.blocks;
        e.failures = 0;
        e.windowStart = nowMs;
    }
}

void Throttle::success(const std::string& peer) {
    const auto it = _peers.find(peer);
    if (it == _peers.end()) return;
    it->second.failures = 0;
    it->second.blocks = 0;
    it->second.blockedUntil = 0;
}

} // namespace ot::remote
