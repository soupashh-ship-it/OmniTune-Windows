// Persistent Track & Artist Blacklist (Wave 2B, D2-21): mirrors ShadeTube 0.18.0 src/app/Blacklist.
// Supports exact id matching AND cross-catalog folded title+artist (+ 3s duration guard) matching.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct BlacklistEntry {
    std::string id;
    std::string name;       // track title or artist name
    std::string artist;     // tracks: artist line (empty for artist entries)
    int durationMs = 0;     // tracks: 0 = unknown
    int64_t addedAtUnix = 0;
};

class BlacklistStore {
public:
    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;

    bool isTrackBlocked(std::string_view trackId, std::string_view title,
                        std::string_view artist, int durationMs = 0) const;
    bool isArtistBlocked(std::string_view artistId, std::string_view artistName) const;
    bool isBlocked(std::string_view trackId, std::string_view title,
                   std::string_view artistId, std::string_view artistName,
                   int durationMs = 0) const;

    void blockTrack(BlacklistEntry entry, int64_t nowUnix = 0);
    void blockArtist(BlacklistEntry entry, int64_t nowUnix = 0);
    bool removeTrack(std::string_view id, std::string_view name = {});
    bool removeArtist(std::string_view id, std::string_view name = {});
    void clear();

    const std::vector<BlacklistEntry>& tracks() const { return tracks_; }
    const std::vector<BlacklistEntry>& artists() const { return artists_; }
    bool empty() const { return tracks_.empty() && artists_.empty(); }
    uint64_t revision() const { return revision_; }

private:
    std::vector<BlacklistEntry> tracks_;
    std::vector<BlacklistEntry> artists_;
    uint64_t revision_ = 0;
};

} // namespace ot::core
