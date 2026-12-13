#include "spotify/SpotifyApi.h"

#include "spotify/SpotifyJson.h"

#include <algorithm>
#include <cstdio>
#include <unordered_set>

namespace ot::spotify {

namespace {

using namespace detail;
using namespace ot::catalog;

std::string httpsUrl(std::string url) {
    if (url.rfind("http://", 0) == 0) url.insert(4, "s");
    return url;
}

std::string releaseTypeLabel(const std::string& type, int tracks) {
    if (type == "SINGLE") return "Single";
    if (type == "EP") return "EP";
    if (type == "COMPILATION") return "Compilation";
    if (type == "ALBUM") return "Album";
    if (tracks >= 1 && tracks <= 3) return "Single";
    if (tracks >= 4 && tracks <= 6) return "EP";
    return "Album";
}

Album feedReleaseFrom(const json& d) {
    Album a;
    a.id = str(d, "uri");
    a.name = str(d, "name");
    a.label = str(d, "label");
    a.firstReleaseDate = dateFrom(at(d, "date"));
    if (a.firstReleaseDate.empty()) a.firstReleaseDate = dateFrom(at(d, "releaseDate"));
    a.images = imagesFrom(at(at(d, "coverArt"), "sources"));
    a.artists = artistRefsFrom(at(d, "artists"));
    a.totalTracks = integer(at(d, "tracks"), "totalCount");
    if (a.totalTracks == 0) a.totalTracks = integer(at(d, "tracksV2"), "totalCount");
    a.primaryType = releaseTypeLabel(str(d, "type"), a.totalTracks);
    return a;
}

std::string normalizeContextUri(const std::string& uri) {
    constexpr std::string_view user = "spotify:user:";
    if (uri.rfind(user, 0) == 0) {
        const size_t pl = uri.find(":playlist:");
        if (pl != std::string::npos) return "spotify:playlist:" + uri.substr(pl + 10);
    }
    return uri;
}

} // namespace

std::vector<FriendActivity> SpotifyApi::friendActivity(const std::function<bool()>& shouldStop) {
    json j;
    try {
        j = spclient("GET", "https://guc-spclient.spotify.com/presence-view/v1/buddylist", nullptr, shouldStop);
    } catch (const ApiError& e) {
        if (e.status == 429 || e.status == 401 || (shouldStop && shouldStop())) throw;
        j = spclient("GET", "https://spclient.wg.spotify.com/presence-view/v1/buddylist", nullptr, shouldStop);
    }
    if (!j.is_object()) throw ApiError(0, "Spotify buddylist: invalid JSON");
    return parseBuddylist(j);
}

std::vector<FriendActivity> SpotifyApi::parseBuddylist(const json& j) {
    std::vector<FriendActivity> out;
    const json& friends = at(j, "friends");
    if (!friends.is_array()) return out;
    for (const auto& f : friends) {
        const json& user = at(f, "user");
        const json& track = at(f, "track");
        FriendActivity a;
        a.userUri = str(user, "uri");
        a.userName = str(user, "name");
        if (a.userName.empty() && a.userUri.rfind("spotify:user:", 0) == 0) a.userName = a.userUri.substr(13);
        a.imageUrl = httpsUrl(str(user, "imageUrl"));
        a.track.id = str(track, "uri");
        a.track.name = str(track, "name");
        if (a.userUri.empty() || a.track.id.empty() || a.track.name.empty()) continue;
        const json& artist = at(track, "artist");
        if (!str(artist, "name").empty()) a.track.artists.push_back({str(artist, "uri"), str(artist, "name")});
        const json& album = at(track, "album");
        a.track.album.id = str(album, "uri");
        a.track.album.name = str(album, "name");
        if (const std::string img = httpsUrl(str(track, "imageUrl")); !img.empty())
            a.track.album.images.push_back({img, 640, 640});
        const json& context = at(track, "context");
        a.contextUri = normalizeContextUri(str(context, "uri"));
        a.contextName = str(context, "name");
        a.timestampMs = integer64(f, "timestamp");
        out.push_back(std::move(a));
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const FriendActivity& x, const FriendActivity& y) { return x.timestampMs > y.timestampMs; });
    return out;
}

std::vector<Album> SpotifyApi::whatsNewReleases(int limit, const std::function<bool()>& shouldStop) {
    json vars{
        {"offset", 0},
        {"limit", limit},
        {"onlyUnPlayedItems", false},
        {"includedContentTypes", json::array({"ALBUM"})},
        {"includeEpisodeContentRatingsV2", false},
    };
    json data;
    try {
        data = query("queryWhatsNewFeed", vars, shouldStop);
    } catch (const ApiError& e) {
        if (e.status != 400) throw;
        vars["includedContentTypes"] = json::array();
        data = query("queryWhatsNewFeed", vars, shouldStop);
    }
    return parseWhatsNewFeed(data);
}

std::vector<Album> SpotifyApi::parseWhatsNewFeed(const json& data) {
    std::vector<Album> out;
    std::unordered_set<std::string> seen;
    const json& items = at(at(data, "whatsNewFeedItems"), "items");
    if (!items.is_array()) return out;
    for (const auto& it : items) {
        const json& content = at(it, "content");
        const json& d = at(content, "data");
        const std::string wrapper = str(content, "__typename");
        const std::string tn = str(d, "__typename");
        if (tn != "Album" && !(tn.empty() && wrapper == "AlbumResponseWrapper")) continue;
        Album a = feedReleaseFrom(d);
        if (a.id.rfind("spotify:album:", 0) != 0 || a.name.empty()) continue;
        if (seen.insert(a.id).second) out.push_back(std::move(a));
    }
    return out;
}

std::vector<Album> SpotifyApi::artistLatestReleases(const std::string& artistUri,
                                                    const std::function<bool()>& shouldStop) {
    return parseArtistReleases(query("queryArtistOverview", {{"uri", artistUri}, {"locale", ""}, {"preReleaseV2", false}},
                                     shouldStop));
}

std::vector<Album> SpotifyApi::parseArtistReleases(const json& data) {
    const json& a = at(data, "artistUnion");
    const json& disc = at(a, "discography");
    const ArtistRef artist{str(a, "uri"), str(at(a, "profile"), "name")};
    std::vector<Album> out;
    std::unordered_set<std::string> seen;
    const auto add = [&](const json& d) {
        if (!d.is_object()) return;
        Album al = feedReleaseFrom(d);
        if (al.id.rfind("spotify:album:", 0) != 0 || al.name.empty() || !seen.insert(al.id).second) return;
        if (al.artists.empty() && !artist.name.empty()) al.artists.push_back(artist);
        out.push_back(std::move(al));
    };
    add(at(disc, "latest"));
    for (const char* group : {"albums", "singles"}) {
        const json& items = at(at(disc, group), "items");
        if (!items.is_array() || items.empty()) continue;
        const json& releases = at(at(items[0], "releases"), "items");
        if (releases.is_array() && !releases.empty()) add(releases[0]);
        else add(items[0]);
    }
    return out;
}

} // namespace ot::spotify
