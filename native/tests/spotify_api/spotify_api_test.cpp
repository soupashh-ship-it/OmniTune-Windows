#include "core/Util.h"
#include "spotify/SpotifyApi.h"
#include "spotify/SpotifyHashRegistry.h"
#include "spotify/SpotifyPlaylistTree.h"
#include "TestHarness.h"

#include <windows.h>

#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    wchar_t base[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, base);
    fs::path dir = fs::path(base) / (L"omnitune_spapi_test_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void testHashRegistryDiscoveryHealingAndFormats() {
    using namespace ot::spotify;

    const std::string h1(64, 'a');
    const std::string h2(64, 'b');
    const std::string h3(64, 'c');
    const std::string h4(64, 'd');

    const std::string sampleJs =
        R"(e.exports=new x.l("searchDesktop","query",")" + h1 + R"(",null);)" +
        R"(var q=new x.l("addToLibrary","mutation",")" + h2 + R"(",null);)";
    const auto ops = extractPersistedOps(sampleJs);
    EXPECT_EQ(ops.size(), size_t{2});
    EXPECT_EQ(ops[0].name, std::string("searchDesktop"));
    EXPECT_EQ(ops[0].kind, std::string("query"));
    EXPECT_EQ(ops[0].hash, h1);
    EXPECT_EQ(ops[1].kind, std::string("mutation"));

    const std::string sampleHtml = R"(
        <script src="/cdn/build/web-player/web-player.abc123.js"></script>
        <script src="https://evil.example.com/cdn/build/web-player/web-player.deadbeef.js"></script>
    )";
    const auto bundles = findBundleUrls(sampleHtml);
    EXPECT_EQ(bundles.size(), size_t{1});
    EXPECT_EQ(bundles[0], std::string("https://open.spotifycdn.com/cdn/build/web-player/web-player.abc123.js"));

    const std::string chunkJs = R"(u.p="https://open.spotifycdn.com/cdn/build/web-player/";)"
                                R"(u.u=e=>""+(({10:"xpui-routes-search",20:"vendor"})[e]||e)+"."+({10:"11aa",20:"22bb"})[e]+".js";)";
    const auto chunks = findChunkUrls(chunkJs, "https://open.spotifycdn.com/cdn/build/web-player/");
    EXPECT_EQ(chunks.size(), size_t{2});
    EXPECT_EQ(chunks[0].url, std::string("https://open.spotifycdn.com/cdn/build/web-player/xpui-routes-search.11aa.js"));

    EXPECT(classifyQueryFailure(412, "Invalid query hash") == QueryFailure::HashRejected);
    EXPECT(classifyQueryFailure(200, R"([{"message":"PersistedQueryNotFound"}])") == QueryFailure::HashRejected);
    std::string var;
    EXPECT(classifyQueryFailure(400, "Variable '$libraryItemUris' not provided", &var) == QueryFailure::VariableError);
    EXPECT_EQ(var, std::string("libraryItemUris"));
    EXPECT_EQ(parseRetryAfter(" 120 "), 120);
    EXPECT_EQ(parseRetryAfter("999999"), 86400);

    // Flat v0.2.1 spotify_hashes.json compatibility + isolated self-healing persistence.
    const fs::path root = tempDir();
    const fs::path storeFile = root / L"spotify_hashes.json";
    EXPECT(ot::core::writeFileUtf8(storeFile, "{\"searchDesktop\":\"" + h1 + "\"}", true));
    auto& reg = HashRegistry::instance();
    reg.setStorePath(storeFile);
    EXPECT_EQ(reg.getHash("searchDesktop"), h1);
    EXPECT(!reg.getHash("home").empty());

    const auto healedHash = reg.heal("queryArtistOverview", HashRegistry::builtin("queryArtistOverview"),
                                     [&](const std::string& url) -> HashTextResponse {
        if (url == "https://open.spotify.com/") {
            return {true, 200, R"(<script src="/cdn/build/web-player/web-player.new1.js"></script>)", {}};
        }
        if (url == "https://open.spotifycdn.com/cdn/build/web-player/web-player.new1.js") {
            return {true, 200,
                    R"(u.p="https://open.spotifycdn.com/cdn/build/web-player/";)"
                    R"(u.u=e=>""+(({7:"xpui-routes-artist"})[e]||e)+"."+({7:"feed"})[e]+".js";)"
                    R"(new a("home","query",")" + h3 + R"(",null);)",
                    {}};
        }
        if (url == "https://open.spotifycdn.com/cdn/build/web-player/xpui-routes-artist.feed.js") {
            return {true, 200, R"(new b("queryArtistOverview","query",")" + h4 + R"(",null);)", {}};
        }
        return {false, 404, {}, {}};
    });
    EXPECT_EQ(healedHash, h4);
    EXPECT_EQ(reg.getHash("queryArtistOverview"), h4);
    EXPECT_EQ(reg.bundle(), std::string("web-player.new1.js"));

    // Reload from disk retains adopted hash.
    reg.setStorePath(storeFile);
    EXPECT_EQ(reg.getHash("queryArtistOverview"), h4);
    reg.setStorePath({});
    std::error_code ec;
    fs::remove_all(root, ec);
}

void testPlaylistTreeFolderHierarchyAndRows() {
    using namespace ot::spotify;
    using namespace ot::catalog;
    const nlohmann::json rootlist = {
        {"contents",
         {{"items",
           {{{"uri", "spotify:playlist:p_top"}},
            {{"uri", "spotify:start-group:g1:Chill+%26+Focus"}},
            {{"uri", "spotify:playlist:p_nested"}},
            {{"uri", "spotify:start-group:g_empty:Empty"}},
            {{"uri", "spotify:end-group:g_empty"}},
            {{"uri", "spotify:end-group:g1"}}}}}}};
    const PlaylistTree tree = parsePlaylistTree(rootlist);
    EXPECT_EQ(tree.folders.size(), size_t{2});
    EXPECT_EQ(tree.folders[0].name, std::string("Chill & Focus"));
    EXPECT_EQ(tree.folders[0].playlistCount, 1);
    EXPECT_EQ(tree.folders[1].parentId, std::string("g1"));
    EXPECT_EQ(tree.folderOf.at("spotify:playlist:p_nested"), std::string("g1"));

    const std::vector<Playlist> playlists = {
        {"spotify:playlist:p_nested", "Lo-Fi", "", {}, 10},
        {"spotify:playlist:p_top", "Favorites", "", {}, 20},
    };
    const auto collapsed = treeRows(playlists, tree, [](const std::string&) { return false; });
    EXPECT_EQ(collapsed.size(), size_t{2});
    EXPECT(collapsed[0].folder);   // g1 ranks by p_nested (index 0) ahead of p_top (index 1)
    EXPECT(!collapsed[1].folder);

    const auto expanded = treeRows(playlists, tree, [](const std::string&) { return true; });
    EXPECT_EQ(expanded.size(), size_t{4});
    EXPECT(!expanded[1].folder && expanded[1].depth == 1 && expanded[1].index == 0);
    EXPECT(expanded[2].folder && expanded[2].depth == 1 && expanded[2].index == 1);
}

void testSpotifyApiSelfHealTokenRenewAndParsers() {
    using namespace ot::spotify;
    using namespace ot::catalog;

    const fs::path root = tempDir();
    auto& reg = HashRegistry::instance();
    reg.setStorePath(root / L"hashes.json");

    const std::string healedSearchHash(64, 'e');
    SpotifyApi api;
    api.setCredentials("stale-tok", "cookie-1");
    int tokenCalls = 0;
    api.setTokenRenewer([&](const std::string&) {
        ++tokenCalls;
        return std::string("fresh-tok");
    });
    api.setHashTextFetcher([&](const std::string& url) -> HashTextResponse {
        if (url == "https://open.spotify.com/") {
            return {true, 200, R"(<script src="/cdn/build/web-player/web-player.api1.js"></script>)", {}};
        }
        if (url == "https://open.spotifycdn.com/cdn/build/web-player/web-player.api1.js") {
            return {true, 200, R"(new a("searchDesktop","query",")" + healedSearchHash + R"(",null);)", {}};
        }
        return {false, 404, {}, {}};
    });

    int queryCalls = 0;
    api.setTransport([&](std::string_view method, std::string_view url,
                         const std::vector<std::pair<std::string, std::string>>& headers,
                         std::string_view body) -> ot::core::HttpResponse {
        ot::core::HttpResponse resp;
        if (method == "POST" && url.find("pathfinder/v2/query") != std::string_view::npos) {
            ++queryCalls;
            std::string auth;
            for (const auto& [k, v] : headers) {
                if (k == "Authorization") auth = v;
            }
            if (auth == "Bearer stale-tok") {
                resp.status = 401;
                return resp;
            }
            const auto req = nlohmann::json::parse(body, nullptr, false);
            const std::string sentHash = req["extensions"]["persistedQuery"]["sha256Hash"].get<std::string>();
            if (sentHash != healedSearchHash) {
                resp.status = 412;
                resp.body = "Invalid query hash";
                return resp;
            }
            resp.status = 200;
            resp.body = R"({
              "data": {
                "searchV2": {
                  "topResultsV2": {"itemsV2":[{"item":{"data":{"__typename":"Track","uri":"spotify:track:abc"}}}]},
                  "tracksV2": {"items":[
                    {"item":{"data":{
                      "__typename":"Track",
                      "uri":"spotify:track:abc",
                      "name":"Night Drive",
                      "duration":{"totalMilliseconds":185000},
                      "contentRating":{"label":"EXPLICIT"},
                      "artists":{"items":[{"uri":"spotify:artist:art1","profile":{"name":"Neon"}}]},
                      "albumOfTrack":{"uri":"spotify:album:alb1","name":"City Lights","coverArt":{"sources":[{"url":"https://i.scdn.co/1","width":640,"height":640}]}}
                    }}}
                  ]}
                }
              }
            })";
            return resp;
        }
        if (url.find("buddylist") != std::string_view::npos) {
            resp.status = 429;
            resp.retryAfter = "42";
            return resp;
        }
        resp.status = 404;
        return resp;
    });

    // Verifies 401 token renewal -> 412 self-healing -> successful Track parse + non-local cloud invariant.
    const SearchResults results = api.search("night drive");
    EXPECT_EQ(tokenCalls, 1);
    EXPECT_EQ(queryCalls, 3);   // 401 -> 412 -> 200
    EXPECT_EQ(results.topResult, std::string("spotify:track:abc"));
    EXPECT_EQ(results.tracks.size(), size_t{1});
    EXPECT_EQ(results.tracks[0].name, std::string("Night Drive"));
    EXPECT(results.tracks[0].explicitContent);
    EXPECT(!results.tracks[0].isLocallyPlayable());   // cloud tracks never pretend to have local files

    // Verifies 429 Retry-After propagation.
    bool got429 = false;
    try {
        api.friendActivity();
    } catch (const ApiError& err) {
        got429 = (err.status == 429 && err.retryAfterSec == 42);
    }
    EXPECT(got429);

    // Pure parser checks for BuddyList, Credits, WhatsNew, Home.
    const auto friends = SpotifyApi::parseBuddylist({
        {"friends",
         {{{"timestamp", 2000},
           {"user", {{"uri", "spotify:user:u1"}, {"name", "Sam"}, {"imageUrl", "http://i.scdn.co/u.jpg"}}},
           {"track",
            {{"uri", "spotify:track:t1"},
             {"name", "Song"},
             {"imageUrl", "http://i.scdn.co/c.jpg"},
             {"artist", {{"uri", "spotify:artist:a1"}, {"name", "Band"}}},
             {"album", {{"uri", "spotify:album:al1"}, {"name", "EP"}}},
             {"context", {{"uri", "spotify:user:someone:playlist:pl1"}, {"name", "Mix"}}}}}}}},
    });
    EXPECT_EQ(friends.size(), size_t{1});
    EXPECT_EQ(friends[0].imageUrl, std::string("https://i.scdn.co/u.jpg"));
    EXPECT_EQ(friends[0].contextUri, std::string("spotify:playlist:pl1"));

    const auto credits = SpotifyApi::parseTrackCredits(nlohmann::json::parse(R"json({
        "trackUnion": {
            "creditsTrait": {
                "contributors": {
                    "items": [
                        {
                            "name": "Jane",
                            "role": "Mix",
                            "roleGroup": {"name": "Engineering"},
                            "uri": "spotify:artist:a2"
                        }
                    ]
                },
                "sources": {
                    "items": [{"name": "Indie Records"}]
                }
            }
        }
    })json"));
    EXPECT_EQ(credits.people(), size_t{1});
    EXPECT_EQ(credits.group(CreditGroup::Engineers)[0].roles[0], std::string("mixing engineer"));
    EXPECT_EQ(credits.sources[0], std::string("Indie Records"));

    reg.setStorePath({});
    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace

int main() {
    testHashRegistryDiscoveryHealingAndFormats();
    testPlaylistTreeFolderHierarchyAndRows();
    testSpotifyApiSelfHealTokenRenewAndParsers();
    return ottest::report("spotify_api_test");
}
