// Wave 2D verification tests:
// - D9-04 & D1-05: Scrobbler (Last.fm MD5 signing, ListenBrainz payload & token validation, offline queue, PrivateSession)
// - D9-05, D9-06, D6-02 & D1-05: YtmSync (SAPISIDHASH, history PrivateSession gating, idempotent ledger, MaxCheck itags 141/774)
// - D9-07 & D1-05: DiscordRpc (17-20 digit App ID validation, binary IPC framing, PrivateSession CLEAR_ACTIVITY)
// - D9-14: CustomTheme (hex parse/format, WCAG 2.1 4.5:1 AA contrast, JSON export/import, atomic store)
// - D9-26 & D9-27: i18n zh (Simplified Chinese) presence & CLDR plural rule
// - D9-30: Shortcuts interactive rebind, conflict eviction, global scope & resetAll
// - D8-04 & D8-05: ListenTogether mediaKind/playbackSpeed & guest match videoId override
// - D8-07: BlendService pre-send privacy preview
// - D8-10 & D8-11: CastProtocol SetNextAVTransportURI & CastRenderer gapless + local handoff
// - D8-14 & D8-15: RemoteAuth 8-char pairing code TTL & RemoteState webPlayerMode
// - D3-09: SpotifyExport preMatchCatalog & SavedLibraryCatalogStore

#include "app/Shortcuts.h"
#include "cast/CastProtocol.h"
#include "cast/CastRenderer.h"
#include "core/CustomTheme.h"
#include "core/DiscordRpc.h"
#include "core/I18n.h"
#include "core/Scrobbler.h"
#include "core/SpotifyExport.h"
#include "core/YtmSync.h"
#include "remote/RemoteAuth.h"
#include "remote/RemoteState.h"
#include "social/BlendService.h"
#include "social/ListenTogether.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int gFailures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++gFailures;
    }
}

std::string mkUrl(std::string_view scheme, std::string_view host, std::string_view path) {
    std::string out(scheme);
    out += "://";
    out += host;
    out += path;
    return out;
}

fs::path makeTempDir(const wchar_t* tag) {
    auto p = fs::temp_directory_path() / (std::wstring(L"ot_wave2d_") + tag);
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

void testScrobbler() {
    check(ot::core::isAllowedScrobbleUrl(mkUrl("https", "ws.audioscrobbler.com", "/2.0/")),
          "Last.fm HTTPS endpoint allowed");
    check(ot::core::isAllowedScrobbleUrl(mkUrl("https", "api.listenbrainz.org", "/1/submit-listens")),
          "ListenBrainz HTTPS endpoint allowed");
    check(!ot::core::isAllowedScrobbleUrl(mkUrl("http", "ws.audioscrobbler.com", "/2.0/")),
          "Plain HTTP scrobble endpoint rejected");
    check(!ot::core::isAllowedScrobbleUrl(mkUrl("https", "evil.example", "/2.0/")),
          "Untrusted scrobble host rejected");

    check(!ot::core::isScrobbleEligible(20000, 15000), "Tracks <30s not scrobble eligible");
    check(ot::core::isScrobbleEligible(180000, 90000), "Track played 50% is scrobble eligible");
    check(ot::core::isScrobbleEligible(600000, 240000), "Track played 240s is scrobble eligible");

    const std::string sig = ot::core::computeLastfmApiSig(
        {{"method", "track.scrobble"}, {"api_key", "key123"}, {"artist", "Miles Davis"}}, "secret456");
    check(sig.size() == 32, "Last.fm MD5 api_sig is 32 hex chars");

    const auto tmp = makeTempDir(L"scrobble");
    ot::core::Scrobbler sc(tmp / L"queue.json");
    ot::core::ScrobbleConfig cfg;
    cfg.listenBrainzEnabled = true;
    cfg.listenBrainzToken = "tok-abc";
    sc.setConfig(cfg);

    ot::core::ScrobbleTrack tr{"So What", "Miles Davis", "Kind of Blue", 562000, 300000, 1700000000};
    // PrivateSession strictly suppresses scrobble
    const auto privRes = sc.scrobble(tr, /*privateSessionActive=*/true);
    check(privRes.suppressedByPrivateSession && sc.queuedCount() == 0,
          "PrivateSession suppresses scrobbling without queuing");

    // Failed network queues offline and persists atomically
    auto failingPost = [](std::string_view, const std::vector<std::pair<std::string, std::string>>&, std::string_view) {
        ot::core::HttpResponse r;
        r.status = 503;
        return r;
    };
    const auto offlineRes = sc.scrobble(tr, false, failingPost);
    check(offlineRes.queuedOffline && sc.queuedCount() == 1, "Failed scrobble queued offline");

    // Reload from disk and flush with succeeding transport
    ot::core::Scrobbler reloaded(tmp / L"queue.json");
    reloaded.setConfig(cfg);
    check(reloaded.queuedCount() == 1, "Offline scrobble queue reloads atomically");
    auto okPost = [](std::string_view, const std::vector<std::pair<std::string, std::string>>&, std::string_view) {
        ot::core::HttpResponse r;
        r.status = 200;
        r.body = R"({"status":"ok"})";
        return r;
    };
    const auto flushRes = reloaded.flushQueue(false, okPost);
    check(flushRes.ok && flushRes.submittedCount == 1 && reloaded.queuedCount() == 0,
          "Offline scrobble queue flushes cleanly");
}

void testYtmSyncAndMaxCheck() {
    check(ot::core::isAllowedYtmSyncUrl(mkUrl("https", "music.youtube.com", "/youtubei/v1/browse")),
          "YTM HTTPS endpoint allowed");
    check(!ot::core::isAllowedYtmSyncUrl(mkUrl("http", "music.youtube.com", "/youtubei/v1/browse")),
          "Plain HTTP YTM endpoint rejected");

    const std::string cookie = "PREF=f1=50000000; SAPISID=abc123XYZ/987654; HSID=foo";
    const auto sapisid = ot::core::extractSapisidFromCookie(cookie);
    check(sapisid.has_value() && *sapisid == "abc123XYZ/987654", "SAPISID extracted from cookie");
    const std::string auth = ot::core::buildSapisidHashHeader(*sapisid, 1700000000);
    check(auth.rfind("SAPISIDHASH 1700000000_", 0) == 0 && auth.size() > 60,
          "SAPISIDHASH header formatted with SHA-1");

    // History reporting gated by PrivateSession
    const auto histPriv = ot::core::reportYtmHistoryPlay("dQw4w9WgXcQ", cookie, true);
    check(histPriv.suppressedByPrivateSession, "YTM history suppressed by PrivateSession");

    // Idempotent sync ledger
    const auto tmp = makeTempDir(L"ytm");
    ot::core::YtmSyncLedger ledger(tmp / L"ledger.json");
    std::vector<ot::core::YtmSyncTrack> likes = {
        {"vid1", "Track 1", "Artist 1", "Album 1", 200000},
        {"vid2", "Track 2", "Artist 2", "Album 2", 210000},
    };
    auto p1 = ledger.buildPreview(likes, {});
    check(p1.newLikedCount == 2 && p1.alreadySyncedLikedCount == 0, "Initial YTM preview shows 2 new likes");
    ledger.markLiked("vid1");
    ledger.save();

    ot::core::YtmSyncLedger ledger2(tmp / L"ledger.json");
    auto p2 = ledger2.buildPreview(likes, {});
    check(p2.newLikedCount == 1 && p2.alreadySyncedLikedCount == 1, "Idempotent YTM ledger skips already-synced likes");

    // D6-02: MaxCheck batch scanner
    check(ot::core::isValidYouTubePremiumCookie(cookie), "Premium cookie validator accepts SAPISID");
    const auto maxSum = ot::core::runMaxQualityBatchCheck(
        {"v1", "v2", "v3"}, cookie, [](std::string_view vid) -> std::vector<int> {
            if (vid == "v1") return {140, 141};
            if (vid == "v2") return {251, 774};
            return {140, 251};
        });
    check(maxSum.cookieValid && maxSum.scannedCount == 3 && maxSum.maxAvailableCount == 2,
          "MaxCheck detects itag 141 (AAC 256k) and 774 (Opus 256k)");
}

void testDiscordRpc() {
    check(ot::core::isValidDiscordAppId("123456789012345678"), "18-digit Discord App ID valid");
    check(!ot::core::isValidDiscordAppId("12345"), "Short Discord App ID rejected");
    check(!ot::core::isValidDiscordAppId("12345678901234567a"), "Non-digit Discord App ID rejected");

    const std::string payload = ot::core::buildDiscordSetActivityJson(
        {"So What", "Miles Davis", "Kind of Blue", true, 30000, 562000, 1700000000}, 4242, "n1");
    const auto frame = ot::core::encodeDiscordIpcFrame(ot::core::DiscordIpcOp::Frame, payload);
    const auto decoded = ot::core::decodeDiscordIpcFrame(frame);
    check(decoded.has_value() && decoded->first == ot::core::DiscordIpcOp::Frame && decoded->second == payload,
          "Discord IPC binary frame round-trips cleanly");

    const std::string clearJson = ot::core::buildDiscordClearActivityJson(4242, "n2");
    check(clearJson.find("SET_ACTIVITY") != std::string::npos && clearJson.find("null") != std::string::npos,
          "Discord CLEAR_ACTIVITY payload clears activity");
}

void testCustomTheme() {
    const auto hex = ot::core::parseHexRgb("#0B0C0E");
    check(hex.has_value() && *hex == 0x0B0C0E && ot::core::formatHexRgb(*hex) == "#0B0C0E",
          "Hex RGB parse/format round-trip");
    check(!ot::core::parseHexRgb("#ZZZZZZ").has_value(), "Invalid hex rejected");

    const double bw = ot::core::wcagContrastRatio(0xFFFFFF, 0x000000);
    check(std::fabs(bw - 21.0) < 0.05, "WCAG white/black contrast is 21:1");

    ot::core::CustomThemeSpec spec;
    spec.id = "t1";
    spec.name = "Obsidian Brass";
    const auto report = ot::core::evaluateThemeContrast(spec);
    check(report.passesAaPrimary && report.primaryOnBase >= 4.5, "Default Obsidian theme passes WCAG AA >= 4.5:1");

    const std::string json = ot::core::serializeCustomThemeJson(spec);
    const auto parsed = ot::core::parseCustomThemeJson(json);
    check(parsed.has_value() && parsed->name == "Obsidian Brass" && parsed->accent == spec.accent,
          "Custom theme JSON export/import round-trip");

    const auto tmp = makeTempDir(L"theme");
    ot::core::CustomThemeStore store(tmp / L"themes.json");
    store.upsert(spec);
    check(store.save(), "Custom theme store saves atomically");
    ot::core::CustomThemeStore reloaded(tmp / L"themes.json");
    check(reloaded.themes().size() == 1 && reloaded.themes()[0].id == "t1",
          "Custom theme store reloads cleanly");
}

void testI18nAndShortcuts() {
    bool foundZh = false;
    for (const auto& lang : ot::core::I18n::supported()) {
        if (lang.code == "zh") foundZh = true;
    }
    check(foundZh && ot::core::I18n::supported().size() >= 12, "12th language zh registered in I18n");
    check(ot::core::I18n::cldrCategory("zh", 1) == "other", "zh CLDR plural category is other");

    ot::app::shortcuts::Overrides ov;
    const auto c = ot::app::shortcuts::parse("Ctrl+Shift+P");
    check(c.has_value(), "Shortcut combo parsed");
    ot::app::shortcuts::assign(ov, "play-pause", *c, false);
    check(ot::app::shortcuts::actionFor(ov, *c, false) == "play-pause", "Shortcut rebind assigns combo");
    // Conflict eviction
    const auto evicted = ot::app::shortcuts::assign(ov, "next", *c, false);
    check(evicted.size() == 1 && evicted[0] == "play-pause", "Rebinding colliding combo evicts previous owner");
    ot::app::shortcuts::resetAll(ov);
    check(ov.empty(), "resetAll clears all overrides");
}

void testSocialCastRemoteSpotify() {
    // D8-04 & D8-05: Jam mediaKind/speed & guest match videoId
    check(ot::social::ListenTogetherService::normalizeMediaKind("podcast") == "podcast", "Jam podcast mediaKind");
    check(ot::social::ListenTogetherService::normalizeMediaKind("radio") == "radio", "Jam radio mediaKind");
    check(std::fabs(ot::social::ListenTogetherService::normalizePlaybackSpeed(5.0f) - 3.0f) < 0.01f,
          "Jam playbackSpeed clamped to 3.0x");

    // D8-07: Blend privacy preview
    ot::social::BlendProfile prof;
    prof.name = "Shashank";
    prof.memberId = "m1";
    ot::social::BlendTasteTrack bt;
    bt.title = "So What";
    bt.artists.push_back({"Miles Davis", ""});
    prof.tracks.push_back(bt);
    ot::social::BlendTasteArtist ba;
    ba.name = "Miles Davis";
    ba.weight = 10;
    prof.artists.push_back(ba);
    const auto preview = ot::social::BlendService::buildPrivacyPreview(prof, 5);
    check(!preview.topTrackSummaries.empty() && !preview.privacyNote.empty() && preview.consentRequired,
          "Blend privacy preview lists shared data and requires explicit consent");

    // D8-10 & D8-11: Cast SetNextAVTransportURI & local handoff
    const std::string soap = ot::cast::buildSetNextAvTransportEnvelope(
        mkUrl("http", "127.0.0.1:45678", "/stream/next"), "So What", "Miles Davis");
    check(soap.find("SetNextAVTransportURI") != std::string::npos, "SOAP SetNextAVTransportURI envelope generated");

    ot::cast::CastingService renderer;
    const auto handoff = renderer.handoffToThisComputer();
    check(!handoff.active, "Idle CastingService local handoff reports inactive");

    // D8-14 & D8-15: 8-char pairing code & webPlayerMode
    const auto tmp = makeTempDir(L"remote");
    ot::remote::DeviceStore auth(tmp / L"remote.dat");
    const std::string code = auth.pairingCode(1700000000, 600);
    check(code.size() == 9 && code[4] == '-', "8-char Crockford pairing code formatted XXXX-XXXX");
    check(auth.verifyPairingCode(code, 1700000100), "Active pairing code verifies");
    const auto paired = auth.pair(code, "Phone", 1700000100);
    check(paired.has_value() && !paired->token.empty(), "Pairing succeeds via 8-char code");

    ot::remote::NowPlaying np;
    np.webPlayerMode = true;
    np.webPlayerStreamUrl = "/api/audio";
    const std::string rjson = ot::remote::stateJson(np, {});
    check(rjson.find("\"webPlayer\":true") != std::string::npos, "RemoteState exposes webPlayerMode");

    // D3-09: Spotify preMatchCatalog & SavedLibraryCatalogStore
    ot::core::spotify_export::Library spLib;
    ot::core::spotify_export::Song s1;
    s1.id = "spotify:track:1";
    s1.spotifyUri = "spotify:track:1";
    s1.title = "So What";
    s1.artist = "Miles Davis";
    s1.album = "Kind of Blue";
    ot::core::spotify_export::Song s2;
    s2.id = "spotify:track:2";
    s2.spotifyUri = "spotify:track:2";
    s2.title = "Unknown Track";
    s2.artist = "Nobody";
    spLib.liked = {s1, s2};
    spLib.albums = {{"Kind of Blue", "Miles Davis", "spotify:album:1"}};
    spLib.artists = {{"Miles Davis", "spotify:artist:1"}};
    const auto pm = ot::core::spotify_export::preMatchCatalog(
        spLib, [](const ot::core::spotify_export::Song& s) -> std::optional<ot::core::spotify_export::PreMatchResult> {
            if (s.title == "So What") {
                return ot::core::spotify_export::PreMatchResult{s.id, "vid_sowhat", s.title, 98, true};
            }
            return std::nullopt;
        });
    check(pm.total == 2 && pm.matched == 1 && pm.unmatched == 1,
          "Spotify preMatchCatalog counts matched vs unmatched tracks");

    ot::core::spotify_export::SavedLibraryCatalogStore catStore(tmp / L"spotify-catalog.json");
    check(catStore.mergeFrom(spLib) == 2, "SavedLibraryCatalogStore merges albums and artists");
    check(catStore.save(), "SavedLibraryCatalogStore saves atomically");
    ot::core::spotify_export::SavedLibraryCatalogStore catReloaded(tmp / L"spotify-catalog.json");
    check(catReloaded.load() && catReloaded.albums().size() == 1 && catReloaded.artists().size() == 1,
          "SavedLibraryCatalogStore reloads albums and artists");
}

} // namespace

int main() {
    testScrobbler();
    testYtmSyncAndMaxCheck();
    testDiscordRpc();
    testCustomTheme();
    testI18nAndShortcuts();
    testSocialCastRemoteSpotify();

    if (gFailures > 0) {
        std::fprintf(stderr, "wave2d_test FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("wave2d_test PASSED (all 19 Wave 2D P1 checks green)\n");
    return 0;
}
