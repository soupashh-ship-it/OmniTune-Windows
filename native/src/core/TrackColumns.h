#pragma once
// Configurable track-table columns, BPM presets, search query filter extraction, and width-responsive collapse
// layout matching v0.2.1 TrackColumnsHelper.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ot::core {

enum class TrackColumn : uint32_t {
    None = 0,
    Album = 1,
    Added = 2,
    Year = 4,
    Plays = 8,
    Bpm = 16,
    Key = 32,
    Default = Album | Added | Plays,
    All = Album | Added | Year | Plays | Bpm | Key
};

inline TrackColumn operator|(TrackColumn a, TrackColumn b) {
    return static_cast<TrackColumn>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
inline TrackColumn operator&(TrackColumn a, TrackColumn b) {
    return static_cast<TrackColumn>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}
inline TrackColumn operator~(TrackColumn a) {
    return static_cast<TrackColumn>(~static_cast<uint32_t>(a));
}
inline bool hasTrackColumn(TrackColumn mask, TrackColumn flag) {
    return (static_cast<uint32_t>(mask) & static_cast<uint32_t>(flag)) != 0;
}

enum class TrackSortKey { None, Title, Album, Added, Year, Plays, Bpm, Key, Duration };

struct BpmPreset {
    std::string_view id;
    std::string_view label;
    double min = 0.0;
    double max = 0.0;
};

inline constexpr std::array<BpmPreset, 4> kBpmPresets{{
    {"calm", "Calm (60-90)", 60.0, 90.0},
    {"walk", "Walk (100-125)", 100.0, 125.0},
    {"upbeat", "Upbeat (125-145)", 125.0, 145.0},
    {"run", "Run (150-175)", 150.0, 175.0},
}};

struct TrackColumnLayout {
    bool showAlbum = false;
    bool showAdded = false;
    bool showYear = false;
    bool showPlays = false;
    bool showBpm = false;
    bool showKey = false;
    bool showQueueButton = true;
    double albumWidth = 0.0;

    static constexpr double kNumW = 28.0;
    static constexpr double kArtW = 42.0;
    static constexpr double kArtCompactW = 34.0;
    static constexpr double kAlbumMin = 110.0;
    static constexpr double kAlbumMax = 240.0;
    static constexpr double kYearW = 48.0;
    static constexpr double kAddedW = 92.0;
    static constexpr double kPlaysW = 72.0;
    static constexpr double kBpmW = 54.0;
    static constexpr double kKeyW = 52.0;
    static constexpr double kActionW = 30.0;
    static constexpr double kDurW = 48.0;
    static constexpr double kGap = 10.0;
    static constexpr double kPadX = 12.0;
};

TrackColumn parseTrackColumns(std::string_view raw);
std::string serializeTrackColumns(TrackColumn cols);
TrackColumnLayout computeTrackColumnLayout(double totalWidth, TrackColumn requested, bool hasPlays, bool compact);
std::string extractSearchFilters(std::string_view query, std::optional<std::pair<double, double>>& bpmRange,
                                 std::string& genreFilter);

} // namespace ot::core
