// Local playlists share v0.2.1's playlists/local_playlists.json file so both clients can edit the same collection.
#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct RemovedPlaylistTrack {
    std::size_t index = 0;
    nlohmann::json track;
};

class LocalPlaylistStore {
public:
    // Missing file means an empty store. Invalid data leaves the store read-only to protect user playlists.
    bool load(const fs::path& file);
    bool save() const;
    bool ready() const { return _ready; }
    const std::vector<nlohmann::json>& playlists() const { return _playlists; }
    const nlohmann::json* find(std::string_view id) const;

    std::optional<std::string> create(std::string name, const std::vector<nlohmann::json>& tracks = {});
    bool updateDetails(std::string_view id, std::string name, std::string description);
    bool updateCover(std::string_view id, std::string imageUrl, uint32_t width, uint32_t height);
    bool addTracks(std::string_view id, const std::vector<nlohmann::json>& tracks);
    std::vector<RemovedPlaylistTrack> removeTracks(std::string_view id, const std::vector<std::size_t>& indices);
    bool reinsertTracks(std::string_view id, const std::vector<RemovedPlaylistTrack>& tracks);
    bool reorderTracks(std::string_view id, const std::vector<std::size_t>& order);
    std::optional<std::vector<std::size_t>> moveTrack(std::string_view id, std::size_t source,
                                                      std::size_t destination);
    std::size_t removeDuplicates(std::string_view id);
    bool deletePlaylist(std::string_view id);

private:
    std::vector<nlohmann::json> _playlists;
    fs::path _file;
    bool _ready = false;
};

} // namespace ot::core
