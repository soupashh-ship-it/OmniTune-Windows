#include "video/VideoSync.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace ot::video {

namespace {

int64_t roundedSaturated(long double value) {
    constexpr auto low = static_cast<long double>(std::numeric_limits<int64_t>::min());
    constexpr auto high = static_cast<long double>(std::numeric_limits<int64_t>::max());
    if (value <= low) return std::numeric_limits<int64_t>::min();
    if (value >= high) return std::numeric_limits<int64_t>::max();
    return static_cast<int64_t>(std::llround(value));
}

} // namespace

bool TimeMap::setAnchors(std::span<const TimeAnchor> anchors) {
    for (std::size_t i = 1; i < anchors.size(); ++i) {
        if (anchors[i].sourceMs <= anchors[i - 1].sourceMs || anchors[i].targetMs <= anchors[i - 1].targetMs)
            return false;
    }
    _anchors.assign(anchors.begin(), anchors.end());
    return true;
}

int64_t TimeMap::interpolate(int64_t value, bool inverse) const {
    if (_anchors.empty()) return value;
    if (_anchors.size() == 1) {
        const auto& anchor = _anchors.front();
        return inverse ? roundedSaturated(static_cast<long double>(value) + anchor.sourceMs - anchor.targetMs)
                       : roundedSaturated(static_cast<long double>(value) + anchor.targetMs - anchor.sourceMs);
    }

    const auto coordinate = [inverse](const TimeAnchor& a) { return inverse ? a.targetMs : a.sourceMs; };
    const auto mapped = [inverse](const TimeAnchor& a) { return inverse ? a.sourceMs : a.targetMs; };
    auto upper = std::upper_bound(_anchors.begin(), _anchors.end(), value,
                                  [&](int64_t needle, const TimeAnchor& anchor) {
                                      return needle < coordinate(anchor);
                                  });
    std::size_t leftIndex = 0;
    if (upper == _anchors.begin()) leftIndex = 0;
    else if (upper == _anchors.end()) leftIndex = _anchors.size() - 2;
    else leftIndex = static_cast<std::size_t>(upper - _anchors.begin() - 1);

    const auto& left = _anchors[leftIndex];
    const auto& right = _anchors[leftIndex + 1];
    const long double x0 = static_cast<long double>(coordinate(left));
    const long double x1 = static_cast<long double>(coordinate(right));
    const long double y0 = static_cast<long double>(mapped(left));
    const long double y1 = static_cast<long double>(mapped(right));
    const long double ratio = (static_cast<long double>(value) - x0) / (x1 - x0);
    return roundedSaturated(y0 + ratio * (y1 - y0));
}

int64_t TimeMap::toTarget(int64_t sourceMs) const { return interpolate(sourceMs, false); }
int64_t TimeMap::toSource(int64_t targetMs) const { return interpolate(targetMs, true); }

AudioAlignment estimateAudioOffset(std::span<const float> reference, std::span<const float> candidate,
                                   uint32_t sampleRate, uint32_t maxOffsetMs, float minimumConfidence) {
    AudioAlignment result;
    if (sampleRate == 0 || reference.size() < 16 || candidate.size() < 16) return result;

    const std::size_t shorter = (std::min)(reference.size(), candidate.size());
    const std::size_t minimumOverlap = (std::max)(static_cast<std::size_t>(16),
                                                  static_cast<std::size_t>(sampleRate) * 50 / 1'000);
    if (shorter <= minimumOverlap) return result;
    const int64_t requestedLag = static_cast<int64_t>(sampleRate) * maxOffsetMs / 1'000;
    const int64_t maxLag = (std::min)(requestedLag, static_cast<int64_t>(shorter - minimumOverlap));
    const int64_t coarseStep = (std::max<int64_t>)(1, maxLag / 1'000);
    const std::size_t sampleStep = (std::max<std::size_t>)(1, sampleRate / 4'000);

    const auto correlationAt = [&](int64_t lag) -> double {
        std::size_t referenceStart = 0;
        std::size_t candidateStart = 0;
        std::size_t overlap = 0;
        if (lag >= 0) {
            const auto candidateShift = static_cast<std::size_t>(lag);
            if (candidateShift >= candidate.size()) return -1.0;
            candidateStart = candidateShift;
            overlap = (std::min)(reference.size(), candidate.size() - candidateShift);
        } else {
            const auto referenceShift = static_cast<std::size_t>(-lag);
            if (referenceShift >= reference.size()) return -1.0;
            referenceStart = referenceShift;
            overlap = (std::min)(reference.size() - referenceShift, candidate.size());
        }
        if (overlap < minimumOverlap) return -1.0;

        long double referenceMean = 0.0;
        long double candidateMean = 0.0;
        std::size_t count = 0;
        for (std::size_t offset = 0; offset < overlap; offset += sampleStep) {
            referenceMean += reference[referenceStart + offset];
            candidateMean += candidate[candidateStart + offset];
            ++count;
        }
        if (count < 16) return -1.0;
        referenceMean /= count;
        candidateMean /= count;

        long double dot = 0.0;
        long double referenceEnergy = 0.0;
        long double candidateEnergy = 0.0;
        for (std::size_t offset = 0; offset < overlap; offset += sampleStep) {
            const long double a = reference[referenceStart + offset] - referenceMean;
            const long double b = candidate[candidateStart + offset] - candidateMean;
            dot += a * b;
            referenceEnergy += a * a;
            candidateEnergy += b * b;
        }
        const long double denominator = std::sqrt(referenceEnergy * candidateEnergy);
        return denominator > 1.0e-12L ? static_cast<double>(dot / denominator) : -1.0;
    };

    int64_t bestLag = 0;
    double bestScore = -1.0;
    for (int64_t lag = -maxLag; lag <= maxLag; lag += coarseStep) {
        const double score = correlationAt(lag);
        if (score > bestScore) {
            bestScore = score;
            bestLag = lag;
        }
    }
    const int64_t refineBegin = (std::max)(-maxLag, bestLag - coarseStep);
    const int64_t refineEnd = (std::min)(maxLag, bestLag + coarseStep);
    for (int64_t lag = refineBegin; lag <= refineEnd; ++lag) {
        const double score = correlationAt(lag);
        if (score > bestScore) {
            bestScore = score;
            bestLag = lag;
        }
    }
    if (bestScore < minimumConfidence) return result;

    result.valid = true;
    result.candidateOffsetMs = roundedSaturated(static_cast<long double>(bestLag) * 1'000.0L / sampleRate);
    result.confidence = static_cast<float>(std::clamp(bestScore, -1.0, 1.0));
    return result;
}

bool SyncScheduler::setSponsorCuts(std::span<const SponsorCut> cuts) {
    std::vector<SponsorCut> validated(cuts.begin(), cuts.end());
    std::sort(validated.begin(), validated.end(), [](const auto& a, const auto& b) { return a.startMs < b.startMs; });
    for (std::size_t i = 0; i < validated.size(); ++i) {
        if (validated[i].startMs < 0 || validated[i].endMs <= validated[i].startMs ||
            (i > 0 && validated[i].startMs < validated[i - 1].endMs)) return false;
    }
    _sponsorCuts = std::move(validated);
    return true;
}

void SyncScheduler::setPlaybackRate(double rate) {
    _playbackRate = std::isfinite(rate) ? std::clamp(rate, 0.25, 4.0) : 1.0;
}

int64_t SyncScheduler::targetVideoTimeMs(int64_t audioPositionMs) const {
    int64_t effectivePosition = audioPositionMs;
    int64_t removedDuration = 0;
    for (const auto& cut : _sponsorCuts) {
        const int64_t duration = cut.endMs - cut.startMs;
        // Convert each source cut boundary to the compressed audio timeline.
        const int64_t compressedStart = cut.startMs - removedDuration;
        if (effectivePosition >= compressedStart) {
            effectivePosition = roundedSaturated(static_cast<long double>(effectivePosition) + duration);
            removedDuration += duration;
        } else {
            break;
        }
    }
    const long double shifted = static_cast<long double>(effectivePosition) - _videoMinusAudioOffsetMs;
    const int64_t aligned = roundedSaturated(shifted);
    return _timeMap.toTarget(aligned);
}

int64_t SyncScheduler::wallClockDeltaToMediaMs(int64_t wallClockDeltaMs) const {
    return roundedSaturated(static_cast<long double>(wallClockDeltaMs) * _playbackRate);
}

} // namespace ot::video
