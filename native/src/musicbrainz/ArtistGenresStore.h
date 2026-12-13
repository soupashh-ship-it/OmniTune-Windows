#pragma once
// Persisted MusicBrainz artist -> curated genre cache matching v0.2.1 ArtistGenresStore (cache/artist_genres.json).
// Honors Settings::flag("genreLookup") unless bypassed explicitly, uses case-/diacritic-folded lookup,
// persists with UTF-8 BOM + atomic rename, and enforces 180-day (non-empty) / 30-day (empty) refresh windows.

#include "catalog/Models.h"

#include <YoutubeExplode/Common/Cancellation.hpp>

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::mb {

struct ArtistGenreCacheEntry {
    std::string displayName;
    std::vector<std::string> genres;
    int64_t fetchedUnix = 0;
    std::string mbid;
};

class ArtistGenresStore {
public:
    explicit ArtistGenresStore(std::filesystem::path file = {});

    static ArtistGenresStore& instance();

    void setPath(std::filesystem::path file);
    void ensureLoaded();

    std::vector<std::string> getCached(std::string_view artistName);
    std::unordered_map<std::string, std::vector<std::string>> getSnapshot();
    bool needsRefresh(std::string_view artistName, int64_t nowUnix = -1);
    void set(std::string_view artistName, std::vector<std::string> genres, std::string mbid = {},
             int64_t fetchedUnix = -1);
    void clear();

private:
    static std::string normalizeKey(std::string_view artistName);
    std::filesystem::path resolvedPath() const;
    void saveLocked() const;

    mutable std::mutex _mutex;
    std::filesystem::path _pathOverride;
    bool _loaded = false;
    std::unordered_map<std::string, ArtistGenreCacheEntry> _entries;
};

// High-level OmniTune v0.2.1 LookupArtistGenresAsync contract:
// - Checks Settings::get().flag("genreLookup") unless bypassSettingCheck is true.
// - Serves fresh cached genres without network when available.
// - Otherwise resolves via MusicBrainz (curated genres first, falling back to artist tags, up to 6 items)
//   and persists the outcome in ArtistGenresStore.
std::vector<std::string> lookupArtistGenres(std::string_view artistName, std::string_view mbid = {},
                                            bool bypassSettingCheck = false,
                                            const YoutubeExplode::CancellationToken& ct = {});

} // namespace ot::mb
