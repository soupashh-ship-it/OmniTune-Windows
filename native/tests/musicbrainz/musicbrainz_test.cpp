#include "TestHarness.h"
#include "core/Settings.h"
#include "core/Util.h"
#include "musicbrainz/ArtistGenresStore.h"
#include "musicbrainz/LbRadio.h"
#include "musicbrainz/MusicBrainz.h"
#include "musicbrainz/Net.h"
#include "musicbrainz/Parse.h"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace d = ot::mb::detail;
namespace lb = ot::mb::lbradio;
using namespace ot::catalog;
using namespace ot::mb;

namespace {

std::string loadText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

d::json fixture(const char* name) {
    const auto text = loadText(fs::path(MB_FIXTURE_DIR) / name);
    auto j = d::json::parse(text, nullptr, false);
    EXPECT(!j.is_discarded());
    return j.is_discarded() ? d::json{} : j;
}

fs::path tempRoot(const wchar_t* tag) {
    wchar_t base[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, base);
    fs::path dir = fs::path(base) / (std::wstring(tag) + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void testOfflineMusicBrainzAndListenBrainzFixtures() {
    // Models and CAA helper.
    {
        auto imgs = coverArt("abc");
        EXPECT_EQ(imgs.size(), size_t{3});
        EXPECT(pickImage(imgs, 300) && pickImage(imgs, 300)->width == 500);
        EXPECT(pickImage(imgs, 5000) && pickImage(imgs, 5000)->width == 1200);
        EXPECT(pickImage({}, 100) == nullptr);
        EXPECT(coverArt("").empty());
        Track t;
        t.artists = {{"1", "A"}, {"2", "B"}};
        EXPECT_EQ(t.artistLine(), std::string("A, B"));
        EXPECT(!t.isLocallyPlayable());
    }

    // Queries.
    {
        EXPECT(d::hasFieldPrefix("tag:\"anadolu rock\""));
        EXPECT(d::hasFieldPrefix("tag:rock"));
        EXPECT(d::hasFieldPrefix("foo AND country:TR"));
        EXPECT(!d::hasFieldPrefix("Tarkan"));
        EXPECT(!d::hasFieldPrefix("Re:Cognition"));
        EXPECT_EQ(d::releaseGroupQuery("tag:\"anadolu rock\""), std::string("tag:\"anadolu rock\""));
        EXPECT_EQ(d::luceneEscape("AC/DC (live)"), std::string("AC\\/DC \\(live\\)"));
        EXPECT_EQ(d::recordingQuery("Tarkan Şımarık"),
                  std::string("(recording:(tarkan Şımarık) OR artist:(tarkan Şımarık)) AND video:false"));
        EXPECT(d::artistQuery("  ").empty());
    }

    // Artists, curated genres, Wikidata, Commons, Wikipedia.
    {
        auto artists = d::parseArtistSearch(fixture("artist_search.json"), 10);
        EXPECT(!artists.empty());
        EXPECT_EQ(artists[0].name, std::string("Tarkan"));
        EXPECT_EQ(artists[0].country, std::string("TR"));
        EXPECT_EQ(artists[0].beginYear, std::string("1972"));
        EXPECT(!artists[0].tags.empty() && artists[0].tags[0] == "pop");

        const auto lookup = fixture("artist_lookup.json");
        const auto a = d::parseArtist(lookup);
        EXPECT_EQ(a.id, std::string("4ec2451d-ed0c-4273-b683-4c1312df25fd"));
        EXPECT_EQ(a.type, std::string("Person"));
        EXPECT_EQ(d::wikidataId(lookup), std::string("Q485771"));
        const auto file = d::wikidataImageFile(fixture("wikidata_entity.json"));
        EXPECT_EQ(file, std::string("Tarkan (9).jpg"));

        const auto genres = d::parseGenres(fixture("artist_genres.json"), 4);
        EXPECT((genres == std::vector<std::string>{"alternative rock", "art rock", "rock", "electronic"}));
        EXPECT_EQ(d::parseGenres(fixture("artist_genres.json")).size(), size_t{5});
        EXPECT(d::parseGenres(lookup).empty());
        EXPECT((d::parseGenres(d::json::parse(R"({"genres":[{"name":"pop","count":0},{"name":"rock","count":2}]})")) ==
                std::vector<std::string>{"rock"}));
        const auto radiohead = fixture("artist_search_radiohead.json");
        EXPECT_EQ(d::pickArtistByName(radiohead, "radiohead"), std::string("a74b1b7f-71a5-4011-9441-d0b5e4122711"));
        EXPECT(d::pickArtistByName(radiohead, "Radiohead 3").empty());
        EXPECT_EQ(d::pickArtistByName(fixture("artist_search.json"), "TARKAN"),
                  std::string("4ec2451d-ed0c-4273-b683-4c1312df25fd"));
        EXPECT(d::pickArtistByName(fixture("artist_search.json"), "DJ Tarkan").empty());

        const auto photos = d::commonsImages(file);
        EXPECT_EQ(photos.size(), size_t{3});
        EXPECT_EQ(photos[1].url,
                  std::string("https://commons.wikimedia.org/wiki/Special:FilePath/Tarkan_%289%29.jpg?width=500"));

        const auto links = d::parseArtistLinks(lookup);
        EXPECT_EQ(links.size(), size_t{5});
        EXPECT_EQ(links[0].kind, std::string("website"));
        EXPECT_EQ(links[4].kind, std::string("youtube"));

        const auto entity = d::json::parse(
            R"j({"entities":{"Q1":{"sitelinks":{"trwiki":{"site":"trwiki","title":"Duman (müzik grubu)"},"enwiki":{"title":"Duman (band)"}}}}})j");
        EXPECT_EQ(d::wikipediaTitle(entity, "trwiki"), std::string("Duman (müzik grubu)"));
        EXPECT_EQ(d::wikipediaTitle(entity, "enwiki"), std::string("Duman (band)"));
        const auto summary = d::parseWikipediaSummary(d::json::parse(
            R"j({"type":"standard","extract":"  Duman, 1999'da kurulan bir rock grubu.\n","content_urls":{"desktop":{"page":"https://tr.wikipedia.org/wiki/Duman_(m%C3%BCzik_grubu)"}}})j"));
        EXPECT_EQ(summary.text, std::string("Duman, 1999'da kurulan bir rock grubu."));
        EXPECT(d::parseWikipediaSummary(d::json::parse(R"({"type":"disambiguation","extract":"x"})")).text.empty());
    }

    // Release groups & representative release.
    {
        auto albums = d::parseReleaseGroupSearch(fixture("release_group_search.json"), true, 10);
        EXPECT(!albums.empty() && albums[0].images.size() == 3);
        auto browse = d::parseReleaseGroupBrowse(fixture("release_group_browse.json"));
        EXPECT_EQ(browse.size(), size_t{10});
        d::sortNewestFirst(browse);
        for (size_t i = 1; i < browse.size(); ++i) EXPECT(browse[i - 1].firstReleaseDate >= browse[i].firstReleaseDate);

        auto rg = fixture("release_group_lookup.json");
        auto al = d::parseReleaseGroup(rg);
        EXPECT_EQ(al.name, std::string("Karma"));
        EXPECT_EQ(d::pickRepresentativeRelease(rg), std::string("39a72717-1477-43ab-90e7-83d429bf85e1"));
        d::applyRelease(al, fixture("release_lookup.json"));
        EXPECT_EQ(al.tracks.size(), size_t{3});
        EXPECT_EQ(al.tracks[0].id, std::string("9c7b0a23-236a-4fb3-880e-62896df12db4"));
        EXPECT(!al.tracks[0].isLocallyPlayable());
    }

    // Recordings, credits, relations, and ListenBrainz.
    {
        auto tracks = d::rankRecordingSearch(d::parseRecordingHits(fixture("recording_search.json")), "Tarkan", true, 10);
        EXPECT(!tracks.empty());
        auto hits = d::parseRecordingHits(fixture("artist_recordings.json"));
        EXPECT_EQ(hits.size(), size_t{12});
        auto pop = d::parsePopularity(fixture("lb_popularity_recording.json"));
        EXPECT_EQ(pop.size(), size_t{2});
        auto top = d::rankTopTracks(hits, {{hits.back().track.id, 999999}}, 5);
        EXPECT_EQ(top.size(), size_t{5});
        EXPECT(top[0].listenCount >= 999999);

        EXPECT_EQ(d::searchableTitle("Song (feat. Guest) - 2011 Remaster"), std::string("Song"));
        const auto credits = d::parseRecordingCredits(d::json::parse(R"({
            "artist-credit": [{"name": "Artist", "artist": {"id": "a1", "name": "Artist"}}],
            "relations": [
                {"type": "producer", "target-type": "artist", "artist": {"id": "p1", "name": "Max"}},
                {"type": "mix", "target-type": "artist", "artist": {"id": "e1", "name": "Alex"}},
                {"type": "recording", "target-type": "label", "label": {"id": "l1", "name": "Warner"}},
                {"type": "performance", "target-type": "work", "work": {"id": "w1", "relations": [{"type": "composer", "target-type": "artist", "artist": {"id": "w2", "name": "Ada"}}]}}
            ]
        })"));
        EXPECT_EQ(credits.group(CreditGroup::Producers).size(), size_t{1});
        EXPECT_EQ(credits.group(CreditGroup::Engineers).size(), size_t{1});
        EXPECT_EQ(credits.group(CreditGroup::Writers).size(), size_t{1});
        EXPECT_EQ(credits.sources[0], std::string("Warner"));

        auto artists = d::parseLbArtists(fixture("lb_sitewide_artists.json"), 10);
        EXPECT_EQ(artists.size(), size_t{3});
        auto rgs = d::parseLbReleaseGroups(fixture("lb_sitewide_release_groups.json"), 10);
        EXPECT(!rgs.empty() && !rgs[0].images.empty());
        auto recs = d::parseLbRecordings(fixture("lb_sitewide_recordings.json"), 10);
        EXPECT_EQ(recs.size(), size_t{2});
        auto fresh = d::parseFreshReleases(fixture("lb_fresh_releases.json"), 10);
        EXPECT(!fresh.empty());
        auto similar = d::parseSimilarArtists(fixture("lb_similar_artists.json"), "4ec2451d-ed0c-4273-b683-4c1312df25fd", 10);
        EXPECT(!similar.empty() && similar[0].name == "Mustafa Sandal");
    }

    // Junk resilience.
    {
        const d::json junk[] = {d::json(), d::json::array(), d::json(42),
                                d::json::parse(R"({"artists":[null,1,{"id":5}],"releases":"x","media":[{"tracks":[{}]}]})")};
        for (const auto& j : junk) {
            (void)d::parseArtistSearch(j, 5);
            (void)d::parseReleaseGroupSearch(j, true, 5);
            (void)d::parseRecordingHits(j);
            (void)d::pickRepresentativeRelease(j);
            Album a;
            d::applyRelease(a, j);
            (void)d::parseLbRecordings(j, 5);
            (void)d::parseFreshReleases(j, 5);
            (void)d::parseSimilarArtists(j, "", 5);
        }
    }
}

void testLbRadioOfflineFixtures() {
    using K = lb::PromptTerm::Kind;
    EXPECT_EQ(lb::prompt({{K::Artist, "Daft Punk"}, {K::Artist, "Justice"}, {K::Tag, "house"}, {K::Tag, "french touch"}}),
              std::string("artist:(Daft Punk) artist:(Justice) tag:(house,french touch)::or"));
    EXPECT_EQ(lb::prompt({{K::Artist, " AC/DC (live): best, of "}}), std::string("artist:(AC/DC live best of)"));
    EXPECT(lb::prompt({{K::Artist, "():,"}, {K::Tag, " "}}).empty());

    EXPECT(lb::modeFor(0.1) == lb::Mode::Easy);
    EXPECT(lb::modeFor(0.5) == lb::Mode::Medium);
    EXPECT(lb::modeFor(0.9) == lb::Mode::Hard);

    auto recs = lb::parseJspf(fixture("lb_explore.json"));
    EXPECT_EQ(recs.size(), size_t{4});
    EXPECT_EQ(recs[0].title, std::string("Imagine"));
    EXPECT(lb::parseJspf(fixture("lb_explore_401.json")).empty());

    auto tags = lb::parseTagRecordings(fixture("lb_tags.json"));
    EXPECT_EQ(tags.size(), size_t{10});

    auto artist = lb::parseArtistRadio(fixture("lb_artist_radio.json"));
    EXPECT_EQ(artist.size(), size_t{9});
    for (size_t i = 0; i + 3 <= artist.size(); i += 3) {
        std::set<std::string> names;
        for (size_t k = i; k < i + 3; ++k) names.insert(artist[k].artists.empty() ? "" : artist[k].artists[0].name);
        EXPECT_EQ(names.size(), size_t{3});
    }

    auto all = artist;
    all.insert(all.end(), tags.begin(), tags.end());
    lb::applyMetadata(all, fixture("lb_metadata.json"));
    int named = 0;
    for (const auto& r : all) named += r.named() ? 1 : 0;
    EXPECT_EQ(named, 3);
    const Track mapped = lb::toTrack(all[0]);
    EXPECT(!mapped.isLocallyPlayable());
}

void testMockedTransportRetryCacheAndGenresStore() {
    const fs::path root = tempRoot(L"omnitune_mb_test_");
    net::resetForTests();
    net::setCacheDir(root / L"mb");
    net::setTimingForTests(0, 5);   // fast unit retries while still invoking backoff path
    ArtistGenresStore::instance().setPath(root / L"artist_genres.json");
    ArtistGenresStore::instance().clear();

    const std::string fArtistSearch = loadText(fs::path(MB_FIXTURE_DIR) / "artist_search_radiohead.json");
    const std::string fArtistGenres = loadText(fs::path(MB_FIXTURE_DIR) / "artist_genres.json");
    const std::string fRgLookup = loadText(fs::path(MB_FIXTURE_DIR) / "release_group_lookup.json");
    const std::string fRelLookup = loadText(fs::path(MB_FIXTURE_DIR) / "release_lookup.json");
    const std::string fExplore = loadText(fs::path(MB_FIXTURE_DIR) / "lb_explore.json");

    const std::string repRgId = "11111111-2222-3333-4444-555555555555";
    std::atomic<int> rgAttempts{0};
    net::setTransport([&](std::string_view, std::string_view url,
                          const std::vector<std::pair<std::string, std::string>>& headers,
                          std::string_view) -> ot::core::HttpResponse {
        ot::core::HttpResponse resp;
        if (url.find("release-group/" + repRgId) != std::string_view::npos) {
            if (++rgAttempts == 1) {
                resp.status = 503;
                return resp;   // exercises MusicBrainz 503 retry/backoff
            }
            resp.status = 200;
            resp.body = fRgLookup;
            return resp;
        }
        if (url.find("release/39a72717-1477-43ab-90e7-83d429bf85e1") != std::string_view::npos) {
            resp.status = 200;
            resp.body = fRelLookup;
            return resp;
        }
        if (url.find("artist?query=") != std::string_view::npos) {
            resp.status = 200;
            resp.body = fArtistSearch;
            return resp;
        }
        if (url.find("artist/a74b1b7f-71a5-4011-9441-d0b5e4122711?inc=genres") != std::string_view::npos) {
            resp.status = 200;
            resp.body = fArtistGenres;
            return resp;
        }
        if (url.find("explore/lb-radio") != std::string_view::npos) {
            bool hasTok = false;
            for (const auto& [k, v] : headers)
                if (k == "Authorization" && v == "Token lb-user-tok") hasTok = true;
            resp.status = hasTok ? 200 : 401;
            resp.rateLimitRemaining = 0;
            resp.rateLimitResetIn = 1;
            resp.body = fExplore;
            return resp;
        }
        resp.status = 404;
        return resp;
    });

    // 1. 503 retry -> album parse -> LRU hit -> disk hit after clearing LRU.
    const Album al = album(repRgId);
    EXPECT_EQ(rgAttempts.load(), 2);
    EXPECT_EQ(al.tracks.size(), size_t{3});
    EXPECT_EQ(al.tracks[0].isLocallyPlayable(), false);
    const auto s1 = net::stats();
    (void)album(repRgId);
    const auto s2 = net::stats();
    EXPECT_EQ(s2.networkRequests, s1.networkRequests);
    EXPECT(s2.memoryHits > s1.memoryHits);
    net::clearMemoryCache();
    (void)album(repRgId);
    const auto s3 = net::stats();
    EXPECT_EQ(s3.networkRequests, s2.networkRequests);
    EXPECT(s3.diskHits > s2.diskHits);

    // 1b. Batch G1 (P1-27): reject invalid / non-UUID MBIDs before constructing URLs.
    bool rejectedBadAlbum = false;
    try { (void)album("../evil"); } catch (const ApiError&) { rejectedBadAlbum = true; }
    EXPECT(rejectedBadAlbum);
    bool rejectedBadArtist = false;
    try { (void)artist("not-a-uuid?inc=x"); } catch (const ApiError&) { rejectedBadArtist = true; }
    EXPECT(rejectedBadArtist);
    bool rejectedBadRec = false;
    try { (void)recording("x/y"); } catch (const ApiError&) { rejectedBadRec = true; }
    EXPECT(rejectedBadRec);

    // 2. ListenBrainz token forwarding.
    const auto explored = lb::explore("artist:(Daft Punk)", lb::Mode::Medium, "lb-user-tok", {});
    EXPECT_EQ(explored.size(), size_t{4});

    // 3. ArtistGenresStore + Settings genreLookup guard + UTF-8 BOM persistence.
    auto& settings = ot::core::Settings::get();
    settings.set("genreLookup", false);
    EXPECT(lookupArtistGenres("Radiohead").empty());

    settings.set("genreLookup", true);
    const auto reqsBeforeGenre = net::stats().networkRequests;
    const auto genres1 = lookupArtistGenres("Radiohead");
    EXPECT_EQ(genres1.size(), size_t{5});
    EXPECT_EQ(genres1[0], std::string("alternative rock"));
    EXPECT(net::stats().networkRequests > reqsBeforeGenre);

    // Case-insensitive cache hit requires zero network calls & persists with UTF-8 BOM.
    const auto reqsAfterFirst = net::stats().networkRequests;
    const auto genres2 = lookupArtistGenres("  RADIOHEAD  ");
    EXPECT_EQ(genres2, genres1);
    EXPECT_EQ(net::stats().networkRequests, reqsAfterFirst);

    std::ifstream rawIn(root / L"artist_genres.json", std::ios::binary);
    std::string rawBytes((std::istreambuf_iterator<char>(rawIn)), std::istreambuf_iterator<char>());
    EXPECT(rawBytes.size() >= 3 && static_cast<unsigned char>(rawBytes[0]) == 0xEF &&
           static_cast<unsigned char>(rawBytes[1]) == 0xBB && static_cast<unsigned char>(rawBytes[2]) == 0xBF);

    // TTL boundaries: non-empty expires > 180 days; empty expires > 30 days.
    auto& gs = ArtistGenresStore::instance();
    const int64_t now = ot::core::nowUnixSeconds();
    gs.set("Band Pop", {"pop"}, "m1", now - 100LL * 86400LL);
    EXPECT(!gs.needsRefresh("band pop", now));
    EXPECT(gs.needsRefresh("band pop", now + 90LL * 86400LL));   // total 190d > 180d
    gs.set("Empty Band", {}, "m2", now - 20LL * 86400LL);
    EXPECT(!gs.needsRefresh("empty band", now));
    EXPECT(gs.needsRefresh("empty band", now + 15LL * 86400LL));   // total 35d > 30d

    // Reload from disk.
    ArtistGenresStore reloaded(root / L"artist_genres.json");
    EXPECT_EQ(reloaded.getCached("Radiohead").size(), size_t{5});

    // Batch G1 (P1-26): transient error fetching artist tags must NOT persist an empty genre entry.
    {
        const std::string failArtistId = "22222222-3333-4444-5555-666666666666";
        net::setTransport([&](std::string_view, std::string_view url,
                              const std::vector<std::pair<std::string, std::string>>&,
                              std::string_view) -> ot::core::HttpResponse {
            ot::core::HttpResponse resp;
            if (url.find("inc=genres") != std::string_view::npos) {
                resp.status = 200;
                resp.body = R"({"genres":[]})";
                return resp;
            }
            resp.status = 500;
            return resp;
        });
        const auto emptyRes = lookupArtistGenres("Transient Fail Band", failArtistId, true);
        EXPECT(emptyRes.empty());
        EXPECT(ArtistGenresStore::instance().needsRefresh("Transient Fail Band"));
    }

    // Live PublicHostGuard still rejects loopback when transport is cleared.
    net::resetForTests();
    bool blocked = false;
    try {
        (void)net::fetch({net::Service::MusicBrainz, "http://127.0.0.1:8080/ws/2/artist/x"}, {});
    } catch (const ApiError& e) {
        blocked = (e.status == 0 && std::string(e.what()).find("PublicHostGuard") != std::string::npos);
    }
    EXPECT(blocked);

    ArtistGenresStore::instance().setPath({});
    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace

int main() {
    testOfflineMusicBrainzAndListenBrainzFixtures();
    testLbRadioOfflineFixtures();
    testMockedTransportRetryCacheAndGenresStore();
    return ottest::report("musicbrainz_test");
}
