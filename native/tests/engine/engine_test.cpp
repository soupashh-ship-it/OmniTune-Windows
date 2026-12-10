// Engine building blocks: the PCM ring (wrap, ordering, reset) and the mix-gain maths (equal-power crossfade, preview
// isolation, guarded ReplayGain). The threaded engine itself is exercised in --test-stream against a real decode.
#include "audio/MixGains.h"
#include "audio/OggDecode.h"
#include "audio/PcmRing.h"
#include "TestHarness.h"

#include <windows.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

void testRing() {
    ot::audio::PcmRing ring;
    ring.configure(8, 1);
    EXPECT_EQ(ring.capacityFrames(), static_cast<size_t>(8));
    EXPECT_EQ(ring.freeFrames(), static_cast<size_t>(8));

    const float first[] = {1, 2, 3, 4, 5};
    EXPECT_EQ(ring.write(first, 5), static_cast<size_t>(5));
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(5));
    EXPECT_EQ(ring.freeFrames(), static_cast<size_t>(3));

    float out[8]{};
    EXPECT_EQ(ring.read(out, 2), static_cast<size_t>(2));
    EXPECT_EQ(out[0], 1.0f);
    EXPECT_EQ(out[1], 2.0f);
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(3));

    // Wrap: after reading 2 of 5 there are 5 free again, so the whole batch goes in and wraps past the end.
    const float more[] = {6, 7, 8, 9, 10};
    EXPECT_EQ(ring.write(more, 5), static_cast<size_t>(5));
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(8));
    EXPECT_EQ(ring.write(more, 5), static_cast<size_t>(0));   // full

    float all[8]{};
    EXPECT_EQ(ring.read(all, 8), static_cast<size_t>(8));
    const float expected[] = {3, 4, 5, 6, 7, 8, 9, 10};
    for (int i = 0; i < 8; ++i) EXPECT_EQ(all[i], expected[i]);

    // clear() drops everything from either side.
    EXPECT_EQ(ring.write(first, 4), static_cast<size_t>(4));
    ring.clear();
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(0));
    EXPECT_EQ(ring.read(out, 4), static_cast<size_t>(0));
    EXPECT_EQ(ring.write(first, 2), static_cast<size_t>(2));

    // Stereo ordering is preserved across the wrap.
    ot::audio::PcmRing stereo;
    stereo.configure(2, 2);
    const float frames[] = {1, 2, 3, 4};
    EXPECT_EQ(stereo.write(frames, 2), static_cast<size_t>(2));
    EXPECT_EQ(stereo.read(out, 1), static_cast<size_t>(1));
    EXPECT_EQ(out[0], 1.0f);
    EXPECT_EQ(out[1], 2.0f);
    EXPECT_EQ(stereo.write(frames, 2), static_cast<size_t>(1));   // one free frame
    float rest[4]{};
    EXPECT_EQ(stereo.read(rest, 2), static_cast<size_t>(2));
    EXPECT_EQ(rest[0], 3.0f);
    EXPECT_EQ(rest[1], 4.0f);
    EXPECT_EQ(rest[2], 1.0f);
    EXPECT_EQ(rest[3], 2.0f);
}

void testMixGains() {
    // Equal power: the squares sum to 1 across the fade, so the mix never dips.
    for (int i = 0; i <= 10; ++i) {
        const auto gains = ot::audio::crossfadeGains(static_cast<float>(i) / 10.0f);
        const float power = gains.outgoing * gains.outgoing + gains.incoming * gains.incoming;
        EXPECT(std::fabs(power - 1.0f) < 1e-5f);
    }
    const auto start = ot::audio::crossfadeGains(0.0f);
    EXPECT(std::fabs(start.outgoing - 1.0f) < 1e-6f);
    EXPECT(std::fabs(start.incoming) < 1e-6f);
    const auto end = ot::audio::crossfadeGains(1.0f);
    EXPECT(std::fabs(end.outgoing) < 1e-6f);
    EXPECT(std::fabs(end.incoming - 1.0f) < 1e-6f);

    // Preview isolation: with a preview playing the main slot is ducked, without one it is untouched.
    const auto idle = ot::audio::previewGains(false, 0.8f);
    EXPECT_EQ(idle.preview, 0.0f);
    EXPECT_EQ(idle.duckedMain, 1.0f);
    const auto active = ot::audio::previewGains(true, 0.8f);
    EXPECT_EQ(active.preview, 0.8f);
    EXPECT_EQ(active.duckedMain, 0.35f);
    const auto loud = ot::audio::previewGains(true, 5.0f);
    EXPECT_EQ(loud.preview, 4.0f);   // clamped, never unbounded

    // ReplayGain: a quiet track may be lifted up to maxBoost; a hot track is pulled down so peak*gain <= full scale.
    EXPECT(std::fabs(ot::audio::dbToLinear(0.0f) - 1.0f) < 1e-6f);
    EXPECT(std::fabs(ot::audio::dbToLinear(6.0f) - 1.9953f) < 1e-3f);
    const float lifted = ot::audio::replayGainLinear(12.0f, 0.1f, 6.0f);
    EXPECT(std::fabs(lifted - ot::audio::dbToLinear(6.0f)) < 1e-5f);   // capped at maxBoost
    const float guarded = ot::audio::replayGainLinear(6.0f, 0.95f, 6.0f);
    EXPECT(guarded * 0.95f <= 0.9661f + 1e-4f);                        // peak guard holds
    const float quiet = ot::audio::replayGainLinear(0.0f, 0.2f, 6.0f);
    EXPECT(std::fabs(quiet - 1.0f) < 1e-6f);                           // nothing to do
}

void testOggSniff() {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("omnitune-ogg-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    const auto ogg = dir / "fake.ogg";
    {
        std::ofstream out(ogg, std::ios::binary | std::ios::trunc);
        out.write("OggS\0\0\0\0junk", 12);
    }
    EXPECT(ot::audio::looksLikeOgg(ogg));
    // A file with the capture pattern but no readable stream reports an error instead of throwing.
    const auto decoded = ot::audio::decodeOggFile(ogg, 1024);
    EXPECT(!decoded.ok);
    EXPECT(!decoded.error.empty());

    const auto other = dir / "plain.bin";
    {
        std::ofstream out(other, std::ios::binary | std::ios::trunc);
        out.write("ID3\x03notogg", 10);
    }
    EXPECT(!ot::audio::looksLikeOgg(other));
    EXPECT(!ot::audio::looksLikeOgg(dir / "missing.ogg"));

    std::filesystem::remove_all(dir, ec);
}

} // namespace

int main() {
    testRing();
    testMixGains();
    testOggSniff();
    return ottest::report("engine_test");
}
