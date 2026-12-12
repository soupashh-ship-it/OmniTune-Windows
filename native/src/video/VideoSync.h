#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace ot::video {

struct TimeAnchor {
    int64_t sourceMs = 0;
    int64_t targetMs = 0;
};

class TimeMap {
public:
    // Empty anchors means identity. Non-empty maps must increase strictly in both domains.
    bool setAnchors(std::span<const TimeAnchor> anchors);
    int64_t toTarget(int64_t sourceMs) const;
    int64_t toSource(int64_t targetMs) const;
    std::span<const TimeAnchor> anchors() const { return _anchors; }

private:
    int64_t interpolate(int64_t value, bool inverse) const;
    std::vector<TimeAnchor> _anchors;
};

struct AudioAlignment {
    bool valid = false;
    int64_t candidateOffsetMs = 0;
    float confidence = 0.0f;
};

// Positive offset means the candidate signal is delayed relative to the reference.
AudioAlignment estimateAudioOffset(std::span<const float> reference, std::span<const float> candidate,
                                   uint32_t sampleRate, uint32_t maxOffsetMs = 1'000,
                                   float minimumConfidence = 0.2f);

struct SponsorCut {
    int64_t startMs = 0;
    int64_t endMs = 0;
};

class SyncScheduler {
public:
    void setTimeMap(TimeMap map) { _timeMap = std::move(map); }
    // Positive means the video candidate is delayed relative to audio.
    void setVideoMinusAudioOffsetMs(int64_t offsetMs) { _videoMinusAudioOffsetMs = offsetMs; }
    // Audio position is on the sponsor-cut timeline; map it back to source video time.
    bool setSponsorCuts(std::span<const SponsorCut> cuts);
    void setPlaybackRate(double rate);

    int64_t targetVideoTimeMs(int64_t audioPositionMs) const;
    int64_t wallClockDeltaToMediaMs(int64_t wallClockDeltaMs) const;

private:
    TimeMap _timeMap;
    std::vector<SponsorCut> _sponsorCuts;
    int64_t _videoMinusAudioOffsetMs = 0;
    double _playbackRate = 1.0;
};

} // namespace ot::video
