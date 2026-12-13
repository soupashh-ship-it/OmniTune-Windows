// Spotify rootlist playlist folder tree parser and library display flattener matching v0.2.1 SpotifyPlaylistTree.
#pragma once

#include "catalog/Models.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::spotify {

struct PlaylistFolder {
    std::string id;
    std::string name;
    std::string parentId;
    int playlistCount = 0;
};

struct PlaylistTree {
    std::vector<PlaylistFolder> folders;
    std::unordered_map<std::string, std::string> folderOf;   // playlist URI -> enclosing folder id

    bool empty() const { return folders.empty(); }
    const PlaylistFolder* folder(const std::string& id) const;
};

std::string decodeGroupName(std::string_view encoded);
PlaylistTree parsePlaylistTree(const nlohmann::json& rootlist);

struct TreeRow {
    bool folder = false;
    int depth = 0;
    size_t index = 0;
};

std::vector<TreeRow> treeRows(const std::vector<catalog::Playlist>& playlists, const PlaylistTree& tree,
                              const std::function<bool(const std::string& folderId)>& expanded = {},
                              const std::string& root = {});

} // namespace ot::spotify
