// 20 second Track Preview: the start offset is ~35% into the track, nudged past any overlapping SponsorBlock segment
// (within 1 s of its start) so the preview lands on music, and clamped so the window always fits. Ported from
// OmniTune v0.2.1 PlaybackController.ComputePreviewStartMs / ShadeTube PreviewSession.cpp.
#pragma once

#include <cstdint>
#include <vector>

namespace ot::audio {

struct SkipSegment {
    int64_t startMs = 0;
    int64_t endMs = 0;
};

inline constexpr int64_t kPreviewLimitMs = 20'000;
inline constexpr int64_t kPreviewShortSongMs = kPreviewLimitMs + 10'000;   // <= 30 s never previews: play from 0

// Returns the position (ms) the preview starts at. 0 for tracks of 30 s or less.
int64_t computePreviewStartMs(int64_t durationMs, const std::vector<SkipSegment>& skipSegments = {});
// How long the preview runs from that position: the limit, or what is left of a short track.
int64_t previewLengthMs(int64_t durationMs, int64_t startMs);

} // namespace ot::audio
