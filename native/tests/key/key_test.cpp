#include "TestHarness.h"

#include "audio/Key.h"
#include "audio/KeyNotation.h"
#include "audio/SmartOrder.h"

#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>

namespace {

namespace key = ot::audio::key;
namespace fs = std::filesystem;

std::vector<float> synthChord(const std::vector<double>& freqs, uint32_t rate, double seconds) {
    const std::size_t n = static_cast<std::size_t>(rate * seconds);
    std::vector<float> pcm(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(rate);
        double sample = 0.0;
        for (double f : freqs) {
            sample += 0.55 * std::sin(2.0 * std::numbers::pi * f * t);
            sample += 0.25 * std::sin(2.0 * std::numbers::pi * (2.0 * f) * t);
            sample += 0.12 * std::sin(2.0 * std::numbers::pi * (3.0 * f) * t);
        }
        pcm[i] = static_cast<float>(sample / (static_cast<double>(freqs.size()) * 1.1));
    }
    return pcm;
}

double midiToHz(double midi) {
    return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0);
}

void testKeyNotationConversions() {
    for (int k = 0; k < key::kCount; ++k) {
        const std::string cam = key::camelot(k);
        const std::string nm = key::name(k);
        const std::string ok = key::openKey(k);
        const std::string mus = key::musical(k);
        EXPECT_EQ(key::parse(cam), k);
        EXPECT_EQ(key::parse(nm), k);
        EXPECT_EQ(key::parse(ok), k);
        EXPECT_EQ(key::parse(mus), k);
        EXPECT_EQ(key::relative(key::relative(k)), k);
    }

    const int cMaj = key::make(0, false);
    const int aMin = key::make(9, true);
    EXPECT_EQ(key::camelot(cMaj), std::string("8B"));
    EXPECT_EQ(key::openKey(cMaj), std::string("1d"));
    EXPECT_EQ(key::camelot(aMin), std::string("8A"));
    EXPECT_EQ(key::openKey(aMin), std::string("1m"));
    EXPECT_EQ(key::relative(cMaj), aMin);
    EXPECT(key::compatible(cMaj, aMin));
    EXPECT(key::compatible(cMaj, key::make(7, false))); // G major = 9B
    EXPECT(key::harmonicCost(cMaj, cMaj) == 0.0f);
    EXPECT(key::harmonicCost(cMaj, key::make(6, false)) > 0.5f);

    EXPECT_EQ(key::formatForNotation("8A", "", "camelot"), std::string("8A"));
    EXPECT_EQ(key::formatForNotation("8A", "", "musical"), std::string("Am"));
    EXPECT_EQ(key::formatForNotation("8A", "", "openkey"), std::string("1m"));
    EXPECT_EQ(key::formatForNotation("8A", "", "both"), std::string("8A/Am"));
    EXPECT_EQ(key::formatForNotation("", "F#m", "openkey"), std::string("4m"));
    EXPECT_EQ(key::parse("o"), key::kNone);
    EXPECT_EQ(key::parse("F\xE2\x99\xAF minor"), key::make(6, true));
}

void testSyntheticChordDetection() {
    constexpr uint32_t kRate = 11025;
    // A minor: A2(45), A3(57), C4(60), E4(64)
    const auto aMinPcm = synthChord({midiToHz(45), midiToHz(57), midiToHz(60), midiToHz(64)}, kRate, 6.0);
    const auto aMinRes = key::analyze(aMinPcm.data(), aMinPcm.size(), kRate);
    EXPECT_EQ(aMinRes.key.key, key::make(9, true));
    EXPECT(aMinRes.key.confidence >= key::kMinCorrelation);
    EXPECT(aMinRes.energy >= 0.0 && aMinRes.energy <= 1.0);

    // C major: C3(48), C4(60), E4(64), G4(67)
    const auto cMajPcm = synthChord({midiToHz(48), midiToHz(60), midiToHz(64), midiToHz(67)}, kRate, 6.0);
    const auto cMajRes = key::analyze(cMajPcm.data(), cMajPcm.size(), kRate);
    EXPECT_EQ(cMajRes.key.key, key::make(0, false));
    EXPECT(cMajRes.key.confidence >= key::kMinCorrelation);

    // F# minor: F#2(42), F#3(54), A3(57), C#4(61)
    const auto fsMinPcm = synthChord({midiToHz(42), midiToHz(54), midiToHz(57), midiToHz(61)}, kRate, 6.0);
    const auto fsMinRes = key::analyze(fsMinPcm.data(), fsMinPcm.size(), kRate);
    EXPECT_EQ(fsMinRes.key.key, key::make(6, true));

    // Too short buffer -> no key, no energy.
    const auto shortPcm = synthChord({midiToHz(48), midiToHz(60)}, kRate, 1.0);
    const auto shortRes = key::analyze(shortPcm.data(), shortPcm.size(), kRate);
    EXPECT_EQ(shortRes.key.key, key::kNone);
    EXPECT(shortRes.energy < 0.0);
}

void testBpmStoreKeyAndEnergyRoundTrip() {
    const fs::path dir = fs::temp_directory_path() / L"ot-key-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path bpmFile = dir / L"bpm.json";
    EXPECT(ot::audio::recordBpm(bpmFile, "track:1", 124.5, "8A", "", 0.72));
    const auto entry = ot::audio::readBpmEntry(bpmFile, "track:1");
    EXPECT(entry.has_value());
    EXPECT(std::abs(entry->bpm - 124.5) < 0.01);
    EXPECT_EQ(entry->camelot, std::string("8A"));
    EXPECT_EQ(entry->musicalKey, std::string("Am"));
    EXPECT(std::abs(entry->energy - 0.72) < 0.01);

    EXPECT(ot::audio::recordBpm(bpmFile, "track:2", 98.0, "", "F#m", 0.41));
    const auto entry2 = ot::audio::readBpmEntry(bpmFile, "track:2");
    EXPECT(entry2.has_value());
    EXPECT_EQ(entry2->camelot, std::string("11A"));
    EXPECT_EQ(entry2->musicalKey, std::string("F#m"));
    fs::remove_all(dir, ec);
}

} // namespace

int main() {
    testKeyNotationConversions();
    testSyntheticChordDetection();
    testBpmStoreKeyAndEnergyRoundTrip();
    return ottest::report("key_test");
}
