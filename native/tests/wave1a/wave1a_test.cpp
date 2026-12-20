#include "TestHarness.h"

#include "audio/Dsp.h"
#include "audio/PlaybackController.h"
#include "core/Settings.h"
#include "core/SleepTimer.h"
#include "core/SponsorBlock.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

using ot::audio::PlaybackController;
using ot::audio::WsolaTimeStretch;
using ot::core::Settings;
using ot::core::SleepTimer;
using ot::core::SleepTimerMode;
using ot::core::SponsorBlock;

void testWsolaTimeStretch() {
    constexpr int kRate = 48000;
    constexpr int kCh = 2;
    constexpr size_t kFrames = 24000; // 0.5 s stereo sine wave

    // 1.0x bypass must append cleanly without wiping unread output.
    {
        WsolaTimeStretch ts(kRate, kCh);
        ts.setTempo(1.0);
        std::vector<float> a(200 * kCh, 0.25f);
        std::vector<float> b(150 * kCh, -0.25f);
        ts.push(a);
        ts.push(b);
        EXPECT(ts.availableOutputFrames() == 350);
        std::vector<float> out(350 * kCh, 0.0f);
        const size_t got = ts.read(out);
        EXPECT(got == 350);
        EXPECT(std::abs(out[0] - 0.25f) < 1e-5f);
        EXPECT(std::abs(out[200 * kCh] + 0.25f) < 1e-5f);
    }

    // 1.5x speed should produce ~0.67x frames with bounded amplitude and zero NaNs.
    {
        WsolaTimeStretch ts(kRate, kCh);
        ts.setTempo(1.5);
        std::vector<float> in(kFrames * kCh, 0.0f);
        for (size_t i = 0; i < kFrames; ++i) {
            const float s = 0.4f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / kRate);
            in[i * 2] = s;
            in[i * 2 + 1] = s;
        }
        ts.push(in);
        const size_t avail = ts.availableOutputFrames();
        EXPECT(avail > 10000 && avail < 20000);
        std::vector<float> out(avail * kCh, 0.0f);
        const size_t got = ts.read(out);
        EXPECT(got == avail);
        for (float v : out) {
            EXPECT(std::isfinite(v));
            EXPECT(std::abs(v) < 1.5f);
        }
        ts.reset();
        EXPECT(ts.availableOutputFrames() == 0);
    }

    // 0.75x slow should lengthen output safely without OOB reads.
    {
        WsolaTimeStretch ts(kRate, kCh);
        ts.setTempo(0.75);
        std::vector<float> in(kFrames * kCh, 0.0f);
        for (size_t i = 0; i < kFrames; ++i) {
            const float s = 0.35f * std::sin(2.0f * 3.14159265f * 330.0f * static_cast<float>(i) / kRate);
            in[i * 2] = s;
            in[i * 2 + 1] = s;
        }
        ts.push(in);
        const size_t avail = ts.availableOutputFrames();
        EXPECT(avail > 26000 && avail < 36000);
    }
}

void testSleepTimer() {
    SleepTimer st;
    EXPECT(!st.active());
    st.setMinutes(5, 1000);
    EXPECT(st.active());
    EXPECT(st.mode() == SleepTimerMode::Countdown);
    EXPECT(st.remainingMs(1000) == 300'000);
    EXPECT(std::abs(st.fadeGain(1000) - 1.0f) < 1e-4f);
    // Mid fade-out (1500 ms remaining out of 3000 ms)
    const auto midTick = st.tick(301'000 - 1500, false);
    EXPECT(!midTick.expired);
    EXPECT(std::abs(midTick.fadeGain - 0.5f) < 0.01f);
    // Expiry
    const auto expTick = st.tick(301'000, false);
    EXPECT(expTick.expired);
    EXPECT(!st.active());

    // End of track mode
    st.setEndOfTrack();
    EXPECT(st.active());
    EXPECT(st.shortLabel(0) == L"End");
    EXPECT(!st.tick(5000, false).expired);
    EXPECT(st.tick(5000, true).expired);
    EXPECT(!st.active());

    // Cancel
    st.setMinutes(10, 0);
    st.cancel();
    EXPECT(!st.active());
}

void testIcyMetadataParsing() {
    // Clean Artist - Title split
    auto [a1, t1] = PlaybackController::parseIcyTitle("Daft Punk - Instant Crush");
    EXPECT(a1 == "Daft Punk");
    EXPECT(t1 == "Instant Crush");

    // En-dash separator
    auto [a2, t2] = PlaybackController::parseIcyTitle("Pink Floyd \xE2\x80\x93 Time");
    EXPECT(a2 == "Pink Floyd");
    EXPECT(t2 == "Time");

    // No separator -> station title preserved as title only
    auto [a3, t3] = PlaybackController::parseIcyTitle("Live Studio Session");
    EXPECT(a3.empty());
    EXPECT(t3 == "Live Studio Session");

    // Malformed Latin-1 byte (0xE9 = é) must convert cleanly to UTF-8 without crashing
    const std::string latin1 = "Caf\xE9 Del Mar - Sunset\x01\x02";
    auto [a4, t4] = PlaybackController::parseIcyTitle(latin1);
    EXPECT(a4 == "Caf\xC3\xA9 Del Mar");
    EXPECT(t4 == "Sunset");

    // Oversized input capped at 256 bytes
    std::string huge(2000, 'A');
    const std::string sanitized = PlaybackController::sanitizeIcyText(huge);
    EXPECT(sanitized.size() <= 256);
}

void testSponsorBlock() {
    const std::string videoId = "dQw4w9WgXcQ";
    const std::string hash = SponsorBlock::sha256Hex(videoId);
    EXPECT(hash.size() == 64);
    const std::string url = SponsorBlock::buildHashPrefixUrl(videoId, SponsorBlock::defaultCategories());
    EXPECT(SponsorBlock::isAllowedEndpointUrl(url));
    // Privacy guarantee: full video ID must NEVER appear in the network URL.
    EXPECT(url.find(videoId) == std::string::npos);
    EXPECT(url.find("https://sponsor.ajay.app/api/skipSegments/" + hash.substr(0, 4) + "?") == 0);

    // Security rejections
    EXPECT(!SponsorBlock::isAllowedEndpointUrl("http://sponsor.ajay.app/api/skipSegments/abcd?x=1"));
    EXPECT(!SponsorBlock::isAllowedEndpointUrl("https://evil.example/api/skipSegments/abcd?x=1"));
    EXPECT(!SponsorBlock::isAllowedEndpointUrl("https://sponsor.ajay.app/api/skipSegments/abcd/../ef?x=1"));
    EXPECT(!SponsorBlock::isAllowedEndpointUrl("https://sponsor.ajay.app/api/skipSegments/abcd@evil?x=1"));

    // Parse hash-prefix response shape + reject non-skip actions + invalid/NaN/negative timestamps
    const std::string payload = R"json([
      {"videoID":"otherVideo","segments":[{"segment":[0,20],"category":"sponsor","actionType":"skip"}]},
      {"videoID":"dQw4w9WgXcQ","segments":[
        {"segment":[10.0,15.0],"category":"music_offtopic","actionType":"skip","videoDuration":212.0},
        {"segment":[15.3,20.0],"category":"sponsor","actionType":"skip","videoDuration":212.0},
        {"segment":[30.0,40.0],"category":"sponsor","actionType":"mute","videoDuration":212.0},
        {"segment":[-5.0,2.0],"category":"intro","actionType":"skip"},
        {"segment":[50.0,50.5],"category":"sponsor","actionType":"skip"}
      ]}
    ])json";
    auto parsed = SponsorBlock::parseResponse(payload, videoId);
    EXPECT(parsed.size() == 3); // mute action and negative start (-5.0) dropped during parse
    auto norm = SponsorBlock::normalize(parsed, 212'000);
    EXPECT(norm.size() == 1); // 10-15 + 15.3-20 merged (gap 300ms <= 500ms); -5 dropped; 0.5s dropped (<1s)
    EXPECT(norm[0].startMs == 10'000 && norm[0].endMs == 20'000);

    // Armed-flag skip & unskip semantics
    SponsorBlock sb;
    sb.setVideo(videoId, 212'000);
    sb.setSegmentsForTest(parsed, 212'000);
    EXPECT(!sb.check(0).has_value());
    EXPECT(!sb.check(5'000).has_value());
    auto skip1 = sb.check(10'500);
    EXPECT(skip1.has_value() && *skip1 == 20'000);
    // Disarmed while stale seek positions arrive -> must NOT loop
    EXPECT(!sb.check(12'000).has_value());
    // Seeking back before start re-arms
    EXPECT(!sb.check(5'000).has_value());
    auto skip2 = sb.check(11'000);
    EXPECT(skip2.has_value() && *skip2 == 20'000);
}

void testSettingsAndBrandingHygiene() {
    const auto d = Settings::defaults();
    EXPECT(d.contains("sponsorBlockCategories"));
    EXPECT(d.contains("tasteModel"));
    EXPECT(d["openCatalog"].get<std::string>() == "ytmusic");

    // Verify no literal ShadeTube UI strings remain in cleaned source files.
    const std::vector<std::string> files = {
        "../../src/app/CommandPalette.cpp",
        "../../src/app/Shortcuts.cpp",
        "../../src/remote/RemoteState.cpp",
    };
    const std::filesystem::path srcRoot = std::filesystem::path(__FILE__).parent_path();
    for (const auto& rel : files) {
        std::ifstream f(srcRoot / rel);
        EXPECT(f.is_open());
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        EXPECT(content.find("ShadeTube'dan") == std::string::npos);
        EXPECT(content.find("ShadeTube'u") == std::string::npos);
        EXPECT(content.find("ShadeTube'da") == std::string::npos);
        EXPECT(content.find("ShadeTube'a") == std::string::npos);
    }
}

} // namespace

int main() {
    testWsolaTimeStretch();
    testSleepTimer();
    testIcyMetadataParsing();
    testSponsorBlock();
    testSettingsAndBrandingHygiene();
    return ottest::report("wave1a_test");
}
