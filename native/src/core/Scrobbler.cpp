#include "core/Scrobbler.h"

#include "core/JsonSafe.h"
#include "core/PrivateSession.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#pragma comment(lib, "bcrypt.lib")

namespace ot::core {

namespace {

using Json = nlohmann::json;

std::string md5HexLower(std::string_view input) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0))) return {};
    DWORD objLen = 0, cb = 0;
    BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cb, 0);
    std::vector<UCHAR> obj(objLen);
    UCHAR digest[16] = {};
    std::string out;
    if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0))) {
        BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                       static_cast<ULONG>(input.size()), 0);
        if (BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
            static constexpr char kHex[] = "0123456789abcdef";
            out.reserve(32);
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

std::string urlEncodeForm(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3 / 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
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

HttpResponse defaultPost(std::string_view url,
                         const std::vector<std::pair<std::string, std::string>>& headers,
                         std::string_view body) {
    return HttpClient::get().request("POST", url, headers, body);
}

std::string buildLastfmFormBody(const std::vector<std::pair<std::string, std::string>>& params,
                                std::string_view apiSecret) {
    auto all = params;
    all.emplace_back("api_sig", computeLastfmApiSig(params, apiSecret));
    all.emplace_back("format", "json");
    std::string body;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i > 0) body.push_back('&');
        body += urlEncodeForm(all[i].first);
        body.push_back('=');
        body += urlEncodeForm(all[i].second);
    }
    return body;
}

} // namespace

bool isAllowedScrobbleUrl(std::string_view url) {
    const std::string host = extractHttpsHostLower(url);
    return host == "ws.audioscrobbler.com" || host == "api.listenbrainz.org";
}

bool isScrobbleEligible(int64_t durationMs, int64_t playedMs) {
    if (durationMs < 30'000) return false;
    const int64_t half = durationMs / 2;
    const int64_t threshold = (std::min)(half, int64_t{240'000});
    return playedMs >= threshold;
}

std::string computeLastfmApiSig(const std::vector<std::pair<std::string, std::string>>& params,
                                std::string_view apiSecret) {
    auto sorted = params;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string concat;
    for (const auto& [k, v] : sorted) {
        if (k == "format" || k == "callback") continue;
        concat += k;
        concat += v;
    }
    concat += apiSecret;
    return md5HexLower(concat);
}

std::string buildListenBrainzPayload(const ScrobbleTrack& track, bool playingNow) {
    Json meta = {
        {"artist_name", track.artist},
        {"track_name", track.title},
    };
    if (!track.album.empty()) meta["release_name"] = track.album;
    if (track.durationMs > 0) meta["additional_info"] = Json{{"duration_ms", track.durationMs}};

    Json entry = {{"track_metadata", meta}};
    if (!playingNow) {
        entry["listened_at"] = track.startedAtUnix > 0 ? track.startedAtUnix : (nowUnixMs() / 1000);
    }
    Json root = {
        {"listen_type", playingNow ? "playing_now" : "single"},
        {"payload", Json::array({entry})},
    };
    return root.dump();
}

std::optional<std::string> validateListenBrainzToken(std::string_view token, const ScrobbleGetFn& getTransport) {
    if (token.empty()) return std::nullopt;
    const std::string url = "https://api.listenbrainz.org/1/validate-token";
    if (!isAllowedScrobbleUrl(url)) return std::nullopt;
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"Authorization", "Token " + std::string(token)},
        {"Accept", "application/json"},
    };
    HttpResponse resp;
    if (getTransport) {
        resp = getTransport(url, headers);
    } else {
        resp = HttpClient::get().get(url, headers);
    }
    if (resp.status != 200) return std::nullopt;
    const Json root = Json::parse(resp.body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return std::nullopt;
    if (!jsonBool(root, "valid", false)) return std::nullopt;
    const std::string user = jsonStr(root, "user_name");
    return user.empty() ? std::nullopt : std::optional<std::string>(user);
}

Scrobbler::Scrobbler(std::filesystem::path queuePath) : _queuePath(std::move(queuePath)) {}

void Scrobbler::setQueuePath(std::filesystem::path queuePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _queuePath = std::move(queuePath);
    _loaded = false;
    _queue.clear();
}

void Scrobbler::setConfig(const ScrobbleConfig& cfg) {
    std::lock_guard<std::mutex> lock(_mutex);
    _cfg = cfg;
}

ScrobbleConfig Scrobbler::config() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _cfg;
}

void Scrobbler::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_queuePath.empty() || !std::filesystem::exists(_queuePath)) return;
    std::ifstream in(_queuePath, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 2 * 1024 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (!root.is_array()) return;
    for (const auto& item : root) {
        if (!item.is_object()) continue;
        ScrobbleTrack t;
        t.title = jsonStr(item, "title");
        t.artist = jsonStr(item, "artist");
        t.album = jsonStr(item, "album");
        t.durationMs = jsonInt64(item, "durationMs", 0);
        t.playedMs = jsonInt64(item, "playedMs", 0);
        t.startedAtUnix = jsonInt64(item, "startedAtUnix", 0);
        if (!t.title.empty() && !t.artist.empty() && _queue.size() < kMaxQueued) {
            _queue.push_back(std::move(t));
        }
    }
}

bool Scrobbler::saveQueueLocked() {
    if (_queuePath.empty()) return false;
    Json arr = Json::array();
    for (const auto& t : _queue) {
        arr.push_back({
            {"title", t.title},
            {"artist", t.artist},
            {"album", t.album},
            {"durationMs", t.durationMs},
            {"playedMs", t.playedMs},
            {"startedAtUnix", t.startedAtUnix},
        });
    }
    return atomicWriteUtf8(_queuePath, arr.dump(2));
}

bool Scrobbler::saveQueue() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return saveQueueLocked();
}

std::size_t Scrobbler::queuedCount() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _queue.size();
}

ScrobbleOutcome Scrobbler::updateNowPlaying(const ScrobbleTrack& track,
                                            bool privateSessionActive,
                                            const ScrobblePostFn& transport) {
    ScrobbleOutcome out;
    if (privateSessionActive || privsession::active()) {
        out.ok = true;
        out.suppressedByPrivateSession = true;
        return out;
    }
    if (track.title.empty() || track.artist.empty()) {
        out.error = "Track title and artist required";
        return out;
    }
    const ScrobbleConfig cfg = config();
    const auto postFn = transport ? transport : ScrobblePostFn(defaultPost);
    bool anyAttempted = false;
    bool allOk = true;

    if (cfg.lastfmEnabled && !cfg.lastfmApiKey.empty() && !cfg.lastfmApiSecret.empty() && !cfg.lastfmSessionKey.empty()) {
        anyAttempted = true;
        const std::string url = "https://ws.audioscrobbler.com/2.0/";
        if (isAllowedScrobbleUrl(url)) {
            std::vector<std::pair<std::string, std::string>> params = {
                {"method", "track.updateNowPlaying"},
                {"api_key", cfg.lastfmApiKey},
                {"sk", cfg.lastfmSessionKey},
                {"artist", track.artist},
                {"track", track.title},
            };
            if (!track.album.empty()) params.emplace_back("album", track.album);
            if (track.durationMs > 0) params.emplace_back("duration", std::to_string(track.durationMs / 1000));
            const auto resp = postFn(url, {{"Content-Type", "application/x-www-form-urlencoded"}},
                                     buildLastfmFormBody(params, cfg.lastfmApiSecret));
            if (resp.status >= 200 && resp.status < 300) ++out.submittedCount;
            else { allOk = false; out.error = "Last.fm now-playing failed"; }
        }
    }

    if (cfg.listenBrainzEnabled && !cfg.listenBrainzToken.empty()) {
        anyAttempted = true;
        const std::string url = "https://api.listenbrainz.org/1/submit-listens";
        if (isAllowedScrobbleUrl(url)) {
            const auto resp = postFn(url,
                                     {{"Authorization", "Token " + cfg.listenBrainzToken},
                                      {"Content-Type", "application/json"}},
                                     buildListenBrainzPayload(track, true));
            if (resp.status >= 200 && resp.status < 300) ++out.submittedCount;
            else { allOk = false; out.error = "ListenBrainz now-playing failed"; }
        }
    }

    out.ok = !anyAttempted || allOk;
    return out;
}

ScrobbleOutcome Scrobbler::scrobble(const ScrobbleTrack& track,
                                    bool privateSessionActive,
                                    const ScrobblePostFn& transport) {
    ScrobbleOutcome out;
    if (privateSessionActive || privsession::active()) {
        out.ok = true;
        out.suppressedByPrivateSession = true;
        return out;
    }
    if (track.title.empty() || track.artist.empty()) {
        out.error = "Track title and artist required";
        return out;
    }
    if (track.durationMs > 0 && track.playedMs > 0 && !isScrobbleEligible(track.durationMs, track.playedMs)) {
        out.ok = true;
        return out;
    }

    const ScrobbleConfig cfg = config();
    const auto postFn = transport ? transport : ScrobblePostFn(defaultPost);
    bool anyEnabled = false;
    bool allOk = true;
    const int64_t ts = track.startedAtUnix > 0 ? track.startedAtUnix : (nowUnixMs() / 1000);

    if (cfg.lastfmEnabled && !cfg.lastfmApiKey.empty() && !cfg.lastfmApiSecret.empty() && !cfg.lastfmSessionKey.empty()) {
        anyEnabled = true;
        const std::string url = "https://ws.audioscrobbler.com/2.0/";
        if (isAllowedScrobbleUrl(url)) {
            std::vector<std::pair<std::string, std::string>> params = {
                {"method", "track.scrobble"},
                {"api_key", cfg.lastfmApiKey},
                {"sk", cfg.lastfmSessionKey},
                {"artist", track.artist},
                {"track", track.title},
                {"timestamp", std::to_string(ts)},
            };
            if (!track.album.empty()) params.emplace_back("album", track.album);
            const auto resp = postFn(url, {{"Content-Type", "application/x-www-form-urlencoded"}},
                                     buildLastfmFormBody(params, cfg.lastfmApiSecret));
            if (resp.status >= 200 && resp.status < 300) ++out.submittedCount;
            else { allOk = false; out.error = "Last.fm scrobble failed"; }
        }
    }

    if (cfg.listenBrainzEnabled && !cfg.listenBrainzToken.empty()) {
        anyEnabled = true;
        const std::string url = "https://api.listenbrainz.org/1/submit-listens";
        if (isAllowedScrobbleUrl(url)) {
            ScrobbleTrack stamped = track;
            stamped.startedAtUnix = ts;
            const auto resp = postFn(url,
                                     {{"Authorization", "Token " + cfg.listenBrainzToken},
                                      {"Content-Type", "application/json"}},
                                     buildListenBrainzPayload(stamped, false));
            if (resp.status >= 200 && resp.status < 300) ++out.submittedCount;
            else { allOk = false; out.error = "ListenBrainz scrobble failed"; }
        }
    }

    if (anyEnabled && !allOk) {
        std::lock_guard<std::mutex> lock(_mutex);
        ensureLoadedLocked();
        bool queued = false;
        if (_queue.size() < kMaxQueued) {
            ScrobbleTrack queuedTrack = track;
            queuedTrack.startedAtUnix = ts;
            _queue.push_back(std::move(queuedTrack));
            saveQueueLocked();
            queued = true;
        }
        out.queuedOffline = queued;
        out.ok = false;
        return out;
    }

    out.ok = true;
    return out;
}

ScrobbleOutcome Scrobbler::flushQueue(bool privateSessionActive, const ScrobblePostFn& transport) {
    ScrobbleOutcome out;
    if (privateSessionActive || privsession::active()) {
        out.ok = true;
        out.suppressedByPrivateSession = true;
        return out;
    }
    const ScrobbleConfig cfg = config();
    const bool anyEnabled =
        (cfg.lastfmEnabled && !cfg.lastfmApiKey.empty() && !cfg.lastfmApiSecret.empty() && !cfg.lastfmSessionKey.empty()) ||
        (cfg.listenBrainzEnabled && !cfg.listenBrainzToken.empty());
    if (!anyEnabled) {
        // Keep offline queue intact when no scrobbling service is configured.
        out.ok = true;
        return out;
    }
    std::vector<ScrobbleTrack> pending;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        ensureLoadedLocked();
        pending.swap(_queue);
    }
    if (pending.empty()) {
        out.ok = true;
        return out;
    }

    bool anyFailed = false;
    std::vector<ScrobbleTrack> requeue;
    for (const auto& t : pending) {
        const auto res = scrobble(t, false, transport);
        if (res.ok) {
            out.submittedCount += res.submittedCount;
        } else {
            anyFailed = true;
            if (!res.queuedOffline) requeue.push_back(t);
        }
    }
    {
        std::lock_guard<std::mutex> lock(_mutex);
        ensureLoadedLocked();
        for (auto& t : requeue) {
            if (_queue.size() >= kMaxQueued) break;
            _queue.push_back(std::move(t));
        }
        saveQueueLocked();
    }
    out.ok = !anyFailed;
    return out;
}

} // namespace ot::core
