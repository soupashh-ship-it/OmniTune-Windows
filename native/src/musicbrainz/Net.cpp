#include "musicbrainz/Net.h"

#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Log.h"
#include "musicbrainz/MusicBrainz.h"

#include <YoutubeExplode/Exceptions.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace ot::mb::net {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using SteadyClock = std::chrono::steady_clock;
using SysClock = std::chrono::system_clock;
using CT = YoutubeExplode::CancellationToken;

namespace {

constexpr const char* kUserAgent = "OmniTune/0.2.1 ( https://github.com/soupashh-ship-it/OmniTune-Windows )";
constexpr size_t kLruMaxEntries = 100;
constexpr size_t kLruMaxBytes = 4u * 1024 * 1024;
constexpr size_t kLruMaxBody = 256u * 1024;
constexpr size_t kDiskMaxEntries = 512;
constexpr uint64_t kDiskMaxBytes = 16ull * 1024 * 1024;
constexpr uint64_t kDiskMaxFileBytes = 4ull * 1024 * 1024;

std::atomic<int> g_netRequests{0}, g_memHits{0}, g_diskHits{0};

std::mutex g_configMutex;
Transport g_transport;
fs::path g_cacheDirOverride;
int g_mbSlotMs = 1000;
int g_backoffBaseMs = 1000;

Transport currentTransport() {
    std::lock_guard lock(g_configMutex);
    return g_transport;
}

void sleepUntil(SteadyClock::time_point t, const CT& ct) {
    for (;;) {
        ct.throwIfCancellationRequested();
        const auto now = SteadyClock::now();
        if (now >= t) return;
        std::this_thread::sleep_for(std::min<SteadyClock::duration>(t - now, 50ms));
    }
}

std::mutex g_mbMutex;
SteadyClock::time_point g_mbNext{};

void mbAcquireSlot(const CT& ct) {
    SteadyClock::time_point slot;
    int intervalMs = 1000;
    {
        std::lock_guard cfgLock(g_configMutex);
        intervalMs = g_mbSlotMs;
    }
    {
        std::lock_guard lock(g_mbMutex);
        slot = std::max(SteadyClock::now(), g_mbNext);
        g_mbNext = slot + std::chrono::milliseconds(std::max(0, intervalMs));
    }
    sleepUntil(slot, ct);
}

void mbPushBack(SteadyClock::duration d) {
    std::lock_guard lock(g_mbMutex);
    g_mbNext = std::max(g_mbNext, SteadyClock::now() + d);
}

std::mutex g_lbMutex;
SteadyClock::time_point g_lbNotBefore{};
std::string g_lbToken;

void lbWait(const CT& ct) {
    SteadyClock::time_point t;
    {
        std::lock_guard lock(g_lbMutex);
        t = g_lbNotBefore;
    }
    sleepUntil(t, ct);
}

void lbObserve(const core::HttpResponse& r) {
    const int remaining = r.rateLimitRemaining;
    const int resetIn = std::clamp(r.rateLimitResetIn >= 0 ? r.rateLimitResetIn : 1, 0, 60);
    if (r.status == 429 || remaining == 0) {
        std::lock_guard lock(g_lbMutex);
        g_lbNotBefore = std::max(g_lbNotBefore, SteadyClock::now() + std::chrono::seconds(std::max(resetIn, 1)));
    }
}

struct LruEntry {
    std::string key;
    std::shared_ptr<const std::string> body;
    SysClock::time_point storedAt;
};

std::mutex g_lruMutex;
std::list<LruEntry> g_lru;
std::unordered_map<std::string, std::list<LruEntry>::iterator> g_lruIndex;
size_t g_lruBytes = 0;

void lruPut(const std::string& key, std::shared_ptr<const std::string> body, SysClock::time_point storedAt) {
    std::lock_guard lock(g_lruMutex);
    if (auto it = g_lruIndex.find(key); it != g_lruIndex.end()) {
        g_lruBytes -= it->second->body->size();
        g_lru.erase(it->second);
        g_lruIndex.erase(it);
    }
    if (body->size() > kLruMaxBody) return;
    g_lruBytes += body->size();
    g_lru.push_front({key, std::move(body), storedAt});
    g_lruIndex[key] = g_lru.begin();
    while (g_lru.size() > kLruMaxEntries || g_lruBytes > kLruMaxBytes) {
        auto& back = g_lru.back();
        g_lruBytes -= back.body->size();
        g_lruIndex.erase(back.key);
        g_lru.pop_back();
    }
}

std::shared_ptr<const std::string> lruGet(const std::string& key, std::chrono::seconds ttl) {
    std::lock_guard lock(g_lruMutex);
    auto it = g_lruIndex.find(key);
    if (it == g_lruIndex.end()) return nullptr;
    if (SysClock::now() - it->second->storedAt > ttl) {
        g_lruBytes = g_lruBytes >= it->second->body->size() ? g_lruBytes - it->second->body->size() : 0;
        g_lru.erase(it->second);
        g_lruIndex.erase(it);
        return nullptr;
    }
    g_lru.splice(g_lru.begin(), g_lru, it->second);
    return it->second->body;
}

fs::path cacheRoot() {
    fs::path dir;
    {
        std::lock_guard lock(g_configMutex);
        dir = g_cacheDirOverride;
    }
    if (dir.empty()) dir = core::AppPaths::get().ytmusicCache.parent_path() / L"mb";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

fs::path cacheFile(const std::string& key) { return cacheRoot() / std::format("{:016x}.json", fnv1a(key)); }

struct DiskEntry {
    std::string body;
    SysClock::time_point storedAt;
};

std::optional<DiskEntry> diskGet(const std::string& key) {
    const fs::path p = cacheFile(key);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return std::nullopt;
    const auto sz = fs::file_size(p, ec);
    if (ec || sz == 0 || sz > kDiskMaxFileBytes) return std::nullopt;
    const auto ftime = fs::last_write_time(p, ec);
    if (ec) return std::nullopt;
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::string line;
    if (!std::getline(in, line) || line != key) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    DiskEntry e;
    e.body = std::move(ss).str();
    e.storedAt = std::chrono::clock_cast<SysClock>(ftime);
    return e;
}

void pruneDiskCache(const fs::path& dir) {
    static std::mutex pruneMu;
    static SteadyClock::time_point lastPrune{};
    static std::atomic<uint32_t> writeCount{0};
    const uint32_t wc = writeCount.fetch_add(1, std::memory_order_relaxed) + 1;
    std::unique_lock lock(pruneMu, std::try_to_lock);
    if (!lock.owns_lock()) return;
    const auto now = SteadyClock::now();
    if (lastPrune.time_since_epoch().count() != 0 && (now - lastPrune) < 30s && wc < 32) return;
    writeCount.store(0, std::memory_order_relaxed);
    lastPrune = now;

    struct DiskItem {
        fs::file_time_type mtime{};
        uint64_t size = 0;
        fs::path path;
    };
    std::error_code dirEc;
    std::vector<DiskItem> cachedFiles;
    uint64_t totalBytes = 0;
    for (const auto& entry : fs::directory_iterator(dir, dirEc)) {
        std::error_code itemEc;
        if (!entry.is_regular_file(itemEc) || itemEc || entry.path().extension() != L".json") continue;
        const uint64_t sz = entry.file_size(itemEc);
        if (itemEc) continue;
        const auto mtime = entry.last_write_time(itemEc);
        if (itemEc) continue;
        totalBytes += sz;
        cachedFiles.push_back({mtime, sz, entry.path()});
    }
    if (cachedFiles.size() <= kDiskMaxEntries && totalBytes <= kDiskMaxBytes) return;
    std::sort(cachedFiles.begin(), cachedFiles.end(),
              [](const auto& a, const auto& b) { return a.mtime < b.mtime; });
    std::size_t remaining = cachedFiles.size();
    for (const auto& item : cachedFiles) {
        if (remaining <= kDiskMaxEntries && totalBytes <= kDiskMaxBytes) break;
        std::error_code rmEc;
        if (fs::remove(item.path, rmEc) && !rmEc) {
            --remaining;
            totalBytes = totalBytes >= item.size ? totalBytes - item.size : 0;
        }
    }
}

void diskPut(const std::string& key, const std::string& body) {
    if (body.size() > kDiskMaxFileBytes) return;
    static std::atomic<uint64_t> counter{0};
    const fs::path finalPath = cacheFile(key);
    fs::path tmp = finalPath;
    tmp += std::format(".{:x}.{}.tmp", std::hash<std::thread::id>{}(std::this_thread::get_id()), counter.fetch_add(1));
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << key << '\n' << body;
        out.flush();
        if (!out) {
            out.close();
            std::error_code ec;
            fs::remove(tmp, ec);
            return;
        }
    }
    std::error_code ec;
    fs::rename(tmp, finalPath, ec);
    if (ec) {
        core::Log::warn("mb", "cache write failed: " + ec.message());
        fs::remove(tmp, ec);
        return;
    }
    pruneDiskCache(finalPath.parent_path());
}

std::string requestKey(const Request& r) {
    std::string k = r.method + " " + r.url;
    if (!r.body.empty()) k += " " + std::format("{:016x}", fnv1a(r.body));
    return k;
}

std::optional<nlohmann::json> parseBody(const std::string& body) {
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded()) return std::nullopt;
    return j;
}

bool isRetryableStatus(int s) { return s == 503 || s == 502 || s == 504 || s == 429 || s == 500; }

core::HttpResponse sendWithPolicy(const Request& r, const CT& ct) {
    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("User-Agent", kUserAgent);
    headers.emplace_back("Accept", "application/json");
    if (!r.body.empty()) headers.emplace_back("Content-Type", "application/json");
    if (r.service == Service::ListenBrainz && !r.token.empty()) {
        headers.emplace_back("Authorization", "Token " + r.token);
    } else if (r.service == Service::ListenBrainz && r.sendToken) {
        std::lock_guard lock(g_lbMutex);
        if (!g_lbToken.empty()) headers.emplace_back("Authorization", "Token " + g_lbToken);
    }

    constexpr int kMaxRetries = 3;
    core::HttpResponse resp;
    for (int attempt = 0;; ++attempt) {
        switch (r.service) {
        case Service::MusicBrainz: mbAcquireSlot(ct); break;
        case Service::ListenBrainz: lbWait(ct); break;
        case Service::Wikidata: ct.throwIfCancellationRequested(); break;
        }
        ++g_netRequests;
        if (auto tr = currentTransport()) {
            resp = tr(r.method, r.url, headers, r.body);
        } else {
            resp = core::HttpClient::get().request(r.method, r.url, headers, r.body);
        }
        if (r.service == Service::ListenBrainz) lbObserve(resp);
        if (!isRetryableStatus(resp.status) || attempt >= kMaxRetries) return resp;

        int baseMs = 1000;
        {
            std::lock_guard lock(g_configMutex);
            baseMs = std::max(0, g_backoffBaseMs);
        }
        const int64_t baseMs64 = static_cast<int64_t>(baseMs);
        const int64_t mult = int64_t{1} << std::min(attempt, 10);
        const int64_t maxBackoffMs = 60'000;
        int64_t backoffMs = (baseMs64 > 0 && mult > maxBackoffMs / baseMs64) ? maxBackoffMs : (baseMs64 * mult);
        if (backoffMs > 0) {
            const int64_t jitterSpan = std::min<int64_t>(250, backoffMs / 4);
            if (jitterSpan > 0) {
                const int64_t tick = static_cast<int64_t>(SteadyClock::now().time_since_epoch().count() & 0x7fffffff);
                backoffMs = std::min<int64_t>(maxBackoffMs, backoffMs + (tick % (jitterSpan + 1)));
            }
        }
        const auto backoff = std::chrono::milliseconds(backoffMs);
        core::Log::warn("mb", "HTTP " + std::to_string(resp.status) + " for " + r.url + " (attempt " +
                                  std::to_string(attempt + 1) + "), backing off");
        if (r.service == Service::MusicBrainz) {
            mbPushBack(backoff);
        } else if (r.service == Service::ListenBrainz && resp.status == 429) {
            continue;
        } else {
            sleepUntil(SteadyClock::now() + backoff, ct);
        }
    }
}

} // namespace

uint64_t fnv1a(std::string_view s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

void setTransport(Transport transport) {
    std::lock_guard lock(g_configMutex);
    g_transport = std::move(transport);
}

void setCacheDir(const std::filesystem::path& dir) {
    std::lock_guard lock(g_configMutex);
    g_cacheDirOverride = dir;
}

void setTimingForTests(int mbSlotMs, int backoffBaseMs) {
    std::lock_guard lock(g_configMutex);
    g_mbSlotMs = mbSlotMs;
    g_backoffBaseMs = backoffBaseMs;
}

void resetForTests() {
    clearMemoryCache();
    g_netRequests = 0;
    g_memHits = 0;
    g_diskHits = 0;
    {
        std::lock_guard lock(g_mbMutex);
        g_mbNext = {};
    }
    {
        std::lock_guard lock(g_lbMutex);
        g_lbNotBefore = {};
        g_lbToken.clear();
    }
    {
        std::lock_guard lock(g_configMutex);
        g_mbSlotMs = 1000;
        g_backoffBaseMs = 1000;
        g_transport = {};
        g_cacheDirOverride.clear();
    }
}

std::optional<nlohmann::json> fetch(const Request& r, const CT& ct) {
    ct.throwIfCancellationRequested();
    const std::string key = requestKey(r);

    if (auto body = lruGet(key, r.ttl)) {
        if (auto j = parseBody(*body)) {
            ++g_memHits;
            return j;
        }
    }

    std::optional<DiskEntry> stale;
    if (auto disk = diskGet(key)) {
        if (SysClock::now() - disk->storedAt <= r.ttl) {
            if (auto j = parseBody(disk->body)) {
                ++g_diskHits;
                lruPut(key, std::make_shared<const std::string>(std::move(disk->body)), disk->storedAt);
                return j;
            }
        } else {
            stale = std::move(disk);
        }
    }
    if (r.cacheOnly) return std::nullopt;

    auto useStale = [&]() -> std::optional<nlohmann::json> {
        if (!stale) return std::nullopt;
        core::Log::warn("mb", "serving stale cache for " + r.url);
        return parseBody(stale->body);
    };

    core::HttpResponse resp;
    try {
        resp = sendWithPolicy(r, ct);
    } catch (const YoutubeExplode::Exceptions::OperationCanceledException&) {
        throw;
    } catch (const std::exception&) {
        if (ct.isCancellationRequested()) throw;
        if (auto j = useStale()) return j;
        throw;
    }

    if (resp.status == 0) {
        const bool ssrfBlocked = resp.error.find("PublicHostGuard") != std::string::npos;
        if (!ssrfBlocked)
            if (auto j = useStale()) return j;
        throw ApiError(0, resp.error.empty() ? ("transport error for " + r.url) : resp.error);
    }

    if (!resp.ok()) {
        if (resp.status >= 500 || resp.status == 429)
            if (auto j = useStale()) return j;
        std::string msg = std::format("HTTP {} from {}", resp.status, r.url);
        if (auto j = parseBody(resp.body); j && j->is_object()) {
            if (auto it = j->find("error"); it != j->end() && it->is_string()) msg += ": " + it->get<std::string>();
        }
        throw ApiError(resp.status, msg);
    }

    auto j = parseBody(resp.body);
    if (!j) {
        if (auto s = useStale()) return s;
        throw ApiError(resp.status, "invalid JSON from " + r.url);
    }
    if (!r.store) return j;
    diskPut(key, resp.body);
    lruPut(key, std::make_shared<const std::string>(std::move(resp.body)), SysClock::now());
    return j;
}

std::optional<std::string> cacheGet(const std::string& key, std::chrono::seconds ttl) {
    if (auto body = lruGet(key, ttl)) return *body;
    if (auto disk = diskGet(key); disk && SysClock::now() - disk->storedAt <= ttl) {
        lruPut(key, std::make_shared<const std::string>(disk->body), disk->storedAt);
        return std::move(disk->body);
    }
    return std::nullopt;
}

void cachePut(const std::string& key, const std::string& value) {
    diskPut(key, value);
    lruPut(key, std::make_shared<const std::string>(value), SysClock::now());
}

void setListenBrainzToken(std::string token) {
    std::lock_guard lock(g_lbMutex);
    g_lbToken = std::move(token);
}

bool hasListenBrainzToken() {
    std::lock_guard lock(g_lbMutex);
    return !g_lbToken.empty();
}

Stats stats() { return {g_netRequests.load(), g_memHits.load(), g_diskHits.load()}; }

void clearMemoryCache() {
    std::lock_guard lock(g_lruMutex);
    g_lru.clear();
    g_lruIndex.clear();
    g_lruBytes = 0;
}

} // namespace ot::mb::net
