#include "audio/AutoMix.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace ot::audio {
namespace {

constexpr int kHop = 110;

std::pair<double, double> fitLine(const std::vector<double>& x, const std::vector<double>& y) {
    if (x.size() < 2 || x.size() != y.size()) return {y.empty() ? 0.0 : y.front(), 0.0};
    double mx = 0, my = 0;
    for (size_t i = 0; i < x.size(); ++i) { mx += x[i]; my += y[i]; }
    mx /= x.size();
    my /= y.size();
    double num = 0, den = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        const double dx = x[i] - mx;
        num += dx * (y[i] - my);
        den += dx * dx;
    }
    const double slope = den > 1e-9 ? num / den : 0;
    return {my - slope * mx, slope};
}

} // namespace

TrackMixGrid AutoMixAnalyzer::analyzeMono(std::span<const float> samples, uint32_t sampleRate,
                                          double segmentOffsetSec) {
    TrackMixGrid grid;
    if (sampleRate < 8000 || samples.size() < static_cast<size_t>(sampleRate) * 4) return grid;

    const int step = std::max(1, static_cast<int>(std::lround(static_cast<double>(sampleRate) / kTargetRate)));
    const double effectiveRate = static_cast<double>(sampleRate) / step;
    const size_t monoLen = samples.size() / static_cast<size_t>(step);
    const size_t envLen = monoLen / kHop;
    if (envLen < 32) return grid;

    std::vector<double> rms(envLen), onset(envLen);
    double prevLow = 0, prevMid = 0, prevHigh = 0;
    double lp = 0, bp = 0;
    for (size_t e = 0; e < envLen; ++e) {
        double square = 0, energyLow = 0, energyMid = 0, energyHigh = 0;
        const size_t off = e * kHop;
        for (int j = 0; j < kHop; ++j) {
            const double x = samples[(off + static_cast<size_t>(j)) * static_cast<size_t>(step)];
            square += x * x;
            lp = lp * 0.85 + x * 0.15;
            bp = bp * 0.65 + (x - lp) * 0.35;
            const double hp = x - lp - bp;
            energyLow += lp * lp;
            energyMid += bp * bp;
            energyHigh += hp * hp;
        }
        rms[e] = std::sqrt(square / kHop);
        const double currentLow = std::sqrt(energyLow / kHop);
        const double currentMid = std::sqrt(energyMid / kHop);
        const double currentHigh = std::sqrt(energyHigh / kHop);
        onset[e] = std::max(0.0, currentLow - prevLow) * 1.3 +
                   std::max(0.0, currentMid - prevMid) +
                   std::max(0.0, currentHigh - prevHigh) * 0.8;
        prevLow = currentLow;
        prevMid = currentMid;
        prevHigh = currentHigh;
    }

    const double framesPerSec = effectiveRate / kHop;
    const int minLag = std::max(10, static_cast<int>(std::floor(60.0 / 190.0 * framesPerSec)));
    const int maxLag = std::min(static_cast<int>(envLen / 3),
                                static_cast<int>(std::ceil(framesPerSec)));
    if (maxLag < minLag) return grid;
    int bestLag = std::clamp(static_cast<int>(std::lround(0.5 * framesPerSec)), minLag, maxLag);
    double bestScore = -1;
    for (int lag = minLag; lag <= maxLag; ++lag) {
        double ac = 0;
        for (size_t i = 0; i + static_cast<size_t>(lag) < envLen; ++i)
            ac += onset[i] * onset[i + static_cast<size_t>(lag)];
        const double candBpm = 60.0 * framesPerSec / lag;
        const double z = std::log(candBpm / 120.0) / 0.45;
        const double score = ac * std::exp(-0.5 * z * z);
        if (score > bestScore) { bestScore = score; bestLag = lag; }
    }
    double rawBpm = 60.0 * framesPerSec / bestLag;
    while (rawBpm < 75.0) rawBpm *= 2.0;
    while (rawBpm > 175.0) rawBpm /= 2.0;
    double period = 60.0 / rawBpm;

    int bestPhase = 0;
    double bestPhaseScore = -1;
    for (int phase = 0; phase < bestLag; ++phase) {
        double sum = 0;
        for (size_t t = static_cast<size_t>(phase); t < envLen; t += static_cast<size_t>(bestLag)) sum += onset[t];
        if (sum > bestPhaseScore) { bestPhaseScore = sum; bestPhase = phase; }
    }

    std::vector<double> beatIndices, peakTimes;
    const int searchRadius = std::max(1, bestLag / 6);
    int beatIndex = 0;
    for (int center = bestPhase; center < static_cast<int>(envLen); center += bestLag) {
        const int lo = std::max(0, center - searchRadius);
        const int hi = std::min(static_cast<int>(envLen) - 1, center + searchRadius);
        int peak = center;
        double peakValue = onset[static_cast<size_t>(center)];
        for (int k = lo; k <= hi; ++k) {
            if (onset[static_cast<size_t>(k)] > peakValue) {
                peakValue = onset[static_cast<size_t>(k)];
                peak = k;
            }
        }
        beatIndices.push_back(beatIndex++);
        peakTimes.push_back(segmentOffsetSec + peak / framesPerSec);
    }

    const auto [intercept, slope] = fitLine(beatIndices, peakTimes);
    if (slope > 0.25 && slope < 1.5) {
        period = slope;
        grid.beatPeriodSec = period;
        grid.bpm = std::round(60.0 / period * 100.0) / 100.0;
        grid.firstBeatSec = intercept;
    } else {
        grid.beatPeriodSec = period;
        grid.bpm = std::round(rawBpm * 100.0) / 100.0;
        grid.firstBeatSec = segmentOffsetSec + bestPhase / framesPerSec;
    }

    const double segmentEnd = segmentOffsetSec + envLen / framesPerSec;
    std::array<double, 4> phaseEnergy{};
    int beat = 0;
    for (double time = grid.firstBeatSec; time < segmentEnd; time += grid.beatPeriodSec, ++beat) {
        if (time < segmentOffsetSec) continue;
        grid.beatTimesSec.push_back(time);
        const int f = std::clamp(static_cast<int>(std::lround((time - segmentOffsetSec) * framesPerSec)),
                                 0, static_cast<int>(envLen) - 1);
        phaseEnergy[static_cast<size_t>(beat & 3)] += onset[static_cast<size_t>(f)] + rms[static_cast<size_t>(f)] * 0.2;
    }

    int downMod = 0;
    for (int p = 1; p < 4; ++p)
        if (phaseEnergy[static_cast<size_t>(p)] > phaseEnergy[static_cast<size_t>(downMod)]) downMod = p;
    grid.firstDownbeatSec = grid.beatTimesSec.size() > static_cast<size_t>(downMod)
                                ? grid.beatTimesSec[static_cast<size_t>(downMod)]
                                : grid.firstBeatSec;
    for (size_t i = static_cast<size_t>(downMod); i < grid.beatTimesSec.size(); i += 32)
        grid.phraseTimesSec.push_back(grid.beatTimesSec[i]);

    std::vector<double> sortedRms = rms;
    std::sort(sortedRms.begin(), sortedRms.end());
    const double bodyRms = sortedRms.empty() ? 0.0 : sortedRms[sortedRms.size() * 3 / 5];
    if (bodyRms > 1e-4) {
        const int tailCheck = std::max(0, static_cast<int>(envLen) - static_cast<int>(std::lround(15.0 * framesPerSec)));
        const double threshold = bodyRms * 0.28;
        int quietRun = 0;
        for (int f = static_cast<int>(envLen) - 1; f >= tailCheck; --f) {
            if (rms[static_cast<size_t>(f)] < threshold) ++quietRun;
            else break;
        }
        if (quietRun > static_cast<int>(std::lround(1.5 * framesPerSec))) {
            grid.fadeOutStartSec = segmentOffsetSec + (envLen - static_cast<size_t>(quietRun)) / framesPerSec;
            grid.fadeOutDurationSec = quietRun / framesPerSec;
        }
    }
    return grid;
}

TrackMixGrid AutoMixAnalyzer::analyzeTail(std::span<const float> monoTrack, uint32_t sampleRate,
                                          double durationSec) {
    if (sampleRate == 0 || durationSec <= 0) return {};
    const size_t maxFrames = static_cast<size_t>(std::ceil(kOutgoingTailSec * sampleRate));
    const size_t frames = std::min(monoTrack.size(), maxFrames);
    const double offset = std::max(0.0, durationSec - static_cast<double>(frames) / sampleRate);
    return analyzeMono(monoTrack.last(frames), sampleRate, offset);
}

TrackMixGrid AutoMixAnalyzer::analyzeHead(std::span<const float> monoTrack, uint32_t sampleRate) {
    if (sampleRate == 0) return {};
    const size_t frames = std::min(monoTrack.size(), static_cast<size_t>(std::ceil(kIncomingHeadSec * sampleRate)));
    return analyzeMono(monoTrack.first(frames), sampleRate, 0.0);
}

AutoMixPlan AutoMixPlanner::plan(const TrackMixGrid* outgoing, double outgoingDurationSec,
                                 const TrackMixGrid* incoming, double incomingDurationSec,
                                 int fallbackCrossfadeSec) {
    const double fallbackOverlap = std::clamp(fallbackCrossfadeSec > 0 ? static_cast<double>(fallbackCrossfadeSec) : 8.0,
                                              2.0, 24.5);
    if (!outgoing || !outgoing->isValid() || !incoming || !incoming->isValid() || outgoingDurationSec < 12.0) {
        const double overlap = std::min(fallbackOverlap, std::max(0.0, outgoingDurationSec) * 0.45);
        return {std::max(0.0, outgoingDurationSec - overlap), overlap,
                0.0, std::max(0.0, outgoingDurationSec), 1.0, 0, 0.005};
    }

    double bestRatio = 1.0;
    double bestDistance = std::numeric_limits<double>::max();
    for (const double mult : {0.5, 1.0, 2.0}) {
        const double ratio = outgoing->bpm / (incoming->bpm * mult);
        const double distance = std::fabs(ratio - 1.0);
        if (distance <= 0.08 && distance < bestDistance) {
            bestDistance = distance;
            bestRatio = ratio;
        }
    }

    int barsChosen = 4;
    double overlapSec = fallbackOverlap;
    for (const int bars : {8, 16, 4}) {
        const double duration = bars * 4.0 * outgoing->beatPeriodSec;
        if (duration >= 7.0 && duration <= 24.5) {
            barsChosen = bars;
            overlapSec = duration;
            break;
        }
    }

    const double usableEnd = outgoing->fadeOutStartSec > 0 && outgoing->fadeOutStartSec > outgoingDurationSec - 22.0
                                 ? std::max(outgoingDurationSec - 18.0, outgoing->fadeOutStartSec + 1.5)
                                 : outgoingDurationSec;
    const double targetStart = std::max(0.0, usableEnd - overlapSec);
    double trigger = targetStart;
    if (!outgoing->phraseTimesSec.empty()) {
        double bestPhrase = targetStart;
        double bestError = 6.0;
        for (const double phrase : outgoing->phraseTimesSec) {
            const double remaining = usableEnd - phrase;
            if (remaining >= 7.0 && remaining <= 25.0 && std::fabs(phrase - targetStart) < bestError) {
                bestError = std::fabs(phrase - targetStart);
                bestPhrase = phrase;
            }
        }
        trigger = bestPhrase;
        overlapSec = std::clamp(usableEnd - trigger, 4.0, 24.5);
    }

    double entry = 0;
    if (incoming->firstDownbeatSec > 0.1 && incoming->firstDownbeatSec < 8.0)
        entry = incoming->firstDownbeatSec;
    if (incomingDurationSec > 45.0 && incoming->phraseTimesSec.size() > 1 && incoming->phraseTimesSec[0] < 16.0)
        entry = incoming->phraseTimesSec[0];

    return {std::max(0.0, trigger), overlapSec, std::max(0.0, entry), usableEnd,
            bestRatio, barsChosen, 0.005};
}

double AutoMixPlanner::computeRecoveryTempo(double initialRatio, double elapsedAfterOverlapSec,
                                             double recoveryRatePerSec) {
    if (!std::isfinite(initialRatio) || std::fabs(initialRatio - 1.0) < 0.001 || elapsedAfterOverlapSec <= 0)
        return initialRatio;
    const double step = std::max(0.0, recoveryRatePerSec) * elapsedAfterOverlapSec;
    return initialRatio > 1.0 ? std::max(1.0, initialRatio - step) : std::min(1.0, initialRatio + step);
}

std::vector<int64_t> AutoMixPlanner::beatAnchorsFrames(const TrackMixGrid& incoming, double entrySec,
                                                        uint32_t sampleRate) {
    std::vector<int64_t> anchors;
    if (sampleRate == 0) return anchors;
    for (const double time : incoming.beatTimesSec)
        if (time >= entrySec - 1e-6) anchors.push_back(static_cast<int64_t>(std::llround(time * sampleRate)));
    return anchors;
}

void AutoMixPlanner::configureIncomingStretch(TimeStretch& stretch, const TrackMixGrid& incoming,
                                              const AutoMixPlan& plan, uint32_t sampleRate) {
    (void)sampleRate;
    stretch.setTempo(std::clamp(plan.initialTempoRatio, TimeStretch::kMinTempo, TimeStretch::kMaxTempo));
    stretch.setAnchors(beatAnchorsFrames(incoming, plan.inEntrySec, sampleRate));
}

void AutoMixCrossover::Biquad::set(uint32_t sampleRate, double frequencyHz, bool highpass) {
    const double rate = std::max<uint32_t>(8000, sampleRate);
    const double frequency = std::clamp(frequencyHz, 20.0, rate * 0.45);
    constexpr double q = 0.7071067811865475;
    const double omega = 2.0 * std::numbers::pi * frequency / rate;
    const double cosine = std::cos(omega), sine = std::sin(omega), alpha = sine / (2.0 * q);
    const double a0 = 1.0 + alpha;
    if (highpass) {
        b0 = (1.0 + cosine) * 0.5 / a0;
        b1 = -(1.0 + cosine) / a0;
        b2 = b0;
    } else {
        b0 = (1.0 - cosine) * 0.5 / a0;
        b1 = (1.0 - cosine) / a0;
        b2 = b0;
    }
    a1 = -2.0 * cosine / a0;
    a2 = (1.0 - alpha) / a0;
    clear();
}

float AutoMixCrossover::Biquad::process(float value) {
    const double out = b0 * value + z1;
    z1 = b1 * value - a1 * out + z2;
    z2 = b2 * value - a2 * out;
    return static_cast<float>(out);
}

void AutoMixCrossover::StereoSection::set(uint32_t sampleRate, double frequencyHz, bool highpass) {
    left.set(sampleRate, frequencyHz, highpass);
    right.set(sampleRate, frequencyHz, highpass);
}

void AutoMixCrossover::StereoSection::process(float& l, float& r) {
    l = left.process(l);
    r = right.process(r);
}

AutoMixCrossover::AutoMixCrossover() { reset(); }

void AutoMixCrossover::reset(uint32_t sampleRate, double frequencyHz) {
    sampleRate_ = std::max<uint32_t>(8000, sampleRate);
    frequencyHz_ = std::clamp(frequencyHz, 20.0, sampleRate_ * 0.45);
    for (auto* section : {&outLow1_, &outLow2_, &inLow1_, &inLow2_})
        section->set(sampleRate_, frequencyHz_, false);
    for (auto* section : {&outHigh1_, &outHigh2_, &inHigh1_, &inHigh2_})
        section->set(sampleRate_, frequencyHz_, true);
}

void AutoMixCrossover::splitStereo(float inL, float inR, float& lowL, float& lowR, float& highL, float& highR) {
    lowL = highL = inL;
    lowR = highR = inR;
    outLow1_.process(lowL, lowR);
    outLow2_.process(lowL, lowR);
    outHigh1_.process(highL, highR);
    outHigh2_.process(highL, highR);
}

void AutoMixCrossover::mixStereo(std::span<float> dst, std::span<const float> incoming,
                                 std::span<const float> outgoing, double& progressFrames,
                                 double totalFrames, float mainDuck, bool bassSwapEnabled) {
    const size_t frames = dst.size() / 2;
    const size_t incomingFrames = incoming.size() / 2;
    const size_t outgoingFrames = outgoing.size() / 2;
    const double duration = std::max(1.0, totalFrames);
    const float duck = std::isfinite(mainDuck) ? mainDuck : 1.0f;
    for (size_t frame = 0; frame < frames; ++frame, progressFrames += 1.0) {
        const float inL = frame < incomingFrames ? incoming[frame * 2] : 0.0f;
        const float inR = frame < incomingFrames ? incoming[frame * 2 + 1] : 0.0f;
        const float outL = frame < outgoingFrames ? outgoing[frame * 2] : 0.0f;
        const float outR = frame < outgoingFrames ? outgoing[frame * 2 + 1] : 0.0f;
        const double t = std::clamp(progressFrames / duration, 0.0, 1.0);
        const float outGain = static_cast<float>(std::cos(t * std::numbers::pi * 0.5));
        const float inGain = static_cast<float>(std::sin(t * std::numbers::pi * 0.5));
        float mixedL = 0, mixedR = 0;
        if (!bassSwapEnabled) {
            mixedL = (inL * inGain + outL * outGain) * duck;
            mixedR = (inR * inGain + outR * outGain) * duck;
        } else {
            float inLowL = inL, inLowR = inR, inHighL = inL, inHighR = inR;
            inLow1_.process(inLowL, inLowR);
            inLow2_.process(inLowL, inLowR);
            inHigh1_.process(inHighL, inHighR);
            inHigh2_.process(inHighL, inHighR);
            float outLowL = outL, outLowR = outR, outHighL = outL, outHighR = outR;
            outLow1_.process(outLowL, outLowR);
            outLow2_.process(outLowL, outLowR);
            outHigh1_.process(outHighL, outHighR);
            outHigh2_.process(outHighL, outHighR);

            const double swap0 = duration * 0.42, swap1 = duration * 0.58;
            const double q = std::clamp((progressFrames - swap0) / std::max(1.0, swap1 - swap0), 0.0, 1.0);
            const float outLowGain = static_cast<float>(std::cos(q * std::numbers::pi * 0.5));
            const float inLowGain = static_cast<float>(std::sin(q * std::numbers::pi * 0.5));
            const float entry = static_cast<float>(std::clamp(progressFrames / std::max(1.0, duration * 0.12), 0.0, 1.0));
            const float mixedOutL = (1.0f - entry) * outGain * outL + entry * (outLowGain * outLowL + outGain * outHighL);
            const float mixedOutR = (1.0f - entry) * outGain * outR + entry * (outLowGain * outLowR + outGain * outHighR);
            mixedL = (inLowGain * inLowL + inGain * inHighL + mixedOutL) * duck;
            mixedR = (inLowGain * inLowR + inGain * inHighR + mixedOutR) * duck;
        }
        dst[frame * 2] += mixedL;
        dst[frame * 2 + 1] += mixedR;
    }
}

} // namespace ot::audio
