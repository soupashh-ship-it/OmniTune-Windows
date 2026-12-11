#pragma once
// Beat-grid analysis, phrase-aware transition planning, and bass-swap mixing used by Smart AutoMix.
#include "audio/TimeStretch.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ot::audio {

struct TrackMixGrid {
    double bpm = 0;
    double beatPeriodSec = 0;
    double firstBeatSec = 0;
    double firstDownbeatSec = 0;
    std::vector<double> beatTimesSec;
    std::vector<double> phraseTimesSec;
    double fadeOutStartSec = -1;
    double fadeOutDurationSec = 0;

    bool isValid() const { return bpm > 0 && beatTimesSec.size() >= 4; }
};

struct AutoMixPlan {
    double triggerAtSec = 0;
    double overlapSec = 8;
    double inEntrySec = 0;
    double outEndSec = 0;
    double initialTempoRatio = 1;
    int overlapBars = 0;
    double recoveryRatePerSec = 0.005;
};

class AutoMixAnalyzer {
public:
    static constexpr uint32_t kTargetRate = 11025;
    static constexpr double kOutgoingTailSec = 40.0;
    static constexpr double kIncomingHeadSec = 50.0;

    // `segmentOffsetSec` is the segment's position in the full track, so returned beat/phrase times are track times.
    static TrackMixGrid analyzeMono(std::span<const float> samples, uint32_t sampleRate,
                                    double segmentOffsetSec = 0);
    static TrackMixGrid analyzeTail(std::span<const float> monoTrack, uint32_t sampleRate, double durationSec);
    static TrackMixGrid analyzeHead(std::span<const float> monoTrack, uint32_t sampleRate);
};

class AutoMixPlanner {
public:
    static AutoMixPlan plan(const TrackMixGrid* outgoing, double outgoingDurationSec,
                            const TrackMixGrid* incoming, double incomingDurationSec,
                            int fallbackCrossfadeSec = 8);
    static double computeRecoveryTempo(double initialRatio, double elapsedAfterOverlapSec,
                                       double recoveryRatePerSec = 0.005);
    static std::vector<int64_t> beatAnchorsFrames(const TrackMixGrid& incoming, double entrySec,
                                                   uint32_t sampleRate);
    static void configureIncomingStretch(TimeStretch& stretch, const TrackMixGrid& incoming,
                                        const AutoMixPlan& plan, uint32_t sampleRate);
};

class AutoMixCrossover {
public:
    AutoMixCrossover();
    void reset(uint32_t sampleRate = 48000, double frequencyHz = 160.0);
    // Adds a stereo mix into `dst`. Progress is measured in frames and advances once per output frame.
    void mixStereo(std::span<float> dst, std::span<const float> incoming, std::span<const float> outgoing,
                   double& progressFrames, double totalFrames, float mainDuck = 1.0f,
                   bool bassSwapEnabled = true);
    // Splits one stereo frame for response plots/tests. Filter state advances.
    void splitStereo(float inL, float inR, float& lowL, float& lowR, float& highL, float& highR);

private:
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void set(uint32_t sampleRate, double frequencyHz, bool highpass);
        float process(float value);
        void clear() { z1 = z2 = 0; }
    };
    struct StereoSection {
        Biquad left, right;
        void set(uint32_t sampleRate, double frequencyHz, bool highpass);
        void process(float& l, float& r);
        void clear() { left.clear(); right.clear(); }
    };

    uint32_t sampleRate_ = 48000;
    double frequencyHz_ = 160;
    StereoSection outLow1_, outLow2_, outHigh1_, outHigh2_;
    StereoSection inLow1_, inLow2_, inHigh1_, inHigh2_;
};

} // namespace ot::audio
