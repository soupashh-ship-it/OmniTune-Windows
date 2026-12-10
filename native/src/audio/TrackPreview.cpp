#include "audio/TrackPreview.h"

#include <algorithm>

namespace ot::audio {

int64_t computePreviewStartMs(int64_t durationMs, const std::vector<SkipSegment>& skipSegments) {
    if (durationMs <= kPreviewShortSongMs) return 0;

    const int64_t latest = durationMs - kPreviewLimitMs;
    int64_t at = std::min(durationMs * 35 / 100, latest);

    if (!skipSegments.empty()) {
        // "Inside" starts 1 s before a segment: a preview that would land in its lead-in jumps too.
        auto inside = [&](int64_t pos) -> const SkipSegment* {
            for (const auto& segment : skipSegments) {
                if (segment.endMs > segment.startMs && pos >= segment.startMs - 1000 && pos < segment.endMs) {
                    return &segment;
                }
            }
            return nullptr;
        };

        for (int round = 0; round < 8; ++round) {
            const SkipSegment* hit = inside(at);
            if (!hit) break;
            at = hit->endMs + 500;   // past the segment, with a little air
        }
        if (at > latest) {
            // No room after the segment: back up so the whole preview sits before it instead.
            at = latest;
            for (int round = 0; round < 8; ++round) {
                const SkipSegment* hit = inside(at);
                if (!hit) break;
                at = hit->startMs - kPreviewLimitMs;
            }
        }
    }

    return std::clamp<int64_t>(at, 0, std::max<int64_t>(0, latest));
}

int64_t previewLengthMs(int64_t durationMs, int64_t startMs) {
    return std::max<int64_t>(0, std::min(kPreviewLimitMs, durationMs - startMs));
}

} // namespace ot::audio
