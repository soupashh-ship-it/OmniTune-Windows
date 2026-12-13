#pragma once
// Official music video discovery, soundtrack alignment (cross-correlation -> TimeMap), and persistent cache
// for Art Tracks / static-cover uploads (Settings::videoOfficial) plus the in-app "Official Video Picker".
#include "video/VideoSync.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::video {

struct OfficialCandidate {
    std::string videoId;
    std::string title;
    std::string channel;
    int durationSec = 0;
    bool officialHint = false;
};

struct OfficialDecision {
    static constexpr int kVersion = 1;

    std::string audioVideoId;
    std::string videoId;       // empty = none / cover-only
    std::string title;
    std::string channel;
    int durationSec = 0;
    int64_t offsetMs = 0;      // videoMinusAudio offset from cross-correlation
    float confidence = 0.0f;
    std::vector<TimeAnchor> anchors;
    std::string verdict;
    bool manual = false;
    std::vector<std::string> rejected;
    int version = kVersion;
    int64_t decidedAt = 0;

    bool hasVideo() const { return !videoId.empty(); }
    TimeMap timeMap() const;
};

class OfficialVideoCache {
public:
    explicit OfficialVideoCache(std::filesystem::path file = {});

    void load();
    bool flush();

    std::optional<OfficialDecision> find(std::string_view trackKey, std::string_view audioVideoId,
                                           int64_t nowUnix) const;
    const OfficialDecision* raw(std::string_view trackKey) const;
    void put(std::string_view trackKey, OfficialDecision decision);
    void rejectVideo(std::string_view trackKey, std::string_view audioVideoId, std::string_view rejectedId);
    void erase(std::string_view trackKey);
    std::size_t size() const { return entries_.size(); }

    static constexpr int64_t kNoneTtlSec = 30LL * 24 * 3600;
    static constexpr int64_t kNoCandidatesTtlSec = 7LL * 24 * 3600;
    static constexpr std::size_t kMaxEntries = 3000;

private:
    std::filesystem::path file_;
    std::unordered_map<std::string, OfficialDecision> entries_;
    bool dirty_ = false;
};

// Decodes a local .webm (Opus) or .m4a/.mp4 (AAC) file into 12 kHz mono float samples for alignment.
std::vector<float> decodeSoundtrackMono12k(const std::filesystem::path& audioFile,
                                           std::size_t maxSamples = 12000 * 180);

// Aligns two local soundtrack files via estimateAudioOffset and produces a TimeMap + confidence.
AudioAlignment alignSoundtrackFiles(const std::filesystem::path& songAudioFile,
                                    const std::filesystem::path& candidateAudioFile,
                                    uint32_t maxLagMs = 45'000,
                                    float minimumConfidence = 0.18f);

std::vector<OfficialCandidate> findOfficialCandidates(std::string_view title, std::string_view artist,
                                                      std::string_view excludeVideoId = {},
                                                      const std::atomic<bool>* cancellation = nullptr);

OfficialDecision resolveAndAlignCandidate(const OfficialCandidate& candidate, std::string_view audioVideoId,
                                          const std::filesystem::path& songAudioFile,
                                          const std::atomic<bool>* cancellation = nullptr,
                                          bool manual = false);

} // namespace ot::video
