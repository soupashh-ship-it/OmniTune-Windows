#pragma once
// Wave 3B core helpers: DWM/Windhawk caption width, route history with scroll restore & retarget,
// legacy Spotify cleanup/migration, press-and-hold preview state, snooze/AI/explicit auto-skip,
// structured library genre:/tür: filter parsing, and release date/NEW badge guards.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

// D1-01: System/Windhawk caption button width in DIPs (clamped 96..220, default 120).
float computeSystemCaptionWidthDip(void* hwnd = nullptr, float dpiScale = 1.0f);

// D1-02: Per-entry route history with scroll offset restoration and in-place retargeting.
struct RouteHistoryEntry {
    int route = 0;
    std::string entityId;
    float scrollY = 0.0f;
};

class RouteHistory {
public:
    void setCurrent(int route, std::string entityId = {}, float scrollY = 0.0f);
    void push(int newRoute, std::string newEntityId, float currentScrollY);
    bool canGoBack() const noexcept { return !back_.empty(); }
    bool canGoForward() const noexcept { return !forward_.empty(); }
    bool goBack(float currentScrollY, RouteHistoryEntry& out);
    bool goForward(float currentScrollY, RouteHistoryEntry& out);
    // Replaces current route/entity in place without polluting back stack.
    void retarget(int route, std::string entityId, float scrollY = 0.0f);
    const RouteHistoryEntry& current() const noexcept { return current_; }
    size_t backCount() const noexcept { return back_.size(); }
    size_t forwardCount() const noexcept { return forward_.size(); }

private:
    static constexpr size_t kMaxDepth = 64;
    RouteHistoryEntry current_{};
    bool initialized_ = false;
    std::vector<RouteHistoryEntry> back_;
    std::vector<RouteHistoryEntry> forward_;
};

// D1-04: Detect and clean legacy Spotify auth/session artifacts during open-catalog migration.
struct LegacySpotifyMigrationResult {
    bool legacyDetected = false;
    int removedFiles = 0;
    bool shouldShowConnectWelcome = false;
    std::vector<std::string> cleanedNames;
};

LegacySpotifyMigrationResult migrateLegacySpotifyArtifacts(const std::filesystem::path& dataDir,
                                                           bool alreadyCompletedOnboarding);

// D2-17: 20-second press-and-hold song preview state machine.
struct PreviewState {
    static constexpr int64_t kHoldThresholdMs = 380;
    static constexpr int64_t kPreviewDurationMs = 20000;

    bool active = false;
    std::string trackId;
    std::string videoId;
    std::wstring title;
    int64_t startedAtMs = 0;
    int64_t durationMs = kPreviewDurationMs;

    static bool isHoldTriggered(int64_t pressedAtMs, int64_t nowMs) noexcept {
        return pressedAtMs > 0 && nowMs >= pressedAtMs && (nowMs - pressedAtMs) >= kHoldThresholdMs;
    }
    void start(std::string id, std::string vid, std::wstring name, int64_t nowMs) {
        active = true;
        trackId = std::move(id);
        videoId = std::move(vid);
        title = std::move(name);
        startedAtMs = nowMs;
        durationMs = kPreviewDurationMs;
    }
    bool isExpired(int64_t nowMs) const noexcept {
        return active && startedAtMs > 0 && (nowMs - startedAtMs) >= durationMs;
    }
    void stop() {
        active = false;
        trackId.clear();
        videoId.clear();
        title.clear();
        startedAtMs = 0;
    }
};

// D2-20 & D2-22: Unified playback/artist auto-skip & visibility guard.
struct TrackFilterContext {
    bool snoozed = false;
    bool blacklisted = false;
    bool isExplicit = false;
    bool skipExplicit = false;
    bool artistIsAi = false;
    bool userCorrectedNotAi = false;
    bool hideAiTracks = false;
};

enum class TrackSkipReason { None, Snoozed, Blacklisted, Explicit, AiBlocked };

TrackSkipReason evaluateTrackSkip(const TrackFilterContext& ctx) noexcept;
bool shouldHideArtistTrack(const TrackFilterContext& ctx) noexcept;

// D3-04: Structured library filter query parser supporting genre:<tag> and tür:<tag> / tur:<tag>.
struct ParsedLibraryFilter {
    std::wstring freeText;
    std::vector<std::wstring> genreTags; // lowercased genre filter tags
};

ParsedLibraryFilter parseLibraryFilterQuery(std::wstring_view rawQuery);
bool matchesGenreTags(const std::vector<std::wstring>& requiredTags, std::wstring_view itemGenres);

// D4-05: Release date parsing (YYYY-MM-DD or YYYY), future-date guard, and <= 30-day NEW pill check.
bool parseIsoDateYmd(std::string_view iso, int& year, int& month, int& day) noexcept;
int daysSinceIsoDate(std::string_view releaseIso, std::string_view todayIso) noexcept; // <0 if future or invalid
bool isFutureReleaseDate(std::string_view releaseIso, std::string_view todayIso) noexcept;
bool isReleaseNewWithinDays(std::string_view releaseIso, std::string_view todayIso, int maxDays = 30) noexcept;
std::string todayIsoDateUtc();

} // namespace ot::core
