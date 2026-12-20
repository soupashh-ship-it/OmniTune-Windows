#include "TestHarness.h"

#include "audio/AltSource.h"
#include "audio/Crossfeed.h"
#include "audio/PlaybackController.h"
#include "audio/TrackPreview.h"
#include "core/PrivateSession.h"
#include "core/Settings.h"
#include "core/SingleInstance.h"
#include "ui/Popups.h"
#include "ui/Shell.h"

#include <cmath>
#include <limits>
#include <vector>

using namespace ot::core;
using namespace ot::audio;
using namespace ot::ui;

namespace {

void testPrivateSession() {
    namespace ps = ot::core::privsession;
    const int64_t t0 = 1'700'000'000;

    // Timed 6h session
    const ps::State timed = ps::begin(t0, ps::Ends::AfterHours);
    EXPECT(ps::activeAt(timed, t0));
    EXPECT(ps::activeAt(timed, t0 + 3600));
    EXPECT(!ps::activeAt(timed, t0 + ps::kHours * 3600));
    EXPECT_EQ(ps::persisted(timed, t0), t0 + ps::kHours * 3600);
    EXPECT_EQ(ps::persisted(timed, t0 + ps::kHours * 3600), int64_t{0});

    // All 6 recorders suppressed while active, allowed after expiry
    for (auto rec : {ps::Recorder::History, ps::Recorder::Stats, ps::Recorder::LibraryRecents,
                     ps::Recorder::RadioRecents, ps::Recorder::Scrobble, ps::Recorder::Discord}) {
        EXPECT(!ps::recordsWith(timed, rec, t0 + 10));
        EXPECT(ps::recordsWith(timed, rec, t0 + ps::kHours * 3600 + 1));
    }

    // Restart survival for timed, non-persistence for AtRestart
    const ps::State restored = ps::restore(t0 + 1000, t0);
    EXPECT(ps::activeAt(restored, t0));
    EXPECT(!ps::activeAt(ps::restore(t0 - 1, t0), t0));
    const ps::State restart = ps::begin(t0, ps::Ends::AtRestart);
    EXPECT(ps::activeAt(restart, t0 + 999'999));
    EXPECT_EQ(ps::persisted(restart, t0), int64_t{0});
}

void testCodecBadge() {
    EXPECT_EQ(PlaybackController::formatAudioBadge("opus", 160), std::wstring(L"OPUS \u00B7 160"));
    EXPECT_EQ(PlaybackController::formatAudioBadge("mp4a.40.2", 256), std::wstring(L"AAC \u00B7 256"));
    EXPECT_EQ(PlaybackController::formatAudioBadge("flac", 940), std::wstring(L"FLAC \u00B7 940"));
    EXPECT_EQ(PlaybackController::formatAudioBadge("mp3", 320), std::wstring(L"MP3 \u00B7 320"));
    EXPECT_EQ(PlaybackController::formatAudioBadge("opus", 0), std::wstring(L"OPUS"));
    EXPECT_EQ(PlaybackController::formatAudioBadge("", 0), std::wstring{});
    EXPECT_EQ(PlaybackController::detectLocalCodec(L"song.FLAC"), std::string("flac"));
    EXPECT_EQ(PlaybackController::detectLocalCodec(L"track.m4a"), std::string("aac"));
    EXPECT_EQ(PlaybackController::detectLocalCodec(L"voice.opus"), std::string("opus"));
    EXPECT_EQ(PlaybackController::detectLocalCodec(L"demo.mp3"), std::string("mp3"));
}

void testSingleInstanceSecurity() {
    // Profile-scoped mutex isolation
    const auto mDefault = SingleInstance::mutexNameForProfile(L"");
    const auto mQa1 = SingleInstance::mutexNameForProfile(L"C:\\Temp\\qa1");
    const auto mQa2 = SingleInstance::mutexNameForProfile(L"C:\\Temp\\qa2");
    EXPECT(mDefault != mQa1);
    EXPECT(mQa1 != mQa2);

    // Allowed URL allowlist
    EXPECT(SingleInstance::isAllowedOpenLink("https://music.youtube.com/playlist?list=PL123"));
    EXPECT(SingleInstance::isAllowedOpenLink("omnitune://playlist/local-1"));
    EXPECT(!SingleInstance::isAllowedOpenLink("http://example.com/x"));
    EXPECT(!SingleInstance::isAllowedOpenLink("javascript:alert(1)"));
    EXPECT(!SingleInstance::isAllowedOpenLink("file:///C:/Windows/cmd.exe"));
    EXPECT(!SingleInstance::isAllowedOpenLink("https://user:pass@evil.example/x"));
    EXPECT(!SingleInstance::isAllowedOpenLink("https://music.youtube.com/\r\ninject"));
    EXPECT(!SingleInstance::isAllowedOpenLink("https://music.youtube.com/a\\b"));
    EXPECT(!SingleInstance::isAllowedOpenLink(std::string("https://example.com/") + std::string(1100, 'a')));

    // Valid round-trip
    InstanceCommand cmd;
    cmd.openLink = "https://music.youtube.com/watch?v=dQw4w9WgXcQ";
    cmd.play = true;
    cmd.mini = true;
    cmd.focus = true;
    cmd.restartAfterPid = 4242;
    const auto bytes = SingleInstance::serialize(cmd);
    const auto decoded = SingleInstance::deserialize(bytes.data(), bytes.size());
    EXPECT(decoded.has_value());
    EXPECT_EQ(decoded->openLink, cmd.openLink);
    EXPECT(decoded->play && decoded->mini && decoded->focus);
    EXPECT_EQ(decoded->restartAfterPid, uint32_t{4242});

    // Hostile packets rejected
    auto badMagic = bytes;
    badMagic[0] ^= 0xFF;
    EXPECT(!SingleInstance::deserialize(badMagic.data(), badMagic.size()).has_value());

    auto badVer = bytes;
    badVer[4] = 9;
    EXPECT(!SingleInstance::deserialize(badVer.data(), badVer.size()).has_value());

    auto badFlags = bytes;
    badFlags[6] = 0x80; // unknown flag bit
    EXPECT(!SingleInstance::deserialize(badFlags.data(), badFlags.size()).has_value());

    EXPECT(!SingleInstance::deserialize(bytes.data(), bytes.size() - 1).has_value());
    std::vector<uint8_t> huge(SingleInstance::kMaxPacketBytes + 1, 0);
    EXPECT(!SingleInstance::deserialize(huge.data(), huge.size()).has_value());
}

void testCrossfeedDsp() {
    // Bypass when Off
    Crossfeed cf;
    cf.configure(48000, 2);
    EXPECT(!cf.active());
    std::vector<float> orig{0.8f, -0.5f, 0.25f, 0.1f, -0.9f, 0.4f};
    auto copy = orig;
    cf.process(copy.data(), 3);
    EXPECT(copy == orig);

    // Mono center passes bit-for-bit identically when Strong crossfeed active
    cf.setPreset(CrossfeedPreset::Strong);
    cf.reset();
    EXPECT(cf.active());
    std::vector<float> mono(256 * 2);
    for (size_t i = 0; i < 256; ++i) {
        const float s = std::sin(static_cast<float>(i) * 0.1f) * 0.5f;
        mono[i * 2] = s;
        mono[i * 2 + 1] = s;
    }
    auto monoCopy = mono;
    cf.process(monoCopy.data(), 256);
    for (size_t i = 0; i < mono.size(); ++i) {
        EXPECT(std::fabs(monoCopy[i] - mono[i]) < 1e-6f);
    }

    // Hard-left signal bleeds gentle low-passed energy into right channel
    cf.reset();
    std::vector<float> leftOnly(512 * 2, 0.0f);
    for (size_t i = 0; i < 512; ++i) {
        leftOnly[i * 2] = 0.7f * std::sin(static_cast<float>(i) * 2.0f * 3.14159f * 200.0f / 48000.0f);
    }
    cf.process(leftOnly.data(), 512);
    float maxRight = 0.0f;
    for (size_t i = 0; i < 512; ++i) {
        EXPECT(std::isfinite(leftOnly[i * 2]) && std::isfinite(leftOnly[i * 2 + 1]));
        maxRight = std::max(maxRight, std::fabs(leftOnly[i * 2 + 1]));
    }
    EXPECT(maxRight > 0.05f && maxRight < 0.45f);

    // NaN safety recovery
    float nanBuf[4]{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.2f, -0.2f};
    cf.process(nanBuf, 2);
    float clean[4]{0.1f, -0.1f, 0.1f, -0.1f};
    cf.process(clean, 2);
    for (float v : clean) EXPECT(std::isfinite(v));
}

void testAltSourceValidationAndParsing() {
    using namespace ot::audio::alt;

    EXPECT_EQ(parseKind("piped"), Kind::Piped);
    EXPECT_EQ(parseKind("invidious"), Kind::Invidious);
    EXPECT_EQ(parseKind("other"), Kind::Off);

    // Instance normalization
    EXPECT_EQ(normalizeInstance("pipedapi.example.org/"), std::optional<std::string>("https://pipedapi.example.org"));
    EXPECT(normalizeInstance("http://127.0.0.1:8080").has_value());
    EXPECT(!normalizeInstance("http://public.example.org").has_value()); // no plaintext HTTP for public hosts
    EXPECT(!normalizeInstance("ftp://example.org").has_value());
    EXPECT(!normalizeInstance("https://example.org?bad=1").has_value());
    EXPECT(!normalizeInstance("https://user@example.org").has_value());

    // Stream host policy
    EXPECT(acceptableStreamUrl("https://pipedproxy.example.org/stream", "https://pipedapi.example.org", "https://pipedproxy.example.org"));
    EXPECT(acceptableStreamUrl("https://rr1---sn.googlevideo.com/videoplayback", "https://pipedapi.example.org"));
    EXPECT(!acceptableStreamUrl("https://evil.attacker.invalid/x", "https://pipedapi.example.org", "https://pipedproxy.example.org"));
    EXPECT(!acceptableStreamUrl("https://127.0.0.1/secret", "https://pipedapi.example.org", "https://127.0.0.1")); // SSRF block
    EXPECT(!acceptableStreamUrl("http://pipedapi.example.org/stream", "https://pipedapi.example.org"));

    // Fallback ordering puts custom first, then preferred builtins, then secondary builtins
    const auto order = buildFallbackOrder(Kind::Piped, "custom.piped.org");
    EXPECT(!order.empty());
    EXPECT_EQ(order.front().instance, std::string("https://custom.piped.org"));
    EXPECT(order.size() >= 6);

    // Piped JSON parser & pickStream (skips dubbed, respects allowWebm & lowQuality)
    const char* pipedJson = R"({
      "title": "Test Track",
      "uploader": "Artist",
      "duration": 180,
      "proxyUrl": "https://proxy.piped.org",
      "audioStreams": [
        {"url": "https://proxy.piped.org/dubbed", "mimeType": "audio/webm", "codec": "opus", "bitrate": 160000, "audioTrackType": "DUBBED"},
        {"url": "https://proxy.piped.org/opus160", "mimeType": "audio/webm", "codec": "opus", "bitrate": 160000, "audioTrackType": "ORIGINAL"},
        {"url": "https://proxy.piped.org/aac128", "mimeType": "audio/mp4", "codec": "mp4a.40.2", "bitrate": 128000}
      ]
    })";
    const VideoInfo pInfo = parsePipedStreams(pipedJson, "https://api.piped.org");
    EXPECT_EQ(pInfo.streams.size(), size_t{3});
    const auto* hi = pickStream(pInfo.streams, true, false);
    EXPECT(hi && hi->bitrate == 160000 && !hi->dubbed);
    const auto* lo = pickStream(pInfo.streams, true, true);
    EXPECT(lo && lo->bitrate == 128000);
    const auto* mp4Only = pickStream(pInfo.streams, false, false);
    EXPECT(mp4Only && mp4Only->mimeType == "audio/mp4");

    // Invidious JSON parser
    const char* invJson = R"({
      "title": "Inv Track",
      "author": "Inv Artist",
      "lengthSeconds": 200,
      "adaptiveFormats": [
        {"url": "/latest_version?id=abc", "type": "audio/webm; codecs=\"opus\"", "bitrate": "140000", "clen": "3500000", "itag": 251},
        {"url": "/video.mp4", "type": "video/mp4", "bitrate": "500000"}
      ]
    })";
    const VideoInfo iInfo = parseInvidiousVideo(invJson, "https://inv.example.org");
    EXPECT_EQ(iInfo.streams.size(), size_t{1});
    EXPECT_EQ(iInfo.streams[0].url, std::string("https://inv.example.org/latest_version?id=abc"));
    EXPECT_EQ(iInfo.streams[0].bitrate, 140000);
}

void testPreviewAndPreload() {
    // 20 s preview window & SponsorBlock skip avoidance
    EXPECT_EQ(computePreviewStartMs(20'000, {}), int64_t{0});
    const int64_t mid = computePreviewStartMs(200'000, {});
    EXPECT_EQ(mid, int64_t{70'000});
    EXPECT_EQ(previewLengthMs(200'000, mid), int64_t{20'000});
    const int64_t skipped = computePreviewStartMs(200'000, {{68'000, 90'000}});
    EXPECT(skipped >= 90'500);

    PlaybackController ctrl;
    EXPECT(!ctrl.isTrackPreloaded("yt:nonexistent"));
    ctrl.cancelPreload();
    ctrl.setCrossfeed(CrossfeedPreset::Light);
    ctrl.setAltSource("piped", "", true);
}

void testContextMenusAndSettings() {
    ShellState state;
    state.playlistStoreReady = true;
    state.audioBadgeText = L"OPUS \u00B7 160";
    state.audioSourceLabel = "youtube";
    state.localPlaylists.push_back({"pl-1", L"Test List", L"Desc", {}, L"", 0, 0});
    state.queueRows.push_back({"yt:dQw4w9WgXcQ", "dQw4w9WgXcQ", L"Song A", L"Artist A", L"Album A", L"", L"", 200'000, 120.0, false});

    auto cat = buildCatalogMenuItems(state);
    bool hasImportZip = false, hasPrivate = false;
    for (const auto& m : cat) {
        if (m.label.find(L"Spotify ZIP") != std::wstring::npos) hasImportZip = true;
        if (m.label.find(L"Private session") != std::wstring::npos) hasPrivate = true;
    }
    EXPECT(hasImportZip && hasPrivate);

    auto plus = buildSidebarPlusMenuItems(state);
    EXPECT(plus.size() >= 4);

    auto sbPl = buildSidebarPlaylistMenuItems(state, 0);
    EXPECT(sbPl.size() >= 10);

    auto qm = buildQueueItemMenuItems(state, 0);
    EXPECT(qm.size() >= 9);

    CardMenuTarget card;
    card.id = "yt:dQw4w9WgXcQ";
    card.kind = "album";
    card.title = L"Album";
    card.playable = true;
    auto cm = buildCardContextMenuItems(state, card);
    EXPECT(cm.size() >= 8);

    auto qual = buildQualityMenuItems(state);
    EXPECT(qual.size() >= 4);

    // Every non-separator menu item must have a non-empty label.
    for (const auto* list : {&cat, &plus, &sbPl, &qm, &cm, &qual}) {
        for (const auto& m : *list) {
            if (!m.separator) EXPECT(!m.label.empty());
        }
    }

    // Settings crossfeed key round-trip
    const auto defs = Settings::defaults();
    EXPECT(defs.contains("crossfeed"));
    EXPECT_EQ(defs["crossfeed"].get<std::string>(), std::string("off"));
}

} // namespace

int main() {
    testPrivateSession();
    testCodecBadge();
    testSingleInstanceSecurity();
    testCrossfeedDsp();
    testAltSourceValidationAndParsing();
    testPreviewAndPreload();
    testContextMenusAndSettings();
    return ottest::report("wave2a_test");
}
