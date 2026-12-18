#include "TestHarness.h"
#include "ytmusic/Parse.h"
#include "ytmusic/YtMusic.h"

#include <YoutubeExplode/Exceptions.hpp>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace ot::catalog;
using namespace ot::ytm;

namespace {

std::string loadText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

Json fixture(const char* name) {
    const auto text = loadText(fs::path(YTM_FIXTURE_DIR) / name);
    auto j = Json::parse(text, nullptr, false);
    EXPECT(!j.is_discarded());
    return j.is_discarded() ? Json::object() : j;
}

bool squareImages(const std::vector<Image>& imgs) {
    if (imgs.empty()) return false;
    for (const auto& i : imgs)
        if (i.width != i.height) return false;
    return true;
}

const Shelf* shelfTitled(const std::vector<Shelf>& shelves, const std::string& title) {
    for (const auto& s : shelves)
        if (s.title == title) return &s;
    return nullptr;
}

fs::path tempCacheDir() {
    wchar_t base[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, base);
    fs::path dir = fs::path(base) / (L"omnitune_ytm_test_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void testIdPrefixesAndPieces() {
    EXPECT_EQ(parseDurationMs("3:47"), 227000);
    EXPECT_EQ(parseDurationMs("1:02:03"), 3723000);
    EXPECT_EQ(parseDurationMs(" 0:05 "), 5000);
    EXPECT_EQ(parseDurationMs("2013"), 0);
    EXPECT_EQ(parseDurationMs("1.2B plays"), 0);
    EXPECT_EQ(parseDurationMs(":30"), 0);
    EXPECT_EQ(parseDurationMs(""), 0);

    EXPECT_EQ(parseCount("65.4M monthly audience"), int64_t{65400000});
    EXPECT_EQ(parseCount("1,234 songs"), int64_t{1234});
    EXPECT_EQ(parseCount("6.5K views"), int64_t{6500});
    EXPECT_EQ(parseCount("1.2B plays"), int64_t{1200000000});
    EXPECT_EQ(parseCount("36 tracks"), int64_t{36});
    EXPECT_EQ(parseCount("songs"), int64_t{0});

    EXPECT(isTrackId("yt:dQw4w9WgXcQ"));
    EXPECT(!isTrackId("yt:short"));
    EXPECT(!isTrackId("spotify:track:x"));
    EXPECT(isYtmId("ytm:album:MPREb_x"));
    EXPECT(!isYtmId("yt:dQw4w9WgXcQ"));
    EXPECT_EQ(playlistId("VLRDCLAK5uy_abc"), std::string("ytm:playlist:RDCLAK5uy_abc"));
    EXPECT_EQ(playlistId("PLabc"), std::string("ytm:playlist:PLabc"));
    EXPECT_EQ(rawPlaylist("ytm:playlist:PLabc"), std::string("PLabc"));
    EXPECT_EQ(rawAlbum("ytm:album:MPREb_x"), std::string("MPREb_x"));
    EXPECT(rawAlbum("ytm:artist:UCx").empty());
    EXPECT_EQ(rawArtist(artistId("UCabc")), std::string("UCabc"));
    EXPECT_EQ(rawVideo("yt:dQw4w9WgXcQ"), std::string("dQw4w9WgXcQ"));

    const Json t = Json::parse(
        R"({"thumbnails":[{"url":"https://lh3.googleusercontent.com/abc=w60-h60-l90-rj","width":60,"height":60},
                          {"url":"https://lh3.googleusercontent.com/abc=w120-h120-l90-rj","width":120,"height":120}]})");
    const auto imgs = images(&t);
    EXPECT_EQ(imgs.size(), size_t{4});
    EXPECT_EQ(imgs.front().width, 60);
    EXPECT_EQ(imgs.back().width, 1080);
    EXPECT_EQ(imgs.back().height, 1080);
    EXPECT_EQ(imgs.back().url, std::string("https://lh3.googleusercontent.com/abc=w1080-h1080-l90-rj"));
    EXPECT(pickImage(imgs, 300) && pickImage(imgs, 300)->width == 544);

    const Json banner = Json::parse(
        R"({"thumbnails":[{"url":"https://lh3.googleusercontent.com/b=w1080-h450-p-l90-rj","width":1080,"height":450}]})");
    const auto sq = images(&banner, true);
    EXPECT(squareImages(sq));
    EXPECT_EQ(sq.size(), size_t{4});
    EXPECT_EQ(sq[2].url, std::string("https://lh3.googleusercontent.com/b=w544-h544-p-l90-rj"));

    const Json s = Json::parse(R"({"thumbnails":[{"url":"https://yt3.ggpht.com/x=s192","width":192,"height":192}]})");
    const auto ss = images(&s);
    EXPECT_EQ(ss.size(), size_t{3});
    EXPECT_EQ(ss[1].url, std::string("https://yt3.ggpht.com/x=s544"));

    const Json yt = Json::parse(R"({"thumbnails":[{"url":"https://i.ytimg.com/vi/x/hqdefault.jpg","width":480,"height":360}]})");
    EXPECT_EQ(images(&yt).size(), size_t{1});
    EXPECT(images(nullptr).empty());

    for (const char* bad : {"{}", "[]", "null", "5", R"({"contents":5})",
                            R"({"contents":{"musicShelfRenderer":{"contents":"x"}}})",
                            R"({"a":{"musicResponsiveListItemRenderer":{"flexColumns":[{"x":1},7]}}})",
                            R"({"a":{"musicTwoRowItemRenderer":{"title":{"runs":5},"navigationEndpoint":[]}}})",
                            R"({"a":{"playlistPanelRenderer":{"contents":[{"playlistPanelVideoRenderer":{"videoId":7}}]}}})"}) {
        const Json j = Json::parse(bad);
        EXPECT(parseSearch(j).tracks.empty());
        EXPECT(parseAlbum(j, "MPREb_x").tracks.empty());
        EXPECT(parseArtist(j, "UCx").page.topTracks.empty());
        EXPECT(parsePlaylist(j, "PLx").tracks.empty());
        EXPECT(parsePlaylistContinuation(j).tracks.empty());
        EXPECT(parseWatch(j).tracks.empty());
        EXPECT(parseShelves(j).shelves.empty());
        EXPECT(parseMoods(j).empty());
    }
}

void testSearchFixtures() {
    {
        const auto r = parseSearch(fixture("search_songs.json"));
        EXPECT_EQ(r.tracks.size(), size_t{16});
        EXPECT(r.albums.empty() && r.artists.empty() && r.playlists.empty());
        if (!r.tracks.empty()) {
            const Track& t = r.tracks[0];
            EXPECT_EQ(t.name, std::string("Instant Crush (feat. Julian Casablancas)"));
            EXPECT_EQ(t.id, std::string("yt:khnokW3Mw24"));
            EXPECT_EQ(t.videoId, std::string("khnokW3Mw24"));
            EXPECT_EQ(t.artists.size(), size_t{2});
            EXPECT_EQ(t.artists[0].name, std::string("Daft Punk"));
            EXPECT_EQ(t.artists[0].id, std::string("ytm:artist:UCRr1xG_2WIDs18a6cIiCxeA"));
            EXPECT_EQ(t.artists[1].name, std::string("Julian Casablancas"));
            EXPECT_EQ(t.album.id, std::string("ytm:album:MPREb_K8qWMWVqXGi"));
            EXPECT_EQ(t.album.name, std::string("Random Access Memories"));
            EXPECT_EQ(t.durationMs, 338000);
            EXPECT(t.playable);
            EXPECT(!t.isLocallyPlayable());   // Cloud tracks must never report locally playable
        }
        bool three = false;
        for (const auto& t : r.tracks)
            if (t.videoId == "Rgrt_8mXrK8") three = t.artists.size() == 3 && t.artists[2].name == "Nile Rodgers";
        EXPECT(three);
        EXPECT(r.topResult.empty());

        const auto page = parseSearchPage(fixture("search_songs.json"));
        EXPECT(!page.continuation.empty());
        EXPECT_EQ(page.results.tracks.size(), size_t{16});
        const auto more = parseSearchPage(fixture("search_songs_cont.json"));
        EXPECT_EQ(more.results.tracks.size(), size_t{4});
        EXPECT_EQ(more.results.tracks[0].videoId, std::string("F7RozpwmUIs"));
        EXPECT(!more.continuation.empty());
    }
    {
        const auto r = parseSearch(fixture("search_albums.json"));
        EXPECT_EQ(r.albums.size(), size_t{4});
        EXPECT_EQ(r.albums[0].name, std::string("Random Access Memories"));
        EXPECT_EQ(r.albums[0].id, std::string("ytm:album:MPREb_K8qWMWVqXGi"));
        EXPECT_EQ(r.albums[0].year(), std::string("2013"));
        EXPECT_EQ(r.albums[0].primaryType, std::string("Album"));
    }
    {
        const auto r = parseSearch(fixture("search_artists.json"));
        EXPECT_EQ(r.artists.size(), size_t{4});
        EXPECT_EQ(r.artists[0].name, std::string("Daft Punk"));
        EXPECT_EQ(r.artists[0].listenCount, int64_t{65400000});
    }
    {
        const auto r = parseSearch(fixture("search_playlists.json"));
        EXPECT_EQ(r.playlists.size(), size_t{4});
        EXPECT_EQ(r.playlists[0].name, std::string("Presenting Daft Punk"));
        EXPECT(r.playlists[0].countKnown);
        EXPECT_EQ(r.playlists[0].totalTracks, 35);
    }
    {
        const auto r = parseSearch(fixture("search_all.json"));
        EXPECT(!r.tracks.empty() && r.tracks[0].videoId == "khnokW3Mw24");
        EXPECT_EQ(r.topResult, std::string("ytm:artist:UCRr1xG_2WIDs18a6cIiCxeA"));
        EXPECT(!r.artists.empty() && r.artists[0].id == r.topResult);
        EXPECT(std::any_of(r.videos.begin(), r.videos.end(),
                           [](const Track& t) { return t.videoId == "yydNF8tuVmU"; }));
        for (const auto& t : r.tracks) {
            EXPECT(t.videoId != "GMKkPLUwWO4");   // podcast episode excluded
            EXPECT(t.videoId != "yydNF8tuVmU");   // music video excluded
            EXPECT(!t.isLocallyPlayable());
        }
        for (const auto& t : r.videos) {
            EXPECT(t.videoId != "GMKkPLUwWO4");   // podcast episode excluded
            EXPECT(!t.isLocallyPlayable());
        }
        for (const auto& a : r.artists) EXPECT(a.id != "ytm:artist:UCGrU_BTtdEEmK4Kl6WD1R3g");
    }
}

void testPagesAndShelvesFixtures() {
    {
        const Album a = parseAlbum(fixture("album.json"), "MPREb_K8qWMWVqXGi");
        EXPECT_EQ(a.id, std::string("ytm:album:MPREb_K8qWMWVqXGi"));
        EXPECT_EQ(a.name, std::string("Random Access Memories"));
        EXPECT_EQ(a.releaseId, std::string("OLAK5uy_kNhM2yaBTOVwrcZJepB1C9P3-n5_Sfy5c"));
        EXPECT_EQ(a.tracks.size(), size_t{13});
        EXPECT_EQ(a.totalTracks, 13);
        EXPECT_EQ(a.tracks[4].videoId, std::string("a5uQMwRMHcs"));
        EXPECT_EQ(a.tracks[4].trackNumber, 5);
        EXPECT(!a.tracks[4].isLocallyPlayable());
    }
    {
        const auto r = parseArtist(fixture("artist.json"), "UCRr1xG_2WIDs18a6cIiCxeA");
        const auto& p = r.page;
        EXPECT_EQ(p.artist.name, std::string("Daft Punk"));
        EXPECT(squareImages(p.artist.images));
        EXPECT_EQ(p.monthlyListeners, int64_t{65400000});
        EXPECT_EQ(p.followers, int64_t{7220000});
        EXPECT(!p.banner.empty() && p.banner.back().width > p.banner.back().height);
        EXPECT(p.bio.rfind("Daft Punk were a French electronic music duo", 0) == 0);
        EXPECT(p.bio.find("From Wikipedia") == std::string::npos);
        EXPECT_EQ(p.bioSource, std::string("Wikipedia"));
        EXPECT_EQ(r.allAlbums.id, std::string("MPADUCRr1xG_2WIDs18a6cIiCxeA"));
        EXPECT_EQ(r.radioPlaylistId, std::string("RDEMni3jl65KF37F9JYsJM8DGg"));
        EXPECT_EQ(r.songsPlaylistId, std::string("OLAK5uy_lNVBcjNtiCwq-n95uoxJ-Gd4vsfMkyZNs"));
        EXPECT_EQ(p.topTracks.size(), size_t{3});
    }
    {
        const auto r = parseReleases(fixture("releases.json"), {"ytm:artist:UCRr1xG_2WIDs18a6cIiCxeA", "Daft Punk"});
        EXPECT_EQ(r.releases.size(), size_t{11});
        EXPECT(r.continuation.empty());
    }
    {
        const auto r = parsePlaylist(fixture("playlist.json"), "PLt5IiqEadInpLjM3jcq_B0kjC4Mm0bL6N");
        EXPECT_EQ(r.playlist.totalTracks, 36);
        EXPECT_EQ(r.tracks.size(), size_t{5});
        EXPECT_EQ(r.tracks[0].videoId, std::string("HyHNuVaZJ-k"));

        const auto rl = parsePlaylist(fixture("playlist_long.json"), "RDCLAK5uy_mkXiaMATud8GJQ3aX7f0nCeCqvehA9wTQ");
        EXPECT(!rl.continuation.empty() && !rl.continuationInUrl);
        EXPECT_EQ(rl.playlist.totalTracks, 118);
        const auto rc = parsePlaylistContinuation(fixture("playlist_cont.json"));
        EXPECT(!rc.tracks.empty() && rc.tracks[0].videoId == "kOkQ4T5WO9E");
    }
    {
        const auto w = parseWatch(fixture("next.json"));
        EXPECT_EQ(w.tracks.size(), size_t{8});
        EXPECT(!w.continuation.empty());
        std::vector<std::string> explicitIds;
        for (const auto& t : w.tracks)
            if (t.explicitContent) explicitIds.push_back(t.videoId);
        EXPECT((explicitIds == std::vector<std::string>{"5nCOjdHeYjM", "3_g2un5M350"}));
        const auto c = parseWatchContinuation(fixture("next_cont.json"));
        EXPECT_EQ(c.tracks.size(), size_t{6});
    }
    {
        const auto h = parseShelves(fixture("home.json"));
        EXPECT(!h.shelves.empty() && !h.continuation.empty());
        const auto hc = parseShelvesContinuation(fixture("home_cont.json"));
        EXPECT(!hc.shelves.empty());
        const auto e = parseShelves(fixture("explore.json"));
        EXPECT(shelfTitled(e.shelves, "New albums & singles") != nullptr);
        EXPECT(shelfTitled(e.shelves, "Trending") != nullptr);
        EXPECT(shelfTitled(e.shelves, "Moods & genres") == nullptr);
        const auto ch = parseShelves(fixture("charts.json"));
        EXPECT(shelfTitled(ch.shelves, "Video charts") != nullptr);
        EXPECT(shelfTitled(ch.shelves, "Top artists") != nullptr);
        const auto m = parseMoods(fixture("moods.json"));
        EXPECT(m.size() >= size_t{6});
        const auto ms = parseShelves(fixture("mood.json")).shelves;
        EXPECT(ms.size() >= size_t{2});
    }
}

void testMockedClientSearchBrowseCacheAndRateLimit() {
    const fs::path cacheDir = tempCacheDir();
    clearCache();
    setDiskCacheDir(cacheDir);
    clearDiskCache();
    resetStatsForTests();

    const std::string fSearchAll = loadText(fs::path(YTM_FIXTURE_DIR) / "search_all.json");
    const std::string fSearchSongs = loadText(fs::path(YTM_FIXTURE_DIR) / "search_songs.json");
    const std::string fSearchSongsCont = loadText(fs::path(YTM_FIXTURE_DIR) / "search_songs_cont.json");
    const std::string fSearchAlbums = loadText(fs::path(YTM_FIXTURE_DIR) / "search_albums.json");
    const std::string fSearchArtists = loadText(fs::path(YTM_FIXTURE_DIR) / "search_artists.json");
    const std::string fSearchPlaylists = loadText(fs::path(YTM_FIXTURE_DIR) / "search_playlists.json");
    const std::string fAlbum = loadText(fs::path(YTM_FIXTURE_DIR) / "album.json");
    const std::string fArtist = loadText(fs::path(YTM_FIXTURE_DIR) / "artist.json");
    const std::string fReleases = loadText(fs::path(YTM_FIXTURE_DIR) / "releases.json");
    const std::string fPlaylist = loadText(fs::path(YTM_FIXTURE_DIR) / "playlist.json");
    const std::string fHome = loadText(fs::path(YTM_FIXTURE_DIR) / "home.json");
    const std::string fHomeCont = loadText(fs::path(YTM_FIXTURE_DIR) / "home_cont.json");
    const std::string fExplore = loadText(fs::path(YTM_FIXTURE_DIR) / "explore.json");
    const std::string fCharts = loadText(fs::path(YTM_FIXTURE_DIR) / "charts.json");
    const std::string fMoods = loadText(fs::path(YTM_FIXTURE_DIR) / "moods.json");
    const std::string fMood = loadText(fs::path(YTM_FIXTURE_DIR) / "mood.json");
    const std::string fNext = loadText(fs::path(YTM_FIXTURE_DIR) / "next.json");
    const std::string fNextCont = loadText(fs::path(YTM_FIXTURE_DIR) / "next_cont.json");

    std::atomic<bool> trigger429{false};
    setTransport([&](const YoutubeExplode::Music::MusicRequest& req, const CT&) -> std::string {
        if (trigger429.load()) throw YoutubeExplode::Exceptions::RequestLimitExceededException("Too Many Requests");
        const Json body = Json::parse(req.body, nullptr, false);
        if (req.endpoint == "search") {
            if (!req.query.empty()) return fSearchSongsCont;
            const std::string params = body.value("params", "");
            if (params.empty()) return fSearchAll;
            if (params == "EgWKAQIIAWoMEA4QChADEAQQCRAF") return fSearchSongs;
            if (params == "EgWKAQIYAWoMEA4QChADEAQQCRAF") return fSearchAlbums;
            if (params == "EgWKAQIgAWoMEA4QChADEAQQCRAF") return fSearchArtists;
            return fSearchPlaylists;
        }
        if (req.endpoint == "browse") {
            if (!req.query.empty()) return fHomeCont;
            const std::string id = body.value("browseId", "");
            if (id == "MPREb_K8qWMWVqXGi") return fAlbum;
            if (id == "UCRr1xG_2WIDs18a6cIiCxeA") return fArtist;
            if (id == "MPADUCRr1xG_2WIDs18a6cIiCxeA") return fReleases;
            if (id == "FEmusic_home") return fHome;
            if (id == "FEmusic_explore") return fExplore;
            if (id == "FEmusic_charts") return fCharts;
            if (id == "FEmusic_moods_and_genres") return fMoods;
            if (id == "FEmusic_moods_and_genres_category") return fMood;
            return fPlaylist;
        }
        if (req.endpoint == "next") return req.query.empty() ? fNext : fNextCont;
        return "{}";
    });

    // Full parallel search + continuation paging + memory cache hit on repeat.
    const SearchResults sr = search("daft punk", 18);
    EXPECT_EQ(sr.topResult, std::string("ytm:artist:UCRr1xG_2WIDs18a6cIiCxeA"));
    EXPECT_EQ(sr.tracks.size(), size_t{18});   // paged through continuation cleanly (16 + 4 -> 18)
    for (const auto& t : sr.tracks) EXPECT(!t.isLocallyPlayable());

    const auto st1 = stats();
    const SearchResults srCached = search("daft punk", 18);
    EXPECT_EQ(srCached.tracks.size(), size_t{18});
    const auto st2 = stats();
    EXPECT_EQ(st2.requests, st1.requests);
    EXPECT(st2.cacheHits > st1.cacheHits);

    // Album browse + memory hit + disk hit after clearing memory cache.
    const Album al1 = album("ytm:album:MPREb_K8qWMWVqXGi");
    EXPECT_EQ(al1.tracks.size(), size_t{13});
    EXPECT(diskCacheBytes() > 0);
    const auto st3 = stats();
    clearCache();
    const Album al2 = album("ytm:album:MPREb_K8qWMWVqXGi");
    EXPECT_EQ(al2.name, std::string("Random Access Memories"));
    const auto st4 = stats();
    EXPECT_EQ(st4.requests, st3.requests);
    EXPECT(st4.diskHits > st3.diskHits);

    // Artist page + "See all" releases + home/explore/charts + moods + radio queues.
    const ArtistPage ap = artistPage("ytm:artist:UCRr1xG_2WIDs18a6cIiCxeA");
    EXPECT_EQ(ap.artist.name, std::string("Daft Punk"));
    EXPECT(!ap.topTracks.empty());
    const auto allRels = artistReleases("ytm:artist:UCRr1xG_2WIDs18a6cIiCxeA", ReleaseGroup::Albums);
    EXPECT_EQ(allRels.size(), size_t{11});
    const auto shelves = home();
    EXPECT(shelves.size() >= size_t{4});
    EXPECT(moods().size() >= size_t{6});
    EXPECT(moodShelves("ggMPOg1uX1JOQWZFeDByc2Jm").size() >= size_t{2});
    const auto rq = radio("yt:khnokW3Mw24", 12);
    EXPECT_EQ(rq.size(), size_t{12});
    for (const auto& t : rq) EXPECT(!t.isLocallyPlayable());

    // 429 rate-limit exception mapping to ApiError(429).
    trigger429.store(true);
    bool got429 = false;
    try {
        (void)searchKind("daft punk 429", SearchKind::Songs);
    } catch (const ApiError& err) {
        got429 = (err.status == 429);
    }
    EXPECT(got429);

    clearCache();
    clearDiskCache();
    setTransport({});
    setDiskCacheDir({});
    std::error_code ec;
    fs::remove_all(cacheDir, ec);
}

void testSearchBoundedTimeoutPartialFailAndCancel() {
    clearCache();
    clearDiskCache();
    resetStatsForTests();

    const std::string fSearchAll = loadText(fs::path(YTM_FIXTURE_DIR) / "search_all.json");
    const std::string fSearchSongs = loadText(fs::path(YTM_FIXTURE_DIR) / "search_songs.json");

    // 1. All-failed: every category throws -> search() throws genuine failure promptly and does not cache.
    {
        setTransport([](const YoutubeExplode::Music::MusicRequest&, const CT&) -> std::string {
            throw YoutubeExplode::Exceptions::HttpRequestException("HTTP 400 offline", 400);
        });
        const auto t0 = std::chrono::steady_clock::now();
        int caughtStatus = 0;
        try {
            (void)search("all fail query", 10, {}, std::chrono::milliseconds(1500));
        } catch (const ApiError& err) {
            caughtStatus = err.status;
        }
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        EXPECT_EQ(caughtStatus, 400);
        EXPECT(elapsedMs < 1000);
        EXPECT_EQ(stats().cacheHits, 0);
    }

    // 2. Partial-completion: Songs succeeds while others fail -> completed category renders, incomplete not cached.
    {
        setTransport([&](const YoutubeExplode::Music::MusicRequest& req, const CT&) -> std::string {
            const Json body = Json::parse(req.body, nullptr, false);
            if (body.value("params", "") == "EgWKAQIIAWoMEA4QChADEAQQCRAF") return fSearchSongs;
            throw YoutubeExplode::Exceptions::HttpRequestException("category unavailable", 503);
        });
        const SearchResults partialRes = search("partial fail query", 10, {}, std::chrono::milliseconds(1500));
        EXPECT(!partialRes.tracks.empty());
        const int reqsBeforeRetry = stats().requests;
        (void)search("partial fail query", 10, {}, std::chrono::milliseconds(1500));
        EXPECT(stats().requests > reqsBeforeRetry);
    }

    // 3. Timeout with partial success: Songs fast, remaining categories hung -> partial callback fires before timeout.
    {
        std::atomic<bool> sawCancelled{false};
        std::atomic<int> partialCount{0};
        setTransport([&](const YoutubeExplode::Music::MusicRequest& req, const CT& ct) -> std::string {
            const Json body = Json::parse(req.body, nullptr, false);
            if (body.value("params", "") == "EgWKAQIIAWoMEA4QChADEAQQCRAF") return fSearchSongs;
            for (int step = 0; step < 30; ++step) {
                if (ct.isCancellationRequested()) {
                    sawCancelled.store(true);
                    ct.throwIfCancellationRequested();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return fSearchAll;
        });
        const auto t0 = std::chrono::steady_clock::now();
        const SearchResults boundedRes = search(
            "partial hang query", 10, {}, std::chrono::milliseconds(120),
            [&](const SearchResults& snap) {
                if (!snap.tracks.empty()) ++partialCount;
            });
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        EXPECT(!boundedRes.tracks.empty());
        EXPECT(partialCount.load() >= 1);
        EXPECT(elapsedMs < 500);
        for (int wait = 0; wait < 20 && !sawCancelled.load(); ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        EXPECT(sawCancelled.load());
    }

    // 4. All categories hung -> bounded deadline throws ApiError(408) without blocking.
    {
        setTransport([](const YoutubeExplode::Music::MusicRequest&, const CT& ct) -> std::string {
            for (int step = 0; step < 30; ++step) {
                ct.throwIfCancellationRequested();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return "{}";
        });
        const auto t0 = std::chrono::steady_clock::now();
        int caughtStatus = 0;
        try {
            (void)search("all hang query", 10, {}, std::chrono::milliseconds(90));
        } catch (const ApiError& err) {
            caughtStatus = err.status;
        }
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        EXPECT_EQ(caughtStatus, 408);
        EXPECT(elapsedMs < 500);
    }

    // 5. External cancellation mid-flight -> throws OperationCanceledException promptly (query-change simulation).
    {
        YoutubeExplode::CancellationTokenSource cts;
        setTransport([](const YoutubeExplode::Music::MusicRequest&, const CT& ct) -> std::string {
            for (int step = 0; step < 30; ++step) {
                ct.throwIfCancellationRequested();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return "{}";
        });
        std::thread canceller([&cts] {
            std::this_thread::sleep_for(std::chrono::milliseconds(70));
            cts.cancel();
        });
        const auto t0 = std::chrono::steady_clock::now();
        bool caughtCancel = false;
        try {
            (void)search("query change cancel", 10, cts.token(), std::chrono::milliseconds(2000));
        } catch (const YoutubeExplode::Exceptions::OperationCanceledException&) {
            caughtCancel = true;
        }
        canceller.join();
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        EXPECT(caughtCancel);
        EXPECT(elapsedMs < 500);
    }

    clearCache();
    clearDiskCache();
    setTransport({});
}

} // namespace

int main() {
    EXPECT(parseDurationMs("999999999999999:59") == 0);
    EXPECT(parseDurationMs("999999:59") == 0);
    EXPECT(parseCount("999999999999999999999999999999999999B") == 0);

    testIdPrefixesAndPieces();
    testSearchFixtures();
    testPagesAndShelvesFixtures();
    testMockedClientSearchBrowseCacheAndRateLimit();
    testSearchBoundedTimeoutPartialFailAndCancel();
    return ottest::report("ytmusic_test");
}
