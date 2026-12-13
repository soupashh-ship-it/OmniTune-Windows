#include "core/ContentFilter.h"

#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Log.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace ot::core {

namespace {

using json = nlohmann::json;

bool isBase62(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}

bool startsWithNoCase(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(prefix[i])))
            return false;
    }
    return true;
}

size_t findNoCase(std::string_view s, std::string_view needle) {
    if (needle.empty() || s.size() < needle.size()) return std::string_view::npos;
    for (size_t i = 0; i + needle.size() <= s.size(); ++i) {
        if (startsWithNoCase(s.substr(i), needle)) return i;
    }
    return std::string_view::npos;
}

std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::string stripUtf8Bom(std::string_view s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return std::string(s);
}

size_t utf8CodepointCount(std::string_view utf8) {
    size_t count = 0;
    for (unsigned char ch : utf8) {
        if ((ch & 0xC0u) != 0x80u) ++count;
    }
    return count;
}

std::vector<std::string> splitCsvLine(std::string_view line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    bool wasQuoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char ch = line[i];
        if (quoted) {
            if (ch == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    cur.push_back('"');
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                cur.push_back(ch);
            }
        } else if (ch == '"' && trimAscii(cur).empty()) {
            quoted = true;
            wasQuoted = true;
            cur.clear();
        } else if (ch == ',') {
            out.push_back(wasQuoted ? std::move(cur) : std::string(trimAscii(cur)));
            cur.clear();
            wasQuoted = false;
        } else {
            cur.push_back(ch);
        }
    }
    out.push_back(wasQuoted ? std::move(cur) : std::string(trimAscii(cur)));
    return out;
}

std::string joinCommaFields(const std::vector<std::string>& parts, size_t beginIndex, size_t endIndex) {
    std::string joined;
    for (size_t i = beginIndex; i < endIndex; ++i) {
        if (i > beginIndex) joined += ", ";
        joined += parts[i];
    }
    return std::string(trimAscii(joined));
}

SpotifyId toSpotifyIdArray(std::string_view id) {
    SpotifyId arr{};
    for (size_t i = 0; i < 22; ++i) arr[i] = id[i];
    return arr;
}

std::string stringField(const json& obj, std::initializer_list<const char*> keys) {
    if (!obj.is_object()) return {};
    for (const char* key : keys) {
        const auto it = obj.find(key);
        if (it != obj.end() && it->is_string()) return it->get<std::string>();
    }
    return {};
}

std::string extractJsonObjectId(const json& item) {
    std::string id = stringField(item, {"id", "spotify_id", "artistId", "artist_id", "uri", "url"});
    if (!id.empty()) return id;
    const auto sp = item.find("spotify");
    if (sp == item.end()) return {};
    if (sp->is_string()) return sp->get<std::string>();
    if (sp->is_object()) return stringField(*sp, {"artistId", "artistUri", "id", "uri", "url"});
    return {};
}

} // namespace

const std::vector<AiListSource>& aiListSources() {
    static const std::vector<AiListSource> sources = {
        {"CennoxX/spotify-ai-blocker",
         "https://raw.githubusercontent.com/CennoxX/spotify-ai-blocker/main/SpotifyAiArtists.csv", "MIT"},
        {"loved.music",
         "https://raw.githubusercontent.com/gounetmusic/loved-music-ai-artists/main/ai-artists.csv", "CC BY 4.0"},
    };
    return sources;
}

bool AiList::hasId(std::string_view id) const {
    if (id.size() != 22) return false;
    const SpotifyId needle = toSpotifyIdArray(id);
    return std::binary_search(ids.begin(), ids.end(), needle);
}

bool AiList::hasWeakName(std::string_view folded) const {
    return std::binary_search(weakNames.begin(), weakNames.end(), folded);
}

bool AiList::hasNameOnly(std::string_view folded) const {
    return std::binary_search(nameOnly.begin(), nameOnly.end(), folded);
}

std::string spotifyArtistId(std::string_view raw) {
    std::string_view s = trimAscii(raw);
    if (s.empty()) return {};

    constexpr std::string_view kUriPrefix = "spotify:artist:";
    if (startsWithNoCase(s, kUriPrefix)) {
        s.remove_prefix(kUriPrefix.size());
    } else if (const size_t pathPos = findNoCase(s, "/artist/"); pathPos != std::string_view::npos) {
        s.remove_prefix(pathPos + std::string_view("/artist/").size());
    }

    const size_t sep = s.find_first_of("?#/ \t\r\n");
    if (sep != std::string_view::npos) s = s.substr(0, sep);
    if (s.size() != 22) return {};
    for (char ch : s) {
        if (!isBase62(ch)) return {};
    }
    return std::string(s);
}

std::string foldArtistName(std::string_view name) { return foldForSearch(name); }

AiList parseAiList(std::string_view text, size_t* skippedOut) {
    AiList list;
    size_t skipped = 0;

    const std::string clean = stripUtf8Bom(text);
    const std::string_view body = trimAscii(clean);
    if (body.empty()) {
        if (skippedOut) *skippedOut = 0;
        return list;
    }

    std::unordered_set<std::string> idSet;
    std::unordered_map<std::string, std::string> weakCandidateByName;   // folded -> unique ID, or "" once ambiguous
    std::unordered_set<std::string> nameOnlySet;

    const auto addEntry = [&](std::string_view rawId, std::string_view rawName) {
        const std::string id = spotifyArtistId(rawId);
        const std::string foldedName = foldArtistName(rawName);
        if (!id.empty()) {
            const bool inserted = idSet.insert(id).second;
            if (!foldedName.empty() && utf8CodepointCount(foldedName) >= 3) {
                auto [it, firstName] = weakCandidateByName.emplace(foldedName, id);
                if (!firstName && it->second != id) it->second.clear();
            }
            if (!inserted) return;
        } else if (!foldedName.empty()) {
            nameOnlySet.insert(foldedName);
        } else {
            ++skipped;
        }
    };

    bool parsedJson = false;
    if (body.front() == '{' || body.front() == '[') {
        const json doc = json::parse(body, nullptr, false);
        if (!doc.is_discarded()) {
            const json* root = &doc;
            if (root->is_object()) {
                const auto artIt = root->find("artists");
                if (artIt != root->end()) root = &(*artIt);
                else root = nullptr;
            }
            if (root && root->is_object()) {
                parsedJson = true;
                for (auto it = root->begin(); it != root->end(); ++it) {
                    if (!it.value().is_boolean() || it.value().get<bool>()) addEntry(it.key(), {});
                }
            } else if (root && root->is_array()) {
                parsedJson = true;
                for (const json& item : *root) {
                    if (item.is_string()) {
                        addEntry(item.get<std::string>(), {});
                    } else if (item.is_object()) {
                        addEntry(extractJsonObjectId(item), stringField(item, {"name", "artist", "artist_name"}));
                    } else {
                        ++skipped;
                    }
                }
            }
        }
    }

    if (!parsedJson) {
        bool firstLine = true;
        bool hasCsvHeader = false;
        size_t headerColumnCount = 0;
        size_t idCol = std::string::npos;
        size_t nameCol = std::string::npos;

        size_t lineStart = 0;
        while (lineStart < clean.size()) {
            size_t lineEnd = clean.find('\n', lineStart);
            if (lineEnd == std::string::npos) lineEnd = clean.size();
            std::string_view rawLine(clean.data() + lineStart, lineEnd - lineStart);
            lineStart = lineEnd + 1;

            const std::string_view line = trimAscii(rawLine);
            if (line.empty() || line.front() == '#' || line.front() == '!') continue;

            if (firstLine) {
                firstLine = false;
                if (line.find(',') != std::string_view::npos) {
                    const auto cols = splitCsvLine(line);
                    for (size_t i = 0; i < cols.size(); ++i) {
                        const std::string col = foldArtistName(cols[i]);
                        if (col == "id" || col == "spotify_id" || col == "artist_id" || col == "artistid" ||
                            col == "spotify" || col == "uri" || col == "spotify_uri" || col == "url") {
                            if (idCol == std::string::npos) idCol = i;
                        } else if (col == "artist" || col == "name" || col == "artist_name") {
                            if (nameCol == std::string::npos) nameCol = i;
                        }
                    }
                    if (idCol != std::string::npos || nameCol != std::string::npos) {
                        hasCsvHeader = true;
                        headerColumnCount = cols.size();
                        continue;
                    }
                }
            }

            if (hasCsvHeader) {
                const auto parts = splitCsvLine(line);
                if (parts.empty()) {
                    ++skipped;
                    continue;
                }
                std::string rawId;
                std::string rawName;
                if (idCol != std::string::npos && idCol < parts.size()) {
                    rawId = parts[idCol];
                }
                if (nameCol != std::string::npos && nameCol < parts.size()) {
                    rawName = parts[nameCol];
                }
                // Recover unquoted artist names containing commas when header places ID at the end (e.g. "artist,id").
                if (spotifyArtistId(rawId).empty() && headerColumnCount >= 2 && parts.size() > headerColumnCount &&
                    idCol == headerColumnCount - 1 && !spotifyArtistId(parts.back()).empty()) {
                    rawId = parts.back();
                    if (nameCol == 0) rawName = joinCommaFields(parts, 0, parts.size() - 1);
                }
                addEntry(rawId, rawName);
            } else if (line.find(',') != std::string_view::npos) {
                const auto parts = splitCsvLine(line);
                if (parts.size() >= 2 && !spotifyArtistId(parts.back()).empty()) {
                    addEntry(parts.back(), joinCommaFields(parts, 0, parts.size() - 1));
                } else if (!parts.empty() && !spotifyArtistId(parts.front()).empty()) {
                    addEntry(parts.front(), parts.size() >= 2 ? parts[1] : std::string{});
                } else if (parts.size() == 1 && !spotifyArtistId(parts.front()).empty()) {
                    addEntry(parts.front(), {});
                } else {
                    ++skipped;
                }
            } else {
                const std::string bareId = spotifyArtistId(line);
                if (!bareId.empty()) addEntry(bareId, {});
                else ++skipped;
            }
        }
    }

    list.ids.reserve(idSet.size());
    for (const std::string& id : idSet) list.ids.push_back(toSpotifyIdArray(id));
    std::sort(list.ids.begin(), list.ids.end());

    list.weakNames.reserve(weakCandidateByName.size());
    for (const auto& [name, ownerId] : weakCandidateByName) {
        if (!ownerId.empty()) list.weakNames.push_back(name);
    }
    std::sort(list.weakNames.begin(), list.weakNames.end());

    list.nameOnly.assign(nameOnlySet.begin(), nameOnlySet.end());
    std::sort(list.nameOnly.begin(), list.nameOnly.end());

    list.entries = list.ids.size() + list.nameOnly.size();
    if (skippedOut) *skippedOut = skipped;
    return list;
}

bool aiRefreshDue(const AiListMeta& meta, int64_t nowSec) {
    if (meta.checkedAt > 0 && nowSec - meta.checkedAt < kAiRetryAfterSec) return false;
    if (meta.fetchedAt <= 0 || meta.entries == 0) return true;
    return nowSec - meta.fetchedAt >= kAiRefreshEverySec;
}

bool acceptableAiList(const AiList& fresh, size_t entriesInUse) {
    if (fresh.entries < kMinAiListEntries) return false;
    if (entriesInUse > 0 && fresh.entries * 4 < entriesInUse) return false;
    return true;
}

bool saveAiListText(const fs::path& listFile, std::string_view text) {
    if (listFile.empty()) return false;
    return writeFileUtf8(listFile, text, false);
}

std::optional<std::string> loadAiListText(const fs::path& listFile) {
    if (listFile.empty()) return std::nullopt;
    return readFileUtf8(listFile);
}

bool saveAiListMeta(const fs::path& metaFile, const AiListMeta& meta) {
    if (metaFile.empty()) return false;
    const json doc = {
        {"version", 1},
        {"fetchedAt", meta.fetchedAt},
        {"checkedAt", meta.checkedAt},
        {"source", meta.source},
        {"etag", meta.etag},
        {"entries", meta.entries},
        {"error", meta.error},
    };
    return writeFileUtf8(metaFile, doc.dump(2), true);
}

AiListMeta loadAiListMeta(const fs::path& metaFile) {
    AiListMeta meta;
    if (metaFile.empty()) return meta;
    const auto raw = readFileUtf8(metaFile);
    if (!raw) return meta;
    const json doc = json::parse(*raw, nullptr, false);
    if (!doc.is_object()) return meta;

    const auto num = [&doc](const char* a, const char* b) -> int64_t {
        for (const char* k : {a, b}) {
            const auto it = doc.find(k);
            if (it != doc.end() && it->is_number()) return it->get<int64_t>();
        }
        return 0;
    };
    const auto str = [&doc](const char* a, const char* b) -> std::string {
        for (const char* k : {a, b}) {
            const auto it = doc.find(k);
            if (it != doc.end() && it->is_string()) return it->get<std::string>();
        }
        return {};
    };

    meta.fetchedAt = num("fetchedAt", "FetchedAt");
    meta.checkedAt = num("checkedAt", "CheckedAt");
    const int64_t count = num("entries", "Entries");
    meta.entries = count > 0 ? static_cast<size_t>(count) : 0;
    meta.source = str("source", "Source");
    meta.etag = str("etag", "Etag");
    meta.error = str("error", "Error");
    return meta;
}

AiFetchResult fetchAiList(const AiListMeta& current, size_t entriesInUse, int64_t nowSec,
                          const AiListGetter& getter) {
    AiListGetter get = getter;
    if (!get) {
        get = [](const std::string& url, const std::string& ifNoneMatch) {
            AiHttpAnswer answer;
            std::vector<std::pair<std::string, std::string>> headers = {{"Accept", "text/csv, text/plain, */*"}};
            if (!ifNoneMatch.empty()) headers.emplace_back("If-None-Match", ifNoneMatch);
            const HttpResponse r = HttpClient::get().get(url, headers);
            answer.status = r.status;
            answer.etag = r.etag;
            answer.error = r.error;
            if (r.ok()) answer.body = r.body;
            return answer;
        };
    }

    AiFetchResult result;
    result.meta = current;
    result.meta.checkedAt = nowSec;
    std::string lastError;

    for (const auto& src : aiListSources()) {
        const bool inUse = entriesInUse > 0 && current.source == src.name;
        const AiHttpAnswer answer = get(src.url, inUse ? current.etag : std::string{});
        if (answer.status == 304 && inUse) {
            result.kind = AiFetchResult::Kind::Unchanged;
            result.meta.fetchedAt = nowSec;
            result.meta.error.clear();
            Log::info("Filter", std::string("AI artist blocklist unchanged (") + src.name + ")");
            return result;
        }
        if (answer.status >= 200 && answer.status < 300) {
            size_t skipped = 0;
            auto parsed = std::make_shared<AiList>(parseAiList(answer.body, &skipped));
            if (acceptableAiList(*parsed, entriesInUse)) {
                result.kind = AiFetchResult::Kind::Updated;
                result.meta.fetchedAt = nowSec;
                result.meta.source = src.name;
                result.meta.etag = answer.etag;
                result.meta.entries = parsed->entries;
                result.meta.error.clear();
                result.text = answer.body;
                result.list = std::move(parsed);
                Log::info("Filter", std::string("Loaded AI artist blocklist from ") + src.name + ": " +
                                        std::to_string(result.meta.entries) + " entries (" + std::to_string(skipped) +
                                        " skipped)");
                return result;
            }
            lastError = std::string(src.name) + ": list too small (" + std::to_string(parsed->entries) + " entries)";
        } else if (answer.status > 0) {
            lastError = std::string(src.name) + ": HTTP " + std::to_string(answer.status);
        } else {
            lastError = std::string(src.name) + ": " +
                        (answer.error.empty() ? std::string("network failure") : answer.error);
        }
        Log::warn("Filter", "AI artist blocklist source failed: " + lastError);
    }

    result.kind = AiFetchResult::Kind::Failed;
    result.meta.error = lastError.empty() ? std::string("no source configured") : lastError;
    return result;
}

AiMode aiModeFrom(std::string_view setting) {
    if (setting == "mark") return AiMode::Mark;
    if (setting == "hide") return AiMode::Hide;
    return AiMode::Off;
}

const char* aiModeName(AiMode mode) {
    switch (mode) {
        case AiMode::Mark: return "mark";
        case AiMode::Hide: return "hide";
        default: return "off";
    }
}

ContentFilterStore::ContentFilterStore(fs::path listFile, fs::path metaFile, fs::path correctionsFile)
    : _listFile(std::move(listFile)),
      _metaFile(std::move(metaFile)),
      _correctionsFile(std::move(correctionsFile)) {}

ContentFilterStore& ContentFilterStore::current() {
    static ContentFilterStore instance;
    static std::once_flag initFlag;
    std::call_once(initFlag, [] {
        const AppPaths& paths = AppPaths::get();
        instance._listFile = paths.aiArtistsCache;
        instance._metaFile = paths.aiArtistsMeta;
        instance._correctionsFile = paths.contentFilters;
    });
    return instance;
}

void ContentFilterStore::load() {
    std::lock_guard lock(_mutex);
    _loaded = true;
    _damaged = false;
    _corrections.clear();
    _list.reset();
    _meta = loadAiListMeta(_metaFile);

    if (const auto text = loadAiListText(_listFile)) {
        auto parsed = std::make_shared<AiList>(parseAiList(*text));
        if (parsed->entries > 0) {
            _meta.entries = parsed->entries;
            _list = std::move(parsed);
        }
    }

    if (!_correctionsFile.empty()) {
        if (const auto raw = readFileUtf8(_correctionsFile)) {
            const json doc = json::parse(*raw, nullptr, false);
            if (!doc.is_object()) {
                _damaged = true;
                backupCorrupt(_correctionsFile);
            } else {
                const json* arr = nullptr;
                if (const auto it = doc.find("artists"); it != doc.end() && it->is_array()) arr = &(*it);
                else if (const auto itUpper = doc.find("Artists"); itUpper != doc.end() && itUpper->is_array())
                    arr = &(*itUpper);
                if (arr) {
                    for (const json& item : *arr) {
                        if (!item.is_object()) continue;
                        AiArtistCorrection c;
                        c.id = stringField(item, {"id", "Id"});
                        c.name = stringField(item, {"name", "Name"});
                        for (const char* k : {"isAi", "IsAi", "ai"}) {
                            const auto boolIt = item.find(k);
                            if (boolIt != item.end() && boolIt->is_boolean()) {
                                c.isAi = boolIt->get<bool>();
                                break;
                            }
                        }
                        for (const char* k : {"addedAt", "AddedAt", "at"}) {
                            const auto timeIt = item.find(k);
                            if (timeIt != item.end() && timeIt->is_number()) {
                                c.addedAt = timeIt->get<int64_t>();
                                break;
                            }
                        }
                        if (!c.id.empty() || !c.name.empty()) _corrections.push_back(std::move(c));
                    }
                }
            }
        }
    }
}

bool ContentFilterStore::damaged() const {
    std::lock_guard lock(_mutex);
    return _damaged;
}

AiListMeta ContentFilterStore::meta() const {
    std::lock_guard lock(_mutex);
    return _meta;
}

size_t ContentFilterStore::listEntryCount() const {
    std::lock_guard lock(_mutex);
    if (_list) return _list->entries;
    return _meta.entries;
}

std::shared_ptr<const AiList> ContentFilterStore::list() const {
    std::lock_guard lock(_mutex);
    return _list;
}

bool ContentFilterStore::correctionMatches(const AiArtistCorrection& correction, const ArtistRef& artist) {
    if (!artist.id.empty() && !correction.id.empty() && artist.id == correction.id) return true;
    const std::string cName = foldArtistName(correction.name);
    const std::string aName = foldArtistName(artist.name);
    if (cName.empty() || aName.empty()) return false;
    return cName == aName;
}

AiVerdict ContentFilterStore::listVerdictLocked(const ArtistRef& artist) const {
    if (!_list || _list->entries == 0) return AiVerdict::No;
    const std::string spotifyId = spotifyArtistId(artist.id);
    const bool isSpotify = startsWithNoCase(artist.id, "spotify:artist:");
    if (!spotifyId.empty() && _list->hasId(spotifyId)) return AiVerdict::Listed;
    if (artist.name.empty() || (_list->nameOnly.empty() && (isSpotify || _list->weakNames.empty())))
        return AiVerdict::No;
    const std::string folded = foldArtistName(artist.name);
    if (folded.empty()) return AiVerdict::No;
    if (_list->hasNameOnly(folded)) return AiVerdict::Listed;
    if (!isSpotify && _list->hasWeakName(folded)) return AiVerdict::Name;
    return AiVerdict::No;
}

AiVerdict ContentFilterStore::listVerdict(const ArtistRef& artist) const {
    std::lock_guard lock(_mutex);
    return listVerdictLocked(artist);
}

AiVerdict ContentFilterStore::verdictLocked(const ArtistRef& artist) const {
    if (artist.id.empty() && artist.name.empty()) return AiVerdict::No;

    const AiArtistCorrection* hit = nullptr;
    for (const auto& c : _corrections) {
        if (!artist.id.empty() && c.id == artist.id) {
            hit = &c;
            break;
        }
    }
    if (!hit) {
        for (const auto& c : _corrections) {
            if (correctionMatches(c, artist)) {
                hit = &c;
                break;
            }
        }
    }
    if (hit) return hit->isAi ? AiVerdict::MarkedAi : AiVerdict::MarkedNotAi;
    return listVerdictLocked(artist);
}

AiVerdict ContentFilterStore::verdict(const ArtistRef& artist) const {
    std::lock_guard lock(_mutex);
    return verdictLocked(artist);
}

bool ContentFilterStore::isCertainAi(const ArtistRef& artist) const { return isCertainAiVerdict(verdict(artist)); }

std::vector<AiArtistCorrection> ContentFilterStore::corrections() const {
    std::lock_guard lock(_mutex);
    return _corrections;
}

bool ContentFilterStore::saveCorrectionsLocked() const {
    if (_correctionsFile.empty()) return false;
    json arr = json::array();
    for (const auto& c : _corrections) {
        arr.push_back({
            {"id", c.id},
            {"name", c.name},
            {"isAi", c.isAi},
            {"addedAt", c.addedAt},
        });
    }
    const json doc = {{"artists", std::move(arr)}};
    return writeFileUtf8(_correctionsFile, doc.dump(2), true);
}

bool ContentFilterStore::setCorrection(const ArtistRef& artist, std::optional<bool> isAi, int64_t nowSec) {
    if (artist.id.empty() && artist.name.empty()) return false;
    std::lock_guard lock(_mutex);
    const size_t before = _corrections.size();
    std::erase_if(_corrections, [&](const AiArtistCorrection& c) { return correctionMatches(c, artist); });
    if (isAi.has_value()) {
        const int64_t ts = nowSec > 0 ? nowSec : nowUnixSeconds();
        _corrections.insert(_corrections.begin(), AiArtistCorrection{artist.id, artist.name, *isAi, ts});
    } else if (_corrections.size() == before) {
        return true;
    }
    _damaged = false;
    return saveCorrectionsLocked();
}

bool ContentFilterStore::clearCorrections() {
    std::lock_guard lock(_mutex);
    _corrections.clear();
    _damaged = false;
    return saveCorrectionsLocked();
}

void ContentFilterStore::setPolicy(ContentFilterPolicy policy) {
    std::lock_guard lock(_mutex);
    _policy = policy;
}

ContentFilterPolicy ContentFilterStore::policy() const {
    std::lock_guard lock(_mutex);
    return _policy;
}

bool ContentFilterStore::shouldMarkArtist(const ArtistRef& artist) const {
    std::lock_guard lock(_mutex);
    if (_policy.aiMode == AiMode::Off) return false;
    return isCertainAiVerdict(verdictLocked(artist));
}

bool ContentFilterStore::shouldHideArtist(const ArtistRef& artist) const {
    if (policy().aiMode != AiMode::Hide) return false;
    return isCertainAi(artist);
}

AiFetchResult ContentFilterStore::refresh(bool force, int64_t nowSec, const AiListGetter& getter) {
    AiListMeta snapshotMeta;
    size_t entriesInUse = 0;
    {
        std::lock_guard lock(_mutex);
        snapshotMeta = _meta;
        entriesInUse = _list ? _list->entries : 0;
    }

    if (!force && !aiRefreshDue(snapshotMeta, nowSec)) {
        AiFetchResult unchanged;
        unchanged.kind = AiFetchResult::Kind::Unchanged;
        unchanged.meta = snapshotMeta;
        return unchanged;
    }

    AiFetchResult result = fetchAiList(snapshotMeta, entriesInUse, nowSec, getter);
    if (result.kind == AiFetchResult::Kind::Updated) {
        saveAiListText(_listFile, result.text);
        saveAiListMeta(_metaFile, result.meta);
        std::lock_guard lock(_mutex);
        _meta = result.meta;
        _list = result.list;
    } else {
        saveAiListMeta(_metaFile, result.meta);
        std::lock_guard lock(_mutex);
        _meta = result.meta;
    }
    return result;
}

} // namespace ot::core
