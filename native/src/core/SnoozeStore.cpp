#include "core/SnoozeStore.h"

#include "core/AppPaths.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace ot::core {

namespace {

const nlohmann::json* findCI(const nlohmann::json& obj, std::string_view lowerKey) {
    if (!obj.is_object()) return nullptr;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        std::string k = it.key();
        for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (k == lowerKey) return &it.value();
    }
    return nullptr;
}

std::string strCI(const nlohmann::json& obj, std::string_view lowerKey) {
    if (const auto* v = findCI(obj, lowerKey); v && v->is_string()) return v->get<std::string>();
    return {};
}

int64_t numCI(const nlohmann::json& obj, std::string_view lowerKey) {
    if (const auto* v = findCI(obj, lowerKey); v && v->is_number_integer()) return v->get<int64_t>();
    return 0;
}

} // namespace

bool SnoozeStore::loadForAccount(std::string_view accountId) {
    const auto& paths = AppPaths::get();
    if (accountId.empty()) {
        return loadFromFiles(paths.snooze, paths.base / L"snoozed.json");
    }
    const std::wstring safeId = AppPaths::sanitizeAccountId(toWide(accountId));
    const fs::path accDir = paths.accounts / safeId;
    const fs::path accMap = accDir / L"snooze.json";
    std::error_code ec;
    const fs::path activeMap = fs::exists(accMap, ec) ? accMap : paths.snooze;
    return loadFromFiles(activeMap, accDir / L"snoozed.json");
}

bool SnoozeStore::loadFromFiles(const fs::path& mapFile, const fs::path& entriesFile) {
    _mapPath = mapFile;
    _entriesPath = entriesFile;
    _untilMap.clear();
    _entries.clear();

    const int64_t now = nowUnixSeconds();
    if (const auto mapText = readFileUtf8(mapFile)) {
        const auto doc = nlohmann::json::parse(*mapText, nullptr, false);
        if (doc.is_object()) {
            for (auto it = doc.begin(); it != doc.end(); ++it) {
                if (it.value().is_number_integer()) {
                    const int64_t until = it.value().get<int64_t>();
                    if (until > now && !it.key().empty()) _untilMap[it.key()] = until;
                }
            }
        }
    }
    if (!entriesFile.empty()) {
        if (const auto entText = readFileUtf8(entriesFile)) {
            const auto arr = nlohmann::json::parse(*entText, nullptr, false);
            if (arr.is_array()) {
                for (const auto& item : arr) {
                    if (!item.is_object()) continue;
                    SnoozeEntry e;
                    e.id = strCI(item, "id");
                    e.name = strCI(item, "name");
                    e.artistLine = strCI(item, "artistline");
                    e.firstArtist = strCI(item, "firstartist");
                    e.durationMs = static_cast<int>(numCI(item, "durationms"));
                    e.snoozedAtUnix = numCI(item, "snoozedatunix");
                    e.untilUnix = numCI(item, "untilunix");
                    if (e.id.empty() || e.untilUnix <= now) continue;
                    _untilMap[e.id] = std::max(_untilMap[e.id], e.untilUnix);
                    _entries.push_back(std::move(e));
                }
            }
        }
    }
    return true;
}

bool SnoozeStore::save() const {
    if (_mapPath.empty()) return false;
    nlohmann::json mapDoc = nlohmann::json::object();
    for (const auto& [k, v] : _untilMap) mapDoc[k] = v;
    bool ok = writeFileUtf8(_mapPath, mapDoc.dump(2), /*withBom=*/true);
    if (!_entriesPath.empty()) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& e : _entries) {
            arr.push_back({
                {"id", e.id},
                {"name", e.name},
                {"artistLine", e.artistLine},
                {"firstArtist", e.firstArtist},
                {"durationMs", e.durationMs},
                {"snoozedAtUnix", e.snoozedAtUnix},
                {"untilUnix", e.untilUnix},
            });
        }
        ok = writeFileUtf8(_entriesPath, arr.dump(2), /*withBom=*/true) && ok;
    }
    return ok;
}

bool SnoozeStore::isSnoozed(std::string_view trackId, int64_t nowUnix) const {
    if (trackId.empty()) return false;
    const auto it = _untilMap.find(std::string(trackId));
    if (it == _untilMap.end()) return false;
    const int64_t now = nowUnix >= 0 ? nowUnix : nowUnixSeconds();
    return it->second > now;
}

int64_t SnoozeStore::untilUnix(std::string_view trackId) const {
    const auto it = _untilMap.find(std::string(trackId));
    return it == _untilMap.end() ? 0 : it->second;
}

void SnoozeStore::snooze(SnoozeEntry entry, int days, int64_t nowUnix) {
    if (entry.id.empty()) return;
    const int64_t now = nowUnix >= 0 ? nowUnix : nowUnixSeconds();
    entry.snoozedAtUnix = entry.snoozedAtUnix > 0 ? entry.snoozedAtUnix : now;
    entry.untilUnix = now + static_cast<int64_t>(std::max(1, days)) * 86400LL;
    _untilMap[entry.id] = entry.untilUnix;
    auto it = std::find_if(_entries.begin(), _entries.end(), [&](const SnoozeEntry& o) { return o.id == entry.id; });
    if (it != _entries.end()) *it = std::move(entry);
    else _entries.push_back(std::move(entry));
}

void SnoozeStore::unsnooze(std::string_view trackId) {
    const std::string key(trackId);
    _untilMap.erase(key);
    std::erase_if(_entries, [&](const SnoozeEntry& e) { return e.id == key; });
}

void SnoozeStore::clear() {
    _untilMap.clear();
    _entries.clear();
}

void SnoozeStore::pruneExpired(int64_t nowUnix) {
    const int64_t now = nowUnix >= 0 ? nowUnix : nowUnixSeconds();
    for (auto it = _untilMap.begin(); it != _untilMap.end();) {
        if (it->second <= now) it = _untilMap.erase(it);
        else ++it;
    }
    std::erase_if(_entries, [&](const SnoozeEntry& e) { return e.untilUnix <= now; });
}

std::vector<SnoozeEntry> SnoozeStore::entries(int64_t nowUnix) const {
    const int64_t now = nowUnix >= 0 ? nowUnix : nowUnixSeconds();
    std::vector<SnoozeEntry> out;
    for (const auto& e : _entries) {
        if (e.untilUnix > now) out.push_back(e);
    }
    return out;
}

} // namespace ot::core
