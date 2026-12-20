// Low-memory paginated history import checkpoint & SAX-style JSONL/NDJSON scanner (Wave 2B, D3-11).
// Ensures Last.fm API and ListenBrainz paginated imports resume cleanly across interruptions,
// honor rate-limit backoff, deduplicate by timestamp + track key, and stay well under 95 MB Working Set.
#pragma once

#include "core/HistoryStore.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_set>

namespace ot::core {

struct HistoryImportCheckpoint {
    std::string source;         // "lastfm" | "listenbrainz"
    std::string username;
    int nextPage = 1;           // Last.fm page cursor
    int64_t maxTs = 0;          // ListenBrainz cursor (unix seconds)
    uint64_t importedCount = 0;
    uint64_t skippedDuplicates = 0;
    bool complete = false;

    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

struct StreamImportResult {
    std::size_t added = 0;
    std::size_t duplicates = 0;
    int64_t oldestTs = 0;
    bool rateLimited = false;
};

// Lightweight line-by-line / object-by-object streaming import (zero full-document DOM bloat).
StreamImportResult importListenBrainzPageStreaming(std::string_view jsonText,
                                                   HistoryStore& store,
                                                   std::unordered_set<std::string>& seenKeys,
                                                   std::string_view source = "listenbrainz-import");

StreamImportResult importLastfmPageStreaming(std::string_view jsonText,
                                             HistoryStore& store,
                                             std::unordered_set<std::string>& seenKeys,
                                             std::string_view source = "lastfm-import");

// Rate-limit backoff helper (exponential backoff with cap, honoring Retry-After seconds).
int computeBackoffMs(int attempt, int retryAfterSec = 0);

// Builds exact validated HTTPS endpoint URLs (rejects unsafe usernames).
std::string buildLastfmRecentTracksUrl(std::string_view username, std::string_view apiKey, int page, int limit = 200);
std::string buildListenBrainzListensUrl(std::string_view username, int64_t maxTs = 0, int count = 100);

} // namespace ot::core
