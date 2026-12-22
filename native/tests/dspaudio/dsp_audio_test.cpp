// DSP and audio-logic parity: equalizers, speech processing, spectrum, WSOLA, SmartOrder, preview windows, ReplayGain.
#include "audio/Equalizer.h"
#include "audio/ParametricEq.h"
#include "audio/ReplayGain.h"
#include "audio/SmartOrder.h"
#include "audio/Spectrum.h"
#include "audio/SpeechDsp.h"
#include "audio/TimeStretch.h"
#include "audio/TrackPreview.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <numbers>
#include <vector>

using namespace ot::audio;

namespace {

constexpr uint32_t kRate = 48000;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

std::vector<float> sine(double frequency, double amplitude, size_t frames, uint32_t channels = 1) {
    std::vector<float> out(frames * channels);
    for (size_t i = 0; i < frames; ++i) {
        const auto value = static_cast<float>(amplitude * std::sin(kTwoPi * frequency * static_cast<double>(i) / kRate));
        for (uint32_t c = 0; c < channels; ++c) out[i * channels + c] = value;
    }
    return out;
}

double rms(const std::vector<float>& samples) {
    if (samples.empty()) return 0.0;
    double sum = 0.0;
    for (const float value : samples) sum += static_cast<double>(value) * value;
    return std::sqrt(sum / static_cast<double>(samples.size()));
}

int peakBandIndex(const float* bands, int count) {
    int best = 0;
    for (int i = 1; i < count; ++i) {
        if (bands[i] > bands[best]) best = i;
    }
    return best;
}

void testEqualizer() {
    std::array<float, kEqBands> flat{};
    EXPECT_EQ(eqHeadroomDb(flat), 0.0);

    std::array<float, kEqBands> boosted{};
    boosted[5] = 6.0f;   // 1 kHz
    const double headroom = eqHeadroomDb(boosted);
    EXPECT(headroom > 5.4 && headroom < 6.6);   // the cut tracks the largest boost

    const double response = eqResponseDb(boosted, 1000.0);
    EXPECT(std::fabs(response - 6.0) < 0.6);    // the band centre really is +6 dB
    EXPECT(std::fabs(eqResponseDb(boosted, 31.0)) < 1.5);   // and far away it does not lift

    // A +6 dB band on a full-scale tone is pulled back under the ceiling by the headroom cut.
    Equalizer eq;
    EqSettings settings;
    settings.enabled = true;
    settings.gainsDb = boosted;
    eq.configure(settings, kRate, 1);
    EXPECT(eq.active());
    auto tone = sine(1000.0, 0.95, 4800);
    eq.process(tone.data(), 4800);
    float peak = 0;
    for (const float value : tone) peak = std::max(peak, std::fabs(value));
    EXPECT(peak < 1.0f);

    // Non-finite input must not latch Equalizer state to NaN forever.
    std::vector<float> dirty(256, 0.25f);
    dirty[0] = std::numeric_limits<float>::quiet_NaN();
    dirty[1] = std::numeric_limits<float>::infinity();
    eq.process(dirty.data(), dirty.size());
    for (float v : dirty) EXPECT(std::isfinite(v));
    EXPECT(std::fabs(dirty.back()) > 0.01f);
}

void testParametricEq() {
    const char* text =
        "# AutoEq profile\n"
        "Preamp: -6.3 dB\n"
        "Filter 1: ON PK Fc 105 Hz Gain 6.5 dB Q 0.70\n"
        "Filter 2: ON LSC Fc 200 Hz Gain -3.0 dB Q 0.70\n"
        "Filter 3: ON HSC Fc 8000 Hz Gain 2.0 dB Q 0.70\n"
        "Filter 4: OFF PK Fc 3000 Hz Gain 9.0 dB Q 1.00\n"
        "Filter 5: ON HPQ Fc 30 Hz Q 0.71\n";

    PeqParseInfo info;
    const auto profile = parsePeqText(text, &info);
    EXPECT(profile.has_value());
    if (!profile) return;
    EXPECT_EQ(info.filters, 4);   // the OFF filter is skipped and counted
    EXPECT_EQ(info.skipped, 1);
    EXPECT(std::fabs(profile->preampDb + 6.3f) < 0.01f);
    EXPECT(profile->enabled);
    EXPECT_EQ(profile->filters.size(), static_cast<size_t>(4));

    // Response at the first filter's centre matches its gain, and the preamp+peak guard keeps the chain under 0 dB.
    const double at105 = peqFilterResponseDb(profile->filters[0], 105.0, kRate);
    EXPECT(std::fabs(at105 - 6.5) < 1.0);
    EXPECT(peqGainDb(*profile, kRate) <= 0.001);
    EXPECT(peqPeakDb(*profile, kRate) >= 0.0);

    // Formatting round-trips through the parser.
    const std::string formatted = formatPeqText(*profile);
    const auto again = parsePeqText(formatted, nullptr);
    EXPECT(again.has_value());
    if (again) EXPECT_EQ(again->filters.size(), profile->filters.size());

    // Junk never throws, it just has nothing usable.
    EXPECT(!parsePeqText("GraphicEQ: 20 0; 100 -2\n", nullptr).has_value());

    // The processor is transparent when the profile is disabled.
    ParametricEq processor;
    PeqProfile off;
    off.enabled = false;
    processor.configure(off, kRate, 2);
    EXPECT(!processor.active());

    // Active ParametricEq recovers from NaN/Inf without latching filter state.
    processor.configure(*profile, kRate, 2);
    EXPECT(processor.active());
    std::vector<float> dirty(256 * 2, 0.25f);
    dirty[0] = std::numeric_limits<float>::quiet_NaN();
    dirty[1] = -std::numeric_limits<float>::infinity();
    processor.process(dirty.data(), 256);
    for (float v : dirty) EXPECT(std::isfinite(v));
    EXPECT(std::fabs(dirty.back()) > 0.01f);
}

void testSpeechDsp() {
    // 1 s voice, 1 s room tone, 1 s voice: the middle of the pause goes, its head and tail stay.
    const size_t second = kRate;
    const size_t total = 3 * second;
    std::vector<float> source(total, 0.0f);
    const auto voiced = sine(220.0, 0.3, second);
    std::copy(voiced.begin(), voiced.end(), source.begin());
    std::copy(voiced.begin(), voiced.end(), source.begin() + static_cast<std::ptrdiff_t>(2 * second));

    SilenceTrimmer trimmer;
    SilenceTrimmer::Params params;
    params.keepHeadMs = 150;
    params.keepTailMs = 150;
    trimmer.configure(kRate, 1, params);

    size_t fed = 0;
    auto pull = [&](float* dst, size_t frames, int64_t& first) -> size_t {
        const size_t n = std::min(frames, total - fed);
        if (n == 0) return 0;
        std::copy(source.begin() + static_cast<std::ptrdiff_t>(fed),
                  source.begin() + static_cast<std::ptrdiff_t>(fed + n), dst);
        first = static_cast<int64_t>(fed);
        fed += n;
        return n;
    };
    auto ended = [&] { return fed >= total; };

    std::vector<float> out(480);
    size_t produced = 0;
    int64_t position = -1;
    for (int guard = 0; guard < 1000; ++guard) {
        const size_t got = trimmer.process(out.data(), out.size(), position, 1.0, pull, ended);
        produced += got;
        if (got == 0 && ended() && trimmer.empty()) break;
    }
    const uint64_t dropped = trimmer.droppedTotal();
    // ~1 s of pause minus the 300 ms that stays.
    EXPECT(dropped > 25'000 && dropped < 44'000);
    EXPECT_EQ(produced + dropped, total);

    // VoiceBoost lifts a quiet voice without clipping. The lift is the +7 dB make-up minus the curve's headroom
    // guard and its -2.5 dB dip at 300 Hz, so it is a gentle raise rather than a raw +7 dB.
    VoiceBoost boost;
    boost.configure(kRate, 1);
    auto quiet = sine(300.0, 0.02, kRate);
    const double before = rms(quiet);
    boost.process(quiet.data(), kRate);
    const double after = rms(quiet);
    EXPECT(after > before * 1.05);
    float peak = 0;
    for (const float value : quiet) peak = std::max(peak, std::fabs(value));
    EXPECT(peak <= 1.0f);
    EXPECT(boost.reductionDb() >= 0.0);

    // A loud voice is compressed: the soft-knee detector reports gain reduction once it settles.
    VoiceBoost loud;
    loud.configure(kRate, 1);
    auto speech = sine(500.0, 0.6, kRate);
    loud.process(speech.data(), kRate);
    EXPECT(loud.reductionDb() > 0.5);
    float loudPeak = 0;
    for (const float value : speech) loudPeak = std::max(loudPeak, std::fabs(value));
    EXPECT(loudPeak <= 1.0f);
}

void testSpectrum() {
    Spectrum spectrum;
    spectrum.setSampleRate(kRate);
    const auto tone = sine(1000.0, 0.5, Spectrum::kSize * 2);
    spectrum.push(tone.data(), Spectrum::kSize * 2, 1);

    float bands[16]{};
    spectrum.compute(bands, 16);
    const int band = peakBandIndex(bands, 16);
    // 1 kHz sits ~9 bands into a 20 Hz .. 20 kHz log scale.
    EXPECT(band >= 7 && band <= 11);
    EXPECT(bands[band] > 0.25f);

    float snapshot[64]{};
    const uint64_t count = spectrum.snapshot(snapshot, 64);
    EXPECT_EQ(count, static_cast<uint64_t>(Spectrum::kSize * 2));
}

void testTimeStretch() {
    TimeStretch stretch;
    stretch.configure(kRate, 1);
    EXPECT_EQ(TimeStretch::kMaxTempo, 3.0);
    stretch.setTempo(10.0);
    EXPECT_EQ(stretch.tempo(), TimeStretch::kMaxTempo);
    stretch.setTempo(2.0);

    const size_t inputFrames = kRate * 2;
    size_t fed = 0;
    auto pull = [&](float* dst, size_t frames, int64_t& first) -> size_t {
        const size_t n = std::min(frames, inputFrames - fed);
        if (n == 0) return 0;
        for (size_t i = 0; i < n; ++i) {
            dst[i] = static_cast<float>(0.2 * std::sin(kTwoPi * 440.0 * static_cast<double>(fed + i) / kRate));
        }
        first = static_cast<int64_t>(fed);
        fed += n;
        return n;
    };
    auto ended = [&] { return fed >= inputFrames; };

    std::vector<float> out(480);
    size_t produced = 0;
    int64_t position = -1;
    bool monotonic = true;
    int64_t last = -1;
    for (int guard = 0; guard < 4000; ++guard) {
        const size_t got = stretch.process(out.data(), out.size(), position, pull, ended);
        if (got == 0 && ended() && stretch.empty()) break;
        if (got > 0 && position >= 0) {
            if (last >= 0 && position < last) monotonic = false;
            last = position;
        }
        produced += got;
    }
    EXPECT(produced > 0);
    // At 2x the output is about half the input.
    EXPECT(produced > inputFrames / 3 && produced < (inputFrames * 3) / 5);
    EXPECT(monotonic);
}

void testSmartOrder() {
    int number = 0;
    char letter = 0;
    EXPECT(parseCamelot("8A", number, letter));
    EXPECT_EQ(number, 8);
    EXPECT_EQ(letter, 'A');
    EXPECT(parseCamelot(" 12b ", number, letter));
    EXPECT_EQ(number, 12);
    EXPECT(!parseCamelot("13A", number, letter));
    EXPECT(!parseCamelot("8C", number, letter));
    EXPECT(!parseCamelot("", number, letter));

    SmartTrack a;
    a.camelot = "8A";
    SmartTrack b;
    b.camelot = "11A";   // the octave-equivalent neighbour wheel position
    EXPECT_EQ(camelotDistance(a, b), 3);
    SmartTrack c;
    c.camelot = "8B";
    EXPECT_EQ(camelotDistance(a, c), 1);
    SmartTrack unknown;
    EXPECT_EQ(camelotDistance(a, unknown), 4);

    EXPECT(std::fabs(octaveFoldedBpmCost(128.0, 128.0)) < 1e-9);
    EXPECT(octaveFoldedBpmCost(128.0, 64.0) < 1e-6);   // folded
    EXPECT(std::fabs(octaveFoldedBpmCost(0.0, 128.0) - 0.35) < 1e-9);

    EXPECT(std::fabs(energyArcTarget(0.0) - 0.15) < 1e-9);
    EXPECT(std::fabs(energyArcTarget(0.62) - 1.00) < 1e-6);
    EXPECT(std::fabs(energyArcTarget(1.0) - 0.50) < 1e-6);

    EXPECT_EQ(countMinimumMoves({0, 1, 2, 3}), 0);
    EXPECT_EQ(countMinimumMoves({3, 2, 1, 0}), 3);   // LIS is a single element, so three tracks moved

    // A deliberately jumbled playlist gets cheaper and keeps every track exactly once.
    std::vector<SmartTrack> tracks;
    const char* keys[] = {"1A", "8A", "3B", "11A", "6B", "8B"};
    const double energies[] = {0.9, 0.2, 0.5, 0.35, 0.7, 0.1};
    const double bpms[] = {174.0, 87.0, 128.0, 130.0, 140.0, 128.0};
    for (int i = 0; i < 6; ++i) {
        SmartTrack track;
        track.camelot = keys[i];
        track.energy = energies[i];
        track.bpm = bpms[i];
        tracks.push_back(track);
    }
    const SmartOrderResult result = optimize(tracks);
    EXPECT_EQ(result.order.size(), tracks.size());
    std::vector<bool> seen(tracks.size(), false);
    for (const int index : result.order) {
        EXPECT(index >= 0 && index < static_cast<int>(tracks.size()));
        if (index >= 0 && index < static_cast<int>(tracks.size())) {
            EXPECT(!seen[static_cast<size_t>(index)]);
            seen[static_cast<size_t>(index)] = true;
        }
    }
    EXPECT(result.afterCost <= result.beforeCost + 1e-9);
    EXPECT(result.movedCount >= 0);

    // bpm.json survives a reload and merges entries.
    const auto dir = std::filesystem::temp_directory_path() / ("omnitune-bpm-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto file = dir / "bpm.json";
    EXPECT(!readBpmEntry(file, "track-1").has_value());
    EXPECT(recordBpm(file, "track-1", 128.0, "8A"));
    EXPECT(recordBpm(file, "track-2", 90.0, "3B"));
    const auto entry = readBpmEntry(file, "track-1");
    EXPECT(entry.has_value());
    if (entry) {
        EXPECT(std::fabs(entry->bpm - 128.0) < 1e-9);
        EXPECT_EQ(entry->camelot, std::string("8A"));
    }
    EXPECT_EQ(bpmEntryCount(file), static_cast<size_t>(2));
    EXPECT(recordBpm(file, "track-1", 130.0, "9A"));   // overwrite keeps the other entry
    const auto updated = readBpmEntry(file, "track-1");
    EXPECT(updated && std::fabs(updated->bpm - 130.0) < 1e-9);
    EXPECT_EQ(bpmEntryCount(file), static_cast<size_t>(2));
    EXPECT(!recordBpm(file, "track-3", 0.0, "8A"));    // no BPM, no entry

    // The on-disk shape matches v0.2.1 BpmService (a JSON array of camelCase records).
    const auto savedText = ot::core::readFileUtf8(file);
    EXPECT(savedText.has_value());
    if (savedText) {
        const auto saved = nlohmann::json::parse(*savedText, nullptr, false);
        EXPECT(saved.is_array());
        if (saved.is_array() && !saved.empty()) {
            EXPECT(saved[0].contains("trackId"));
            EXPECT(saved[0].contains("camelotKey"));
            EXPECT(saved[0].contains("updatedAtUnix"));
        }
    }

    // Existing v0.2.1 tag entries remain authoritative when the native analyzer writes another result.
    const auto compatible = dir / "compatible.json";
    EXPECT(ot::core::writeFileUtf8(compatible,
        R"([{"trackId":"tagged","bpm":91.0,"musicalKey":"F maj","camelotKey":"7B","energy":0.7,"source":"tag","updatedAtUnix":1}])"));
    EXPECT(!recordBpm(compatible, "tagged", 130.0, "9A"));
    const auto tagEntry = readBpmEntry(compatible, "tagged");
    EXPECT(tagEntry && std::fabs(tagEntry->bpm - 91.0) < 1e-9);
    EXPECT(tagEntry && tagEntry->camelot == "7B");
    EXPECT(recordBpm(compatible, "analysis", 120.0, "8B"));
    EXPECT_EQ(bpmEntryCount(compatible), static_cast<size_t>(2));

    // Files written by the early native prototype are migrated on the next write, preserving all known BPMs.
    const auto legacy = dir / "legacy.json";
    EXPECT(ot::core::writeFileUtf8(legacy,
        R"({"version":1,"tracks":{"old-track":{"bpm":99.0,"camelot":"2A"}}})"));
    EXPECT(recordBpm(legacy, "new-track", 128.0, "8A"));
    const auto oldEntry = readBpmEntry(legacy, "old-track");
    EXPECT(oldEntry && std::fabs(oldEntry->bpm - 99.0) < 1e-9);
    EXPECT(oldEntry && oldEntry->camelot == "2A");
    const auto migratedText = ot::core::readFileUtf8(legacy);
    EXPECT(migratedText && nlohmann::json::parse(*migratedText, nullptr, false).is_array());
    std::filesystem::remove_all(dir, ec);
}

void testPreview() {
    EXPECT_EQ(computePreviewStartMs(25'000), static_cast<int64_t>(0));    // short track: no preview
    EXPECT_EQ(computePreviewStartMs(30'000), static_cast<int64_t>(0));

    // 200 s -> 35% = 70 s, and the 20 s window still fits.
    EXPECT_EQ(computePreviewStartMs(200'000), static_cast<int64_t>(70'000));
    EXPECT_EQ(previewLengthMs(200'000, 70'000), kPreviewLimitMs);

    // A sponsor segment over the 70 s mark pushes the start past its end (+500 ms), all within the track.
    const std::vector<SkipSegment> sponsor{{60'000, 80'000}};
    EXPECT_EQ(computePreviewStartMs(200'000, sponsor), static_cast<int64_t>(80'500));

    // A segment that runs to the end forces the window back before it.
    const std::vector<SkipSegment> tail{{60'000, 195'000}};
    const int64_t start = computePreviewStartMs(200'000, tail);
    EXPECT_EQ(start, static_cast<int64_t>(40'000));
    EXPECT_EQ(previewLengthMs(200'000, start), kPreviewLimitMs);

    // 35% of 60 s is 21 s, and the 20 s window still fits inside the track.
    EXPECT_EQ(computePreviewStartMs(60'000), static_cast<int64_t>(21'000));
    EXPECT_EQ(previewLengthMs(60'000, 21'000), kPreviewLimitMs);

    // Just over the short-song threshold: integer 35% (as v0.2.1 computes it) still fits a full window.
    EXPECT_EQ(computePreviewStartMs(31'000), static_cast<int64_t>(10'850));
    EXPECT_EQ(previewLengthMs(31'000, 10'850), kPreviewLimitMs);
}

void testReplayGainParsing() {
    namespace rg = ot::audio::replaygain;
    EXPECT(rg::parseGain("-6.54 dB") && std::fabs(*rg::parseGain("-6.54 dB") + 6.54f) < 0.01f);
    EXPECT(rg::parseGain("+1.20 dB") && std::fabs(*rg::parseGain("+1.20 dB") - 1.20f) < 0.01f);
    EXPECT(rg::parseGain("-6,54dB") && std::fabs(*rg::parseGain("-6,54dB") + 6.54f) < 0.01f);
    EXPECT(rg::parseGain(" 3 ").has_value());
    EXPECT(!rg::parseGain("loud"));
    EXPECT(!rg::parseGain("999 dB"));   // implausible
}

} // namespace

int main() {
    testEqualizer();
    testParametricEq();
    testSpeechDsp();
    testSpectrum();
    testTimeStretch();
    testSmartOrder();
    testPreview();
    testReplayGainParsing();
    return ottest::report("dsp_audio_test");
}
