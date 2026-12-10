// Mirrors v0.2.1 Dsp_EqHeadroomAndLimiterProtectAgainstClipping and Dsp_WsolaSupportsUpToThreeTimesTempo.
#include "audio/Dsp.h"
#include "TestHarness.h"

#include <cmath>
#include <vector>

using namespace ot::audio;

int main() {
    // ---- EQ headroom: a +6 dB band must attenuate the preamp, flat must not ----
    const double headroom = Equalizer10Band::computeHeadroomDb({0, 0, 6, 0, 0, 0, 0, 0, 0, 0});
    EXPECT(headroom < 0.0);
    EXPECT(headroom > -12.0);

    const double flat = Equalizer10Band::computeHeadroomDb({0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    EXPECT(flat > -0.01);   // -0.0 for a perfectly flat curve

    // ---- Look-ahead limiter: a 4.0-amplitude sine must come out bounded ----
    LookAheadLimiter limiter(48000);
    limiter.configure(48000);
    EXPECT_EQ(limiter.latencyFrames(), 240);   // 5 ms @ 48 kHz

    std::vector<float> samples(2048);
    for (size_t i = 0; i < samples.size(); ++i) samples[i] = 4.0f * std::sin(static_cast<float>(i) * 0.05f);
    limiter.process(samples);

    float maxAbs = 0.0f;
    for (const float value : samples) maxAbs = std::max(maxAbs, std::abs(value));
    EXPECT(maxAbs >= 0.01f);
    EXPECT(maxAbs <= 1.01f);
    EXPECT(maxAbs <= LookAheadLimiter::kCeilingLinear + 1e-4f);

    // ---- WSOLA tempo ceiling ----
    WsolaTimeStretch stretch(44100, 2);
    stretch.setTempo(3.0);
    EXPECT(std::abs(stretch.tempo() - 3.0) < 1e-9);
    stretch.setTempo(4.5);
    EXPECT(std::abs(stretch.tempo() - 3.0) < 1e-9);
    stretch.setTempo(0.1);
    EXPECT(std::abs(stretch.tempo() - 0.5) < 1e-9);

    // Unity tempo passes samples through unchanged.
    stretch.setTempo(1.0);
    std::vector<float> input(480 * 2);
    for (size_t i = 0; i < input.size(); ++i) input[i] = static_cast<float>(i % 100) / 100.0f;
    stretch.push(input);
    std::vector<float> output(480 * 2, 0.0f);
    const size_t frames = stretch.read(output);
    EXPECT_EQ(frames, static_cast<size_t>(480));
    EXPECT_EQ(output[0], input[0]);
    EXPECT_EQ(output[input.size() - 1], input[input.size() - 1]);

    return ottest::report("dsp_test");
}
