#include "core/HistoryPaging.h"

#include "core/TasteModel.h"
#include "core/Util.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>

namespace ot::core {

using nlohmann::json;

namespace {

bool atomicWriteFile(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) return false;
    }
    return ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool isSafeUsername(std::string_view u) {
    if (u.empty() || u.size() > 80) return false;
    for (char ch : u) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.') continue;
        return false;
    }
    return true;
}

std::string dedupKey(int64_t ts, std::string_view title, std::string_view artist) {
    return std::to_string(ts) + "|" + TasteModel::trackKey(title, artist);
}

// SAX-style minimal bounded streaming consumer (never keeps full DOM for giant multi-year payloads).
struct ListenSax final : nlohmann::json_sax<json> {
    HistoryStore& store;
    std::unordered_set<std::string>& seen;
    std::string source;
    StreamImportResult res;

    int depth = 0;
    bool inListensArr = false;
    int arrDepth = -1;
    bool inListenObj = false;
    int objDepth = -1;
    std::string currentKey;
    std::string trackName, artistName, albumName;
    int64_t listenedAt = 0;

    ListenSax(HistoryStore& s, std::unordered_set<std::string>& k, std::string_view src)
        : store(s), seen(k), source(src) {}

    void resetEntry() {
        trackName.clear(); artistName.clear(); albumName.clear(); listenedAt = 0;
    }
    void commitEntry() {
        if (trackName.empty() || listenedAt <= 0) return;
        if (res.oldestTs == 0 || listenedAt < res.oldestTs) res.oldestTs = listenedAt;
        const std::string dk = dedupKey(listenedAt, trackName, artistName);
        if (!seen.insert(dk).second) { ++res.duplicates; return; }
        HistoryEntry e;
        e.trackName = trackName;
        e.artistName = artistName;
        e.albumName = albumName;
        e.startedAtUnix = listenedAt;
        e.source = source;
        store.append(std::move(e));
        ++res.added;
    }

    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(number_integer_t val) override {
        if (inListenObj && currentKey == "listened_at") listenedAt = val;
        return true;
    }
    bool number_unsigned(number_unsigned_t val) override {
        if (inListenObj && currentKey == "listened_at") listenedAt = static_cast<int64_t>(val);
        return true;
    }
    bool number_float(number_float_t, const string_t&) override { return true; }
    bool string(string_t& val) override {
        if (inListenObj) {
            if (currentKey == "track_name" || (currentKey == "name" && trackName.empty())) trackName = val;
            else if (currentKey == "artist_name" || (currentKey == "#text" && artistName.empty())) artistName = val;
            else if (currentKey == "release_name" || currentKey == "album") albumName = val;
            else if (currentKey == "uts" && listenedAt == 0) listenedAt = std::atoll(val.c_str());
        }
        return true;
    }
    bool binary(binary_t&) override { return true; }
    bool key(string_t& val) override {
        currentKey = val;
        if (!inListensArr && (val == "listens" || val == "track")) {
            inListensArr = true;
            arrDepth = depth;
        }
        return true;
    }
    bool start_object(std::size_t) override {
        ++depth;
        if (inListensArr && !inListenObj && depth == arrDepth + 2) {
            inListenObj = true;
            objDepth = depth;
            resetEntry();
        }
        return true;
    }
    bool end_object() override {
        if (inListenObj && depth == objDepth) {
            commitEntry();
            inListenObj = false;
            objDepth = -1;
        }
        --depth;
        return true;
    }
    bool start_array(std::size_t) override {
        ++depth;
        if (inListensArr && arrDepth == depth - 1) return true;
        return true;
    }
    bool end_array() override {
        if (inListensArr && depth == arrDepth + 1) {
            inListensArr = false;
            arrDepth = -1;
        }
        --depth;
        return true;
    }
    bool parse_error(std::size_t, const std::string&, const json::exception&) override { return false; }
};

} // namespace

bool HistoryImportCheckpoint::load(const std::filesystem::path& file) {
    const auto text = readFileUtf8(file);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    source = doc.value("source", std::string());
    username = doc.value("username", std::string());
    nextPage = (std::max)(1, doc.value("nextPage", 1));
    maxTs = doc.value("maxTs", int64_t{0});
    importedCount = doc.value("importedCount", uint64_t{0});
    skippedDuplicates = doc.value("skippedDuplicates", uint64_t{0});
    complete = doc.value("complete", false);
    return true;
}

bool HistoryImportCheckpoint::save(const std::filesystem::path& file) const {
    json doc{
        {"source", source},
        {"username", username},
        {"nextPage", nextPage},
        {"maxTs", maxTs},
        {"importedCount", importedCount},
        {"skippedDuplicates", skippedDuplicates},
        {"complete", complete}
    };
    return atomicWriteFile(file, doc.dump(2));
}

StreamImportResult importListenBrainzPageStreaming(std::string_view jsonText,
                                                   HistoryStore& store,
                                                   std::unordered_set<std::string>& seenKeys,
                                                   std::string_view source) {
    ListenSax sax(store, seenKeys, source);
    if (jsonText.size() > (16u << 20)) return sax.res; // safety cap 16 MB per page
    json::sax_parse(jsonText.begin(), jsonText.end(), &sax);
    return sax.res;
}

StreamImportResult importLastfmPageStreaming(std::string_view jsonText,
                                             HistoryStore& store,
                                             std::unordered_set<std::string>& seenKeys,
                                             std::string_view source) {
    StreamImportResult res;
    if (jsonText.size() > (16u << 20)) return res;
    // Reuse bounded SAX parser directly on Last.fm "recenttracks.track" arrays.
    ListenSax sax(store, seenKeys, source);
    json::sax_parse(jsonText.begin(), jsonText.end(), &sax);
    return sax.res;
}

int computeBackoffMs(int attempt, int retryAfterSec) {
    if (retryAfterSec > 0) return (std::min)(retryAfterSec * 1000, 30'000);
    const int clamped = std::clamp(attempt, 0, 5);
    return (std::min)(1000 << clamped, 30'000);
}

std::string buildLastfmRecentTracksUrl(std::string_view username, std::string_view apiKey, int page, int limit) {
    if (!isSafeUsername(username) || apiKey.empty()) return {};
    const int p = (std::max)(1, page);
    const int l = std::clamp(limit, 1, 200);
    return "https://ws.audioscrobbler.com/2.0/?method=user.getrecenttracks&user=" + std::string(username) +
           "&api_key=" + std::string(apiKey) + "&format=json&limit=" + std::to_string(l) +
           "&page=" + std::to_string(p);
}

std::string buildListenBrainzListensUrl(std::string_view username, int64_t maxTs, int count) {
    if (!isSafeUsername(username)) return {};
    const int c = std::clamp(count, 1, 1000);
    std::string url = "https://api.listenbrainz.org/1/user/" + std::string(username) +
                      "/listens?count=" + std::to_string(c);
    if (maxTs > 0) url += "&max_ts=" + std::to_string(maxTs);
    return url;
}

} // namespace ot::core
