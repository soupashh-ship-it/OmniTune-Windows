#include "app/PlaylistImport.h"

#include "core/Http.h"
#include "core/PlaylistLink.h"
#include "core/Util.h"
#include "ytmusic/YtMusic.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <regex>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

namespace ot::app {
namespace {

using Json = nlohmann::json;

std::string text(const Json& value, std::string_view key) {
    if (!value.is_object()) return {};
    const auto it = value.find(std::string(key));
    if (it == value.end() || it->is_null()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<int64_t>());
    return {};
}

int64_t integer(const Json& value, std::string_view key) {
    if (!value.is_object()) return 0;
    const auto it = value.find(std::string(key));
    if (it == value.end() || !it->is_number()) return 0;
    return it->get<int64_t>();
}

std::string normalizedCover(std::string url) {
    for (const std::pair<std::string_view, std::string_view> token : {
             std::pair<std::string_view, std::string_view>{"{w}", "600"}, {"{h}", "600"}, {"{f}", "jpg"}}) {
        std::size_t offset = 0;
        while ((offset = url.find(token.first, offset)) != std::string::npos) {
            url.replace(offset, token.first.size(), token.second);
            offset += token.second.size();
        }
    }
    return url;
}

Json makeTrack(std::string id, std::string title, std::string artist, std::string album,
               int64_t durationMs, std::string videoId = {}, std::string coverUrl = {}) {
    Json artists = Json::array();
    if (!artist.empty()) artists.push_back({{"name", artist}});
    Json albumImages = Json::array();
    if (!coverUrl.empty()) albumImages.push_back({{"url", normalizedCover(std::move(coverUrl))},
                                                   {"width", 600}, {"height", 600}});
    return {{"id", std::move(id)}, {"videoId", std::move(videoId)}, {"name", std::move(title)},
            {"artists", std::move(artists)}, {"album", {{"name", std::move(album)}, {"images", std::move(albumImages)}}},
            {"durationMs", durationMs}, {"localPath", ""}};
}

bool getJson(std::string_view url, Json& body, std::string& error,
             const std::vector<std::pair<std::string, std::string>>& headers = {}) {
    const auto response = ot::core::HttpClient::get().get(url, headers);
    if (!response.ok()) {
        error = response.error.empty() ? "Request failed (HTTP " + std::to_string(response.status) + ")."
                                       : response.error;
        return false;
    }
    body = Json::parse(response.body, nullptr, false);
    if (body.is_discarded()) {
        error = "The service returned invalid JSON.";
        return false;
    }
    return true;
}

std::string jsonArt(const Json& node, std::string_view key = "artwork") {
    const auto it = node.find(std::string(key));
    if (it == node.end() || !it->is_object()) return {};
    return normalizedCover(text(*it, "url"));
}

void appendDeezerTrack(PlaylistImportResult& result, const Json& track, std::string_view fallbackAlbum = {},
                       std::string_view fallbackArtist = {}, std::string_view fallbackCover = {}) {
    if (!track.is_object() || text(track, "title").empty()) return;
    const Json& album = track.contains("album") && track["album"].is_object() ? track["album"] : Json::object();
    const Json& artist = track.contains("artist") && track["artist"].is_object() ? track["artist"] : Json::object();
    std::string artistName = text(artist, "name");
    if (artistName.empty()) artistName = std::string(fallbackArtist);
    std::string albumName = text(album, "title");
    if (albumName.empty()) albumName = std::string(fallbackAlbum);
    std::string cover = text(album, "cover_xl");
    if (cover.empty()) cover = text(album, "cover_big");
    if (cover.empty()) cover = std::string(fallbackCover);
    const int64_t durSec = std::clamp<int64_t>(integer(track, "duration"), 0, (std::numeric_limits<int64_t>::max)() / 1000);
    result.tracks.push_back(makeTrack("deezer:" + text(track, "id"), text(track, "title"), artistName, albumName,
                                      durSec * 1000, {}, std::move(cover)));
}

bool fetchDeezer(const ot::core::PlaylistLink& link, PlaylistImportResult& result) {
    if (link.id.empty()) {
        const auto redirected = ot::core::HttpClient::get().get(link.normalizedUrl);
        if (redirected.finalUrl.empty()) {
            result.error = redirected.error.empty() ? "Could not resolve this Deezer short link." : redirected.error;
            return false;
        }
        const auto resolved = ot::core::parsePlaylistLink(redirected.finalUrl);
        if (!resolved || resolved->service != ot::core::PlaylistService::Deezer || resolved->id.empty()) {
            result.error = "The Deezer short link did not redirect to a supported playlist.";
            return false;
        }
        return fetchDeezer(*resolved, result);
    }
    if (link.entity == ot::core::PlaylistEntity::Track) {
        result.error = "Paste a Deezer playlist or album link, not a single track.";
        return false;
    }
    const bool album = link.entity == ot::core::PlaylistEntity::Album;
    Json root;
    std::string error;
    const std::string collectionUrl = "https://api.deezer.com/" + std::string(album ? "album/" : "playlist/") + link.id;
    if (!getJson(collectionUrl, root, error)) {
        result.error = "Deezer import failed: " + error;
        return false;
    }
    if (root.contains("error")) {
        result.error = "Deezer could not read that playlist. It may be private or unavailable.";
        return false;
    }
    result.name = text(root, "title");
    result.description = text(root, "description");
    result.coverUrl = text(root, "picture_xl");
    if (result.coverUrl.empty()) result.coverUrl = text(root, "cover_xl");
    if (result.coverUrl.empty()) result.coverUrl = text(root, "picture_big");
    const Json& trackData = root.contains("tracks") && root["tracks"].is_object() &&
                                    root["tracks"].contains("data") ? root["tracks"]["data"] : Json::array();
    if (trackData.is_array()) for (const auto& track : trackData) appendDeezerTrack(result, track);
    const int64_t total = integer(root.value("tracks", Json::object()), "total");
    for (int64_t offset = static_cast<int64_t>(result.tracks.size()); offset < total && offset < 5000; offset += 100) {
        Json page;
        const std::string url = "https://api.deezer.com/" + std::string(album ? "album/" : "playlist/") +
                                link.id + "/tracks?index=" + std::to_string(offset) + "&limit=100";
        if (!getJson(url, page, error)) break;
        const auto data = page.find("data");
        if (data == page.end() || !data->is_array() || data->empty()) break;
        for (const auto& track : *data) appendDeezerTrack(result, track);
    }
    if (result.name.empty()) result.name = album ? "Deezer album" : "Deezer playlist";
    if (result.tracks.empty()) result.error = "Deezer returned no readable tracks.";
    return !result.tracks.empty();
}

bool isAllowedHttpsUrl(std::string_view url, std::span<const std::string_view> allowedHosts) {
    if (url.empty() || url.find_first_of("\r\n") != std::string_view::npos) return false;
    const auto toLowerAscii = [](std::string_view s) {
        std::string out(s);
        std::transform(out.begin(), out.end(), out.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    };
    const std::wstring wide = ot::core::toWide(url);
    if (wide.empty()) return false;
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) return false;
    if (parts.dwUserNameLength > 0 || parts.dwPasswordLength > 0) return false;
    const std::string scheme = toLowerAscii(ot::core::toUtf8(std::wstring_view(parts.lpszScheme, parts.dwSchemeLength)));
    if (scheme != "https" || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT) return false;
    const std::string host = toLowerAscii(ot::core::toUtf8(std::wstring_view(parts.lpszHostName, parts.dwHostNameLength)));
    for (std::string_view allowed : allowedHosts) {
        if (host == allowed) return true;
    }
    return false;
}

constexpr std::string_view kApplePageHosts[] = {"music.apple.com", "itunes.apple.com"};
constexpr std::string_view kAppleApiHosts[] = {"amp-api.music.apple.com"};
constexpr std::string_view kTidalPageHosts[] = {"tidal.com", "listen.tidal.com", "api.tidal.com"};

std::string extractAppleToken(std::string_view html) {
    std::vector<std::string> bundles;
    const std::regex asset(R"((?:src|href)\s*=\s*["']([^"']*\.js(?:\?[^"']*)?)["'])", std::regex::icase);
    for (std::regex_iterator<std::string_view::const_iterator> it(html.begin(), html.end(), asset), end;
         it != end && bundles.size() < 4; ++it) {
        std::string path = (*it)[1].str();
        if (path.find("/assets/") == std::string::npos) continue;
        if (path.starts_with("//")) continue;
        if (path.find("://") == std::string::npos)
            path = std::string("https://music.apple.com") + (path.starts_with('/') ? "" : "/") + path;
        if (!isAllowedHttpsUrl(path, kApplePageHosts)) continue;
        bundles.push_back(std::move(path));
    }
    const std::regex jwt(R"(eyJ[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,})");
    for (const auto& url : bundles) {
        const auto response = ot::core::HttpClient::get().get(url);
        if (!response.ok()) continue;
        std::smatch match;
        if (std::regex_search(response.body, match, jwt)) return match[0].str();
    }
    return {};
}

void appendAppleTracks(PlaylistImportResult& result, const Json& data) {
    if (!data.is_array()) return;
    for (const auto& node : data) {
        if (!node.is_object()) continue;
        const Json& attr = node.contains("attributes") && node["attributes"].is_object()
                               ? node["attributes"] : Json::object();
        const std::string title = text(attr, "name");
        if (title.empty()) continue;
        std::string album = text(attr, "albumName");
        if (album.empty()) album = result.name;
        const std::string cover = jsonArt(attr);
        result.tracks.push_back(makeTrack("apple:" + text(node, "id"), title, text(attr, "artistName"), album,
                                          integer(attr, "durationInMillis"), {},
                                          cover.empty() ? result.coverUrl : cover));
    }
}

bool fetchAppleMusic(const ot::core::PlaylistLink& link, PlaylistImportResult& result) {
    if (link.entity == ot::core::PlaylistEntity::Unknown) {
        result.error = "Paste an Apple Music playlist or album link.";
        return false;
    }
    if (!isAllowedHttpsUrl(link.normalizedUrl, kApplePageHosts)) {
        result.error = "Apple Music link must use https:// on music.apple.com or itunes.apple.com.";
        return false;
    }
    const auto page = ot::core::HttpClient::get().get(link.normalizedUrl);
    if (!page.ok()) {
        result.error = "Apple Music page request failed (HTTP " + std::to_string(page.status) + ").";
        return false;
    }
    const std::string token = extractAppleToken(page.body);
    if (token.empty()) {
        result.error = "Apple Music did not expose its public catalog token. Try again later.";
        return false;
    }
    const std::string kind = link.entity == ot::core::PlaylistEntity::Album ? "albums"
                           : link.entity == ot::core::PlaylistEntity::Track ? "songs" : "playlists";
    const std::string url = "https://amp-api.music.apple.com/v1/catalog/" + link.storefront + "/" + kind + "/" +
                            ot::core::urlEncode(link.id) + (kind == "songs" ? "" : "?include=tracks");
    Json root;
    std::string error;
    if (!getJson(url, root, error, {{"Authorization", "Bearer " + token}, {"Origin", "https://music.apple.com"},
                                   {"Referer", "https://music.apple.com/"}})) {
        result.error = "Apple Music import failed: " + error;
        return false;
    }
    const auto data = root.find("data");
    if (data == root.end() || !data->is_array() || data->empty()) {
        result.error = "Apple Music returned no catalog item for that link.";
        return false;
    }
    const Json& item = data->front();
    const Json& attr = item.contains("attributes") && item["attributes"].is_object()
                           ? item["attributes"] : Json::object();
    result.name = text(attr, "name");
    if (attr.contains("description") && attr["description"].is_object()) {
        result.description = text(attr["description"], "standard");
        if (result.description.empty()) result.description = text(attr["description"], "short");
    } else {
        result.description = text(attr, "description");
    }
    result.coverUrl = jsonArt(attr);
    if (link.entity == ot::core::PlaylistEntity::Track) {
        appendAppleTracks(result, *data);
    } else if (item.contains("relationships") && item["relationships"].is_object()) {
        const Json& rel = item["relationships"];
        if (rel.contains("tracks") && rel["tracks"].is_object() && rel["tracks"].contains("data"))
            appendAppleTracks(result, rel["tracks"]["data"]);
        std::string next;
        if (rel.contains("tracks") && rel["tracks"].is_object() && rel["tracks"].contains("next"))
            next = text(rel["tracks"], "next");
        for (int pageIndex = 0; pageIndex < 50 && !next.empty() && result.tracks.size() < 5000; ++pageIndex) {
            if (!isAllowedHttpsUrl(next, kAppleApiHosts)) {
                result.error = "Apple Music returned an invalid pagination URL.";
                break;
            }
            Json nextRoot;
            if (!getJson(next, nextRoot, error, {{"Authorization", "Bearer " + token},
                                                {"Origin", "https://music.apple.com"}})) {
                result.error = error;
                break;
            }
            const auto pageData = nextRoot.find("data");
            if (pageData != nextRoot.end()) appendAppleTracks(result, *pageData);
            next.clear();
            if (nextRoot.contains("links")) next = text(nextRoot["links"], "next");
        }
    }
    if (result.name.empty()) result.name = "Apple Music playlist";
    if (result.tracks.empty() && result.error.empty()) result.error = "Apple Music returned no tracks.";
    return !result.tracks.empty();
}

std::string base64(std::string_view input) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve((input.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < input.size(); i += 3) {
        const uint32_t a = static_cast<unsigned char>(input[i]);
        const uint32_t b = i + 1 < input.size() ? static_cast<unsigned char>(input[i + 1]) : 0;
        const uint32_t c = i + 2 < input.size() ? static_cast<unsigned char>(input[i + 2]) : 0;
        const uint32_t word = (a << 16) | (b << 8) | c;
        output.push_back(alphabet[(word >> 18) & 63]);
        output.push_back(alphabet[(word >> 12) & 63]);
        output.push_back(i + 1 < input.size() ? alphabet[(word >> 6) & 63] : '=');
        output.push_back(i + 2 < input.size() ? alphabet[word & 63] : '=');
    }
    return output;
}

std::string scrapeTidalToken() {
    const auto home = ot::core::HttpClient::get().get("https://listen.tidal.com/");
    if (!home.ok()) return {};
    std::vector<std::string> scripts;
    const std::regex jsRef(R"((?:src|href)\s*=\s*["']([^"']+\.js(?:\?[^"']*)?)["'])", std::regex::icase);
    for (std::sregex_iterator it(home.body.begin(), home.body.end(), jsRef), end;
         it != end && scripts.size() < 8; ++it) {
        std::string url = (*it)[1].str();
        if (url.starts_with("//")) continue;
        if (url.find("://") == std::string::npos)
            url = std::string("https://listen.tidal.com") + (url.starts_with('/') ? "" : "/") + url;
        if (!isAllowedHttpsUrl(url, kTidalPageHosts)) continue;
        scripts.push_back(std::move(url));
    }
    const std::regex idRegex(R"((?:TIDAL_CLIENT_ID|clientId)\s*[:=]\s*["']([A-Za-z0-9_\-]{10,40})["'])");
    const std::regex secretRegex(R"((?:TIDAL_CLIENT_SECRET|clientSecret)\s*[:=]\s*["']([A-Za-z0-9_=+\/\-]{16,100})["'])");
    std::string clientId, clientSecret;
    for (const auto& script : scripts) {
        const auto response = ot::core::HttpClient::get().get(script);
        if (!response.ok()) continue;
        std::smatch idMatch, secretMatch;
        if (std::regex_search(response.body, idMatch, idRegex) &&
            std::regex_search(response.body, secretMatch, secretRegex)) {
            clientId = idMatch[1].str();
            clientSecret = secretMatch[1].str();
            break;
        }
    }
    if (clientId.empty() || clientSecret.empty()) return {};
    const std::string credentials = base64(clientId + ":" + clientSecret);
    const auto response = ot::core::HttpClient::get().request(
        "POST", "https://auth.tidal.com/v1/oauth2/token",
        {{"Authorization", "Basic " + credentials}, {"Content-Type", "application/x-www-form-urlencoded"},
         {"Accept", "application/json"}}, "grant_type=client_credentials");
    if (!response.ok()) return {};
    const Json token = Json::parse(response.body, nullptr, false);
    return token.is_object() ? text(token, "access_token") : std::string{};
}

std::unordered_map<std::string, Json> indexIncluded(const Json& root) {
    std::unordered_map<std::string, Json> included;
    const auto values = root.find("included");
    if (values == root.end() || !values->is_array()) return included;
    for (const auto& item : *values) {
        const std::string type = text(item, "type"), id = text(item, "id");
        if (!type.empty() && !id.empty()) included.insert_or_assign(type + ":" + id, item);
    }
    return included;
}

void appendTidalItems(PlaylistImportResult& result, const Json& relationship,
                      const std::unordered_map<std::string, Json>& included) {
    const auto data = relationship.find("data");
    if (data == relationship.end() || !data->is_array()) return;
    for (const auto& ref : *data) {
        if (result.tracks.size() >= 5000) break;
        const std::string id = text(ref, "id"), type = text(ref, "type");
        auto found = included.find(type + ":" + id);
        if (found == included.end()) found = included.find("tracks:" + id);
        if (found == included.end()) continue;
        const Json& node = found->second;
        const Json& attr = node.contains("attributes") && node["attributes"].is_object()
                               ? node["attributes"] : Json::object();
        std::string title = text(attr, "title");
        if (title.empty()) title = text(attr, "name");
        if (title.empty()) continue;
        std::string artist;
        std::string album;
        const Json& rels = node.contains("relationships") && node["relationships"].is_object()
                               ? node["relationships"] : Json::object();
        const auto artists = rels.find("artists");
        if (artists != rels.end() && artists->is_object() && artists->contains("data") &&
            (*artists)["data"].is_array()) {
            for (const auto& artistRef : (*artists)["data"]) {
                const auto artistItem = included.find(text(artistRef, "type") + ":" + text(artistRef, "id"));
                if (artistItem == included.end()) continue;
                const std::string name = text(artistItem->second.value("attributes", Json::object()), "name");
                if (!name.empty()) artist += (artist.empty() ? "" : ", ") + name;
            }
        }
        const auto albums = rels.find("albums");
        if (albums != rels.end() && albums->is_object() && albums->contains("data") && (*albums)["data"].is_array() &&
            !(*albums)["data"].empty()) {
            const auto albumRef = (*albums)["data"].front();
            const auto albumItem = included.find(text(albumRef, "type") + ":" + text(albumRef, "id"));
            if (albumItem != included.end()) album = text(albumItem->second.value("attributes", Json::object()), "title");
        }
        int64_t durationMs = integer(attr, "durationInMillis");
        if (durationMs <= 0) {
            const int64_t durSec = std::clamp<int64_t>(integer(attr, "duration"), 0, (std::numeric_limits<int64_t>::max)() / 1000);
            durationMs = durSec * 1000;
        }
        result.tracks.push_back(makeTrack("tidal:" + id, std::move(title), std::move(artist),
                                          album.empty() ? result.name : std::move(album), durationMs,
                                          {}, result.coverUrl));
    }
}

bool fetchTidal(const ot::core::PlaylistLink& link, PlaylistImportResult& result) {
    if (link.entity == ot::core::PlaylistEntity::Unknown || link.entity == ot::core::PlaylistEntity::Track) {
        result.error = "Paste a TIDAL playlist or album link.";
        return false;
    }
    if (!isAllowedHttpsUrl(link.normalizedUrl, kTidalPageHosts)) {
        result.error = "TIDAL link must use https:// on tidal.com, listen.tidal.com, or api.tidal.com.";
        return false;
    }
    const std::string token = scrapeTidalToken();
    if (token.empty()) {
        result.error = "TIDAL's public web client credentials could not be obtained. Try again later.";
        return false;
    }
    const bool album = link.entity == ot::core::PlaylistEntity::Album;
    std::string url = "https://openapi.tidal.com/v2/" + std::string(album ? "albums/" : "playlists/") +
                      ot::core::urlEncode(link.id) + "?countryCode=US&include=items,artists,albums,coverArt,owners";
    Json root;
    std::string error;
    const std::vector<std::pair<std::string, std::string>> headers{{"Authorization", "Bearer " + token},
                                                                   {"Accept", "application/vnd.api+json"}};
    if (!getJson(url, root, error, headers)) {
        result.error = "TIDAL import failed: " + error;
        return false;
    }
    const Json& data = root.contains("data") && root["data"].is_object() ? root["data"] : Json::object();
    const Json& attr = data.contains("attributes") && data["attributes"].is_object()
                           ? data["attributes"] : Json::object();
    result.name = text(attr, "name");
    if (result.name.empty()) result.name = text(attr, "title");
    result.description = text(attr, "description");
    const auto included = indexIncluded(root);
    const Json& rels = data.contains("relationships") && data["relationships"].is_object()
                           ? data["relationships"] : Json::object();
    if (rels.contains("items")) appendTidalItems(result, rels["items"], included);
    if (result.name.empty()) result.name = album ? "TIDAL album" : "TIDAL playlist";
    if (result.tracks.empty()) result.error = "TIDAL returned no track entries for that link.";
    return !result.tracks.empty();
}

bool fetchYouTube(const ot::core::PlaylistLink& link, PlaylistImportResult& result) {
    if (link.entity == ot::core::PlaylistEntity::Album) {
        const auto album = ot::ytm::album(link.id);
        result.name = album.name;
        for (const auto& track : album.tracks) {
            std::string artists = track.artistLine();
            result.tracks.push_back(makeTrack(track.id, track.name, std::move(artists), album.name,
                                              track.durationMs, track.videoId,
                                              album.images.empty() ? std::string{} : album.images.front().url));
        }
    } else {
        auto page = ot::ytm::playlist(link.id);
        result.name = page.playlist.name;
        result.description = page.playlist.description;
        if (!page.playlist.images.empty()) result.coverUrl = page.playlist.images.front().url;
        for (int pageIndex = 0; pageIndex < 25; ++pageIndex) {
            for (const auto& track : page.tracks) {
                result.tracks.push_back(makeTrack(track.id, track.name, track.artistLine(), track.album.name,
                                                  track.durationMs, track.videoId,
                                                  track.album.images.empty() ? result.coverUrl : track.album.images.front().url));
                if (result.tracks.size() >= 5000) break;
            }
            if (result.tracks.size() >= 5000 || page.continuation.empty()) break;
            page = ot::ytm::playlistMore(page);
        }
    }
    if (result.name.empty()) result.name = "YouTube Music playlist";
    if (result.tracks.empty()) result.error = "YouTube Music returned no playlist tracks.";
    return !result.tracks.empty();
}

} // namespace

PlaylistImportResult fetchPlaylistImport(std::string_view url) {
    PlaylistImportResult result;
    auto link = ot::core::parsePlaylistLink(url);
    if (!link) {
        result.error = "Unsupported link. Use a YouTube Music, Deezer, Apple Music, or TIDAL playlist or album.";
        return result;
    }
    try {
        switch (link->service) {
            case ot::core::PlaylistService::YouTube: fetchYouTube(*link, result); break;
            case ot::core::PlaylistService::Deezer: fetchDeezer(*link, result); break;
            case ot::core::PlaylistService::AppleMusic: fetchAppleMusic(*link, result); break;
            case ot::core::PlaylistService::Tidal: fetchTidal(*link, result); break;
        }
    } catch (const std::exception& exception) {
        result.error = exception.what();
    }
    return result;
}

} // namespace ot::app
