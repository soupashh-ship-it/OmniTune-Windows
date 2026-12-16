#pragma once
// Skeleton shimmer timing shared by the widget toolkit and tests.
#include <algorithm>
#include <cmath>

namespace ot::gfx {

inline constexpr double kSkeletonSweepMs = 1400, kSkeletonRestMs = 500;

// Horizontal centre of the shimmer band crossing a window `width` DIP wide at `nowMs`. While the band runs it goes
// from left of the window to past its right edge; then it rests off the left edge until the next sweep.
inline float skeletonBand(double nowMs, float width, float* bandW = nullptr) {
    const float w = std::clamp(width * 0.30f, 240.f, 520.f);
    if (bandW) *bandW = w;
    const double t = std::fmod(std::max(0.0, nowMs), kSkeletonSweepMs + kSkeletonRestMs);
    if (t >= kSkeletonSweepMs) return -w * 2.f;
    const float u = static_cast<float>(t / kSkeletonSweepMs);
    return -w * 0.5f + u * (width + w);
}

} // namespace ot::gfx
