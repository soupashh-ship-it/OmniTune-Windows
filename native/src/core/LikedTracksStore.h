// Local liked tracks use the v0.2.1 liked_tracks.json Track array so either client can edit the same collection.
#pragma once

#include <filesystem>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace ot::core {

namespace fs = std::filesystem;

struct LikedTrack {
    std::string id;
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    std::string localPath;
    int64_t durationMs = 0;
    int64_t addedAtUnix = 0;
};

class LikedTracksStore {
public:
    // A missing file is a valid empty store. Invalid JSON leaves the store read-only to avoid overwriting user data.
    bool load(const fs::path& file);
    bool save(const fs::path& file) const;
    bool ready() const { return _ready; }

    bool isLiked(const LikedTrack& track) const;
    bool toggle(LikedTrack track);  // true when added, false when removed
    std::vector<LikedTrack> tracks() const;
    std::size_t size() const { return _records.size(); }

private:
    std::vector<nlohmann::json> _records;
    bool _ready = false;
};

// Mirrors LocalLibraryService.ReadTrackFromFile's stable local:<sha256(path-lowercase)[0..16]> ID.
std::string localTrackId(const fs::path& path);

} // namespace ot::core
