#pragma once
// Artist Geography / Listening World Map (D7-30):
// Equal Earth projection, ISO-3166-1 alpha-2 normalization (mapCode), MusicBrainz artist->country
// atomic disk cache (artist-countries.json, TTL 365d found / 60d unknown, max 20,000),
// per-country listening aggregation, and compact embedded continent/country markers for native D2D rendering.

#include "core/HistoryStore.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ot::core {

struct EqualEarthPoint {
    float x = 0.0f; // [-2.71, 2.71]
    float y = 0.0f; // [-1.32, 1.32]
};

// Equal Earth forward projection from (latDeg, lonDeg) to projected plane coordinates.
EqualEarthPoint projectEqualEarth(double latDeg, double lonDeg);

// Normalizes ISO alpha-2 country codes (XG/DD -> DE, drops XW/XE/XU, uppercases).
std::string normalizeMapCountryCode(std::string_view rawCode);

struct CountryGeoInfo {
    const char* code = "";
    const char* name = "";
    float latDeg = 0.0f;
    float lonDeg = 0.0f;
    float radiusScale = 1.0f;
};

const std::vector<CountryGeoInfo>& knownWorldMapCountries();
const CountryGeoInfo* findWorldMapCountry(std::string_view code);

struct CountryListeningStat {
    std::string code;
    std::string name;
    int playCount = 0;
    int64_t listenMs = 0;
    std::vector<std::string> topArtists;
    float latDeg = 0.0f;
    float lonDeg = 0.0f;
};

struct ArtistCountryEntry {
    std::string countryCode; // empty means unknown/negative cache
    int64_t updatedAtUnix = 0;
};

// Lazy-loaded atomic artist->country cache (artist-countries.json).
class ArtistCountryStore {
public:
    static constexpr std::size_t kMaxEntries = 20'000;
    static constexpr int64_t kFoundTtlSec = 365LL * 24 * 3600;
    static constexpr int64_t kUnknownTtlSec = 60LL * 24 * 3600;

    explicit ArtistCountryStore(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    std::optional<std::string> lookup(std::string_view artistName, int64_t nowUnix = 0);
    void put(std::string_view artistName, std::string_view countryCode, int64_t nowUnix = 0);
    bool save();
    std::size_t size();

private:
    void ensureLoadedLocked();
    static std::string normalizeArtistKey(std::string_view name);

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    std::unordered_map<std::string, ArtistCountryEntry> _entries;
};

// Aggregates listening history entries by artist country code, sorted by playCount desc.
std::vector<CountryListeningStat> aggregateListeningByCountry(
    std::span<const HistoryEntry> history,
    ArtistCountryStore& countryStore,
    int64_t nowUnix = 0);

// Parses MusicBrainz /ws/2/artist/?fmt=json response and returns normalized country code.
std::string parseMusicBrainzArtistCountry(std::string_view jsonBody);

} // namespace ot::core
