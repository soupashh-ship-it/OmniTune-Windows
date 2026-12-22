#include "musicbrainz/ArtistGenresStore.h"

#include "core/AppPaths.h"
#include "core/Settings.h"
#include "core/Util.h"
#include "musicbrainz/MusicBrainz.h"

#include <YoutubeExplode/Exceptions.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace ot::mb {

namespace {

std::string trimAscii(std::string_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

const nlohmann::json* findCaseInsensitive(const nlohmann::json& obj, std::string_view lowerKey) {
    if (!obj.is_object()) return nullptr;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        std::string k = it.key();
        for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (k == lowerKey) return &it.value();
    }
    return nullptr;
}

} // namespace

ArtistGenresStore::ArtistGenresStore(std::filesystem::path file) : _pathOverride(std::move(file)) {}

ArtistGenresStore& ArtistGenresStore::instance() {
    static ArtistGenresStore store;
    return store;
}

std::filesystem::path ArtistGenresStore::resolvedPath() const {
    if (!_pathOverride.empty()) return _pathOverride;
    return core::AppPaths::get().artistGenres;
}

std::string ArtistGenresStore::normalizeKey(std::string_view artistName) {
    return core::foldForSearch(trimAscii(artistName));
}

void ArtistGenresStore::setPath(std::filesystem::path file) {
    std::lock_guard lock(_mutex);
    _pathOverride = std::move(file);
    _loaded = false;
    _entries.clear();
}

void ArtistGenresStore::ensureLoaded() {
    std::lock_guard lock(_mutex);
    if (_loaded) return;
    _entries.clear();
    _loaded = true;

    const auto text = core::readFileUtf8(resolvedPath());
    if (!text) return;
    const auto parsed = nlohmann::json::parse(*text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return;

    for (auto it = parsed.begin(); it != parsed.end(); ++it) {
        if (!it.value().is_object()) continue;
        const std::string norm = normalizeKey(it.key());
        if (norm.empty()) continue;

        ArtistGenreCacheEntry entry;
        entry.displayName = trimAscii(it.key());
        if (const auto* g = findCaseInsensitive(it.value(), "genres"); g && g->is_array()) {
            for (const auto& item : *g) {
                if (item.is_string()) {
                    const std::string val = item.get<std::string>();
                    if (!val.empty()) entry.genres.push_back(val);
                }
            }
        }
        if (const auto* ts = findCaseInsensitive(it.value(), "fetchedunix"); ts && ts->is_number_integer()) {
            entry.fetchedUnix = ts->get<int64_t>();
        }
        if (const auto* mb = findCaseInsensitive(it.value(), "mbid"); mb && mb->is_string()) {
            entry.mbid = mb->get<std::string>();
        }
        _entries[norm] = std::move(entry);
    }
}

std::vector<std::string> ArtistGenresStore::getCached(std::string_view artistName) {
    ensureLoaded();
    std::lock_guard lock(_mutex);
    const std::string key = normalizeKey(artistName);
    if (key.empty()) return {};
    const auto it = _entries.find(key);
    return it == _entries.end() ? std::vector<std::string>{} : it->second.genres;
}

std::unordered_map<std::string, std::vector<std::string>> ArtistGenresStore::getSnapshot() {
    ensureLoaded();
    std::lock_guard lock(_mutex);
    std::unordered_map<std::string, std::vector<std::string>> out;
    for (const auto& [k, v] : _entries) {
        if (!v.genres.empty()) out[v.displayName.empty() ? k : v.displayName] = v.genres;
    }
    return out;
}

bool ArtistGenresStore::needsRefresh(std::string_view artistName, int64_t nowUnix) {
    ensureLoaded();
    std::lock_guard lock(_mutex);
    const std::string key = normalizeKey(artistName);
    if (key.empty()) return false;
    const auto it = _entries.find(key);
    if (it == _entries.end()) return true;
    const int64_t now = nowUnix >= 0 ? nowUnix : core::nowUnixSeconds();
    const int64_t age = now - it->second.fetchedUnix;
    return it->second.genres.empty() ? (age > 30LL * 86400LL) : (age > 180LL * 86400LL);
}

void ArtistGenresStore::set(std::string_view artistName, std::vector<std::string> genres, std::string mbid,
                            int64_t fetchedUnix) {
    ensureLoaded();
    std::lock_guard lock(_mutex);
    const std::string display = trimAscii(artistName);
    const std::string key = normalizeKey(display);
    if (key.empty()) return;

    ArtistGenreCacheEntry entry;
    entry.displayName = display;
    entry.genres = std::move(genres);
    entry.fetchedUnix = fetchedUnix >= 0 ? fetchedUnix : core::nowUnixSeconds();
    entry.mbid = std::move(mbid);
    _entries[key] = std::move(entry);
    saveLocked();
}

void ArtistGenresStore::clear() {
    std::lock_guard lock(_mutex);
    _entries.clear();
    _loaded = true;
    std::error_code ec;
    std::filesystem::remove(resolvedPath(), ec);
}

void ArtistGenresStore::saveLocked() const {
    nlohmann::json doc = nlohmann::json::object();
    for (const auto& [norm, entry] : _entries) {
        const std::string key = entry.displayName.empty() ? norm : entry.displayName;
        doc[key] = {
            {"genres", entry.genres},
            {"fetchedUnix", entry.fetchedUnix},
            {"mbid", entry.mbid},
        };
    }
    core::writeFileUtf8(resolvedPath(), doc.dump(2), /*withBom=*/true);
}

std::vector<std::string> lookupArtistGenres(std::string_view artistName, std::string_view mbid,
                                            bool bypassSettingCheck, const YoutubeExplode::CancellationToken& ct) {
    const std::string clean = trimAscii(artistName);
    if (clean.empty()) return {};
    if (!bypassSettingCheck && !core::Settings::get().flag("genreLookup")) return {};

    auto& store = ArtistGenresStore::instance();
    if (const auto cached = store.getCached(clean); !cached.empty() && !store.needsRefresh(clean)) {
        return cached;
    }

    auto res = artistGenres(std::string(mbid), clean, ct);
    bool lookupFailed = false;
    if (res.genres.empty() && !res.mbid.empty()) {
        try {
            auto a = artist(res.mbid, ct);
            for (const auto& tag : a.tags) {
                if (res.genres.size() >= 6) break;
                res.genres.push_back(tag);
            }
        } catch (const YoutubeExplode::Exceptions::OperationCanceledException&) {
            throw;
        } catch (...) {
            lookupFailed = true;
        }
    }
    if (res.genres.size() > 6) res.genres.resize(6);
    if (!lookupFailed && (!res.genres.empty() || (!res.mbid.empty() && store.getCached(clean).empty()))) {
        store.set(clean, res.genres, res.mbid);
    }
    return res.genres;
}

} // namespace ot::mb
