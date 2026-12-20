// Local TasteModel (Wave 2B, D2-18): learns from plays, completions, likes, skips, blocks, and time-of-day.
// Strictly respects PrivateSession pause; persists atomically via MoveFileExW.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::core {

enum class TasteOutcome { Complete, Skip, Partial, Like, Block };

enum class TasteReason { None, ArtistAffinity, RecentPlay, Daypart, Liked, Explore };

struct TasteStat {
    float plays = 0.0f;
    float skips = 0.0f;
    float completions = 0.0f;
    bool liked = false;
    int64_t lastPlayedUnix = 0;
    std::array<float, 4> daypart{}; // 0=night(0-5), 1=morning(6-11), 2=afternoon(12-17), 3=evening(18-23)
};

struct TasteScore {
    float score = 0.0f;
    TasteReason reason = TasteReason::None;
    std::wstring explanation; // human-readable "Why picked?" string
};

class TasteModel {
public:
    static int daypartOfHour(int localHour);
    static std::string foldKey(std::string_view text);
    static std::string trackKey(std::string_view title, std::string_view artist);
    static std::wstring reasonLabel(TasteReason reason, std::wstring_view detail = {});

    void record(std::string_view title, std::string_view artist, TasteOutcome outcome,
                int localHour = -1, int64_t nowUnix = 0, bool respectsPrivateSession = true);

    TasteScore scoreCandidate(std::string_view title, std::string_view artist,
                              int localHour = -1, int64_t nowUnix = 0,
                              bool isLiked = false, float discovery = 0.35f) const;

    std::wstring explainTrack(std::string_view title, std::string_view artist,
                              int localHour = -1, bool isLiked = false) const;

    std::vector<std::string> topArtists(std::size_t limit = 10) const;
    uint64_t totalEvents() const { return totalEvents_; }
    uint64_t completions() const { return completions_; }
    uint64_t skips() const { return skips_; }
    std::size_t artistCount() const { return artists_.size(); }
    std::size_t trackCount() const { return tracks_.size(); }

    void clear();
    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;

private:
    std::unordered_map<std::string, TasteStat> artists_;
    std::unordered_map<std::string, TasteStat> tracks_;
    std::unordered_map<std::string, std::string> artistDisplay_;
    uint64_t totalEvents_ = 0;
    uint64_t completions_ = 0;
    uint64_t skips_ = 0;
};

} // namespace ot::core
