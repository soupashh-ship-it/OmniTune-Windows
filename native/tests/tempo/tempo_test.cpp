// Onset-grid tempo estimation and the Media Foundation PCM analysis path.
#include "audio/Tempo.h"
#include "audio/SmartOrder.h"
#include "TestHarness.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <vector>

#ifndef OT_FIXTURES_DIR
#define OT_FIXTURES_DIR "tests/fixtures"
#endif

namespace {

constexpr uint32_t kRate = ot::audio::tempo::kRate;

void writeU16(std::ofstream& out, uint16_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

void writeU32(std::ofstream& out, uint32_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff),
                          static_cast<char>((value >> 16) & 0xff), static_cast<char>((value >> 24) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

std::vector<float> clickTrack(double bpm, double seconds) {
    const size_t frames = static_cast<size_t>(seconds * kRate);
    std::vector<float> samples(frames, 0.0f);
    const size_t period = static_cast<size_t>(std::llround(60.0 * kRate / bpm));
    for (size_t beat = 0; beat < frames; beat += period) {
        const size_t end = std::min(frames, beat + static_cast<size_t>(kRate / 12));
        for (size_t i = beat; i < end; ++i) {
            const double t = static_cast<double>(i - beat) / kRate;
            const double envelope = std::exp(-t * 38.0);
            const double click = 0.48 * std::sin(2.0 * std::numbers::pi * 1200.0 * t);
            const double kick = 0.42 * std::sin(2.0 * std::numbers::pi * 72.0 * t) * std::exp(-t * 18.0);
            samples[i] += static_cast<float>((click + kick) * envelope);
        }
    }
    return samples;
}

std::filesystem::path makeWav() {
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path() /
                      ("OmniTune-tempo-mf-" + std::to_string(::GetCurrentProcessId()) + ".wav");
    std::error_code ec;
    fs::remove(file, ec);

    constexpr uint32_t rate = 48000;
    constexpr uint16_t channels = 1;
    constexpr uint16_t bits = 16;
    constexpr uint32_t frames = rate * 20;
    constexpr uint32_t dataSize = frames * channels * (bits / 8);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write("RIFF", 4);
    writeU32(out, 36 + dataSize);
    out.write("WAVEfmt ", 8);
    writeU32(out, 16);
    writeU16(out, 1);
    writeU16(out, channels);
    writeU32(out, rate);
    writeU32(out, rate * channels * (bits / 8));
    writeU16(out, channels * (bits / 8));
    writeU16(out, bits);
    out.write("data", 4);
    writeU32(out, dataSize);
    for (uint32_t i = 0; i < frames; ++i) {
        constexpr uint32_t beatPeriod = rate / 2;
        const double t = static_cast<double>(i % beatPeriod) / rate;
        const double envelope = std::exp(-t * 38.0);
        const double sample = (0.48 * std::sin(2.0 * std::numbers::pi * 1200.0 * t) +
                               0.42 * std::sin(2.0 * std::numbers::pi * 72.0 * t) * std::exp(-t * 18.0)) * envelope;
        const auto pcm = static_cast<int16_t>(std::lround(sample * 32767.0));
        writeU16(out, static_cast<uint16_t>(pcm));
    }
    return file;
}

void testSyntheticTempo() {
    const auto samples = clickTrack(120.0, 32.0);
    const auto result = ot::audio::tempo::estimate(samples.data(), samples.size(), kRate);
    EXPECT(result.bpm >= 118.0 && result.bpm <= 122.0);
    EXPECT(result.confidence > 0.08);

    const std::vector<float> silence(kRate * 10, 0.0f);
    EXPECT_EQ(ot::audio::tempo::estimate(silence.data(), silence.size(), kRate).bpm, 0.0);

    double frameRate = -1.0;
    EXPECT(ot::audio::tempo::onsetEnvelope(nullptr, 1000, kRate, frameRate).empty());
    EXPECT_EQ(frameRate, 0.0);
}

void testMediaFoundationDecode() {
    namespace fs = std::filesystem;
    const fs::path file = makeWav();
    size_t callbackFrames = 0;
    uint32_t callbackRate = 0;
    const auto result = ot::audio::tempo::analyzeFile(
        file.wstring(), "audio/wav", 30.0, nullptr,
        [&](const float* mono, size_t frames, uint32_t rate) {
            EXPECT(mono != nullptr);
            callbackFrames = frames;
            callbackRate = rate;
        });
    EXPECT(result.ok);
    EXPECT(result.error.empty());
    EXPECT(result.seconds >= 19.9 && result.seconds <= 20.1);
    EXPECT_EQ(callbackRate, kRate);
    EXPECT(callbackFrames >= kRate * 19 && callbackFrames <= kRate * 20 + 100);
    EXPECT(result.tempo.bpm >= 118.0 && result.tempo.bpm <= 122.0);

    const auto bpmStore = file.parent_path() / "OmniTune-tempo-mf-bpm.json";
    std::error_code ec;
    fs::remove(bpmStore, ec);
    const auto now = ot::audio::tempo::analyzeNow("mf-test-track", file, bpmStore);
    EXPECT(now.analysis.ok);
    EXPECT(now.stored);
    const auto saved = ot::audio::readBpmEntry(bpmStore, "mf-test-track");
    EXPECT(saved && saved->bpm >= 118.0 && saved->bpm <= 122.0);

    std::atomic<bool> cancel{true};
    const auto cancelled = ot::audio::tempo::analyzeFile(file.wstring(), "audio/wav", 30.0, &cancel);
    EXPECT(!cancelled.ok);
    EXPECT_EQ(cancelled.error, std::string("cancelled"));

    fs::remove(file, ec);
    EXPECT(!ec);
    fs::remove(bpmStore, ec);
    EXPECT(!ec);
}

void testOggStreamingDecode() {
    const std::filesystem::path file = std::filesystem::path(OT_FIXTURES_DIR) / "tone440.ogg";
    const auto head = ot::audio::tempo::decodeExcerpt(file.wstring(), "audio/ogg", 2.0,
                                                       ot::audio::tempo::ExcerptRegion::Beginning);
    const auto tail = ot::audio::tempo::decodeExcerpt(file.wstring(), "audio/ogg", 2.0,
                                                       ot::audio::tempo::ExcerptRegion::Ending);
    EXPECT(head.ok && tail.ok);
    EXPECT_EQ(head.sampleRate, static_cast<uint32_t>(48000));
    EXPECT(head.durationSeconds >= 3.8 && head.durationSeconds <= 4.1);
    EXPECT(head.mono.size() >= 95000 && head.mono.size() <= 97000);
    EXPECT_EQ(tail.mono.size(), head.mono.size());

    size_t callbackFrames = 0;
    uint32_t callbackRate = 0;
    const auto result = ot::audio::tempo::analyzeFile(
        file.wstring(), "audio/ogg", 30.0, nullptr,
        [&](const float* mono, size_t frames, uint32_t rate) {
            EXPECT(mono != nullptr);
            callbackFrames = frames;
            callbackRate = rate;
        });
    EXPECT(!result.ok);
    EXPECT_EQ(result.error, std::string("too short"));
    EXPECT(result.seconds >= 3.8 && result.seconds <= 4.1);
    EXPECT_EQ(callbackRate, static_cast<uint32_t>(0));   // callback waits until the minimum 8 s analysis window
    EXPECT_EQ(callbackFrames, static_cast<size_t>(0));
}

} // namespace

int main() {
    testSyntheticTempo();
    testMediaFoundationDecode();
    testOggStreamingDecode();
    return ottest::report("tempo_test");
}
