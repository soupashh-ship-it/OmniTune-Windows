#pragma once
// v0.2.1 30-day track snooze store (snooze.json map + account-scoped snoozed.json entries list).

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::core {

struct SnoozeEntry {
    std::string id;
    std::string name;
    std::string artistLine;
    std::string firstArtist;
    int durationMs = 0;
    int64_t snoozedAtUnix = 0;
    int64_t untilUnix = 0;
};

class SnoozeStore {
public:
    static constexpr int64_t kDefaultDurationSec = 30LL * 86400LL;

    bool loadForAccount(std::string_view accountId = {});
    bool loadFromFiles(const std::filesystem::path& mapFile, const std::filesystem::path& entriesFile = {});
    bool save() const;

    bool isSnoozed(std::string_view trackId, int64_t nowUnix = -1) const;
    int64_t untilUnix(std::string_view trackId) const;
    void snooze(SnoozeEntry entry, int days = 30, int64_t nowUnix = -1);
    void unsnooze(std::string_view trackId);
    void clear();
    void pruneExpired(int64_t nowUnix = -1);

    std::vector<SnoozeEntry> entries(int64_t nowUnix = -1) const;
    const std::unordered_map<std::string, int64_t>& untilMap() const { return _untilMap; }

private:
    std::filesystem::path _mapPath;
    std::filesystem::path _entriesPath;
    std::unordered_map<std::string, int64_t> _untilMap;
    std::vector<SnoozeEntry> _entries;
};

} // namespace ot::core
