// Engine building blocks and the real thing: the PCM ring, the mix-gain maths, real Ogg/Opus fixtures decoded to PCM,
// and the multi-slot engine (dual-track crossfade, preview ducking, speech trimming).
//
// The fixtures are committed because this build vendors libopus' decoder only (no encoder sources); they were produced
// with libopus through ffmpeg (48 kHz stereo, 96 kbps) so OggDecode is still exercised on real Opus packets.
#include "audio/AudioEngine.h"
#include "audio/MixGains.h"
#include "audio/OggDecode.h"
#include "audio/PcmRing.h"
#include "audio/SpeechDsp.h"
#include "TestHarness.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#ifndef OT_FIXTURES_DIR
#define OT_FIXTURES_DIR "tests/fixtures"
#endif

namespace {

namespace fs = std::filesystem;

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

double rmsOf(const std::vector<float>& samples) {
    if (samples.empty()) return 0.0;
    double sum = 0.0;
    for (const float value : samples) sum += static_cast<double>(value) * value;
    return std::sqrt(sum / static_cast<double>(samples.size()));
}

// Pulls `frames` frames out of the engine, sleeping while the decode ring refills.
std::vector<float> pull(ot::audio::AudioEngine& engine, size_t frames, size_t channels, int maxAttempts = 4000) {
    std::vector<float> block(480 * channels, 0.0f);
    std::vector<float> out;
    out.reserve(frames * channels);
    size_t total = 0;
    for (int attempt = 0; attempt < maxAttempts && total < frames; ++attempt) {
        // Read in 10 ms blocks, like a device callback: a single huge read would jump a crossfade.
        const size_t want = std::min<size_t>(480, frames - total);
        const size_t got = engine.read(block.data(), want);
        if (got == 0) {
            ::Sleep(1);
            continue;
        }
        out.insert(out.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(got * channels));
        total += got;
        ::Sleep(1);   // let the decode worker refill both rings between blocks
    }
    return out;
}

const fs::path fixtures() { return fs::path(OT_FIXTURES_DIR); }

void testOggDecode() {
    const auto file = fixtures() / "tone440.ogg";
    EXPECT(fs::exists(file));
    EXPECT(ot::audio::looksLikeOgg(file));

    const auto decoded = ot::audio::decodeOggFile(file);
    EXPECT(decoded.ok);
    EXPECT(decoded.isOpus);
    EXPECT_EQ(decoded.sampleRate, static_cast<uint32_t>(48000));
    EXPECT_EQ(decoded.channels, static_cast<uint32_t>(2));
    EXPECT(decoded.frames > 180000 && decoded.frames <= 192000);   // 4 s at 48 kHz
    EXPECT(decoded.peak > 0.4f && decoded.peak < 0.6f);
    EXPECT(decoded.rms > 0.3 && decoded.rms < 0.4);   // a 0.5 sine is 0.354 RMS

    // The same bytes through the engine: real decode into the ring, then the gain stage.
    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24000, 2);
    EXPECT(pcm.size() >= 20000);
    EXPECT(rmsOf(pcm) > 0.3 && rmsOf(pcm) < 0.4);
    engine.close();
}

void testDeviceEqHotSwap() {
    const auto file = fixtures() / "tone440.ogg";
    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.setVolume(1.0f);
    engine.play();
    const double baseline = rmsOf(pull(engine, 4800, 2));
    EXPECT(baseline > 0.3 && baseline < 0.4);

    ot::audio::PeqProfile headphones;
    headphones.enabled = true;
    headphones.filters = {{ot::audio::PeqType::Peaking, 440.0f, -24.0f, 3.0f}};
    ot::audio::PeqProfile speakers;
    speakers.enabled = true;
    speakers.filters = {{ot::audio::PeqType::HighPass, 80.0f, 0.0f, 0.7071f}};
    engine.setDeviceEqProfiles({{L"headphones", headphones}, {L"speakers", speakers}});

    engine.setOutputDeviceId(L"headphones");
    const double headphoneRms = rmsOf(pull(engine, 9600, 2));
    EXPECT(headphoneRms < baseline * 0.25);

    // Changing the selected output key while the engine runs applies the second device's curve on the next block.
    engine.setOutputDeviceId(L"speakers");
    const double speakerRms = rmsOf(pull(engine, 9600, 2));
    EXPECT(speakerRms > baseline * 0.75);
    engine.close();
}

void testEngineMp4() {
    const auto file = fixtures() / "tone440.m4a";
    EXPECT(fs::exists(file));

    ot::audio::AudioEngine engine;
    std::string error;
    if (!engine.open(file, &error)) {
        std::fprintf(stderr, "mp4 engine open failed: %s\n", error.c_str());
        EXPECT(false);
        return;
    }
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 9600, 2);
    EXPECT(pcm.size() >= 8000);
    EXPECT(rmsOf(pcm) > 0.3 && rmsOf(pcm) < 0.4);

    // The MF source seeks; the engine keeps decoding the same 48 kHz stereo format.
    engine.seekMs(1000);
    const auto after = pull(engine, 4800, 2);
    EXPECT(after.size() >= 4000);
    EXPECT(engine.positionMs() >= 1000);
    engine.close();
}

void testEngineCrossfade() {
    const auto first = fixtures() / "tone440.ogg";
    const auto second = fixtures() / "tone660.ogg";

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(first, &error));
    engine.setVolume(1.0f);
    engine.play();

    const auto before = pull(engine, 9600, 2);   // 200 ms of the outgoing track only
    const double baseline = rmsOf(before);
    EXPECT(baseline > 0.3 && baseline < 0.4);

    EXPECT(engine.beginCrossfade(second, 500, &error));
    EXPECT(engine.crossfading());
    const auto during = pull(engine, 28800, 2);   // 600 ms: all of the ramp plus its end
    const double duringRms = rmsOf(during);
    // Two different tones through an equal-power ramp keep the power constant: no dip in the middle.
    EXPECT(duringRms > baseline * 0.8 && duringRms < baseline * 1.2);
    EXPECT(!engine.crossfading());               // the incoming track is the main one now

    // After the hand-over the 660 Hz track keeps playing.
    const auto after = pull(engine, 9600, 2);
    EXPECT(rmsOf(after) > 0.3);
    engine.close();
}

void testPreviewDucking() {
    const auto main = fixtures() / "tone440.ogg";
    const auto silent = fixtures() / "silence.ogg";

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(main, &error));
    engine.setVolume(1.0f);
    engine.play();

    const double baseline = rmsOf(pull(engine, 9600, 2));
    EXPECT(baseline > 0.3 && baseline < 0.4);

    // A silent preview isolates the ducking: the main slot runs at 35% while it is audible.
    EXPECT(engine.startPreview(silent, 0, 1.0f, &error));
    EXPECT(engine.previewActive());
    const double ducked = rmsOf(pull(engine, 14400, 2));
    EXPECT(ducked > baseline * 0.25 && ducked < baseline * 0.45);

    engine.stopPreview();
    EXPECT(!engine.previewActive());
    const double restored = rmsOf(pull(engine, 9600, 2));
    EXPECT(restored > baseline * 0.9 && restored < baseline * 1.1);
    engine.close();
}

void testEngineSpeechTrimming() {
    const auto file = fixtures() / "voice.ogg";   // 0.4 s speech, 1.2 s pause, 0.4 s speech

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.setVolume(1.0f);
    ot::audio::SpeechDsp speech;
    speech.trimSilence = true;
    engine.setSpeech(speech);
    engine.play();

    // Reading real time would not walk past the trimmed pause, so keep reading until the source ends.
    std::vector<float> block(960 * 2, 0.0f);
    int idle = 0;
    for (int attempt = 0; attempt < 6000 && idle < 40; ++attempt) {
        const size_t got = engine.read(block.data(), 960);
        if (got == 0) {
            ++idle;
            ::Sleep(1);
        } else {
            idle = 0;
        }
    }
    const auto stats = engine.stats();
    // The middle 1.2 s pause keeps 150 ms at each end: about 0.9 s = 43,200 frames go.
    EXPECT(stats.speechFramesDropped > 20000);
    EXPECT(stats.speechFramesDropped < 52000);
    engine.close();
}

void testOggSniff() {
    const auto dir = fs::temp_directory_path() / ("omnitune-ogg-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(dir, ec);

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
    testOggDecode();
    testDeviceEqHotSwap();
    testEngineMp4();
    testEngineCrossfade();
    testPreviewDucking();
    testEngineSpeechTrimming();
    testOggSniff();
    return ottest::report("engine_test");
}
