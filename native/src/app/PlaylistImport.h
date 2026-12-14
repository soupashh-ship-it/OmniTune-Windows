#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace ot::app {

struct PlaylistImportResult {
    std::string name;
    std::string description;
    std::string coverUrl;
    std::vector<nlohmann::json> tracks;
    std::string error;
};

// Fetches public playlist/album metadata for YouTube Music, Deezer, Apple Music, or TIDAL links.
// Network work is synchronous and must run on a worker thread.
PlaylistImportResult fetchPlaylistImport(std::string_view url);

} // namespace ot::app
