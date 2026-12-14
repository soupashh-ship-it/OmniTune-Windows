#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace ot::core {

enum class PlaylistService { YouTube, Deezer, AppleMusic, Tidal };
enum class PlaylistEntity { Playlist, Album, Track, Unknown };

struct PlaylistLink {
    PlaylistService service = PlaylistService::YouTube;
    PlaylistEntity entity = PlaylistEntity::Unknown;
    std::string id;
    std::string storefront;
    std::string normalizedUrl;
    std::string secondaryId;
};

// Recognizes the same public link shapes as the v0.2.1 transfer importer. It only accepts the four
// provider host families; fetching and provider-specific redirects are handled by the importer.
std::optional<PlaylistLink> parsePlaylistLink(std::string_view rawUrl);

} // namespace ot::core
