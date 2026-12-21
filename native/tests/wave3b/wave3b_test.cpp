#include "core/Wave3BHelpers.h"
#include "ui/LibraryView.h"
#include "ui/TitleBar.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

} // namespace

int main() {
    using namespace ot::core;
    using namespace ot::ui;

    // 1. D1-01: TitleBarLayout with system caption width, NowPlaying collapse, and active cast pill
    {
        const float cap = computeSystemCaptionWidthDip(nullptr, 1.0f);
        check(cap >= 96.0f && cap <= 220.0f, "D1-01: default caption width clamped in 96..220");
        TitleBarLayout npLayout(1280.0f, 150.0f, true, true);
        check(!npLayout.nowPlayingCollapse.empty(), "D1-01: NowPlaying collapse button present");
        check(npLayout.back.empty() && npLayout.forward.empty(), "D1-01: Back/Forward hidden in NowPlaying mode");
        check(!npLayout.castPill.empty(), "D1-01: Active cast pill present when castActive");
        check(npLayout.close.width() > 49.0f && npLayout.close.width() < 51.0f, "D1-01: custom captionWidth divides evenly");
    }

    // 2. D1-02: RouteHistory per-entry scroll restore & retarget
    {
        RouteHistory hist;
        hist.setCurrent(1, "home", 0.0f);
        hist.push(2, "artist:a", 240.0f);
        hist.push(3, "album:b", 510.0f);
        check(hist.backCount() == 2, "D1-02: back stack depth == 2");
        RouteHistoryEntry out{};
        check(hist.goBack(80.0f, out) && out.route == 2 && out.entityId == "artist:a" && out.scrollY == 510.0f,
              "D1-02: goBack restores artist scrollY");
        check(hist.goBack(510.0f, out) && out.route == 1 && out.scrollY == 240.0f,
              "D1-02: second goBack restores home scrollY");
        check(hist.goForward(240.0f, out) && out.route == 2 && out.scrollY == 510.0f,
              "D1-02: goForward restores artist scrollY");
        const size_t beforeBack = hist.backCount();
        hist.retarget(2, "artist:canonical", 120.0f);
        check(hist.backCount() == beforeBack && hist.current().entityId == "artist:canonical",
              "D1-02: retarget updates current entry in place without growing back stack");
    }

    // 3. D1-04: Legacy Spotify artifact cleanup & Connect Welcome trigger
    {
        const auto tmp = std::filesystem::temp_directory_path() / "ot_w3b_mig_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
        std::filesystem::create_directories(tmp, ec);
        {
            std::ofstream(tmp / "spotify_token.json") << "{}";
            std::ofstream(tmp / "sp_dc.bin") << "legacy";
        }
        const auto res = migrateLegacySpotifyArtifacts(tmp, true);
        check(res.legacyDetected && res.removedFiles == 2 && res.shouldShowConnectWelcome,
              "D1-04: detects & removes legacy Spotify files and triggers Connect screen");
        check(!std::filesystem::exists(tmp / "spotify_token.json"), "D1-04: spotify_token.json removed");
        std::filesystem::remove_all(tmp, ec);
    }

    // 4. D2-17: Press-and-hold 20s preview state machine
    {
        check(!PreviewState::isHoldTriggered(1000, 1200), "D2-17: 200ms press does not trigger hold preview");
        check(PreviewState::isHoldTriggered(1000, 1400), "D2-17: 400ms hold triggers preview");
        PreviewState pv;
        pv.start("trk1", "vid1", L"So What", 5000);
        check(pv.active && !pv.isExpired(24000), "D2-17: active within 20s window");
        check(pv.isExpired(25000), "D2-17: expires at 20s");
    }

    // 5. D2-20 & D2-22: Snooze, explicit, and AI auto-skip + user correction override
    {
        TrackFilterContext snoozed{};
        snoozed.snoozed = true;
        check(evaluateTrackSkip(snoozed) == TrackSkipReason::Snoozed, "D2-20: snoozed track auto-skipped");

        TrackFilterContext aiHidden{};
        aiHidden.artistIsAi = true;
        aiHidden.hideAiTracks = true;
        check(evaluateTrackSkip(aiHidden) == TrackSkipReason::AiBlocked && shouldHideArtistTrack(aiHidden),
              "D2-22: AI artist hidden when hideAiTracks enabled");

        aiHidden.userCorrectedNotAi = true;
        check(evaluateTrackSkip(aiHidden) == TrackSkipReason::None && !shouldHideArtistTrack(aiHidden),
              "D2-22: user correction overrides AI blocklist");
    }

    // 6. D3-03 & D3-04: Library pinned-first, folder grouping, RecentlyAdded sort, and genre:/tür: filter
    {
        const auto parsed = parseLibraryFilterQuery(L"genre:jazz t\u00FCr:modal blue");
        check(parsed.genreTags.size() == 2 && parsed.genreTags[0] == L"jazz" && parsed.genreTags[1] == L"modal",
              "D3-04: parses genre: and tür: tokens");
        check(parsed.freeText == L"blue", "D3-04: preserves free text query");

        std::vector<LibraryCell> cells(4);
        cells[0].key = "a"; cells[0].title = L"Kind of Blue"; cells[0].genre = L"Modal Jazz"; cells[0].added = 100;
        cells[1].key = "b"; cells[1].title = L"Rock Anthems"; cells[1].genre = L"Classic Rock"; cells[1].added = 300;
        cells[2].key = "c"; cells[2].title = L"Pinned Jazz"; cells[2].genre = L"Jazz"; cells[2].added = 50; cells[2].pinned = true;
        cells[3].key = "d"; cells[3].title = L"Foldered Jazz"; cells[3].genre = L"Jazz"; cells[3].added = 200; cells[3].folderName = L"Classics";

        const auto jazzOnly = libraryOrder(cells, LibrarySort::Added, L"genre:jazz");
        check(jazzOnly.size() == 3, "D3-04: genre:jazz excludes non-jazz item");
        check(jazzOnly[0] == 2, "D3-03: pinned item stays first");
        check(jazzOnly[1] == 3, "D3-03: foldered item groups ahead of unfoldered");
    }

    // 7. D4-05: Release date future guard & <= 30-day NEW pill
    {
        check(isFutureReleaseDate("2027-01-15", "2026-12-21"), "D4-05: future date detected");
        check(!isFutureReleaseDate("2026-12-01", "2026-12-21"), "D4-05: past date not future");
        check(isReleaseNewWithinDays("2026-12-01", "2026-12-21", 30), "D4-05: 20-day-old release gets NEW pill");
        check(!isReleaseNewWithinDays("2026-10-01", "2026-12-21", 30), "D4-05: >30-day-old release no NEW pill");
        check(!isReleaseNewWithinDays("2026", "2026-12-21", 30), "D4-05: year-only date does not falsely trigger NEW pill");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "wave3b_test FAILED (%d failures)\n", g_failures);
        return 1;
    }
    std::printf("wave3b_test PASSED (all Wave 3B D1/D2/D3/D4 checks green)\n");
    return 0;
}
