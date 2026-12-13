// Self-healing Pathfinder GraphQL persisted-query hash registry matching v0.2.1 SpotifyHashRegistry + ShadeTube.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::spotify {

struct PersistedOp {
    std::string name;
    std::string kind;   // "query" | "mutation"
    std::string hash;   // 64 lowercase hex characters
};

struct ChunkRef {
    std::string name;
    std::string url;
};

enum class QueryFailure {
    Other,
    HashRejected,    // HTTP 412 or GraphQL PersistedQueryNotFound / invalid query hash
    VariableError,   // HTTP 400 naming a missing/mistyped variable
};

// Pure discovery and classification helpers (exposed for deterministic offline unit testing).
std::vector<PersistedOp> extractPersistedOps(std::string_view js);
std::vector<std::string> findBundleUrls(std::string_view html);
std::vector<ChunkRef> findChunkUrls(std::string_view bundleJs, std::string_view baseUrl);
QueryFailure classifyQueryFailure(int status, std::string_view body, std::string* variable = nullptr);
int parseRetryAfter(std::string_view value);

struct HashTextResponse {
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};
using TextFetcher = std::function<HashTextResponse(const std::string& url)>;

struct HashDiscovery {
    std::string bundle;
    std::map<std::string, PersistedOp> ops;
    int chunksScanned = 0;
    bool complete = false;
    std::vector<std::string> fromChunks;
    std::vector<std::string> fromRegistry;
    std::string error;
};

HashDiscovery discoverHashes(const std::vector<std::string>& wanted, const TextFetcher& fetcher = {},
                             int maxChunks = 40, const std::function<bool()>& shouldStop = {});

// Thread-safe Pathfinder persisted-query hash store loaded from AppPaths::spotifyHashes.
class HashRegistry {
public:
    static HashRegistry& instance();

    static const std::vector<std::pair<const char*, const char*>>& builtins();
    static std::string builtin(std::string_view op);

    std::string getHash(std::string_view op);
    std::map<std::string, std::string, std::less<>> snapshot();

    // Heals a rejected hash by scanning Spotify's web-player bundles/chunks and the community fallback registry.
    std::string heal(const std::string& op, const std::string& rejectedHash, const TextFetcher& fetcher = {},
                     const std::function<bool()>& shouldStop = {});

    void setStorePath(std::filesystem::path path);
    void setOverride(const std::string& op, const std::string& hash);
    std::string bundle();

    static constexpr std::chrono::minutes kRefreshInterval{10};

private:
    HashRegistry() = default;
    void ensureLoadedLocked();
    void saveLocked();
    std::string lookupLocked(std::string_view op) const;
    void adoptLocked(const std::string& op, const std::string& hash, std::string_view source);

    std::mutex _mutex;
    std::mutex _healMutex;
    bool _loaded = false;
    std::filesystem::path _path;
    std::map<std::string, std::string, std::less<>> _adopted;
    std::map<std::string, std::string, std::less<>> _replaced;
    std::map<std::string, std::string, std::less<>> _discovered;
    std::set<std::string, std::less<>> _searched;
    std::set<std::string, std::less<>> _transient;
    std::string _bundle;
    int64_t _fetchedAt = 0;
    std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> _lastAttempt;
};

} // namespace ot::spotify
