#include "core/ScrobbleImport.h"

#include "core/Http.h"
#include "core/JsonSafe.h"
#include "core/Log.h"
#include "core/Util.h"
#include "core/Version.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <unordered_set>

namespace ot::core {
namespace {

std::string dedupeKey(const HistoryEntry& e) {
    return std::to_string(e.startedAtUnix) + "\n" + e.artistName + "\n" + e.trackName;
}

std::unordered_set<std::string> existingKeys(const HistoryStore& store) {
    std::unordered_set<std::string> keys;
    keys.reserve(store.size() + 64);
    for (const auto& e : store.entries()) {
        keys.insert(dedupeKey(e));
    }
    return keys;
}

int64_t parseJsonInt64(const nlohmann::json& v) {
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_string()) {
        const auto& s = v.get_ref<const std::string&>();
        if (!s.empty()) return std::strtoll(s.c_str(), nullptr, 10);
    }
    return 0;
}

std::string buildHttpsEndpoint(std::string_view host, std::string_view pathAndQuery) {
    std::string out;
    out.reserve(8 + host.size() + pathAndQuery.size());
    out.append("https");
    out.push_back(':');
    out.append("//");
    out.append(host);
    out.append(pathAndQuery);
    return out;
}

std::vector<HistoryEntry> parseLastfmApiPageImpl(std::string_view jsonText,
                                                 int* outTotalPages,
                                                 int64_t* outNewestTs,
                                                 std::string* outError) {
    std::vector<HistoryEntry> out;
    if (outTotalPages) *outTotalPages = 0;
    if (outNewestTs) *outNewestTs = 0;
    if (outError) outError->clear();
    try {
        const auto doc = nlohmann::json::parse(jsonText);
        if (!doc.is_object() || !doc.contains("recenttracks")) {
            const std::string err = "Last.fm returned an unexpected JSON payload.";
            Log::warn("ScrobbleImport", err);
            if (outError) *outError = err;
            return out;
        }
        const auto& rt = doc["recenttracks"];
        if (rt.contains("@attr") && rt["@attr"].is_object()) {
            const auto& attr = rt["@attr"];
            if (outTotalPages && attr.contains("totalPages"))
                *outTotalPages = static_cast<int>(parseJsonInt64(attr["totalPages"]));
        }
        if (!rt.contains("track")) return out;
        const auto& tracks = rt["track"];
        auto consume = [&](const nlohmann::json& t) {
            if (!t.is_object()) return;
            if (t.contains("@attr") && t["@attr"].is_object() &&
                jsonStr(t["@attr"], "nowplaying") == "true") {
                return;
            }
            const std::string name = jsonStr(t, "name");
            std::string artist;
            if (t.contains("artist")) {
                if (t["artist"].is_object()) artist = jsonStr(t["artist"], "#text");
                else if (t["artist"].is_string()) artist = t["artist"].get<std::string>();
            }
            std::string album;
            if (t.contains("album") && t["album"].is_object()) {
                album = jsonStr(t["album"], "#text");
            }
            int64_t uts = 0;
            if (t.contains("date") && t["date"].is_object() && t["date"].contains("uts")) {
                uts = parseJsonInt64(t["date"]["uts"]);
            }
            if (name.empty() || artist.empty() || uts <= 0) return;
            HistoryEntry entry;
            entry.trackName = name;
            entry.artistName = artist;
            entry.albumName = album;
            entry.startedAtUnix = uts;
            entry.playedMs = 180000;
            entry.durationMs = 180000;
            entry.source = "lastfm-api";
            if (outNewestTs && uts > *outNewestTs) *outNewestTs = uts;
            out.push_back(std::move(entry));
        };
        if (tracks.is_array()) {
            for (const auto& t : tracks) consume(t);
        } else if (tracks.is_object()) {
            consume(tracks);
        }
    } catch (const std::exception& ex) {
        const std::string err = std::string("Last.fm API returned invalid JSON: ") + ex.what();
        Log::warn("ScrobbleImport", err);
        if (outError) *outError = err;
    } catch (...) {
        const std::string err = "Last.fm API returned invalid JSON.";
        Log::warn("ScrobbleImport", err);
        if (outError) *outError = err;
    }
    return out;
}

std::vector<HistoryEntry> parseListenBrainzApiPageImpl(std::string_view jsonText,
                                                       int64_t* outOldestTs,
                                                       int64_t* outNewestTs,
                                                       std::string* outError) {
    std::vector<HistoryEntry> out;
    if (outOldestTs) *outOldestTs = 0;
    if (outNewestTs) *outNewestTs = 0;
    if (outError) outError->clear();
    try {
        const auto doc = nlohmann::json::parse(jsonText);
        if (!doc.is_object() || !doc.contains("payload") || !doc["payload"].is_object()) {
            const std::string err = "ListenBrainz returned an unexpected JSON payload.";
            Log::warn("ScrobbleImport", err);
            if (outError) *outError = err;
            return out;
        }
        const auto& payload = doc["payload"];
        if (!payload.contains("listens") || !payload["listens"].is_array()) return out;
        for (const auto& item : payload["listens"]) {
            if (!item.is_object()) continue;
            const int64_t ts = item.contains("listened_at") ? parseJsonInt64(item["listened_at"]) : 0;
            if (ts <= 0) continue;
            if (!item.contains("track_metadata") || !item["track_metadata"].is_object()) continue;
            const auto& meta = item["track_metadata"];
            const std::string name = jsonStr(meta, "track_name");
            const std::string artist = jsonStr(meta, "artist_name");
            const std::string album = jsonStr(meta, "release_name");
            if (name.empty() || artist.empty()) continue;
            HistoryEntry entry;
            entry.trackName = name;
            entry.artistName = artist;
            entry.albumName = album;
            entry.startedAtUnix = ts;
            entry.playedMs = 180000;
            entry.durationMs = 180000;
            entry.source = "listenbrainz-api";
            if (outNewestTs && ts > *outNewestTs) *outNewestTs = ts;
            if (outOldestTs && (*outOldestTs == 0 || ts < *outOldestTs)) *outOldestTs = ts;
            out.push_back(std::move(entry));
        }
    } catch (const std::exception& ex) {
        const std::string err = std::string("ListenBrainz API returned invalid JSON: ") + ex.what();
        Log::warn("ScrobbleImport", err);
        if (outError) *outError = err;
    } catch (...) {
        const std::string err = "ListenBrainz API returned invalid JSON.";
        Log::warn("ScrobbleImport", err);
        if (outError) *outError = err;
    }
    return out;
}

} // namespace

std::vector<HistoryEntry> parseLastfmApiPage(std::string_view jsonText,
                                             int* outTotalPages,
                                             int64_t* outNewestTs) {
    return parseLastfmApiPageImpl(jsonText, outTotalPages, outNewestTs, nullptr);
}

std::vector<HistoryEntry> parseListenBrainzApiPage(std::string_view jsonText,
                                                   int64_t* outOldestTs,
                                                   int64_t* outNewestTs) {
    return parseListenBrainzApiPageImpl(jsonText, outOldestTs, outNewestTs, nullptr);
}

ScrobbleApiResult importLastfmApi(std::string_view username,
                                  std::string_view apiKey,
                                  int64_t sinceUnix,
                                  int maxPages,
                                  HistoryStore& store) {
    ScrobbleApiResult res;
    if (username.empty() || apiKey.empty()) {
        res.error = "Last.fm username and API key are required.";
        return res;
    }
    const int pageCap = std::clamp(maxPages, 1, 25);
    auto seen = existingKeys(store);
    int totalPages = 1;
    for (int page = 1; page <= pageCap && page <= totalPages; ++page) {
        std::string query = "/2.0/?method=user.getrecenttracks&format=json&limit=200&user=" +
                            urlEncode(username) + "&api_key=" + urlEncode(apiKey) +
                            "&page=" + std::to_string(page);
        if (sinceUnix > 0) query += "&from=" + std::to_string(sinceUnix);
        const std::string endpoint = buildHttpsEndpoint("ws.audioscrobbler.com", query);
        const auto resp = HttpClient::get().get(endpoint, {{"User-Agent", "OmniTune/" OT_APP_VERSION}});
        if (!resp.ok()) {
            res.error = "Last.fm API error (HTTP " + std::to_string(resp.status) + ").";
            break;
        }
        int reportedPages = 0;
        int64_t newestTs = 0;
        std::string parseError;
        auto rows = parseLastfmApiPageImpl(resp.body, &reportedPages, &newestTs, &parseError);
        if (!parseError.empty()) {
            res.error = std::move(parseError);
            break;
        }
        if (reportedPages > 0) totalPages = reportedPages;
        if (newestTs > res.newestTimestamp) res.newestTimestamp = newestTs;
        ++res.pagesFetched;
        if (rows.empty()) break;
        for (auto& entry : rows) {
            const std::string key = dedupeKey(entry);
            if (seen.insert(key).second) {
                store.append(std::move(entry));
                ++res.imported;
            }
        }
        if (page < pageCap && page < totalPages) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }
    return res;
}

ScrobbleApiResult importListenBrainzApi(std::string_view username,
                                        std::string_view token,
                                        int64_t sinceUnix,
                                        int maxPages,
                                        HistoryStore& store) {
    ScrobbleApiResult res;
    if (username.empty()) {
        res.error = "ListenBrainz username is required.";
        return res;
    }
    const int pageCap = std::clamp(maxPages, 1, 25);
    auto seen = existingKeys(store);
    std::vector<std::pair<std::string, std::string>> headers{{"User-Agent", "OmniTune/" OT_APP_VERSION}};
    if (!token.empty()) headers.emplace_back("Authorization", "Token " + std::string(token));
    int64_t maxTs = 0;
    for (int page = 0; page < pageCap; ++page) {
        std::string query = "/1/user/" + urlEncode(username) + "/listens?count=100";
        if (sinceUnix > 0) query += "&min_ts=" + std::to_string(sinceUnix);
        if (maxTs > 0) query += "&max_ts=" + std::to_string(maxTs);
        const std::string endpoint = buildHttpsEndpoint("api.listenbrainz.org", query);
        const auto resp = HttpClient::get().get(endpoint, headers);
        if (!resp.ok()) {
            res.error = "ListenBrainz API error (HTTP " + std::to_string(resp.status) + ").";
            break;
        }
        int64_t oldestTs = 0;
        int64_t newestTs = 0;
        std::string parseError;
        auto rows = parseListenBrainzApiPageImpl(resp.body, &oldestTs, &newestTs, &parseError);
        if (!parseError.empty()) {
            res.error = std::move(parseError);
            break;
        }
        if (newestTs > res.newestTimestamp) res.newestTimestamp = newestTs;
        ++res.pagesFetched;
        if (rows.empty()) break;
        for (auto& entry : rows) {
            const std::string key = dedupeKey(entry);
            if (seen.insert(key).second) {
                store.append(std::move(entry));
                ++res.imported;
            }
        }
        if (oldestTs <= 0 || (sinceUnix > 0 && oldestTs <= sinceUnix)) break;
        maxTs = oldestTs;
        if (page + 1 < pageCap) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }
    return res;
}

} // namespace ot::core
