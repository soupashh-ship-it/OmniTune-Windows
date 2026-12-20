// Persistent pinned YouTube video overrides for "Wrong match? / Change YouTube source" (Wave 1B D2-15).
// Strictly validates YouTube / YouTube Music HTTPS URLs and 11-character video IDs.
#pragma once

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ot::core {

namespace fs = std::filesystem;

struct MatchOverride {
    std::string trackKey;
    std::string videoId;
    std::string matchedTitle;
    std::string matchedArtist;
    int64_t durationMs = 0;
    int64_t pinnedAtUnix = 0;
};

// Strict 11-char [A-Za-z0-9_-]{11} video ID check.
bool isValidYouTubeVideoId(std::string_view id);

// Parses either a bare 11-char YouTube video ID or a strict HTTPS YouTube / YouTube Music URL:
//   - https://www.youtube.com/watch?v=<id>
//   - https://youtube.com/watch?v=<id>
//   - https://m.youtube.com/watch?v=<id>
//   - https://music.youtube.com/watch?v=<id>
//   - https://www.youtube.com/shorts/<id>
//   - https://www.youtube.com/embed/<id>
//   - https://youtu.be/<id>
// Rejects http://, userinfo (@), javascript:, file:, non-YouTube domains, lookalike hosts.
std::optional<std::string> parseYouTubeVideoId(std::string_view input);

// Builds a canonical lookup key from trackId or normalized title|artist.
std::string matchOverrideKey(std::string_view trackId, std::string_view title, std::string_view artist);

class MatchOverrideStore {
public:
    bool load(const fs::path& file);
    bool save(const fs::path& file) const;

    void pin(MatchOverride entry);
    bool unpin(std::string_view trackKey);
    std::optional<MatchOverride> lookup(std::string_view trackKey) const;
    std::optional<MatchOverride> lookupTrack(std::string_view trackId, std::string_view title,
                                             std::string_view artist) const;
    size_t size() const;

private:
    mutable std::mutex _mutex;
    std::unordered_map<std::string, MatchOverride> _entries;
};

} // namespace ot::core
