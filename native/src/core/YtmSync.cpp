#include "core/YtmSync.h"

#include "core/PrivateSession.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <fstream>

#pragma comment(lib, "bcrypt.lib")

namespace ot::core {

namespace {

using Json = nlohmann::json;

std::string sha1HexLower(std::string_view input) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0))) return {};
    DWORD objLen = 0, cb = 0;
    BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cb, 0);
    std::vector<UCHAR> obj(objLen);
    UCHAR digest[20] = {};
    std::string out;
    if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0))) {
        BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                       static_cast<ULONG>(input.size()), 0);
        if (BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
            static constexpr char kHex[] = "0123456789abcdef";
            out.reserve(40);
            for (UCHAR b : digest) {
                out.push_back(kHex[(b >> 4) & 0x0F]);
                out.push_back(kHex[b & 0x0F]);
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return out;
}

std::string extractHttpsHostLower(std::string_view url) {
    constexpr std::string_view kPrefix = "https://";
    if (url.size() <= kPrefix.size() || url.substr(0, kPrefix.size()) != kPrefix) return {};
    const std::string_view rest = url.substr(kPrefix.size());
    const std::size_t slash = rest.find_first_of("/?#");
    const std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return {};
    const std::size_t colon = authority.find(':');
    const std::string_view host = colon == std::string_view::npos ? authority : authority.substr(0, colon);
    std::string lower(host);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

bool atomicWriteUtf8(const std::filesystem::path& path, const std::string& content) {
    if (path.empty()) return false;
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out.good()) return false;
    }
    return ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::string trimAscii(std::string_view sv) {
    std::size_t b = 0, e = sv.size();
    while (b < e && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n')) ++b;
    while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
    return std::string(sv.substr(b, e - b));
}

} // namespace

bool isAllowedYtmSyncUrl(std::string_view url) {
    const std::string host = extractHttpsHostLower(url);
    return host == "music.youtube.com" || host == "www.youtube.com";
}

std::optional<std::string> extractSapisidFromCookie(std::string_view cookieHeader) {
    std::size_t pos = 0;
    std::optional<std::string> fallback;
    while (pos < cookieHeader.size()) {
        const std::size_t semi = cookieHeader.find(';', pos);
        const std::string_view part = semi == std::string_view::npos
            ? cookieHeader.substr(pos)
            : cookieHeader.substr(pos, semi - pos);
        const std::size_t eq = part.find('=');
        if (eq != std::string_view::npos) {
            const std::string k = trimAscii(part.substr(0, eq));
            const std::string v = trimAscii(part.substr(eq + 1));
            if (k == "__Secure-3PAPISID" && !v.empty()) return v;
            if (k == "SAPISID" && !v.empty()) fallback = v;
        }
        if (semi == std::string_view::npos) break;
        pos = semi + 1;
    }
    return fallback;
}

std::string buildSapisidHashHeader(std::string_view sapisid, int64_t unixSec, std::string_view origin) {
    if (sapisid.empty()) return {};
    const std::string ts = std::to_string(unixSec);
    const std::string payload = ts + " " + std::string(sapisid) + " " + std::string(origin);
    return "SAPISIDHASH " + ts + "_" + sha1HexLower(payload);
}

YtmHistoryOutcome reportYtmHistoryPlay(std::string_view videoId,
                                       std::string_view cookieHeader,
                                       bool privateSessionActive,
                                       const YtmPostFn& transport) {
    YtmHistoryOutcome out;
    if (privateSessionActive || privsession::active()) {
        out.ok = true;
        out.suppressedByPrivateSession = true;
        return out;
    }
    if (videoId.empty() || cookieHeader.empty()) {
        out.error = "Video ID and YouTube Music cookie required";
        return out;
    }
    const auto sapisid = extractSapisidFromCookie(cookieHeader);
    if (!sapisid) {
        out.error = "Cookie missing SAPISID / __Secure-3PAPISID";
        return out;
    }
    const std::string url = "https://music.youtube.com/youtubei/v1/player?prettyPrint=false";
    if (!isAllowedYtmSyncUrl(url)) {
        out.error = "Blocked YTM URL";
        return out;
    }
    const std::string auth = buildSapisidHashHeader(*sapisid, nowUnixMs() / 1000);
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"Authorization", auth},
        {"Cookie", std::string(cookieHeader)},
        {"Origin", "https://music.youtube.com"},
        {"Content-Type", "application/json"},
    };
    const Json body = {
        {"videoId", std::string(videoId)},
        {"context", {{"client", {{"clientName", "WEB_REMIX"}, {"clientVersion", "1.20250101.01.00"}}}}},
    };

    HttpResponse resp;
    if (transport) {
        resp = transport(url, headers, body.dump());
    } else {
        resp = HttpClient::get().request("POST", url, headers, body.dump());
    }
    out.ok = (resp.status >= 200 && resp.status < 300);
    if (!out.ok) out.error = "YTM history request failed (HTTP " + std::to_string(resp.status) + ")";
    return out;
}

bool parseYtmLibrarySyncPayload(std::string_view jsonBody,
                                std::vector<YtmSyncTrack>& outLiked,
                                std::vector<YtmSyncPlaylist>& outPlaylists) {
    outLiked.clear();
    outPlaylists.clear();
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;

    auto parseTrack = [](const Json& j) -> std::optional<YtmSyncTrack> {
        if (!j.is_object()) return std::nullopt;
        YtmSyncTrack t;
        t.videoId = j.value("videoId", std::string{});
        t.title = j.value("title", std::string{});
        t.artist = j.value("artist", std::string{});
        t.album = j.value("album", std::string{});
        t.durationMs = j.value("durationMs", int64_t{0});
        if (t.videoId.empty() || t.title.empty()) return std::nullopt;
        return t;
    };

    if (root.contains("liked") && root["liked"].is_array()) {
        for (const auto& item : root["liked"]) {
            if (auto t = parseTrack(item)) outLiked.push_back(std::move(*t));
        }
    }
    if (root.contains("playlists") && root["playlists"].is_array()) {
        for (const auto& pl : root["playlists"]) {
            if (!pl.is_object()) continue;
            YtmSyncPlaylist p;
            p.playlistId = pl.value("playlistId", std::string{});
            p.title = pl.value("title", std::string{});
            p.selected = pl.value("selected", true);
            if (p.playlistId.empty() || p.title.empty()) continue;
            if (pl.contains("tracks") && pl["tracks"].is_array()) {
                for (const auto& tr : pl["tracks"]) {
                    if (auto t = parseTrack(tr)) p.tracks.push_back(std::move(*t));
                }
            }
            outPlaylists.push_back(std::move(p));
        }
    }
    return true;
}

YtmSyncLedger::YtmSyncLedger(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void YtmSyncLedger::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _likedIds.clear();
    _playlistKeys.clear();
}

std::string YtmSyncLedger::makePlaylistKey(std::string_view playlistId, std::string_view videoId) {
    return std::string(playlistId) + "|" + std::string(videoId);
}

void YtmSyncLedger::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty() || !std::filesystem::exists(_path)) return;
    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 4 * 1024 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (!root.is_object()) return;
    if (root.contains("liked") && root["liked"].is_array()) {
        for (const auto& v : root["liked"]) if (v.is_string()) _likedIds.insert(v.get<std::string>());
    }
    if (root.contains("playlistTracks") && root["playlistTracks"].is_array()) {
        for (const auto& v : root["playlistTracks"]) if (v.is_string()) _playlistKeys.insert(v.get<std::string>());
    }
}

bool YtmSyncLedger::hasLiked(std::string_view videoId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _likedIds.contains(std::string(videoId));
}

bool YtmSyncLedger::hasPlaylistTrack(std::string_view playlistId, std::string_view videoId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _playlistKeys.contains(makePlaylistKey(playlistId, videoId));
}

void YtmSyncLedger::markLiked(std::string_view videoId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    if (!videoId.empty()) _likedIds.insert(std::string(videoId));
}

void YtmSyncLedger::markPlaylistTrack(std::string_view playlistId, std::string_view videoId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    if (!playlistId.empty() && !videoId.empty()) _playlistKeys.insert(makePlaylistKey(playlistId, videoId));
}

YtmSyncPreview YtmSyncLedger::buildPreview(const std::vector<YtmSyncTrack>& remoteLiked,
                                           const std::vector<YtmSyncPlaylist>& remotePlaylists) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    YtmSyncPreview prev;
    for (const auto& t : remoteLiked) {
        if (_likedIds.contains(t.videoId)) {
            ++prev.alreadySyncedLikedCount;
        } else {
            ++prev.newLikedCount;
            prev.likedToImport.push_back(t);
        }
    }
    for (const auto& pl : remotePlaylists) {
        if (!pl.selected) continue;
        ++prev.selectedPlaylistCount;
        YtmSyncPlaylist filtered;
        filtered.playlistId = pl.playlistId;
        filtered.title = pl.title;
        filtered.selected = true;
        for (const auto& t : pl.tracks) {
            if (!_playlistKeys.contains(makePlaylistKey(pl.playlistId, t.videoId))) {
                filtered.tracks.push_back(t);
                ++prev.newPlaylistTracksCount;
            }
        }
        prev.playlistsToImport.push_back(std::move(filtered));
    }
    return prev;
}

bool YtmSyncLedger::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    if (_path.empty()) return false;
    Json root;
    root["liked"] = Json::array();
    for (const auto& id : _likedIds) root["liked"].push_back(id);
    root["playlistTracks"] = Json::array();
    for (const auto& k : _playlistKeys) root["playlistTracks"].push_back(k);
    return atomicWriteUtf8(_path, root.dump(2));
}

std::size_t YtmSyncLedger::syncedLikedCount() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _likedIds.size();
}

bool isValidYouTubePremiumCookie(std::string_view cookieHeader) {
    if (cookieHeader.size() < 20 || cookieHeader.size() > 16384) return false;
    const auto sapisid = extractSapisidFromCookie(cookieHeader);
    if (!sapisid || sapisid->size() < 8) return false;
    // Require standard auth session cookie pair alongside SAPISID.
    return cookieHeader.find("HSID=") != std::string_view::npos ||
           cookieHeader.find("SSID=") != std::string_view::npos ||
           cookieHeader.find("SID=") != std::string_view::npos;
}

MaxCheckTrackResult evaluateMaxItags(std::string_view videoId, const std::vector<int>& itags) {
    MaxCheckTrackResult res;
    res.videoId = std::string(videoId);
    for (int tag : itags) {
        if (tag == 774) {
            res.hasMax256 = true;
            res.bestBitrateKbps = 256;
            res.matchedItag = 774;
            return res;
        }
        if (tag == 141 && res.bestBitrateKbps < 256) {
            res.hasMax256 = true;
            res.bestBitrateKbps = 256;
            res.matchedItag = 141;
        } else if (tag == 251 && res.bestBitrateKbps < 160) {
            res.bestBitrateKbps = 160;
            res.matchedItag = 251;
        } else if (tag == 140 && res.matchedItag == 0) {
            res.bestBitrateKbps = 128;
            res.matchedItag = 140;
        }
    }
    return res;
}

MaxCheckSummary runMaxQualityBatchCheck(const std::vector<std::string>& videoIds,
                                        std::string_view cookieHeader,
                                        const FormatProbeFn& probeFn) {
    MaxCheckSummary summary;
    summary.cookieValid = isValidYouTubePremiumCookie(cookieHeader);
    if (!summary.cookieValid || !probeFn) return summary;
    summary.results.reserve(videoIds.size());
    for (const auto& vid : videoIds) {
        if (vid.empty()) continue;
        const auto itags = probeFn(vid);
        auto item = evaluateMaxItags(vid, itags);
        if (item.hasMax256) ++summary.maxAvailableCount;
        summary.results.push_back(std::move(item));
        ++summary.scannedCount;
    }
    return summary;
}

} // namespace ot::core
