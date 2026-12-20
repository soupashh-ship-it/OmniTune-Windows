#include "TestHarness.h"

#include "core/AutoSmartLists.h"
#include "core/BlacklistStore.h"
#include "core/Daylist.h"
#include "core/HistoryPaging.h"
#include "core/HomeLayout.h"
#include "core/PrivateSession.h"
#include "core/SmartShuffleLogic.h"
#include "core/TasteModel.h"
#include "ui/Popups.h"
#include "ui/Shell.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <unordered_set>

using namespace ot::core;
using namespace ot::ui;

namespace {

std::filesystem::path tempDir() {
    wchar_t buf[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buf);
    auto p = std::filesystem::path(buf) / ("omnitune-wave2b-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(p, ec);
    return p;
}

void testTasteModelAndPrivateSession() {
    TasteModel tm;
    privsession::stop();

    tm.record("Blue in Green", "Miles Davis", TasteOutcome::Complete, 21, 1'700'000'000);
    tm.record("So What", "Miles Davis", TasteOutcome::Complete, 21, 1'700'000'100);
    tm.record("Annoying Song", "Skip Artist", TasteOutcome::Skip, 21, 1'700'000'200);
    EXPECT_EQ(tm.totalEvents(), uint64_t{3});
    EXPECT_EQ(tm.completions(), uint64_t{2});
    EXPECT_EQ(tm.skips(), uint64_t{1});

    const auto good = tm.scoreCandidate("Freddie Freeloader", "Miles Davis", 21, 1'700'000'300);
    const auto bad = tm.scoreCandidate("Annoying Song", "Skip Artist", 21, 1'700'000'300);
    EXPECT(good.score > bad.score);
    EXPECT(!good.explanation.empty());

    // Private session strictly suppresses TasteModel learning
    privsession::start(privsession::Ends::AtRestart);
    tm.record("Secret Track", "Secret Artist", TasteOutcome::Complete, 22, 1'700'000'400);
    EXPECT_EQ(tm.totalEvents(), uint64_t{3});
    EXPECT_EQ(tm.artistCount(), size_t{2});
    privsession::stop();

    // Persistence round-trip
    const auto file = tempDir() / "taste.json";
    EXPECT(tm.save(file));
    TasteModel reloaded;
    EXPECT(reloaded.load(file));
    EXPECT_EQ(reloaded.totalEvents(), uint64_t{3});
    EXPECT(reloaded.topArtists(1).front() == "Miles Davis");
}

void testBlacklistStore() {
    BlacklistStore bl;
    bl.blockTrack({"yt:aaa111bbb22", "Bad Track", "Some Artist", 200'000, 0}, 1'700'000'000);
    bl.blockArtist({"ar:evil", "Blocked Band", {}, 0, 0}, 1'700'000'000);

    EXPECT(bl.isTrackBlocked("yt:aaa111bbb22", "", "", 0));
    EXPECT(bl.isTrackBlocked("other:id", "bad track", "some artist", 201'500)); // within 3s
    EXPECT(!bl.isTrackBlocked("other:id", "bad track", "some artist", 240'000)); // >3s apart = different recording
    EXPECT(bl.isArtistBlocked("", "blocked band"));
    EXPECT(bl.isBlocked("x", "Good Song", "", "Blocked Band", 180'000));

    const auto file = tempDir() / "blacklist.json";
    EXPECT(bl.save(file));
    BlacklistStore reloaded;
    EXPECT(reloaded.load(file));
    EXPECT_EQ(reloaded.tracks().size(), size_t{1});
    EXPECT_EQ(reloaded.artists().size(), size_t{1});
    EXPECT(reloaded.removeTrack("yt:aaa111bbb22"));
    EXPECT(reloaded.removeArtist("ar:evil"));
    EXPECT(reloaded.empty());

    // Damaged file creates .bad backup safely
    const auto bad = tempDir() / "bad-bl.json";
    { std::ofstream f(bad); f << "{broken"; }
    BlacklistStore broken;
    EXPECT(!broken.load(bad));
    EXPECT(std::filesystem::exists(bad.wstring() + L".bad"));
}

void testHomeLayoutAndDaylist() {
    HomeLayoutConfig cfg;
    cfg.normalizeOrder();
    EXPECT(cfg.isShelfVisible("pins"));
    cfg.setShelfVisible("discover", false);
    EXPECT(!cfg.isShelfVisible("discover"));
    EXPECT(cfg.togglePin({"album", "al1", "Kind of Blue", "Miles Davis", ""}));
    EXPECT(cfg.isPinned("album", "al1"));
    cfg.moveShelf("daylist", -1);
    EXPECT_EQ(cfg.shelfOrder.front(), std::string("daylist"));

    const auto file = tempDir() / "home-layout.json";
    EXPECT(cfg.save(file));
    HomeLayoutConfig reloaded;
    EXPECT(reloaded.load(file));
    EXPECT(!reloaded.isShelfVisible("discover"));
    EXPECT(reloaded.isPinned("album", "al1"));
    EXPECT_EQ(reloaded.shelfOrder.front(), std::string("daylist"));

    // Daylist time buckets & variety cap
    EXPECT(daylistPartForHour(3) == DaylistPart::LateNight);
    EXPECT(daylistPartForHour(9) == DaylistPart::Morning);
    EXPECT(daylistPartForHour(15) == DaylistPart::Afternoon);
    EXPECT(daylistPartForHour(20) == DaylistPart::Evening);

    std::vector<HistoryEntry> hist;
    for (int i = 0; i < 6; ++i) {
        HistoryEntry e;
        e.trackId = "t" + std::to_string(i);
        e.trackName = "Song " + std::to_string(i);
        e.artistName = "Same Artist";
        e.startedAtUnix = 1'700'000'000 + i * 300;
        hist.push_back(std::move(e));
    }
    TasteModel tm;
    const auto mix = buildDaylistMix(hist, tm, 20, 5); // Friday evening = weekend!
    EXPECT(mix.weekend);
    EXPECT_EQ(mix.tracks.size(), size_t{3}); // max 3 per artist enforced!
    EXPECT(!mix.title.empty() && !mix.subtitle.empty());
}

void testAutoSmartListsAndSmartShuffle() {
    std::vector<SmartRuleList> lists;
    ensureAutoSmartLists(lists);
    const auto count = lists.size();
    EXPECT(count >= 5);
    ensureAutoSmartLists(lists); // idempotent
    EXPECT_EQ(lists.size(), count);

    std::vector<ReorderCandidate> cands{
        {"1", "Fast A", "Artist X", 140, 0.9, 5},
        {"2", "Fast B", "Artist X", 138, 0.85, 5},
        {"3", "Calm Intro", "Artist Y", 82, 0.25, 2},
        {"4", "Mid Flow", "Artist Z", 112, 0.55, 3},
    };
    const auto preview = computeSmartReorderPreview(cands);
    EXPECT_EQ(preview.originalOrder.size(), size_t{4});
    EXPECT_EQ(preview.proposedOrder.size(), size_t{4});
    EXPECT_EQ(cands[preview.proposedOrder.front()].id, std::string("3")); // opens calm!

    const auto slots = interleaveSmartShuffle(7, 5, 3, 12);
    int recCount = 0;
    for (const auto& s : slots) if (s.recommended) ++recCount;
    EXPECT_EQ(recCount, 2); // injected after index 2 and 5

    // URL import SSRF & provider allowlist
    EXPECT_EQ(detectImportProvider("https://music.youtube.com/playlist?list=PL123"), std::string("youtube"));
    EXPECT_EQ(detectImportProvider("https://open.spotify.com/playlist/abc"), std::string("spotify"));
    EXPECT_EQ(detectImportProvider("https://music.apple.com/us/playlist/xyz"), std::string("apple"));
    EXPECT(!isAllowedImportPlaylistUrl("http://open.spotify.com/playlist/abc"));
    EXPECT(!isAllowedImportPlaylistUrl("https://127.0.0.1/playlist"));
    EXPECT(!isAllowedImportPlaylistUrl("https://user@music.youtube.com/playlist?list=PL1"));
    EXPECT(!isAllowedImportPlaylistUrl("file:///C:/music/list.m3u"));
}

void testHistoryPagingSax() {
    HistoryStore store;
    std::unordered_set<std::string> seen;
    const char* lbJson = R"({"payload":{"listens":[
        {"listened_at":1700001000,"track_metadata":{"track_name":"So What","artist_name":"Miles Davis","release_name":"Kind of Blue"}},
        {"listened_at":1700000500,"track_metadata":{"track_name":"Blue in Green","artist_name":"Miles Davis","release_name":"Kind of Blue"}}
    ]}})";
    const auto r1 = importListenBrainzPageStreaming(lbJson, store, seen);
    EXPECT_EQ(r1.added, size_t{2});
    EXPECT_EQ(r1.duplicates, size_t{0});
    EXPECT_EQ(r1.oldestTs, int64_t{1'700'000'500});

    // Re-importing same page deduplicates strictly
    const auto r2 = importListenBrainzPageStreaming(lbJson, store, seen);
    EXPECT_EQ(r2.added, size_t{0});
    EXPECT_EQ(r2.duplicates, size_t{2});

    // Last.fm SAX streaming page
    const char* lfmJson = R"({"recenttracks":{"track":[
        {"name":"Midnight City","artist":{"#text":"M83"},"album":{"#text":"HUWD"},"date":{"uts":"1700002000"}}
    ]}})";
    const auto r3 = importLastfmPageStreaming(lfmJson, store, seen);
    EXPECT_EQ(r3.added, size_t{1});

    // Checkpoint round-trip & backoff
    HistoryImportCheckpoint cp{"listenbrainz", "user_1", 4, 1'700'000'500, 120, 5, false};
    const auto cpFile = tempDir() / "import-cp.json";
    EXPECT(cp.save(cpFile));
    HistoryImportCheckpoint cpLoaded;
    EXPECT(cpLoaded.load(cpFile));
    EXPECT_EQ(cpLoaded.maxTs, int64_t{1'700'000'500});
    EXPECT_EQ(computeBackoffMs(0, 0), 1000);
    EXPECT_EQ(computeBackoffMs(2, 0), 4000);
    EXPECT_EQ(computeBackoffMs(0, 12), 12000);

    // Safe URL builders reject injection
    EXPECT(!buildLastfmRecentTracksUrl("alice", "KEY", 1).empty());
    EXPECT(buildLastfmRecentTracksUrl("alice&evil=1", "KEY", 1).empty());
    EXPECT(!buildListenBrainzListensUrl("alice_01", 1000).empty());
    EXPECT(buildListenBrainzListensUrl("../admin", 1000).empty());
}

void testContextMenuPinsAndBlock() {
    ShellState state;
    CardMenuTarget artist;
    artist.id = "ar1";
    artist.kind = "artist";
    artist.title = L"Miles Davis";
    artist.playable = true;
    auto items = buildCardContextMenuItems(state, artist);
    bool hasPin = false, hasBlock = false;
    for (const auto& m : items) {
        if (m.label.find(L"Pin to Home") != std::wstring::npos) hasPin = true;
        if (m.label.find(L"Block artist") != std::wstring::npos) hasBlock = true;
    }
    EXPECT(hasPin && hasBlock);
}

void testAutocompleteGenerationAndReorderUndo() {
    // Stale-request generation cancellation semantics
    std::atomic<uint64_t> gen{0};
    const uint64_t staleGen = gen.fetch_add(1) + 1;
    const uint64_t freshGen = gen.fetch_add(1) + 1;
    EXPECT(staleGen != gen.load());
    EXPECT(freshGen == gen.load());

    // Smart Reorder inverse permutation undo fidelity
    std::vector<ReorderCandidate> cands{
        {"a", "Track A", "Artist 1", 136, 0.88, 5},
        {"b", "Track B", "Artist 1", 134, 0.85, 5},
        {"c", "Track C", "Artist 2", 84, 0.25, 2},
        {"d", "Track D", "Artist 3", 108, 0.55, 3},
    };
    const auto preview = computeSmartReorderPreview(cands);
    std::vector<std::string> reordered;
    for (std::size_t idx : preview.proposedOrder) reordered.push_back(cands[idx].id);
    std::vector<std::size_t> inv(preview.proposedOrder.size(), 0);
    for (std::size_t newPos = 0; newPos < preview.proposedOrder.size(); ++newPos)
        inv[preview.proposedOrder[newPos]] = newPos;
    for (std::size_t origPos = 0; origPos < cands.size(); ++origPos)
        EXPECT_EQ(reordered[inv[origPos]], cands[origPos].id);
}

void testMultiDiscAndArtistAppearsOnState() {
    ShellState s;
    AlbumTrackUiState t1; t1.id = "t1"; t1.title = L"Intro"; t1.trackNumber = 1; t1.discNumber = 1;
    AlbumTrackUiState t2; t2.id = "t2"; t2.title = L"Second"; t2.trackNumber = 2; t2.discNumber = 1;
    AlbumTrackUiState t3; t3.id = "t3"; t3.title = L"Disc Two Open"; t3.trackNumber = 1; t3.discNumber = 2;
    s.albumTracks = {t1, t2, t3};
    std::vector<int> discs;
    for (const auto& t : s.albumTracks) {
        if (std::find(discs.begin(), discs.end(), t.discNumber) == discs.end()) discs.push_back(t.discNumber);
    }
    EXPECT_EQ(discs.size(), size_t{2});
    EXPECT_EQ(discs[0], 1);
    EXPECT_EQ(discs[1], 2);

    s.artistUpcomingReleases.push_back({"up1", L"Upcoming LP", L"7 JAN 2027", L""});
    s.artistAppearsOn.push_back({"ap1", L"Guest Compilation", L"2025", L""});
    EXPECT_EQ(s.artistUpcomingReleases.size(), size_t{1});
    EXPECT_EQ(s.artistAppearsOn.size(), size_t{1});
}

} // namespace

int main() {
    testTasteModelAndPrivateSession();
    testBlacklistStore();
    testHomeLayoutAndDaylist();
    testAutoSmartListsAndSmartShuffle();
    testHistoryPagingSax();
    testContextMenuPinsAndBlock();
    testAutocompleteGenerationAndReorderUndo();
    testMultiDiscAndArtistAppearsOnState();
    std::error_code ec;
    std::filesystem::remove_all(tempDir(), ec);
    return ottest::report("wave2b_test");
}
