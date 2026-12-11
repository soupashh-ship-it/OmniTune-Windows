// Beat-grid, phrase planning, anchored stretch and bass-swap crossover coverage.
#include "audio/AutoMix.h"
#include "TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr uint32_t kRate = 11025;

std::vector<float> clickTrack(double bpm, double seconds, bool fadeTail = false) {
    const size_t frames = static_cast<size_t>(seconds * kRate);
    std::vector<float> samples(frames, 0.0f);
    const size_t period = static_cast<size_t>(std::llround(60.0 * kRate / bpm));
    for (size_t beat = 0; beat < frames; beat += period) {
        const size_t end = std::min(frames, beat + static_cast<size_t>(kRate / 10));
        for (size_t i = beat; i < end; ++i) {
            const double t = static_cast<double>(i - beat) / kRate;
            const double envelope = std::exp(-t * 34.0);
            samples[i] += static_cast<float>((0.48 * std::sin(2.0 * std::numbers::pi * 1200.0 * t) +
                                               0.42 * std::sin(2.0 * std::numbers::pi * 72.0 * t) * std::exp(-t * 18.0)) * envelope);
        }
    }
    for (size_t i = 0; i < frames; ++i)
        samples[i] += 0.08f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 220.0 * i / kRate));
    if (fadeTail) {
        const size_t fadeStart = frames - static_cast<size_t>(7 * kRate);
        const size_t silentStart = frames - static_cast<size_t>(3 * kRate);
        for (size_t i = fadeStart; i < silentStart; ++i) {
            const float gain = 1.0f - static_cast<float>(i - fadeStart) / static_cast<float>(silentStart - fadeStart);
            samples[i] *= gain;
        }
        std::fill(samples.begin() + static_cast<std::ptrdiff_t>(silentStart), samples.end(), 0.0f);
    }
    return samples;
}

double rms(const std::vector<float>& values) {
    double sum = 0;
    for (const float value : values) sum += static_cast<double>(value) * value;
    return values.empty() ? 0.0 : std::sqrt(sum / values.size());
}

void testGridsAndPlan() {
    const auto outgoing = clickTrack(120.0, 80.0, true);
    const auto incoming = clickTrack(112.0, 55.0);
    const auto outGrid = ot::audio::AutoMixAnalyzer::analyzeTail(outgoing, kRate, 80.0);
    const auto inGrid = ot::audio::AutoMixAnalyzer::analyzeHead(incoming, kRate);
    EXPECT(outGrid.isValid());
    EXPECT(inGrid.isValid());
    EXPECT(outGrid.bpm >= 118.0 && outGrid.bpm <= 122.0);
    EXPECT(inGrid.bpm >= 110.0 && inGrid.bpm <= 114.0);
    EXPECT(!outGrid.phraseTimesSec.empty());
    EXPECT(outGrid.beatTimesSec.front() >= 39.0);   // tail analysis returns full-track timestamps
    EXPECT(outGrid.fadeOutStartSec > 0);
    EXPECT(outGrid.fadeOutDurationSec > 1.5);

    const auto plan = ot::audio::AutoMixPlanner::plan(&outGrid, 80.0, &inGrid, 55.0);
    EXPECT(plan.triggerAtSec >= 0 && plan.triggerAtSec < 80.0);
    EXPECT(plan.overlapSec >= 4.0 && plan.overlapSec <= 24.5);
    EXPECT(std::fabs(plan.initialTempoRatio - (outGrid.bpm / inGrid.bpm)) < 0.01);
    EXPECT(plan.overlapBars > 0);
    EXPECT(std::fabs(plan.recoveryRatePerSec - 0.005) < 1e-12);

    const auto anchors = ot::audio::AutoMixPlanner::beatAnchorsFrames(inGrid, plan.inEntrySec, 48000);
    EXPECT(anchors.size() >= 4);
    EXPECT(std::is_sorted(anchors.begin(), anchors.end()));
    EXPECT(anchors.front() >= static_cast<int64_t>(plan.inEntrySec * 48000.0) - 1);
    ot::audio::TimeStretch stretch;
    stretch.configure(48000, 2);
    ot::audio::AutoMixPlanner::configureIncomingStretch(stretch, inGrid, plan, 48000);
    EXPECT(std::fabs(stretch.tempo() - plan.initialTempoRatio) < 1e-9);

    EXPECT(std::fabs(ot::audio::AutoMixPlanner::computeRecoveryTempo(1.1, 10.0) - 1.05) < 1e-9);
    EXPECT(std::fabs(ot::audio::AutoMixPlanner::computeRecoveryTempo(0.9, 10.0) - 0.95) < 1e-9);
    EXPECT_EQ(ot::audio::AutoMixPlanner::computeRecoveryTempo(1.1, 30.0), 1.0);

    const auto fallback = ot::audio::AutoMixPlanner::plan(nullptr, 100.0, nullptr, 100.0, 8);
    EXPECT(std::fabs(fallback.triggerAtSec - 92.0) < 1e-9);
    EXPECT(std::fabs(fallback.overlapSec - 8.0) < 1e-9);
    EXPECT_EQ(fallback.initialTempoRatio, 1.0);

    const auto shortTrack = ot::audio::AutoMixPlanner::plan(nullptr, 4.0, nullptr, 4.0, 4);
    EXPECT(std::fabs(shortTrack.overlapSec - 1.8) < 1e-9);
    EXPECT(std::fabs(shortTrack.triggerAtSec - 2.2) < 1e-9);
}

void testCrossover() {
    ot::audio::AutoMixCrossover crossover;
    crossover.reset(48000, 160.0);
    std::vector<float> lowOut(48000), highOut(48000);
    for (size_t i = 0; i < 24000; ++i) {
        const float x = static_cast<float>(std::sin(2.0 * std::numbers::pi * 80.0 * i / 48000.0));
        crossover.splitStereo(x, x, lowOut[i], lowOut[i + 24000], highOut[i], highOut[i + 24000]);
    }
    EXPECT(rms(lowOut) > rms(highOut) * 5.0);

    crossover.reset(48000, 160.0);
    std::fill(lowOut.begin(), lowOut.end(), 0.0f);
    std::fill(highOut.begin(), highOut.end(), 0.0f);
    for (size_t i = 0; i < 24000; ++i) {
        const float x = static_cast<float>(std::sin(2.0 * std::numbers::pi * 1000.0 * i / 48000.0));
        crossover.splitStereo(x, x, lowOut[i], lowOut[i + 24000], highOut[i], highOut[i + 24000]);
    }
    EXPECT(rms(highOut) > rms(lowOut) * 5.0);

    const std::vector<float> incoming(8, 1.0f), outgoing(8, 1.0f);
    std::vector<float> mixed(8, 0.0f);
    double progress = 0;
    crossover.reset();
    crossover.mixStereo(mixed, incoming, outgoing, progress, 3.0, 1.0f, false);
    EXPECT_EQ(progress, 4.0);
    EXPECT(std::fabs(mixed[0] - 1.0f) < 1e-6f);   // outgoing only at the start
    EXPECT(mixed[2] > 1.3f && mixed[2] < 1.5f);   // equal-power midpoint
    EXPECT(std::fabs(mixed[6] - 1.0f) < 1e-6f);   // incoming only at the end

    std::fill(mixed.begin(), mixed.end(), 0.0f);
    progress = 0;
    crossover.reset();
    crossover.mixStereo(mixed, incoming, outgoing, progress, 3.0, 0.5f, true);
    EXPECT(std::fabs(progress - 4.0) < 1e-9);
    for (const float value : mixed) EXPECT(std::isfinite(value));
}

} // namespace

int main() {
    testGridsAndPlan();
    testCrossover();
    return ottest::report("automix_test");
}
