#include "core/WorldMap.h"
#include "core/JsonSafe.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <unordered_map>

#include <windows.h>

namespace ot::core {
namespace {

using Json = nlohmann::json;

constexpr double kPi = 3.14159265358979323846;
// Equal Earth projection polynomial constants (Savric et al. 2018)
constexpr double kA1 = 1.340264;
constexpr double kA2 = -0.081106;
constexpr double kA3 = 0.000893;
constexpr double kA4 = 0.003796;
constexpr double kM = 0.86602540378443864676; // sqrt(3)/2

int64_t nowUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

EqualEarthPoint projectEqualEarth(double latDeg, double lonDeg) {
    const double lat = (std::clamp)(latDeg, -90.0, 90.0) * (kPi / 180.0);
    const double lon = (std::clamp)(lonDeg, -180.0, 180.0) * (kPi / 180.0);
    const double sinTheta = (std::clamp)(kM * std::sin(lat), -1.0, 1.0);
    const double theta = std::asin(sinTheta);
    const double t2 = theta * theta;
    const double t6 = t2 * t2 * t2;
    (void)t6;

    const double denom = 3.0 * (kA1 + 3.0 * kA2 * t2 + t6 * (7.0 * kA3 + 9.0 * kA4 * t2));
    const double x = (2.0 * std::sqrt(3.0) * lon * std::cos(theta)) / denom;
    const double y = theta * (kA1 + kA2 * t2 + t6 * (kA3 + kA4 * t2));
    return {static_cast<float>(x), static_cast<float>(y)};
}

std::string normalizeMapCountryCode(std::string_view rawCode) {
    std::string c;
    for (unsigned char ch : rawCode) {
        if (std::isalpha(ch)) c.push_back(static_cast<char>(std::toupper(ch)));
    }
    if (c.size() != 2) return {};
    if (c == "XG" || c == "DD") return "DE";
    if (c == "XW" || c == "XE" || c == "XU") return {};
    return c;
}

const std::vector<CountryGeoInfo>& knownWorldMapCountries() {
    static const std::vector<CountryGeoInfo> kCountries = {
        {"US", "United States", 39.8f, -98.6f, 1.35f},
        {"CA", "Canada", 56.1f, -106.3f, 1.3f},
        {"MX", "Mexico", 23.6f, -102.5f, 1.0f},
        {"BR", "Brazil", -14.2f, -51.9f, 1.3f},
        {"AR", "Argentina", -38.4f, -63.6f, 1.0f},
        {"CO", "Colombia", 4.6f, -74.3f, 0.9f},
        {"CL", "Chile", -35.7f, -71.5f, 0.85f},
        {"GB", "United Kingdom", 55.4f, -3.4f, 0.95f},
        {"IE", "Ireland", 53.1f, -7.7f, 0.75f},
        {"FR", "France", 46.2f, 2.2f, 0.95f},
        {"DE", "Germany", 51.2f, 10.5f, 0.95f},
        {"ES", "Spain", 40.5f, -3.7f, 0.9f},
        {"IT", "Italy", 41.9f, 12.6f, 0.9f},
        {"PT", "Portugal", 39.4f, -8.2f, 0.75f},
        {"NL", "Netherlands", 52.1f, 5.3f, 0.75f},
        {"BE", "Belgium", 50.5f, 4.5f, 0.75f},
        {"SE", "Sweden", 60.1f, 18.6f, 0.95f},
        {"NO", "Norway", 60.5f, 8.5f, 0.9f},
        {"FI", "Finland", 61.9f, 25.7f, 0.9f},
        {"DK", "Denmark", 56.3f, 9.5f, 0.75f},
        {"PL", "Poland", 51.9f, 19.1f, 0.9f},
        {"CH", "Switzerland", 46.8f, 8.2f, 0.75f},
        {"AT", "Austria", 47.5f, 14.6f, 0.75f},
        {"TR", "Turkey", 39.0f, 35.2f, 0.95f},
        {"RU", "Russia", 61.5f, 105.3f, 1.4f},
        {"UA", "Ukraine", 48.4f, 31.2f, 0.9f},
        {"IN", "India", 20.6f, 78.9f, 1.3f},
        {"PK", "Pakistan", 30.4f, 69.3f, 0.9f},
        {"JP", "Japan", 36.2f, 138.3f, 1.0f},
        {"KR", "South Korea", 35.9f, 127.8f, 0.9f},
        {"CN", "China", 35.9f, 104.2f, 1.35f},
        {"TW", "Taiwan", 23.7f, 121.0f, 0.75f},
        {"ID", "Indonesia", -0.8f, 113.9f, 1.05f},
        {"PH", "Philippines", 12.9f, 121.8f, 0.85f},
        {"TH", "Thailand", 15.9f, 101.0f, 0.85f},
        {"VN", "Vietnam", 14.1f, 108.3f, 0.85f},
        {"AU", "Australia", -25.3f, 133.8f, 1.3f},
        {"NZ", "New Zealand", -40.9f, 174.9f, 0.85f},
        {"ZA", "South Africa", -30.6f, 22.9f, 1.0f},
        {"NG", "Nigeria", 9.1f, 8.7f, 0.95f},
        {"EG", "Egypt", 26.8f, 30.8f, 0.9f},
        {"MA", "Morocco", 31.8f, -7.1f, 0.85f},
        {"JM", "Jamaica", 18.1f, -77.3f, 0.75f},
        {"PR", "Puerto Rico", 18.2f, -66.6f, 0.75f},
        {"IS", "Iceland", 64.9f, -19.0f, 0.8f},
        {"GR", "Greece", 39.1f, 21.8f, 0.8f},
        {"IL", "Israel", 31.0f, 34.9f, 0.75f},
    };
    return kCountries;
}

const CountryGeoInfo* findWorldMapCountry(std::string_view code) {
    const std::string norm = normalizeMapCountryCode(code);
    if (norm.empty()) return nullptr;
    for (const auto& c : knownWorldMapCountries()) {
        if (norm == c.code) return &c;
    }
    return nullptr;
}

ArtistCountryStore::ArtistCountryStore(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void ArtistCountryStore::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _entries.clear();
}

std::string ArtistCountryStore::normalizeArtistKey(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    bool prevSpace = true;
    for (unsigned char c : name) {
        if (std::isspace(c)) {
            if (!prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(std::tolower(c)));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

void ArtistCountryStore::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty() || !std::filesystem::exists(_path)) return;
    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 8 * 1024 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("artists") || !root["artists"].is_object()) return;

    for (auto it = root["artists"].begin(); it != root["artists"].end(); ++it) {
        if (!it.value().is_object()) continue;
        ArtistCountryEntry e;
        e.countryCode = normalizeMapCountryCode(jsonStr(it.value(), "code"));
        e.updatedAtUnix = jsonInt64(it.value(), "updatedAt", 0);
        _entries[it.key()] = std::move(e);
        if (_entries.size() >= kMaxEntries) break;
    }
}

std::optional<std::string> ArtistCountryStore::lookup(std::string_view artistName, int64_t nowUnix) {
    const std::string key = normalizeArtistKey(artistName);
    if (key.empty()) return std::nullopt;
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    auto it = _entries.find(key);
    if (it == _entries.end()) return std::nullopt;
    const int64_t now = nowUnix > 0 ? nowUnix : nowUnixSeconds();
    const int64_t ttl = it->second.countryCode.empty() ? kUnknownTtlSec : kFoundTtlSec;
    if (it->second.updatedAtUnix > 0 && (now - it->second.updatedAtUnix) > ttl) {
        return std::nullopt;
    }
    return it->second.countryCode;
}

void ArtistCountryStore::put(std::string_view artistName, std::string_view countryCode, int64_t nowUnix) {
    const std::string key = normalizeArtistKey(artistName);
    if (key.empty()) return;
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    if (_entries.size() >= kMaxEntries && _entries.find(key) == _entries.end()) {
        _entries.erase(_entries.begin());
    }
    ArtistCountryEntry e;
    e.countryCode = normalizeMapCountryCode(countryCode);
    e.updatedAtUnix = nowUnix > 0 ? nowUnix : nowUnixSeconds();
    _entries[key] = std::move(e);
}

bool ArtistCountryStore::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_path.empty()) return false;
    ensureLoadedLocked();

    Json artists = Json::object();
    for (const auto& [k, v] : _entries) {
        artists[k] = {{"code", v.countryCode}, {"updatedAt", v.updatedAtUnix}};
    }
    Json root = {{"version", 1}, {"artists", std::move(artists)}};
    std::error_code ec;
    if (_path.has_parent_path()) std::filesystem::create_directories(_path.parent_path(), ec);
    const std::filesystem::path tmp = _path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        const std::string s = root.dump();
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!out.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), _path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::size_t ArtistCountryStore::size() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _entries.size();
}

std::vector<CountryListeningStat> aggregateListeningByCountry(
    std::span<const HistoryEntry> history,
    ArtistCountryStore& countryStore,
    int64_t nowUnix) {
    struct Bucket {
        int playCount = 0;
        int64_t listenMs = 0;
        std::unordered_map<std::string, int> artistPlays;
    };
    std::unordered_map<std::string, Bucket> byCode;
    for (const auto& h : history) {
        if (h.artistName.empty()) continue;
        auto codeOpt = countryStore.lookup(h.artistName, nowUnix);
        if (!codeOpt || codeOpt->empty()) continue;
        auto& b = byCode[*codeOpt];
        ++b.playCount;
        b.listenMs += (h.durationMs > 0 ? h.durationMs : 180'000);
        ++b.artistPlays[h.artistName];
    }

    std::vector<CountryListeningStat> out;
    out.reserve(byCode.size());
    for (auto& [code, b] : byCode) {
        CountryListeningStat stat;
        stat.code = code;
        stat.playCount = b.playCount;
        stat.listenMs = b.listenMs;
        if (const auto* geo = findWorldMapCountry(code)) {
            stat.name = geo->name;
            stat.latDeg = geo->latDeg;
            stat.lonDeg = geo->lonDeg;
        } else {
            stat.name = code;
        }
        std::vector<std::pair<std::string, int>> ranked(b.artistPlays.begin(), b.artistPlays.end());
        std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
            return a.second != b.second ? a.second > b.second : a.first < b.first;
        });
        for (std::size_t i = 0; i < ranked.size() && i < 5; ++i) {
            stat.topArtists.push_back(ranked[i].first);
        }
        out.push_back(std::move(stat));
    }

    std::sort(out.begin(), out.end(), [](const CountryListeningStat& a, const CountryListeningStat& b) {
        return a.playCount != b.playCount ? a.playCount > b.playCount : a.code < b.code;
    });
    return out;
}

std::string parseMusicBrainzArtistCountry(std::string_view jsonBody) {
    if (jsonBody.empty() || jsonBody.size() > 2 * 1024 * 1024) return {};
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return {};
    if (!root.contains("artists") || !root["artists"].is_array() || root["artists"].empty()) return {};
    const auto& first = root["artists"][0];
    if (!first.is_object()) return {};
    std::string code = normalizeMapCountryCode(jsonStr(first, "country"));
    if (!code.empty()) return code;
    if (first.contains("area") && first["area"].is_object() &&
        first["area"].contains("iso-3166-1-codes") && first["area"]["iso-3166-1-codes"].is_array() &&
        !first["area"]["iso-3166-1-codes"].empty() && first["area"]["iso-3166-1-codes"][0].is_string()) {
        return normalizeMapCountryCode(first["area"]["iso-3166-1-codes"][0].get<std::string>());
    }
    return {};
}

} // namespace ot::core
