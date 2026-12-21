#pragma once
// Wave 4B: Live Last.fm (user.getRecentTracks) and ListenBrainz (/1/user/<name>/listens)
// paginated scrobble history API importer feeding HistoryStore with deduplication.

#include "core/HistoryStore.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct ScrobbleApiResult {
    std::size_t imported = 0;
    int pagesFetched = 0;
    int64_t newestTimestamp = 0;
    std::string error;
};

// Pure JSON parsers (directly unit-testable without network).
std::vector<HistoryEntry> parseLastfmApiPage(std::string_view jsonText,
                                             int* outTotalPages = nullptr,
                                             int64_t* outNewestTs = nullptr);

std::vector<HistoryEntry> parseListenBrainzApiPage(std::string_view jsonText,
                                                   int64_t* outOldestTs = nullptr,
                                                   int64_t* outNewestTs = nullptr);

// Paginated live API importers with deduplication against existing HistoryStore entries.
ScrobbleApiResult importLastfmApi(std::string_view username,
                                  std::string_view apiKey,
                                  int64_t sinceUnix,
                                  int maxPages,
                                  HistoryStore& store);

ScrobbleApiResult importListenBrainzApi(std::string_view username,
                                        std::string_view token,
                                        int64_t sinceUnix,
                                        int maxPages,
                                        HistoryStore& store);

} // namespace ot::core
