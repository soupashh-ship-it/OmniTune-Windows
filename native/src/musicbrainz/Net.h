#pragma once
// Internal transport for MusicBrainz, Cover Art Archive, ListenBrainz, and Wikidata/Wikipedia:
// polite rate limiting per service, retries with cancellation, SSRF/proxy-safe WinHTTP via HttpClient,
// two-level LRU + disk response cache, and injectable mock transport for offline unit tests.

#include "core/Http.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::mb::net {

enum class Service { MusicBrainz, ListenBrainz, Wikidata };

namespace ttl {
inline constexpr std::chrono::seconds lookup{7 * 24 * 3600};
inline constexpr std::chrono::seconds search{24 * 3600};
inline constexpr std::chrono::seconds listenBrainz{12 * 3600};
inline constexpr std::chrono::seconds wikidata{30 * 24 * 3600};
} // namespace ttl

struct Request {
    Service service = Service::MusicBrainz;
    std::string url;
    std::string method = "GET";
    std::string body;
    std::chrono::seconds ttl = ttl::lookup;
    bool cacheOnly = false;
    bool sendToken = false;
    std::string token;
    bool store = true;
};

using Transport = std::function<ot::core::HttpResponse(
    std::string_view method, std::string_view url,
    const std::vector<std::pair<std::string, std::string>>& headers, std::string_view body)>;

void setTransport(Transport transport);
void setCacheDir(const std::filesystem::path& dir);
void setTimingForTests(int mbSlotMs, int backoffBaseMs);
void resetForTests();

std::optional<nlohmann::json> fetch(const Request& request, const YoutubeExplode::CancellationToken& ct);

std::optional<std::string> cacheGet(const std::string& key, std::chrono::seconds ttl);
void cachePut(const std::string& key, const std::string& value);

void setListenBrainzToken(std::string token);
bool hasListenBrainzToken();

uint64_t fnv1a(std::string_view s);

struct Stats {
    int networkRequests = 0;
    int memoryHits = 0;
    int diskHits = 0;
};
Stats stats();
void clearMemoryCache();

} // namespace ot::mb::net
