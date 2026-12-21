#include "spotify/SpotifyApi.h"

#include "core/I18n.h"
#include "core/Log.h"
#include "core/Util.h"
#include "spotify/SpotifyJson.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <unordered_set>

namespace ot::spotify {

namespace {

using namespace detail;
using namespace ot::catalog;

constexpr const char* kGraphQlEndpoint = "https://api-partner.spotify.com/pathfinder/v2/query";
constexpr const char* kPlaylistService = "https://spclient.wg.spotify.com/playlist/v2";
constexpr const char* kWebPlayerUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36";

std::string toUri(const char* kind, const std::string& idOrUri) {
    return idOrUri.rfind("spotify:", 0) == 0 ? idOrUri : std::string("spotify:") + kind + ":" + idOrUri;
}

std::vector<std::string> toUris(const char* kind, const std::vector<std::string>& in) {
    std::vector<std::string> out;
    out.reserve(in.size());
    for (const auto& s : in) out.push_back(toUri(kind, s));
    return out;
}

std::string lastSegment(const std::string& uri) {
    const size_t p = uri.rfind(':');
    return p == std::string::npos ? uri : uri.substr(p + 1);
}

std::string percentDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    const auto hex = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F'                                ? c - 'A' + 10
                                                                     : -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out.push_back(static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2])));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string usernameOf(const std::string& userUri) {
    const std::string raw = userUri.rfind("spotify:user:", 0) == 0 ? userUri.substr(13) : userUri;
    return percentDecode(raw);
}

std::vector<Image> imageFromUrl(const std::string& u) {
    if (u.rfind("https://", 0) == 0) return {Image{u, 0, 0}};
    if (u.rfind("spotify:image:", 0) == 0) return {Image{"https://i.scdn.co/image/" + u.substr(14), 0, 0}};
    if (u.rfind("spotify:mosaic:", 0) == 0) {
        std::string ids = u.substr(15);
        std::erase(ids, ':');
        return {Image{"https://mosaic.scdn.co/640/" + ids, 640, 640},
                Image{"https://mosaic.scdn.co/300/" + ids, 300, 300}};
    }
    return {};
}

Track trackFrom(const json& d, const AlbumRef* albumCtx = nullptr) {
    Track t;
    t.id = str(d, "uri");
    t.name = str(d, "name");
    if (at(d, "trackDuration").is_object()) t.durationMs = integer(at(d, "trackDuration"), "totalMilliseconds");
    else if (at(d, "duration").is_object()) t.durationMs = integer(at(d, "duration"), "totalMilliseconds");
    t.trackNumber = integer(d, "trackNumber");
    if (at(d, "playability").is_object()) {
        const json& p = at(at(d, "playability"), "playable");
        t.playable = p.is_boolean() ? p.get<bool>() : true;
    }
    t.explicitContent = str(at(d, "contentRating"), "label") == "EXPLICIT";
    if (at(d, "playcount").is_string()) {
        try {
            t.listenCount = std::stoll(at(d, "playcount").get<std::string>());
        } catch (const std::exception& e) {
            core::Log::warn("Spotify", std::string("parse playcount failed: ") + e.what());
        }
    }
    t.artists = artistRefsFrom(at(d, "artists"));
    if (at(d, "albumOfTrack").is_object()) {
        const json& a = at(d, "albumOfTrack");
        t.album.id = str(a, "uri");
        t.album.name = str(a, "name");
        t.album.images = imagesFrom(at(at(a, "coverArt"), "sources"));
        if (t.artists.empty()) t.artists = artistRefsFrom(at(a, "artists"));
    } else if (albumCtx) {
        t.album = *albumCtx;
    }
    return t;
}

void ownershipFrom(const json& d, const std::string& me, Playlist& p) {
    const json& owner = at(at(d, "ownerV2"), "data");
    p.ownerId = str(owner, "username");
    if (p.ownerId.empty()) p.ownerId = str(owner, "id");
    if (p.ownerId.empty()) {
        const std::string ou = str(owner, "uri");
        if (ou.rfind("spotify:user:", 0) == 0) p.ownerId = ou.substr(13);
    }
    p.ownerName = str(owner, "name");
    const json& canEdit = at(at(d, "currentUserCapabilities"), "canEditItems");
    p.owned = !me.empty() && p.ownerId == me;
    p.editable = canEdit.is_boolean() ? canEdit.get<bool>() : p.owned;
    if (str(d, "format") == "listen-later") p.owned = p.editable = false;
}

Playlist playlistFrom(const json& d, const std::string& me = {}) {
    Playlist p;
    p.id = str(d, "uri");
    p.name = str(d, "name");
    p.description = str(d, "description");
    const json& items = at(at(d, "images"), "items");
    if (items.is_array() && !items.empty()) p.images = imagesFrom(at(items[0], "sources"));
    ownershipFrom(d, me, p);
    return p;
}

Artist artistFrom(const json& d) {
    Artist ar;
    ar.id = str(d, "uri");
    ar.name = str(at(d, "profile"), "name");
    if (ar.name.empty()) ar.name = str(d, "name");
    const json& avatar = at(at(d, "visuals"), "avatarImage");
    if (avatar.is_object()) ar.images = imagesFrom(at(avatar, "sources"));
    return ar;
}

Album albumFrom(const json& a, bool withTracks) {
    Album al;
    al.id = str(a, "uri");
    al.name = str(a, "name");
    al.primaryType = str(a, "type");
    al.label = str(a, "label");
    al.firstReleaseDate = dateFrom(at(a, "date"));
    al.images = imagesFrom(at(at(a, "coverArt"), "sources"));
    al.artists = artistRefsFrom(at(a, "artists"));
    if (withTracks && at(a, "tracksV2").is_object()) {
        al.totalTracks = integer(at(a, "tracksV2"), "totalCount");
        AlbumRef ctx{al.id, al.name, al.images};
        const json& items = at(at(a, "tracksV2"), "items");
        if (items.is_array()) {
            for (const auto& it : items) {
                if (at(it, "track").is_object()) {
                    Track t = trackFrom(at(it, "track"), &ctx);
                    if (t.artists.empty()) t.artists = al.artists;
                    al.tracks.push_back(std::move(t));
                }
            }
        }
    }
    if (al.totalTracks == 0) al.totalTracks = static_cast<int>(al.tracks.size());
    return al;
}

json libraryVariables(const char* filter, int offset = 0, bool flatten = false) {
    return json{
        {"order", nullptr},
        {"textFilter", ""},
        {"features", {"LIKED_SONGS", "YOUR_EPISODES_V2", "PRERELEASES", "PRERELEASES_V2", "EVENTS"}},
        {"filters", {filter}},
        {"limit", 50},
        {"offset", offset},
        {"flatten", flatten},
        {"expandedFolders", json::array()},
        {"folderUri", nullptr},
        {"includeFoldersWhenFlattening", true},
    };
}

LibraryEntry entryOf(const json& entry) {
    LibraryEntry e;
    e.addedAt = isoToUnix(str(at(entry, "addedAt"), "isoString"));
    e.playedAt = isoToUnix(str(at(entry, "playedAt"), "isoString"));
    const json& pinned = at(entry, "pinned");
    e.pinned = pinned.is_boolean() && pinned.get<bool>();
    return e;
}

template <class T, class Fetch, class Parse>
std::vector<T> libraryPaged(const char* filter, Fetch fetch, Parse parse, LibraryEntries* outEntries) {
    std::vector<T> out;
    std::unordered_set<std::string> seen;
    for (int offset = 0, page = 0; page < 20; ++page) {
        json data;
        try {
            data = fetch(offset);
        } catch (const std::exception& e) {
            if (page == 0) throw;
            core::Log::warn("Spotify", std::string("libraryV3 ") + filter + " page failed: " + e.what());
            break;
        }
        const json& lib = at(at(data, "me"), "libraryV3");
        const json& items = at(lib, "items");
        if (!items.is_array() || items.empty()) break;
        for (const auto& entry : items) {
            const json& d = at(at(entry, "item"), "data");
            if (!d.is_object() || str(d, "uri").empty()) continue;
            T v = parse(d);
            if (v.id.empty() || !seen.insert(v.id).second) continue;
            if (outEntries) (*outEntries)[v.id] = entryOf(entry);
            out.push_back(std::move(v));
        }
        offset += static_cast<int>(items.size());
        if (offset >= integer(lib, "totalCount")) break;
    }
    return out;
}

json positionJson(const PlaylistPosition& p) {
    using K = PlaylistPosition::Kind;
    switch (p.kind) {
        case K::Top: return {{"moveType", "TOP_OF_PLAYLIST"}, {"fromUid", nullptr}};
        case K::BeforeUid: return {{"moveType", "BEFORE_UID"}, {"fromUid", p.uid}};
        case K::AfterUid: return {{"moveType", "AFTER_UID"}, {"fromUid", p.uid}};
        default: return {{"moveType", "BOTTOM_OF_PLAYLIST"}, {"fromUid", nullptr}};
    }
}

bool positionValid(const PlaylistPosition& p) {
    using K = PlaylistPosition::Kind;
    return (p.kind != K::BeforeUid && p.kind != K::AfterUid) || !p.uid.empty();
}

json listChangesJson(const json& ops) { return json{{"deltas", json::array({json{{"ops", ops}}})}}; }

json nameOpJson(const std::string& name, const std::string& description) {
    json vals{{"name", name}};
    if (!description.empty()) vals["description"] = description;
    return {{"kind", "UPDATE_LIST_ATTRIBUTES"}, {"updateListAttributes", {{"newAttributes", {{"values", vals}}}}}};
}

const char* searchOperation(SearchKind k) {
    switch (k) {
        case SearchKind::Tracks: return "searchTracks";
        case SearchKind::Albums: return "searchAlbums";
        case SearchKind::Artists: return "searchArtists";
        case SearchKind::Playlists: return "searchPlaylists";
        case SearchKind::Shows: return "searchPodcasts";
        case SearchKind::Profiles: return "searchUsers";
    }
    return "searchTracks";
}

const char* searchKey(SearchKind k) {
    switch (k) {
        case SearchKind::Tracks: return "tracksV2";
        case SearchKind::Albums: return "albumsV2";
        case SearchKind::Artists: return "artists";
        case SearchKind::Playlists: return "playlists";
        case SearchKind::Shows: return "podcasts";
        case SearchKind::Profiles: return "users";
    }
    return "tracksV2";
}

const json* searchItem(const json& it, const char* typeName) {
    const json& inner = at(it, "item").is_object() ? at(it, "item") : it;
    const json& d = at(inner, "data");
    if (!d.is_object()) return nullptr;
    const std::string tn = str(d, "__typename");
    if (*typeName && !tn.empty() && tn != typeName) return nullptr;
    return str(d, "uri").empty() ? nullptr : &d;
}

Profile profileFrom(const json& d) {
    Profile p;
    p.id = str(d, "uri");
    if (p.id.empty() && !str(d, "username").empty()) p.id = "spotify:user:" + str(d, "username");
    p.name = str(d, "displayName");
    if (p.name.empty()) p.name = str(d, "name");
    if (p.name.empty()) p.name = str(d, "username");
    if (p.name.empty() && p.id.rfind("spotify:user:", 0) == 0) p.name = p.id.substr(13);
    p.images = imagesFrom(at(at(d, "avatar"), "sources"));
    return p;
}

Playlist searchPlaylistFrom(const json& d) {
    Playlist p = playlistFrom(d);
    p.description = plainText(p.description);
    p.countKnown = false;
    return p;
}

template <class T, class Parse>
void collectSearchPage(const json& page, const char* typeName, std::vector<T>& out, Parse parse) {
    const json& items = at(page, "items");
    if (!items.is_array()) return;
    for (const auto& it : items) {
        if (const json* d = searchItem(it, typeName)) {
            T v = parse(*d);
            if (!v.id.empty()) out.push_back(std::move(v));
        }
    }
}

void collectSearchKind(SearchKind kind, const json& page, SearchResults& out) {
    switch (kind) {
        case SearchKind::Tracks: collectSearchPage(page, "Track", out.tracks, [](const json& d) { return trackFrom(d); }); break;
        case SearchKind::Albums: collectSearchPage(page, "Album", out.albums, [](const json& d) { return albumFrom(d, false); }); break;
        case SearchKind::Artists: collectSearchPage(page, "Artist", out.artists, artistFrom); break;
        case SearchKind::Playlists: collectSearchPage(page, "Playlist", out.playlists, searchPlaylistFrom); break;
        case SearchKind::Shows: collectSearchPage(page, "Podcast", out.shows, SpotifyApi::parseShow); break;
        case SearchKind::Profiles: collectSearchPage(page, "User", out.profiles, profileFrom); break;
    }
}

constexpr SearchKind kSearchKinds[] = {SearchKind::Tracks,    SearchKind::Albums, SearchKind::Artists,
                                       SearchKind::Playlists, SearchKind::Shows,  SearchKind::Profiles};

std::string labelText(const json& j) {
    if (j.is_string()) return j.get<std::string>();
    std::string s = str(j, "transformedLabel");
    if (s.empty()) s = str(j, "text");
    if (s.empty()) {
        s = str(j, "translatedBaseText");
        if (s.find('{') != std::string::npos) s.clear();
    }
    return s;
}

size_t utf8Length(const std::string& s) {
    size_t n = 0;
    for (char ch : s) {
        if ((static_cast<unsigned char>(ch) & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

bool isLikedSongsUri(const std::string& uri) {
    if (uri == SpotifyApi::kLikedSongsUri) return true;
    constexpr std::string_view user = "spotify:user:";
    constexpr std::string_view tail = ":collection";
    return uri.size() > user.size() + tail.size() && uri.rfind(user, 0) == 0 &&
           uri.compare(uri.size() - tail.size(), tail.size(), tail) == 0;
}

std::string artistNames(const std::vector<ArtistRef>& artists, size_t max = 2) {
    std::string s;
    for (size_t i = 0; i < artists.size() && i < max; ++i) {
        if (i) s += ", ";
        s += artists[i].name;
    }
    return s;
}

bool homeCard(const json& item, CardItem& out) {
    using Kind = CardItem::Kind;
    const json& content = at(item, "content");
    const json& d = at(content, "data");
    std::string uri = str(item, "uri");
    if (uri.empty()) uri = str(content, "uri");
    std::string tn = d.is_object() ? str(d, "__typename") : std::string{};
    if (tn.empty() && d.is_object()) {
        tn = str(content, "__typename");
        const size_t w = tn.find("ResponseWrapper");
        tn = w == std::string::npos ? std::string{} : tn.substr(0, w);
    }

    if (isLikedSongsUri(uri) || isLikedSongsUri(str(d, "uri"))) {
        out.kind = Kind::Playlist;
        out.id = SpotifyApi::kLikedSongsUri;
        out.title = "Liked Songs";
        if (d.is_object()) out.images = imagesFrom(at(at(d, "image"), "sources"));
        out.subtitle = "Playlist";
        return true;
    }
    if (tn == "Playlist") {
        const Playlist p = playlistFrom(d);
        out.kind = Kind::Playlist;
        out.id = p.id.empty() ? uri : p.id;
        out.title = p.name;
        out.images = p.images;
        out.subtitle = plainText(p.description);
        if (out.subtitle.empty()) out.subtitle = str(at(at(d, "ownerV2"), "data"), "name");
    } else if (tn == "Album") {
        const Album a = albumFrom(d, false);
        out.kind = Kind::Album;
        out.id = a.id.empty() ? uri : a.id;
        out.title = a.name;
        out.images = a.images;
        out.subtitle = artistNames(a.artists);
        out.artists = a.artists;
    } else if (tn == "Artist") {
        const Artist ar = artistFrom(d);
        out.kind = Kind::Artist;
        out.id = ar.id.empty() ? uri : ar.id;
        out.title = ar.name;
        out.images = ar.images;
        out.subtitle = "Artist";
    } else if (tn == "Track") {
        Track t = trackFrom(d);
        if (t.id.empty()) t.id = uri;
        out.kind = Kind::Track;
        out.id = t.id;
        out.title = t.name;
        out.images = t.album.images;
        out.subtitle = t.artistLine();
        out.track = std::move(t);
    } else {
        return false;
    }
    return !out.id.empty() && !out.title.empty() && out.id.rfind("spotify:", 0) == 0;
}

std::string overviewReleaseType(const std::string& type) {
    if (type == "SINGLE") return "Single";
    if (type == "EP") return "EP";
    if (type == "COMPILATION") return "Compilation";
    return "Album";
}

Album overviewRelease(const json& d, const ArtistRef& owner) {
    Album al = albumFrom(d, false);
    if (al.primaryType.empty()) al.primaryType = "ALBUM";
    al.primaryType = overviewReleaseType(al.primaryType);
    if (al.artists.empty() && !owner.name.empty()) al.artists.push_back(owner);
    if (al.totalTracks == 0) al.totalTracks = integer(at(d, "tracks"), "totalCount");
    return al;
}

int overviewReleases(const json& group, const ArtistRef& owner, std::vector<Album>& out) {
    const json& items = at(group, "items");
    if (!items.is_array()) return 0;
    const auto add = [&](const json& d) {
        if (!d.is_object() || str(d, "uri").rfind("spotify:album:", 0) != 0) return;
        Album a = overviewRelease(d, owner);
        if (!a.name.empty() && std::none_of(out.begin(), out.end(), [&](const Album& x) { return x.id == a.id; }))
            out.push_back(std::move(a));
    };
    for (const auto& it : items) {
        const json& releases = at(at(it, "releases"), "items");
        if (releases.is_array()) {
            if (!releases.empty()) add(releases[0]);
        } else {
            add(it);
        }
    }
    return integer(group, "totalCount");
}

int moreThan(int total, size_t shown) { return total > static_cast<int>(shown) ? total : 0; }

std::vector<Image> sizedImages(const json& sources) {
    std::vector<Image> out = imagesFrom(sources);
    if (!sources.is_array()) return out;
    size_t k = 0;
    for (const auto& s : sources) {
        if (str(s, "url").empty()) continue;
        if (k < out.size() && out[k].width == 0) {
            out[k].width = integer(s, "maxWidth");
            out[k].height = integer(s, "maxHeight");
        }
        ++k;
    }
    return out;
}

std::string biographyText(const std::string& raw) {
    std::string out;
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find('\n', start);
        if (end == std::string::npos) end = raw.size();
        if (const std::string para = plainText(raw.substr(start, end - start)); !para.empty()) {
            if (!out.empty()) out += '\n';
            out += para;
        }
        start = end + 1;
    }
    return out;
}

std::string artistUriOfCredit(const json& item) {
    std::string uri = str(item, "uri");
    if (uri.empty()) uri = str(at(item, "reference"), "uri");
    if (uri.empty()) uri = str(item, "creatorUri");
    return uri.rfind("spotify:artist:", 0) == 0 ? uri : std::string();
}

} // namespace

void SpotifyApi::setCredentials(std::string accessToken, std::string spDc) {
    std::lock_guard lock(_mutex);
    _accessToken = std::move(accessToken);
    _spDc = std::move(spDc);
}

void SpotifyApi::setAccessToken(std::string accessToken) {
    std::lock_guard lock(_mutex);
    _accessToken = std::move(accessToken);
}

void SpotifyApi::clearCredentials() {
    std::lock_guard lock(_mutex);
    _accessToken.clear();
    _spDc.clear();
    _username.clear();
}

bool SpotifyApi::hasCredentials() const {
    std::lock_guard lock(_mutex);
    return !_accessToken.empty();
}

void SpotifyApi::setTokenRenewer(TokenRenewer renew) {
    std::lock_guard lock(_mutex);
    _renewer = std::move(renew);
}

void SpotifyApi::setTransport(Transport transport) {
    std::lock_guard lock(_mutex);
    _transport = std::move(transport);
}

void SpotifyApi::setHashTextFetcher(TextFetcher fetcher) {
    std::lock_guard lock(_mutex);
    _hashTextFetcher = std::move(fetcher);
}

std::string SpotifyApi::username() const {
    std::lock_guard lock(_mutex);
    return _username;
}

void SpotifyApi::setUsername(std::string username) {
    std::lock_guard lock(_mutex);
    _username = std::move(username);
}

core::HttpResponse SpotifyApi::send(std::string_view method, std::string_view url,
                                    const std::vector<std::pair<std::string, std::string>>& headers,
                                    std::string_view body) {
    Transport custom;
    {
        std::lock_guard lock(_mutex);
        custom = _transport;
    }
    if (custom) return custom(method, url, headers, body);
    return core::HttpClient::get().request(method, url, headers, body);
}

std::string SpotifyApi::renewToken(const std::string& stale) {
    TokenRenewer fn;
    {
        std::lock_guard lock(_mutex);
        fn = _renewer;
    }
    return fn ? fn(stale) : std::string{};
}

json SpotifyApi::query(const std::string& operationName, const json& variables,
                       const std::function<bool()>& shouldStop, const char* acceptLanguage) {
    std::string token;
    std::string cookie;
    TextFetcher textFetcher;
    {
        std::lock_guard lock(_mutex);
        token = _accessToken;
        cookie = _spDc;
        textFetcher = _hashTextFetcher;
    }
    if (token.empty()) throw ApiError(401, "Spotify: not authenticated");

    auto& registry = HashRegistry::instance();
    std::string hash = registry.getHash(operationName);
    if (hash.empty()) throw ApiError(0, "Spotify " + operationName + ": no persisted-query hash known");

    bool healed = false;
    bool renewed = false;
    for (;;) {
        if (shouldStop && shouldStop()) throw ApiError(0, "Spotify " + operationName + ": cancelled");
        const json body = {
            {"variables", variables},
            {"operationName", operationName},
            {"extensions", {{"persistedQuery", {{"version", 1}, {"sha256Hash", hash}}}}},
        };
        std::vector<std::pair<std::string, std::string>> headers = {
            {"Authorization", "Bearer " + token},
            {"Content-Type", "application/json"},
            {"Accept", "application/json"},
            {"User-Agent", kWebPlayerUserAgent},
            {"Origin", "https://open.spotify.com"},
            {"Referer", "https://open.spotify.com/"},
            {"App-Platform", "WebPlayer"},
        };
        if (!cookie.empty()) headers.push_back({"Cookie", "sp_dc=" + cookie + ";"});
        if (acceptLanguage && *acceptLanguage) headers.push_back({"Accept-Language", acceptLanguage});

        const core::HttpResponse resp = send("POST", kGraphQlEndpoint, headers, body.dump());
        if (resp.status == 401 && !renewed) {
            renewed = true;
            if (std::string fresh = renewToken(token); !fresh.empty() && fresh != token) {
                token = std::move(fresh);
                continue;
            }
        }
        const json j = resp.ok() ? json::parse(resp.body, nullptr, false) : json();
        const bool gqlErrors = at(j, "errors").is_array() && !at(j, "errors").empty();
        if (resp.ok() && !gqlErrors) {
            if (j.is_discarded()) throw ApiError(resp.status, "Spotify " + operationName + ": invalid JSON");
            if (!at(j, "data").is_object()) throw ApiError(resp.status, "Spotify " + operationName + ": no data");
            return j["data"];
        }

        const std::string detail = gqlErrors ? at(j, "errors").dump() : resp.body;
        std::string variable;
        const QueryFailure kind = classifyQueryFailure(resp.status, detail, &variable);
        if (kind == QueryFailure::HashRejected && !healed) {
            healed = true;
            const std::string fresh = registry.heal(operationName, hash, textFetcher, shouldStop);
            if (!fresh.empty() && fresh != hash) {
                hash = fresh;
                continue;
            }
        }
        if (gqlErrors)
            throw ApiError(resp.status, "Spotify " + operationName + ": " + str(at(j, "errors")[0], "message"));
        throw ApiError(resp.status,
                       resp.status > 0 ? ("Spotify " + operationName + " HTTP " + std::to_string(resp.status))
                                       : ("Spotify " + operationName + ": " + resp.error),
                       parseRetryAfter(resp.retryAfter));
    }
}

json SpotifyApi::spclient(const char* method, const std::string& url, const json* body,
                          const std::function<bool()>& shouldStop, int quietStatus) {
    (void)quietStatus;
    std::string token;
    std::string cookie;
    {
        std::lock_guard lock(_mutex);
        token = _accessToken;
        cookie = _spDc;
    }
    if (token.empty()) throw ApiError(401, "Spotify: not authenticated");

    bool renewed = false;
    for (;;) {
        if (shouldStop && shouldStop()) throw ApiError(0, "Spotify request cancelled");
        std::vector<std::pair<std::string, std::string>> headers = {
            {"Authorization", "Bearer " + token},
            {"Accept", "application/json"},
            {"User-Agent", kWebPlayerUserAgent},
            {"Origin", "https://open.spotify.com"},
            {"Referer", "https://open.spotify.com/"},
            {"App-Platform", "WebPlayer"},
        };
        if (!cookie.empty()) headers.push_back({"Cookie", "sp_dc=" + cookie + ";"});
        std::string payload;
        if (body) {
            headers.push_back({"Content-Type", "application/json"});
            payload = body->dump();
        }
        const core::HttpResponse resp = send(method, url, headers, payload);
        if (resp.status == 401 && !renewed) {
            renewed = true;
            if (std::string fresh = renewToken(token); !fresh.empty() && fresh != token) {
                token = std::move(fresh);
                continue;
            }
        }
        if (!resp.ok()) {
            throw ApiError(resp.status,
                           resp.status > 0 ? ("Spotify HTTP " + std::to_string(resp.status))
                                           : ("Spotify transport error: " + resp.error),
                           parseRetryAfter(resp.retryAfter));
        }
        if (resp.body.empty()) return json::object();
        const json j = json::parse(resp.body, nullptr, false);
        if (j.is_discarded()) throw ApiError(resp.status, "Spotify: invalid JSON response");
        return j;
    }
}

json SpotifyApi::playlistService(const char* method, const std::string& path, const json* body,
                                 const std::function<bool()>& shouldStop) {
    return spclient(method, std::string(kPlaylistService) + path, body, shouldStop);
}

json SpotifyApi::rootlist(const std::function<bool()>& shouldStop) {
    std::string user = username();
    if (user.empty()) user = me(shouldStop).username;
    if (user.empty()) throw ApiError(0, "Spotify: unknown username");
    const std::string path = "/user/" + detail::urlEncode(user) +
                             "/rootlist?decorate=revision%2Clength%2Cattributes%2Ctimestamp%2Cowner%2Ccapabilities"
                             "&bustCache=" +
                             std::to_string(core::nowUnixMs());
    return playlistService("GET", path, nullptr, shouldStop);
}

void SpotifyApi::rootlistChanges(const json& ops, const std::function<bool()>& shouldStop) {
    std::string user = username();
    if (user.empty()) user = me(shouldStop).username;
    if (user.empty()) throw ApiError(0, "Spotify: unknown username");
    const json body = listChangesJson(ops);
    playlistService("POST", "/user/" + detail::urlEncode(user) + "/rootlist/changes", &body, shouldStop);
}

std::string SpotifyApi::uploadPlaylistImage(const std::vector<uint8_t>& jpeg,
                                            const std::function<bool()>& shouldStop) {
    (void)shouldStop;
    std::string token;
    {
        std::lock_guard lock(_mutex);
        token = _accessToken;
    }
    if (token.empty()) throw ApiError(401, "Spotify: not authenticated");

    std::vector<std::pair<std::string, std::string>> headers = {
        {"Authorization", "Bearer " + token},
        {"Content-Type", "image/jpeg"},
        {"Accept", "application/json"},
        {"User-Agent", kWebPlayerUserAgent},
        {"Origin", "https://open.spotify.com"},
        {"Referer", "https://open.spotify.com/"},
    };
    const std::string_view bytes(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
    core::HttpResponse resp = send("POST", "https://image-upload.spotify.com/v4/playlist", headers, bytes);
    if (resp.status == 401) {
        if (std::string fresh = renewToken(token); !fresh.empty() && fresh != token) {
            headers[0].second = "Bearer " + fresh;
            resp = send("POST", "https://image-upload.spotify.com/v4/playlist", headers, bytes);
        }
    }
    if (!resp.ok()) throw ApiError(resp.status, "Spotify image upload HTTP " + std::to_string(resp.status));
    const json j = json::parse(resp.body, nullptr, false);
    const std::string uploadToken = str(j, "uploadToken");
    if (uploadToken.empty()) throw ApiError(0, "Spotify image upload: no upload token");
    return uploadToken;
}

UserProfile SpotifyApi::me(const std::function<bool()>& shouldStop) {
    const json data = query("profileAttributes", json::object(), shouldStop);
    const json& p = at(at(data, "me"), "profile");
    UserProfile u;
    u.id = str(p, "uri");
    u.name = str(p, "name");
    u.username = str(p, "username");
    if (u.username.empty() && u.id.rfind("spotify:user:", 0) == 0) u.username = usernameOf(u.id);
    const json& src = at(at(p, "avatar"), "sources");
    if (src.is_array() && !src.empty()) u.imageUrl = str(src.back(), "url");
    if (!u.username.empty()) setUsername(u.username);
    return u;
}

std::vector<Playlist> SpotifyApi::libraryPlaylists(PlaylistTree* outTree, LibraryEntries* outEntries,
                                                   const std::function<bool()>& shouldStop) {
    const std::string currentMe = username();
    std::vector<Playlist> out;
    std::unordered_set<std::string> seen;
    for (int offset = 0, page = 0; page < 20; ++page) {
        json data;
        try {
            data = query("libraryV3", libraryVariables("Playlists", offset, true), shouldStop);
        } catch (const std::exception& e) {
            if (page == 0) throw;
            core::Log::warn("Spotify", std::string("libraryV3 playlists failed: ") + e.what());
            break;
        }
        const json& lib = at(at(data, "me"), "libraryV3");
        const json& items = at(lib, "items");
        if (!items.is_array() || items.empty()) break;
        for (const auto& entry : items) {
            const json& wrap = at(entry, "item");
            const json& d = at(wrap, "data");
            if (!d.is_object()) continue;
            const std::string tn = str(wrap, "__typename");
            Playlist p;
            if (tn.find("PseudoPlaylist") != std::string::npos || str(d, "__typename") == "PseudoPlaylist") {
                p.id = str(d, "uri");
                p.name = p.id == kLikedSongsUri ? "Liked Songs" : str(d, "name");
                p.totalTracks = integer(d, "count");
                p.images = imagesFrom(at(at(d, "image"), "sources"));
                p.ownerId = currentMe;
            } else {
                if (str(d, "__typename") != "Playlist") {
                    std::string fu = str(d, "uri");
                    if (fu.empty()) fu = str(wrap, "_uri");
                    if (const size_t k = fu.find(":folder:"); outEntries && k != std::string::npos)
                        (*outEntries)["folder:" + fu.substr(k + 8)] = entryOf(entry);
                    continue;
                }
                p = playlistFrom(d, currentMe);
                p.countKnown = false;
            }
            if (!p.id.empty() && seen.insert(p.id).second) {
                if (outEntries) (*outEntries)[p.id] = entryOf(entry);
                out.push_back(std::move(p));
            }
        }
        offset += static_cast<int>(items.size());
        if (offset >= integer(lib, "totalCount")) break;
    }

    try {
        const json root = rootlist(shouldStop);
        const json& items = at(at(root, "contents"), "items");
        const json& metas = at(at(root, "contents"), "metaItems");
        std::unordered_map<std::string, int> lengths;
        if (items.is_array() && metas.is_array()) {
            std::vector<size_t> rows;
            for (size_t i = 0; i < items.size(); ++i) {
                if (metas.size() == items.size() || str(items[i], "uri").rfind("spotify:playlist:", 0) == 0)
                    rows.push_back(i);
            }
            if (rows.size() == metas.size()) {
                for (size_t k = 0; k < rows.size(); ++k) {
                    const std::string uri = str(items[rows[k]], "uri");
                    if (uri.rfind("spotify:playlist:", 0) == 0 && metas[k].is_object())
                        lengths[uri] = integer(metas[k], "length");
                }
            }
        }
        if (outTree) *outTree = parsePlaylistTree(root);
        for (auto& p : out) {
            if (const auto it = lengths.find(p.id); it != lengths.end()) {
                p.totalTracks = it->second;
                p.countKnown = true;
            }
        }
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("rootlist failed: ") + e.what());
    }
    return out;
}

std::vector<Album> SpotifyApi::libraryAlbums(LibraryEntries* outEntries, const std::function<bool()>& shouldStop) {
    return libraryPaged<Album>(
        "Albums", [&](int offset) { return query("libraryV3", libraryVariables("Albums", offset), shouldStop); },
        [](const json& d) { return albumFrom(d, false); }, outEntries);
}

std::vector<Artist> SpotifyApi::libraryArtists(LibraryEntries* outEntries, const std::function<bool()>& shouldStop) {
    return libraryPaged<Artist>(
        "Artists", [&](int offset) { return query("libraryV3", libraryVariables("Artists", offset), shouldStop); },
        artistFrom, outEntries);
}

Page<Track> SpotifyApi::savedTracks(int offset, int limit, Playlist* outMeta,
                                    const std::function<bool()>& shouldStop) {
    const json data = query("fetchLibraryTracks", {{"offset", offset}, {"limit", limit}}, shouldStop);
    const json& tracks = at(at(at(data, "me"), "library"), "tracks");
    Page<Track> page;
    page.offset = offset;
    page.total = integer(tracks, "totalCount");
    const json& items = at(tracks, "items");
    if (items.is_array()) {
        for (const auto& it : items) {
            const json& tw = at(it, "track");
            const json& d = at(tw, "data");
            if (!d.is_object()) continue;
            Track t = trackFrom(d);
            if (t.id.empty()) t.id = str(tw, "_uri");
            if (t.id.empty()) continue;
            t.addedAt = isoToUnix(str(at(it, "addedAt"), "isoString"));
            page.items.push_back(std::move(t));
        }
    }
    const int raw = items.is_array() ? static_cast<int>(items.size()) : 0;
    page.nextOffset = offset + raw;
    page.hasMore = raw > 0 && page.nextOffset < page.total;
    if (outMeta) {
        outMeta->id = kLikedSongsUri;
        outMeta->name = "Liked Songs";
        outMeta->totalTracks = page.total;
    }
    return page;
}

Page<Track> SpotifyApi::playlistTracks(const std::string& uri, int offset, int limit, Playlist* outMeta,
                                       std::string* outOwner, const std::function<bool()>& shouldStop) {
    if (uri == kLikedSongsUri) return savedTracks(offset, limit, outMeta, shouldStop);
    const json vars{{"uri", uri}, {"offset", offset}, {"limit", limit}, {"enableWatchFeedEntrypoint", false}};
    const json data = query("fetchPlaylist", vars, shouldStop);

    const json& pv2 = at(data, "playlistV2");
    if (outMeta && pv2.is_object()) {
        outMeta->id = str(pv2, "uri").empty() ? uri : str(pv2, "uri");
        outMeta->name = str(pv2, "name");
        outMeta->description = plainText(str(pv2, "description"));
        const json& imgItems = at(at(pv2, "images"), "items");
        if (imgItems.is_array() && !imgItems.empty()) outMeta->images = imagesFrom(at(imgItems[0], "sources"));
        ownershipFrom(pv2, username(), *outMeta);
        outMeta->totalTracks = integer(at(pv2, "content"), "totalCount");
        outMeta->countKnown = at(pv2, "content").is_object();
    }
    if (outOwner) {
        const json& owner = at(at(pv2, "ownerV2"), "data");
        *outOwner = str(owner, "name");
        if (outOwner->empty()) *outOwner = str(at(pv2, "owner"), "name");
    }

    Page<Track> page;
    page.offset = offset;
    const json& content = at(pv2, "content");
    if (content.is_object()) {
        page.total = integer(content, "totalCount");
        const json& items = at(content, "items");
        if (items.is_array()) {
            for (const auto& it : items) {
                const json& d = at(at(it, "itemV2"), "data");
                if (!d.is_object() || str(d, "__typename") != "Track") continue;
                Track t = trackFrom(d);
                t.uid = str(it, "uid");
                t.addedAt = isoToUnix(str(at(it, "addedAt"), "isoString"));
                page.items.push_back(std::move(t));
            }
            const int raw = static_cast<int>(items.size());
            page.nextOffset = offset + raw;
            page.hasMore = raw > 0 && page.nextOffset < page.total;
            return page;
        }
    }
    page.hasMore = offset + static_cast<int>(page.items.size()) < page.total;
    return page;
}

Album SpotifyApi::album(const std::string& uri, const std::function<bool()>& shouldStop) {
    const json data = query("getAlbum", {{"uri", uri}, {"offset", 0}, {"limit", 50}}, shouldStop);
    const json& a = at(data, "albumUnion");
    if (!a.is_object()) throw ApiError(404, "album not found");
    return albumFrom(a, true);
}

SearchResults SpotifyApi::parseSearch(const json& s) {
    SearchResults out;
    for (const SearchKind k : kSearchKinds) collectSearchKind(k, at(s, searchKey(k)), out);
    const json& top = at(at(s, "topResultsV2"), "itemsV2");
    if (top.is_array() && !top.empty()) {
        const json& d = at(at(top[0], "item"), "data");
        const std::string tn = str(d, "__typename");
        if (tn == "Artist" || tn == "Track" || tn == "Album" || tn == "Playlist" || tn == "Podcast" || tn == "User")
            out.topResult = str(d, "uri");
    }
    return out;
}

SearchResults SpotifyApi::search(const std::string& q, int limit, const std::function<bool()>& shouldStop) {
    const json vars{
        {"searchTerm", q},
        {"offset", 0},
        {"limit", limit},
        {"numberOfTopResults", 5},
        {"includeAudiobooks", false},
        {"includeArtistHasConcertsField", false},
        {"includePreReleases", false},
        {"includeLocalConcertsField", false},
        {"includeAuthors", false},
    };
    return parseSearch(at(query("searchDesktop", vars, shouldStop), "searchV2"));
}

SearchBatch SpotifyApi::parseSearchBatch(SearchKind kind, const json& data) {
    SearchBatch b;
    const json& page = at(at(data, "searchV2"), searchKey(kind));
    collectSearchKind(kind, page, b.results);
    b.total = integer(page, "totalCount");
    const json& next = at(at(page, "pagingInfo"), "nextOffset");
    const json& items = at(page, "items");
    const bool rows = items.is_array() && !items.empty();
    if (next.is_number_integer()) b.nextOffset = rows ? next.get<int>() : -1;
    return b;
}

SearchBatch SpotifyApi::searchMore(SearchKind kind, const std::string& q, int offset, int limit,
                                   const std::function<bool()>& shouldStop) {
    const json vars{
        {"searchTerm", q},
        {"offset", offset},
        {"limit", limit},
        {"numberOfTopResults", limit},
        {"includeAudiobooks", true},
        {"includePreReleases", false},
        {"includeAlbumPreReleases", false},
        {"includeAuthors", false},
        {"includeEpisodeContentRatingsV2", false},
    };
    SearchBatch b = parseSearchBatch(kind, query(searchOperation(kind), vars, shouldStop));
    if (b.nextOffset >= 0 && b.nextOffset <= offset) b.nextOffset = -1;
    return b;
}

PodcastShow SpotifyApi::parseShow(const json& d) {
    PodcastShow s;
    s.id = str(d, "uri");
    s.name = str(d, "name");
    s.publisher = str(at(d, "publisher"), "name");
    s.description = plainText(str(d, "description"));
    s.images = imagesFrom(at(at(d, "coverArt"), "sources"));
    s.mediaType = str(d, "mediaType");
    return s;
}

std::vector<PodcastShow> SpotifyApi::parseLibraryShows(const json& data, int* totalCount) {
    std::vector<PodcastShow> out;
    const json& lib = at(at(data, "me"), "libraryV3");
    if (totalCount) *totalCount = integer(lib, "totalCount");
    const json& items = at(lib, "items");
    if (!items.is_array()) return out;
    for (const auto& entry : items) {
        const json& wrap = at(entry, "item");
        const json& d = at(wrap, "data");
        if (!d.is_object()) continue;
        const std::string tn = str(d, "__typename");
        if (tn != "Podcast" && str(wrap, "__typename").find("Podcast") == std::string::npos) continue;
        PodcastShow s = parseShow(d);
        if (s.id.rfind("spotify:show:", 0) == 0 && !s.name.empty()) out.push_back(std::move(s));
    }
    return out;
}

std::vector<PodcastShow> SpotifyApi::libraryShows(const std::function<bool()>& shouldStop) {
    std::vector<PodcastShow> out;
    std::unordered_set<std::string> seen;
    for (int offset = 0, page = 0; page < 20; ++page) {
        const json data = query("libraryV3", libraryVariables("Podcasts & Shows", offset), shouldStop);
        int total = 0;
        const auto batch = parseLibraryShows(data, &total);
        const json& items = at(at(at(data, "me"), "libraryV3"), "items");
        if (!items.is_array() || items.empty()) break;
        for (const auto& s : batch) {
            if (seen.insert(s.id).second) out.push_back(s);
        }
        offset += static_cast<int>(items.size());
        if (offset >= total) break;
    }
    return out;
}

PodcastShow SpotifyApi::show(const std::string& uri, const std::function<bool()>& shouldStop) {
    if (uri.rfind("spotify:show:", 0) != 0) throw ApiError(0, "Spotify show: invalid uri " + uri);
    const json vars{{"uri", uri}, {"includeContentCapabilityTrait", false}, {"includeEpisodeContentRatingsV2", false}};
    const json data = query("queryShowMetadataV2", vars, shouldStop);
    PodcastShow s = parseShow(at(data, "podcastUnionV2"));
    if (s.id.empty()) throw ApiError(404, "Spotify show not found: " + uri);
    return s;
}

Profile SpotifyApi::parseProfile(const json& j) {
    Profile p;
    p.id = str(j, "uri");
    p.name = str(j, "name");
    p.images = imageFromUrl(str(j, "image_url"));
    p.followers = integer64(j, "followers_count", -1);
    p.following = integer64(j, "following_count", -1);
    p.publicPlaylists = static_cast<int>(integer64(j, "total_public_playlists_count", -1));
    const auto iv = j.find("is_verified");
    p.verified = iv != j.end() && iv->is_boolean() && iv->get<bool>();
    if (p.name.empty() && p.id.rfind("spotify:user:", 0) == 0) p.name = usernameOf(p.id);
    p.username = p.id.rfind("spotify:user:", 0) == 0 ? usernameOf(p.id) : p.name;
    return p;
}

ProfilePlaylists SpotifyApi::parseProfilePlaylists(const json& j, int offset, int limit) {
    ProfilePlaylists out;
    out.total = integer(j, "total_public_playlists_count");
    const json& items = at(j, "public_playlists");
    int raw = 0;
    if (items.is_array()) {
        raw = static_cast<int>(items.size());
        for (const auto& it : items) {
            Playlist p;
            p.id = str(it, "uri");
            if (p.id.rfind("spotify:playlist:", 0) != 0) continue;
            p.name = str(it, "name");
            p.images = imageFromUrl(str(it, "image_url"));
            p.ownerName = str(it, "owner_name");
            const std::string owner = str(it, "owner_uri");
            if (owner.rfind("spotify:user:", 0) == 0) p.ownerId = usernameOf(owner);
            p.countKnown = false;
            out.playlists.push_back(std::move(p));
        }
    }
    if (raw > 0 && (out.total <= 0 || offset + limit < out.total)) out.nextOffset = offset + limit;
    return out;
}

Profile SpotifyApi::profile(const std::string& userUri, const std::function<bool()>& shouldStop) {
    const std::string user = usernameOf(userUri);
    if (user.empty()) throw ApiError(0, "Spotify profile: no username");
    const std::string url = "https://spclient.wg.spotify.com/user-profile-view/v3/profile/" + detail::urlEncode(user) +
                            "?playlist_limit=0&artist_limit=0&episode_limit=0&market=from_token";
    Profile p = parseProfile(spclient("GET", url, nullptr, shouldStop, 404));
    if (p.id.empty()) p.id = "spotify:user:" + detail::urlEncode(user);
    return p;
}

ProfilePlaylists SpotifyApi::profilePlaylists(const std::string& userUri, int offset, int limit,
                                              const std::function<bool()>& shouldStop) {
    const std::string user = usernameOf(userUri);
    if (user.empty()) throw ApiError(0, "Spotify profile: no username");
    const std::string url = "https://spclient.wg.spotify.com/user-profile-view/v3/profile/" + detail::urlEncode(user) +
                            "/playlists?offset=" + std::to_string(offset) + "&limit=" + std::to_string(limit) +
                            "&market=from_token";
    return parseProfilePlaylists(spclient("GET", url, nullptr, shouldStop, 404), offset, limit);
}

std::vector<Shelf> SpotifyApi::parseHome(const json& data) {
    std::vector<Shelf> out;
    const json& sections = at(at(at(at(data, "home"), "sectionContainer"), "sections"), "items");
    if (!sections.is_array()) return out;
    for (const auto& s : sections) {
        const json& sd = at(s, "data");
        Shelf shelf;
        shelf.id = str(s, "uri");
        shelf.title = labelText(at(sd, "title"));
        if (shelf.title.empty()) continue;
        const std::string sub = labelText(at(sd, "subtitle"));
        if (utf8Length(sub) <= 26) shelf.label = sub;
        std::unordered_set<std::string> seen;
        const json& items = at(at(s, "sectionItems"), "items");
        if (items.is_array()) {
            for (const auto& it : items) {
                CardItem card;
                if (homeCard(it, card) && seen.insert(card.id).second) shelf.items.push_back(std::move(card));
            }
        }
        if (!shelf.items.empty()) out.push_back(std::move(shelf));
    }
    return out;
}

std::vector<Shelf> SpotifyApi::home(const std::function<bool()>& shouldStop) {
    const json vars{
        {"homeEndUserIntegration", "INTEGRATION_WEB_PLAYER"},
        {"timeZone", "UTC"},
        {"sp_t", ""},
        {"facet", ""},
        {"sectionItemsLimit", 10},
        {"includeEpisodeContentRatingsV2", false},
    };
    const std::string lang = core::I18n::get().current();
    const std::string acceptLanguage = lang + ";q=0.9,en;q=0.5";
    return parseHome(query("home", vars, shouldStop, acceptLanguage.c_str()));
}

ArtistPage SpotifyApi::parseArtistOverview(const json& data) {
    const json& a = at(data, "artistUnion");
    ArtistPage page;
    if (!a.is_object()) return page;
    const json& profile = at(a, "profile");
    page.artist.id = str(a, "uri");
    page.artist.name = str(profile, "name");
    page.artist.images = imagesFrom(at(at(at(a, "visuals"), "avatarImage"), "sources"));
    const ArtistRef owner{page.artist.id, page.artist.name};

    const json& stats = at(a, "stats");
    page.monthlyListeners = integer64(stats, "monthlyListeners");
    page.followers = integer64(stats, "followers");
    page.worldRank = integer(stats, "worldRank");
    page.artist.listenCount = page.monthlyListeners;
    if (const json& cities = at(at(stats, "topCities"), "items"); cities.is_array()) {
        for (const auto& c : cities) {
            CityListeners cl{str(c, "city"), str(c, "country"), integer64(c, "numberOfListeners")};
            if (!cl.city.empty()) page.topCities.push_back(std::move(cl));
        }
    }
    const json& verified = at(at(at(a, "onPlatformReputationTrait"), "verification"), "isVerified");
    page.verified = verified.is_boolean() ? verified.get<bool>()
                                          : (at(profile, "verified").is_boolean() && at(profile, "verified").get<bool>());

    page.banner = sizedImages(at(at(at(a, "headerImage"), "data"), "sources"));
    if (page.banner.empty()) page.banner = sizedImages(at(at(at(a, "visuals"), "headerImage"), "sources"));
    if (const json& gallery = at(at(at(a, "visuals"), "gallery"), "items"); gallery.is_array()) {
        for (const auto& g : gallery) {
            auto imgs = imagesFrom(at(g, "sources"));
            if (imgs.empty()) continue;
            page.gallery.push_back(*std::max_element(imgs.begin(), imgs.end(),
                                                     [](const Image& x, const Image& y) { return x.width < y.width; }));
        }
    }

    page.bio = biographyText(str(at(profile, "biography"), "text"));
    if (!page.bio.empty()) page.bioSource = "Spotify";
    if (const json& links = at(at(profile, "externalLinks"), "items"); links.is_array()) {
        for (const auto& l : links) {
            ArtistLink link{str(l, "name"), str(l, "url")};
            if (link.url.rfind("https://", 0) != 0 && link.url.rfind("http://", 0) != 0) continue;
            std::transform(link.kind.begin(), link.kind.end(), link.kind.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (link.kind.empty()) link.kind = "website";
            page.links.push_back(std::move(link));
        }
    }

    const json& disc = at(a, "discography");
    if (const json& top = at(at(disc, "topTracks"), "items"); top.is_array()) {
        for (const auto& it : top) {
            const json& d = at(it, "track").is_object() ? at(it, "track") : at(it, "data");
            if (d.is_object() && !str(d, "uri").empty()) page.topTracks.push_back(trackFrom(d));
        }
    }
    overviewReleases(at(disc, "popularReleasesAlbums"), owner, page.popular);
    page.albumsTotal = moreThan(overviewReleases(at(disc, "albums"), owner, page.albums), page.albums.size());
    page.singlesTotal = moreThan(overviewReleases(at(disc, "singles"), owner, page.singles), page.singles.size());
    page.otherTotal = moreThan(overviewReleases(at(disc, "compilations"), owner, page.other), page.other.size());
    if (const json& latest = at(disc, "latest"); latest.is_object() && !str(latest, "uri").empty())
        page.latest = overviewRelease(latest, owner);
    if (page.albums.empty() && page.singles.empty() && page.other.empty()) {
        for (const auto& r : page.popular) {
            if (r.primaryType == "Single" || r.primaryType == "EP") page.singles.push_back(r);
            else if (r.primaryType == "Compilation") page.other.push_back(r);
            else page.albums.push_back(r);
        }
    }

    const json& related = at(a, "relatedContent");
    if (const json& artists = at(at(related, "relatedArtists"), "items"); artists.is_array()) {
        for (const auto& it : artists) {
            const json& d = at(it, "data").is_object() ? at(it, "data") : it;
            if (!str(d, "uri").empty()) page.similar.push_back(artistFrom(d));
        }
    }
    page.appearsOnTotal = moreThan(overviewReleases(at(related, "appearsOn"), {}, page.appearsOn), page.appearsOn.size());
    for (const char* group : {"featuringV2", "discoveredOnV2"}) {
        const json& items = at(at(related, group), "items");
        if (!items.is_array()) continue;
        for (const auto& it : items) {
            const json& d = at(it, "data");
            if (str(d, "__typename") != "Playlist" || str(d, "uri").empty()) continue;
            Playlist p = playlistFrom(d);
            p.description = plainText(p.description);
            p.countKnown = false;
            if (std::none_of(page.playlists.begin(), page.playlists.end(), [&](const Playlist& x) { return x.id == p.id; }))
                page.playlists.push_back(std::move(p));
        }
    }
    return page;
}

ArtistPage SpotifyApi::artistPage(const std::string& uri, const std::function<bool()>& shouldStop) {
    const json vars{{"uri", uri}, {"locale", ""}, {"preReleaseV2", true}};
    const json data = query("queryArtistOverview", vars, shouldStop);
    if (str(at(data, "artistUnion"), "__typename") == "NotFound") throw ApiError(404, "artist not found");
    return parseArtistOverview(data);
}

std::vector<Album> SpotifyApi::parseArtistReleasePage(const json& data, ReleaseGroup group, int* total) {
    const json& a = at(data, "artistUnion");
    const ArtistRef owner{str(a, "uri"), str(at(a, "profile"), "name")};
    const json& list = group == ReleaseGroup::AppearsOn ? at(at(a, "relatedContent"), "appearsOn")
                       : group == ReleaseGroup::Singles ? at(at(a, "discography"), "singles")
                       : group == ReleaseGroup::Albums  ? at(at(a, "discography"), "albums")
                                                        : at(at(a, "discography"), "compilations");
    std::vector<Album> out;
    const int n = overviewReleases(list, group == ReleaseGroup::AppearsOn ? ArtistRef{} : owner, out);
    if (total) *total = n;
    return out;
}

std::vector<Album> SpotifyApi::artistReleases(const std::string& artistUri, ReleaseGroup group, int max,
                                              const std::function<bool()>& shouldStop) {
    const char* op = group == ReleaseGroup::AppearsOn ? "queryArtistAppearsOn"
                     : group == ReleaseGroup::Singles ? "queryArtistDiscographySingles"
                     : group == ReleaseGroup::Albums  ? "queryArtistDiscographyAlbums"
                                                      : "queryArtistDiscographyCompilations";
    constexpr int kPage = 50;
    std::vector<Album> out;
    for (int offset = 0; offset < max; offset += kPage) {
        json vars{{"uri", artistUri}, {"offset", offset}, {"limit", kPage}};
        if (group != ReleaseGroup::AppearsOn) vars["order"] = "DATE_DESC";
        int total = 0;
        auto page = parseArtistReleasePage(query(op, vars, shouldStop), group, &total);
        const bool last = page.empty() || offset + kPage >= total;
        for (auto& r : page) {
            if (std::none_of(out.begin(), out.end(), [&](const Album& x) { return x.id == r.id; }))
                out.push_back(std::move(r));
        }
        if (last) break;
    }
    if (static_cast<int>(out.size()) > max) out.resize(static_cast<size_t>(max));
    return out;
}

Credits SpotifyApi::parseTrackCredits(const json& data) {
    Credits c;
    c.provider = "spotify";
    const json& trait = at(at(data, "trackUnion"), "creditsTrait");
    for (const auto& item : at(at(trait, "contributors"), "items")) {
        const std::string name = str(item, "name");
        if (name.empty()) continue;
        const std::string role = str(item, "role");
        const std::string group = str(at(item, "roleGroup"), "name");
        c.add(name, artistUriOfCredit(item), role, roleGroup(role, group));
    }
    for (const auto& s : at(at(trait, "sources"), "items")) c.addSource(str(s, "name"));
    return c;
}

Credits SpotifyApi::parseLegacyCredits(const json& j) {
    Credits c;
    c.provider = "spotify";
    for (const auto& rc : at(j, "roleCredits")) {
        const std::string title = str(rc, "roleTitle");
        for (const auto& a : at(rc, "artists")) {
            const std::string name = str(a, "name");
            if (name.empty()) continue;
            const std::string id = artistUriOfCredit(a);
            bool any = false;
            for (const auto& sub : at(a, "subroles")) {
                if (!sub.is_string()) continue;
                const std::string role = sub.get<std::string>();
                c.add(name, id, role, roleGroup(role, title));
                any = true;
            }
            if (!any) c.add(name, id, {}, roleGroup({}, title));
        }
    }
    for (const auto& s : at(j, "sourceNames")) {
        if (s.is_string()) c.addSource(s.get<std::string>());
    }
    return c;
}

Credits SpotifyApi::trackCredits(const std::string& trackUri, const std::function<bool()>& shouldStop) {
    const std::string id = trackUri.rfind("spotify:track:", 0) == 0 ? trackUri.substr(14) : trackUri;
    if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") !=
                          std::string::npos) {
        throw ApiError(0, "Spotify credits: invalid track id " + trackUri);
    }
    try {
        return parseTrackCredits(
            query("queryTrackCreditsGroupedModal",
                  json{{"trackUri", "spotify:track:" + id}, {"contributorsLimit", 100}, {"contributorsOffset", 0}},
                  shouldStop));
    } catch (const ApiError& e) {
        if (e.status == 401 || e.status == 429 || (shouldStop && shouldStop())) throw;
        try {
            const json j = spclient(
                "GET", "https://spclient.wg.spotify.com/track-credits-view/v0/experimental/" + id + "/credits",
                nullptr, shouldStop, 404);
            return parseLegacyCredits(j);
        } catch (const ApiError& e) {
            core::Log::warn("Spotify", std::string("legacy credits lookup failed: ") + e.what());
            throw e;
        }
    }
}

std::string SpotifyApi::radioPlaylist(const std::string& seedUri, const std::function<bool()>& shouldStop) {
    if (seedUri.rfind("spotify:", 0) != 0) throw ApiError(0, "Spotify radio: invalid seed " + seedUri);
    const std::string url =
        "https://spclient.wg.spotify.com/inspiredby-mix/v2/seed_to_playlist/" + detail::urlEncode(seedUri) +
        "?response-format=json";
    const json j = spclient("GET", url, nullptr, shouldStop);
    const json& media = at(j, "mediaItems");
    if (media.is_array() && !media.empty()) {
        const std::string uri = str(media[0], "uri");
        if (uri.rfind("spotify:playlist:", 0) == 0) return uri;
    }
    throw ApiError(0, "Spotify radio: empty response");
}

std::vector<bool> SpotifyApi::tracksSaved(const std::vector<std::string>& ids,
                                          const std::function<bool()>& shouldStop) {
    std::vector<bool> out(ids.size(), false);
    if (ids.empty()) return out;
    try {
        const json data = query("areEntitiesInLibrary", json{{"uris", toUris("track", ids)}}, shouldStop);
        const json& lookup = at(data, "lookup");
        if (lookup.is_array()) {
            for (size_t i = 0; i < ids.size() && i < lookup.size(); ++i) {
                const json& e = lookup[i];
                const json& sv = at(at(e, "data"), "saved");
                if (sv.is_boolean()) out[i] = sv.get<bool>();
                else if (at(e, "saved").is_boolean()) out[i] = at(e, "saved").get<bool>();
            }
        }
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("tracksSaved failed: ") + e.what());
    }
    return out;
}

bool SpotifyApi::setTracksSaved(const std::vector<std::string>& ids, bool saved,
                                const std::function<bool()>& shouldStop) {
    if (ids.empty()) return true;
    try {
        query(saved ? "addToLibrary" : "removeFromLibrary", json{{"libraryItemUris", toUris("track", ids)}}, shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("setTracksSaved failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "setTracksSaved failed: unknown error");
        return false;
    }
}

bool SpotifyApi::setAlbumsSaved(const std::vector<std::string>& ids, bool saved,
                                const std::function<bool()>& shouldStop) {
    if (ids.empty()) return true;
    try {
        query(saved ? "addToLibrary" : "removeFromLibrary", json{{"libraryItemUris", toUris("album", ids)}}, shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("setAlbumsSaved failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "setAlbumsSaved failed: unknown error");
        return false;
    }
}

bool SpotifyApi::setArtistsFollowed(const std::vector<std::string>& ids, bool follow,
                                    const std::function<bool()>& shouldStop) {
    if (ids.empty()) return true;
    try {
        query(follow ? "addToLibrary" : "removeFromLibrary", json{{"libraryItemUris", toUris("artist", ids)}},
              shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("setArtistsFollowed failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "setArtistsFollowed failed: unknown error");
        return false;
    }
}

std::string SpotifyApi::createPlaylist(const std::string& name, const std::string& description,
                                       const std::function<bool()>& shouldStop) {
    if (name.empty()) return {};
    try {
        const json body{{"ops", json::array({nameOpJson(name, description)})}};
        const json created = playlistService("POST", "/playlist", &body, shouldStop);
        const std::string uri = str(created, "uri");
        if (uri.rfind("spotify:playlist:", 0) != 0) return {};
        const json item{{"uri", uri}, {"attributes", {{"timestamp", std::to_string(core::nowUnixMs())}}}};
        const json ops = json::array(
            {json{{"kind", "ADD"}, {"add", {{"addFirst", true}, {"items", json::array({item})}}}}});
        rootlistChanges(ops, shouldStop);
        return uri;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("createPlaylist failed: ") + e.what());
        return {};
    } catch (...) {
        core::Log::warn("Spotify", "createPlaylist failed: unknown error");
        return {};
    }
}

bool SpotifyApi::renamePlaylist(const std::string& playlistUri, const std::string& name,
                                const std::function<bool()>& shouldStop) {
    if (name.empty() || playlistUri.empty()) return false;
    try {
        const json body = listChangesJson(json::array({nameOpJson(name, {})}));
        playlistService("POST", "/playlist/" + lastSegment(playlistUri) + "/changes", &body, shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("renamePlaylist failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "renamePlaylist failed: unknown error");
        return false;
    }
}

bool SpotifyApi::updatePlaylistDetails(const std::string& playlistUri, const PlaylistDetailsChange& change,
                                       const std::function<bool()>& shouldStop) {
    using Cover = PlaylistDetailsChange::Cover;
    if (playlistUri.rfind("spotify:playlist:", 0) != 0 || (change.name && change.name->empty())) return false;
    if (change.empty()) return true;
    if (change.cover == Cover::Set && change.jpeg.empty()) return false;
    const std::string id = lastSegment(playlistUri);
    try {
        json values = json::object();
        json noValue = json::array();
        if (change.cover == Cover::Set) {
            const std::string uploadToken = uploadPlaylistImage(change.jpeg, shouldStop);
            const json body{{"uploadToken", uploadToken}};
            const json reg = playlistService("POST", "/playlist/" + id + "/register-image", &body, shouldStop);
            const std::string picture = str(reg, "picture");
            if (picture.empty()) return false;
            values["picture"] = picture;
        } else if (change.cover == Cover::Remove) {
            noValue.push_back("LIST_PICTURE");
        }
        if (change.name) values["name"] = *change.name;
        if (change.description) {
            if (change.description->empty()) noValue.push_back("LIST_DESCRIPTION");
            else values["description"] = *change.description;
        }
        json attrs{{"values", std::move(values)}};
        if (!noValue.empty()) attrs["noValue"] = std::move(noValue);
        const json op{{"kind", "UPDATE_LIST_ATTRIBUTES"}, {"updateListAttributes", {{"newAttributes", std::move(attrs)}}}};
        const json body = listChangesJson(json::array({op}));
        playlistService("POST", "/playlist/" + id + "/changes", &body, shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("updatePlaylistDetails failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "updatePlaylistDetails failed: unknown error");
        return false;
    }
}

bool SpotifyApi::deletePlaylist(const std::string& playlistUri, const std::function<bool()>& shouldStop) {
    if (playlistUri.rfind("spotify:playlist:", 0) != 0) return false;
    try {
        const json rem{{"itemsAsKey", true}, {"items", json::array({json{{"uri", playlistUri}}})}};
        const json ops = json::array({json{{"kind", "REM"}, {"rem", rem}}});
        rootlistChanges(ops, shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("deletePlaylist failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "deletePlaylist failed: unknown error");
        return false;
    }
}

bool SpotifyApi::addToPlaylist(const std::string& playlistUri, const std::vector<std::string>& trackUris,
                               const std::function<bool()>& shouldStop) {
    return insertIntoPlaylist(playlistUri, trackUris, PlaylistPosition{}, shouldStop);
}

bool SpotifyApi::insertIntoPlaylist(const std::string& playlistUri, const std::vector<std::string>& trackUris,
                                    const PlaylistPosition& position, const std::function<bool()>& shouldStop) {
    if (trackUris.empty()) return true;
    if (!positionValid(position)) return false;
    try {
        query("addToPlaylist",
              {{"playlistUri", toUri("playlist", playlistUri)},
               {"playlistItemUris", toUris("track", trackUris)},
               {"newPosition", positionJson(position)}},
              shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("insertIntoPlaylist failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "insertIntoPlaylist failed: unknown error");
        return false;
    }
}

bool SpotifyApi::moveInPlaylist(const std::string& playlistUri, const std::vector<std::string>& uids,
                                const PlaylistPosition& to, const std::function<bool()>& shouldStop) {
    if (uids.empty()) return true;
    if (!positionValid(to) || std::any_of(uids.begin(), uids.end(), [](const std::string& u) { return u.empty(); }))
        return false;
    try {
        query("moveItemsInPlaylist",
              {{"playlistUri", toUri("playlist", playlistUri)}, {"uids", uids}, {"newPosition", positionJson(to)}},
              shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("moveInPlaylist failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "moveInPlaylist failed: unknown error");
        return false;
    }
}

bool SpotifyApi::removeFromPlaylist(const std::string& playlistUri, const std::vector<std::string>& uids,
                                    const std::function<bool()>& shouldStop) {
    std::vector<std::string> clean;
    for (const auto& u : uids) {
        if (!u.empty()) clean.push_back(u);
    }
    if (clean.empty()) return uids.empty();
    try {
        query("removeFromPlaylist", {{"playlistUri", toUri("playlist", playlistUri)}, {"uids", clean}}, shouldStop);
        return true;
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("removeFromPlaylist failed: ") + e.what());
        return false;
    } catch (...) {
        core::Log::warn("Spotify", "removeFromPlaylist failed: unknown error");
        return false;
    }
}

std::optional<json> SpotifyApi::trackLyricsJson(std::string_view trackIdOrUri,
                                                const std::function<bool()>& shouldStop) {
    const std::string id = lastSegment(std::string(trackIdOrUri));
    if (id.empty() || !hasCredentials()) return std::nullopt;
    try {
        return spclient("GET",
                        "https://spclient.wg.spotify.com/color-lyrics/v2/track/" + detail::urlEncode(id) +
                            "?format=json&vocalRemoval=false&market=from_token",
                        nullptr, shouldStop);
    } catch (const std::exception& e) {
        core::Log::warn("Spotify", std::string("trackLyricsJson failed: ") + e.what());
        return std::nullopt;
    } catch (...) {
        core::Log::warn("Spotify", "trackLyricsJson failed: unknown error");
        return std::nullopt;
    }
}

} // namespace ot::spotify
