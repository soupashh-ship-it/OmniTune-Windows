// Home customization & Pins shelf store (Wave 2B, D2-04):
// Persists custom Home shelf order, hidden shelves, and pinned playlists/albums/artists/stations atomically.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct HomePin {
    std::string kind;   // "playlist" | "album" | "artist" | "station" | "liked"
    std::string id;
    std::string title;
    std::string subtitle;
    std::string cover;
};

struct HomeLayoutConfig {
    std::vector<std::string> shelfOrder;   // e.g. {"pins","daylist","coming-soon","recent","shelves","playlists"}
    std::vector<std::string> hiddenShelves;
    std::vector<HomePin> pins;

    static std::vector<std::string> defaultShelfOrder();
    bool isShelfVisible(std::string_view id) const;
    void setShelfVisible(std::string_view id, bool visible);
    void moveShelf(std::string_view id, int delta); // -1 up, +1 down
    bool isPinned(std::string_view kind, std::string_view id) const;
    bool togglePin(HomePin pin); // returns true if now pinned, false if unpinned
    void normalizeOrder();

    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

} // namespace ot::core
