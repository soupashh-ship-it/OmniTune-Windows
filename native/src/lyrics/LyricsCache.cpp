#include "lyrics/LyricsCache.h"

#include "core/JsonSafe.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <system_error>

namespace ot::lyrics {

using nlohmann::json;

namespace {

constexpr int kMinOffsetMs = -30'000;
constexpr int kMaxOffsetMs = 30'000;
constexpr std::size_t kMaxOffsetEntries = 10'000;
constexpr std::size_t kMaxCacheFileBytes = 2u * 1024 * 1024;
constexpr std::size_t kMaxOffsetFileBytes = 4u * 1024 * 1024;
constexpr std::size_t kMaxLyricsLines = 5'000;
constexpr std::size_t kMaxWordsPerLine = 500;
constexpr std::size_t kMaxDiskFiles = 1024;
constexpr uint64_t kMaxLyricsDiskBytes = 16ull * 1024 * 1024;
constexpr uint64_t kMaxRomDiskBytes = 8ull * 1024 * 1024;

void pruneJsonDiskCache(const std::filesystem::path& dir, std::size_t maxFiles, uint64_t maxBytes) {
    if (dir.empty()) return;
    static std::mutex pruneMu;
    static std::unordered_map<std::wstring, std::chrono::steady_clock::time_point> lastPrune;
    static std::unordered_map<std::wstring, uint32_t> writeCounts;
    std::unique_lock lock(pruneMu, std::try_to_lock);
    if (!lock.owns_lock()) return;
    const std::wstring key = dir.wstring();
    const uint32_t wc = ++writeCounts[key];
    const auto now = std::chrono::steady_clock::now();
    if (auto it = lastPrune.find(key);
        it != lastPrune.end() && (now - it->second) < std::chrono::seconds(30) && wc < 32) {
        return;
    }
    writeCounts[key] = 0;
    lastPrune[key] = now;

    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec) return;
    struct Item {
        std::filesystem::path path;
        uint64_t size = 0;
        std::filesystem::file_time_type mtime{};
    };
    std::vector<Item> items;
    uint64_t total = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        std::error_code itemEc;
        if (!entry.is_regular_file(itemEc) || itemEc) continue;
        if (entry.path().extension() != L".json") continue;
        const uint64_t sz = entry.file_size(itemEc);
        if (itemEc) continue;
        const auto mtime = entry.last_write_time(itemEc);
        if (itemEc) continue;
        total += sz;
        items.push_back({entry.path(), sz, mtime});
    }
    if (items.size() <= maxFiles && total <= maxBytes) return;
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.mtime < b.mtime; });
    std::size_t remaining = items.size();
    for (const auto& item : items) {
        if (remaining <= maxFiles && total <= maxBytes) break;
        std::error_code rmEc;
        if (std::filesystem::remove(item.path, rmEc) && !rmEc) {
            --remaining;
            total = total >= item.size ? total - item.size : 0;
        }
    }
}

bool isFileWithinLimit(const std::filesystem::path& path, std::size_t maxBytes) {
    if (path.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
    const auto sz = std::filesystem::file_size(path, ec);
    return !ec && sz > 0 && sz <= maxBytes;
}

int64_t resolveEpochSec(int64_t nowEpochSec) {
    return nowEpochSec > 0 ? nowEpochSec : ot::core::nowUnixSeconds();
}

std::string choiceKindToString(LyricsChoice::Kind kind) {
    switch (kind) {
        case LyricsChoice::Kind::Lrclib: return "lrclib";
        case LyricsChoice::Kind::Spotify: return "spotify";
        case LyricsChoice::Kind::Source: return "source";
        case LyricsChoice::Kind::None: return "none";
        case LyricsChoice::Kind::Auto:
        default: return "auto";
    }
}

LyricsChoice::Kind choiceKindFromString(std::string_view s) {
    if (s == "lrclib") return LyricsChoice::Kind::Lrclib;
    if (s == "spotify") return LyricsChoice::Kind::Spotify;
    if (s == "source") return LyricsChoice::Kind::Source;
    if (s == "none") return LyricsChoice::Kind::None;
    return LyricsChoice::Kind::Auto;
}

json wordsToJson(std::span<const WordSpan> words) {
    json arr = json::array();
    for (const auto& w : words) {
        arr.push_back({
            {"timeMs", w.timeMs},
            {"endMs", w.endMs},
            {"text", ot::core::toUtf8(w.text)},
        });
    }
    return arr;
}

std::vector<WordSpan> wordsFromJson(const json& arr) {
    std::vector<WordSpan> out;
    if (!arr.is_array()) return out;
    out.reserve((std::min)(arr.size(), kMaxWordsPerLine));
    for (const auto& item : arr) {
        if (out.size() >= kMaxWordsPerLine) break;
        if (!item.is_object()) continue;
        WordSpan w;
        w.timeMs = ot::core::jsonInt64(item, "timeMs", 0);
        w.endMs = ot::core::jsonInt64(item, "endMs", -1);
        w.text = ot::core::toWide(ot::core::jsonStr(item, "text"));
        out.push_back(std::move(w));
    }
    return out;
}

json richLyricsToJson(const RichLyrics& l) {
    json lines = json::array();
    for (const auto& line : l.lines) {
        json obj{
            {"timeMs", line.timeMs},
            {"endMs", line.endMs},
            {"text", ot::core::toUtf8(line.text)},
            {"voice", static_cast<int>(line.voice)},
        };
        if (!line.words.empty()) obj["words"] = wordsToJson(line.words);
        if (!line.bgText.empty()) obj["bgText"] = ot::core::toUtf8(line.bgText);
        if (!line.bgWords.empty()) obj["bgWords"] = wordsToJson(line.bgWords);
        if (!line.romanized.empty()) obj["romanized"] = ot::core::toUtf8(line.romanized);
        if (!line.translation.empty()) obj["translation"] = ot::core::toUtf8(line.translation);
        lines.push_back(std::move(obj));
    }
    return json{
        {"synced", l.synced},
        {"instrumental", l.instrumental},
        {"wordSynced", l.wordSynced},
        {"source", l.source},
        {"lrclibId", l.lrclibId},
        {"language", l.language},
        {"lines", std::move(lines)},
    };
}

std::optional<RichLyrics> richLyricsFromJson(const json& j) {
    if (!j.is_object()) return std::nullopt;
    RichLyrics out;
    out.synced = ot::core::jsonBool(j, "synced", false);
    out.instrumental = ot::core::jsonBool(j, "instrumental", false);
    out.wordSynced = ot::core::jsonBool(j, "wordSynced", false);
    out.source = ot::core::jsonStr(j, "source");
    out.lrclibId = ot::core::jsonInt64(j, "lrclibId", 0);
    out.language = ot::core::jsonStr(j, "language");
    if (const auto it = j.find("lines"); it != j.end() && it->is_array()) {
        out.lines.reserve((std::min)(it->size(), kMaxLyricsLines));
        for (const auto& item : *it) {
            if (out.lines.size() >= kMaxLyricsLines) break;
            if (!item.is_object()) continue;
            RichLine line;
            line.timeMs = ot::core::jsonInt64(item, "timeMs", -1);
            line.endMs = ot::core::jsonInt64(item, "endMs", -1);
            line.text = ot::core::toWide(ot::core::jsonStr(item, "text"));
            const int voiceInt = ot::core::jsonInt(item, "voice", 0);
            line.voice = voiceInt == 1 ? LyricsVoice::Two
                                       : (voiceInt == 2 ? LyricsVoice::Both : LyricsVoice::One);
            if (const auto wit = item.find("words"); wit != item.end()) line.words = wordsFromJson(*wit);
            if (const auto bit = item.find("bgText"); bit != item.end() && bit->is_string())
                line.bgText = ot::core::toWide(bit->get<std::string>());
            if (const auto bwit = item.find("bgWords"); bwit != item.end()) line.bgWords = wordsFromJson(*bwit);
            if (const auto rit = item.find("romanized"); rit != item.end() && rit->is_string())
                line.romanized = ot::core::toWide(rit->get<std::string>());
            if (const auto tit = item.find("translation"); tit != item.end() && tit->is_string())
                line.translation = ot::core::toWide(tit->get<std::string>());
            out.lines.push_back(std::move(line));
        }
    }
    return out;
}

bool containsSource(std::span<const std::string> list, std::string_view src) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& s) { return s == src; });
}

void mergeSources(std::vector<std::string>& dest, std::span<const std::string> extra) {
    for (const auto& s : extra) {
        if (!s.empty() && !containsSource(dest, s)) dest.push_back(s);
    }
}

void applyRomanizationStage(LyricsLoadResult& out, std::string_view cacheKey, const RomanizationCache& romCache,
                            bool romanizeEnabled, bool forceRefresh) {
    if (!romanizeEnabled || !out.found) return;
    if (!forceRefresh && !cacheKey.empty()) {
        if (auto cached = romCache.load(cacheKey);
            cached && cached->lines.size() == out.lyrics.lines.size() &&
            (cached->source.empty() || cached->source == out.lyrics.source)) {
            applyRomanization(out.lyrics, *cached);
            out.script = cached->script;
            return;
        }
    }
    RomanizationResult computed = detectAndRomanizeLyrics(out.lyrics);
    if (!computed.language.empty() || computed.script != RomanizeScript::None) {
        applyRomanization(out.lyrics, computed);
        out.script = computed.script;
        if (!cacheKey.empty() && !romCache.directory().empty()) {
            (void)romCache.save(cacheKey, computed);
        }
    }
}

} // namespace

std::string sanitizeCacheKey(std::string_view key) {
    uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char b : key) {
        hash ^= b;
        hash *= 1099511628211ULL;
    }

    std::string slug;
    slug.reserve(40);
    for (const unsigned char c : key) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            slug.push_back(static_cast<char>(c));
        } else if (slug.empty() || slug.back() != '_') {
            slug.push_back('_');
        }
        if (slug.size() >= 40) break;
    }
    while (!slug.empty() && slug.back() == '_') slug.pop_back();
    if (slug.empty()) slug = "track";

    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return slug + "_" + hex;
}

LyricsOffsetStore::LyricsOffsetStore(std::filesystem::path file) : _path(std::move(file)) {}

void LyricsOffsetStore::setPath(std::filesystem::path file) {
    std::scoped_lock lock(_mutex);
    _path = std::move(file);
    _entries.clear();
}

std::filesystem::path LyricsOffsetStore::path() const {
    std::scoped_lock lock(_mutex);
    return _path;
}

bool LyricsOffsetStore::load() {
    std::scoped_lock lock(_mutex);
    _entries.clear();
    if (!isFileWithinLimit(_path, kMaxOffsetFileBytes)) return false;
    const auto text = ot::core::readFileUtf8(_path);
    if (!text) return false;

    const json doc = json::parse(*text, nullptr, false);
    if (!doc.is_object()) return false;

    for (const auto& [k, v] : doc.items()) {
        if (_entries.size() >= kMaxOffsetEntries) break;
        Entry e;
        if (v.is_number_integer()) {
            const int64_t raw = v.get<int64_t>();
            e.offsetMs = static_cast<int>(std::clamp<int64_t>(raw, kMinOffsetMs, kMaxOffsetMs));
        } else if (v.is_object()) {
            e.offsetMs = std::clamp(ot::core::jsonInt(v, "offsetMs", 0), kMinOffsetMs, kMaxOffsetMs);
            e.choice.kind = choiceKindFromString(ot::core::jsonStr(v, "kind", "auto"));
            e.choice.lrclibId = ot::core::jsonInt64(v, "lrclibId", 0);
            e.choice.source = ot::core::jsonStr(v, "source");
        } else {
            continue;
        }
        if (e.offsetMs != 0 || e.choice.kind != LyricsChoice::Kind::Auto) {
            _entries.emplace(k, std::move(e));
        }
    }
    return true;
}

bool LyricsOffsetStore::save() const {
    std::scoped_lock writeLock(_writeMutex);
    std::filesystem::path targetPath;
    json root = json::object();
    {
        std::scoped_lock lock(_mutex);
        targetPath = _path;
        for (const auto& [k, e] : _entries) {
            if (e.offsetMs == 0 && e.choice.kind == LyricsChoice::Kind::Auto) continue;
            json obj{{"offsetMs", e.offsetMs}};
            if (e.choice.kind != LyricsChoice::Kind::Auto) {
                obj["kind"] = choiceKindToString(e.choice.kind);
                if (e.choice.lrclibId != 0) obj["lrclibId"] = e.choice.lrclibId;
                if (!e.choice.source.empty()) obj["source"] = e.choice.source;
            }
            root[k] = std::move(obj);
        }
    }
    if (targetPath.empty()) return false;
    return ot::core::writeFileUtf8(targetPath, root.dump(2), false);
}

int LyricsOffsetStore::offsetMs(std::string_view key) const {
    if (key.empty()) return 0;
    std::scoped_lock lock(_mutex);
    const auto it = _entries.find(std::string(key));
    return it == _entries.end() ? 0 : it->second.offsetMs;
}

void LyricsOffsetStore::setOffsetMs(std::string_view key, int ms) {
    if (key.empty()) return;
    const int clamped = std::clamp(ms, kMinOffsetMs, kMaxOffsetMs);
    {
        std::scoped_lock lock(_mutex);
        const std::string k(key);
        auto& entry = _entries[k];
        entry.offsetMs = clamped;
        if (entry.offsetMs == 0 && entry.choice.kind == LyricsChoice::Kind::Auto) _entries.erase(k);
    }
    (void)save();
}

LyricsChoice LyricsOffsetStore::choice(std::string_view key) const {
    if (key.empty()) return {};
    std::scoped_lock lock(_mutex);
    const auto it = _entries.find(std::string(key));
    return it == _entries.end() ? LyricsChoice{} : it->second.choice;
}

void LyricsOffsetStore::setChoice(std::string_view key, const LyricsChoice& choice) {
    if (key.empty()) return;
    {
        std::scoped_lock lock(_mutex);
        const std::string k(key);
        auto& entry = _entries[k];
        entry.choice = choice;
        if (entry.offsetMs == 0 && entry.choice.kind == LyricsChoice::Kind::Auto) _entries.erase(k);
    }
    (void)save();
}

void LyricsOffsetStore::clear(std::string_view key) {
    if (key.empty()) return;
    {
        std::scoped_lock lock(_mutex);
        _entries.erase(std::string(key));
    }
    (void)save();
}

LyricsDiskCache::LyricsDiskCache(std::filesystem::path cacheDir) : _dir(std::move(cacheDir)) {}

void LyricsDiskCache::setDirectory(std::filesystem::path cacheDir) {
    std::scoped_lock lock(_mutex);
    _dir = std::move(cacheDir);
}

std::filesystem::path LyricsDiskCache::directory() const {
    std::scoped_lock lock(_mutex);
    return _dir;
}

std::filesystem::path LyricsDiskCache::pathForKey(std::string_view key) const {
    if (key.empty()) return {};
    std::filesystem::path dir;
    {
        std::scoped_lock lock(_mutex);
        dir = _dir;
    }
    if (dir.empty()) return {};
    return dir / (sanitizeCacheKey(key) + ".json");
}

std::optional<LyricsDiskCache::CachedEntry> LyricsDiskCache::loadEntry(std::string_view key) const {
    const auto path = pathForKey(key);
    if (!isFileWithinLimit(path, kMaxCacheFileBytes)) return std::nullopt;
    const auto text = ot::core::readFileUtf8(path);
    if (!text) return std::nullopt;

    const json doc = json::parse(*text, nullptr, false);
    if (!doc.is_object()) return std::nullopt;
    if (const auto kit = doc.find("key"); kit != doc.end() && kit->is_string() &&
        kit->get_ref<const std::string&>() != key) {
        return std::nullopt;
    }

    CachedEntry out;
    out.found = ot::core::jsonBool(doc, "found", false);
    out.exhausted = ot::core::jsonBool(doc, "exhausted", false);
    out.updatedEpochSec = ot::core::jsonInt64(doc, "updatedAt", 0);
    if (const auto it = doc.find("tried"); it != doc.end() && it->is_array()) {
        for (const auto& s : *it) {
            if (s.is_string()) out.triedSources.push_back(s.get<std::string>());
        }
    }
    if (out.found) {
        if (const auto lit = doc.find("lyrics"); lit != doc.end()) {
            auto parsed = richLyricsFromJson(*lit);
            if (!parsed) return std::nullopt;
            out.lyrics = std::move(*parsed);
        } else {
            return std::nullopt;
        }
    }
    return out;
}

std::optional<RichLyrics> LyricsDiskCache::loadPositive(std::string_view key) const {
    auto entry = loadEntry(key);
    if (!entry || !entry->found) return std::nullopt;
    return std::move(entry->lyrics);
}

bool LyricsDiskCache::isSourceKnownNegative(std::string_view key, std::string_view sourceId,
                                            int64_t nowEpochSec) const {
    auto entry = loadEntry(key);
    if (!entry || entry->found) return false;
    const int64_t now = resolveEpochSec(nowEpochSec);
    if (now < entry->updatedEpochSec || now - entry->updatedEpochSec >= kNegativeTtlSec) return false;
    return containsSource(entry->triedSources, sourceId);
}

bool LyricsDiskCache::savePositive(std::string_view key, const RichLyrics& lyrics,
                                   std::span<const std::string> triedSources, int64_t nowEpochSec) const {
    const auto path = pathForKey(key);
    if (path.empty()) return false;
    json doc{
        {"version", 1},
        {"key", std::string(key)},
        {"found", true},
        {"exhausted", false},
        {"updatedAt", resolveEpochSec(nowEpochSec)},
        {"tried", triedSources},
        {"lyrics", richLyricsToJson(lyrics)},
    };
    const bool ok = ot::core::writeFileUtf8(path, doc.dump(2), false);
    if (ok) pruneJsonDiskCache(path.parent_path(), kMaxDiskFiles, kMaxLyricsDiskBytes);
    return ok;
}

bool LyricsDiskCache::saveNegative(std::string_view key, std::span<const std::string> triedSources, bool exhausted,
                                   int64_t nowEpochSec) const {
    const auto path = pathForKey(key);
    if (path.empty()) return false;
    std::scoped_lock lock(_mutex);
    const int64_t now = resolveEpochSec(nowEpochSec);

    std::vector<std::string> merged;
    if (isFileWithinLimit(path, kMaxCacheFileBytes)) {
        if (const auto text = ot::core::readFileUtf8(path)) {
            const json prev = json::parse(*text, nullptr, false);
            if (prev.is_object() && !ot::core::jsonBool(prev, "found", false)) {
                const bool keyMatches = !prev.contains("key") || !prev["key"].is_string() ||
                                        prev["key"].get_ref<const std::string&>() == key;
                const int64_t prevAt = ot::core::jsonInt64(prev, "updatedAt", 0);
                if (keyMatches && now >= prevAt && now - prevAt < kNegativeTtlSec) {
                    if (const auto it = prev.find("tried"); it != prev.end() && it->is_array()) {
                        for (const auto& s : *it) {
                            if (s.is_string()) merged.push_back(s.get<std::string>());
                        }
                    }
                }
            }
        }
    }
    mergeSources(merged, triedSources);

    json doc{
        {"version", 1},
        {"key", std::string(key)},
        {"found", false},
        {"exhausted", exhausted},
        {"updatedAt", now},
        {"tried", std::move(merged)},
    };
    const bool ok = ot::core::writeFileUtf8(path, doc.dump(2), false);
    if (ok) pruneJsonDiskCache(path.parent_path(), kMaxDiskFiles, kMaxLyricsDiskBytes);
    return ok;
}

void LyricsDiskCache::erase(std::string_view key) const {
    const auto path = pathForKey(key);
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

RomanizationCache::RomanizationCache(std::filesystem::path cacheDir) : _dir(std::move(cacheDir)) {}

void RomanizationCache::setDirectory(std::filesystem::path cacheDir) {
    std::scoped_lock lock(_mutex);
    _dir = std::move(cacheDir);
}

std::filesystem::path RomanizationCache::directory() const {
    std::scoped_lock lock(_mutex);
    return _dir;
}

std::filesystem::path RomanizationCache::pathForKey(std::string_view key) const {
    if (key.empty()) return {};
    std::filesystem::path dir;
    {
        std::scoped_lock lock(_mutex);
        dir = _dir;
    }
    if (dir.empty()) return {};
    return dir / (sanitizeCacheKey(key) + ".json");
}

std::optional<RomanizationResult> RomanizationCache::load(std::string_view key) const {
    const auto path = pathForKey(key);
    if (!isFileWithinLimit(path, kMaxCacheFileBytes)) return std::nullopt;
    const auto text = ot::core::readFileUtf8(path);
    if (!text) return std::nullopt;

    const json doc = json::parse(*text, nullptr, false);
    if (!doc.is_object()) return std::nullopt;
    if (const auto kit = doc.find("key"); kit != doc.end() && kit->is_string() &&
        kit->get_ref<const std::string&>() != key) {
        return std::nullopt;
    }

    RomanizationResult out;
    out.language = ot::core::jsonStr(doc, "language");
    const int sc = ot::core::jsonInt(doc, "script", 0);
    if (sc >= static_cast<int>(RomanizeScript::None) && sc <= static_cast<int>(RomanizeScript::Cyrillic)) {
        out.script = static_cast<RomanizeScript>(sc);
    }
    out.source = ot::core::jsonStr(doc, "source");
    if (const auto it = doc.find("lines"); it != doc.end() && it->is_array()) {
        out.lines.reserve((std::min)(it->size(), kMaxLyricsLines));
        for (const auto& s : *it) {
            if (out.lines.size() >= kMaxLyricsLines) break;
            out.lines.push_back(s.is_string() ? ot::core::toWide(s.get<std::string>()) : std::wstring{});
        }
    }
    return out;
}

bool RomanizationCache::save(std::string_view key, const RomanizationResult& result) const {
    const auto path = pathForKey(key);
    if (path.empty()) return false;
    json arr = json::array();
    for (const auto& line : result.lines) arr.push_back(ot::core::toUtf8(line));
    json doc{
        {"key", std::string(key)},
        {"language", result.language},
        {"script", static_cast<int>(result.script)},
        {"source", result.source},
        {"lines", std::move(arr)},
    };
    const bool ok = ot::core::writeFileUtf8(path, doc.dump(2), false);
    if (ok) pruneJsonDiskCache(path.parent_path(), kMaxDiskFiles, kMaxRomDiskBytes);
    return ok;
}

void RomanizationCache::erase(std::string_view key) const {
    const auto path = pathForKey(key);
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

RomanizationResult detectAndRomanizeLyrics(const RichLyrics& lyrics) {
    RomanizationResult result;
    result.source = lyrics.source;

    std::vector<std::wstring_view> views;
    views.reserve(lyrics.lines.size());
    for (const auto& line : lyrics.lines) {
        if (!line.text.empty()) views.push_back(line.text);
    }
    if (views.empty()) {
        result.language = lyrics.language;
        return result;
    }

    const std::wstring explicitLang = ot::core::toWide(lyrics.language);
    result.script = detectScript(views);
    result.language = detectLanguage(views, explicitLang);

    const bool ukrainianCyrillic = result.language == "uk";
    const bool japanese = (result.script == RomanizeScript::Japanese || result.language == "ja");
    if (result.script == RomanizeScript::None && !japanese) return result;

    result.lines.resize(lyrics.lines.size());
    bool anyProduced = false;
    for (std::size_t i = 0; i < lyrics.lines.size(); ++i) {
        const auto& line = lyrics.lines[i];
        if (line.text.empty()) continue;
        if (auto rom = romanize(line.text, ukrainianCyrillic, japanese); rom && *rom != line.text) {
            result.lines[i] = std::move(*rom);
            anyProduced = true;
        }
    }
    if (!anyProduced) result.lines.clear();
    return result;
}

void applyRomanization(RichLyrics& lyrics, const RomanizationResult& rom) {
    if (lyrics.language.empty() && !rom.language.empty()) lyrics.language = rom.language;
    if (rom.lines.size() != lyrics.lines.size()) return;
    for (std::size_t i = 0; i < lyrics.lines.size(); ++i) {
        lyrics.lines[i].romanized = rom.lines[i];
    }
}

std::string scriptDisplayLabel(RomanizeScript script, std::string_view language) {
    if (script == RomanizeScript::Japanese || language == "ja") return "Japanese";
    if (script == RomanizeScript::Korean || language == "ko") return "Korean";
    if (script == RomanizeScript::Cyrillic) {
        if (language == "uk") return "Ukrainian";
        if (language == "ru") return "Russian";
        return "Cyrillic";
    }
    return {};
}

LyricsLoadResult fetchOrLoadTrackLyrics(const LyricsQuery& query, const LyricsDiskCache& diskCache,
                                        const RomanizationCache& romCache, const LyricsOffsetStore& offsets,
                                        bool romanizeEnabled, const HttpGetFn& transport, int64_t nowEpochSec,
                                        bool forceRefresh) {
    LyricsLoadResult result;
    const std::string& cacheKey = !query.cacheKey.empty() ? query.cacheKey : query.trackUri;
    result.offsetMs = offsets.offsetMs(cacheKey);
    result.choice = query.choice.kind != LyricsChoice::Kind::Auto ? query.choice : offsets.choice(cacheKey);

    if (result.choice.kind == LyricsChoice::Kind::None) {
        result.noneChosen = true;
        return result;
    }

    // Explicit user override takes priority over cache & automatic waterfall.
    if (result.choice.kind == LyricsChoice::Kind::Lrclib && result.choice.lrclibId > 0) {
        const auto reply = fetchLrclibById(result.choice.lrclibId, transport);
        if (reply.status == ProviderStatus::Found) {
            result.found = true;
            result.lyrics = reply.lyrics;
            if (!cacheKey.empty() && !diskCache.directory().empty()) {
                (void)diskCache.savePositive(cacheKey, result.lyrics, {}, nowEpochSec);
            }
            applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, true);
        }
        return result;
    }

    if (result.choice.kind == LyricsChoice::Kind::Spotify) {
        if (query.spotifyFetcher) {
            const std::string& spotifyId = !query.trackUri.empty() ? query.trackUri : cacheKey;
            if (auto sp = query.spotifyFetcher(spotifyId); sp) {
                result.found = true;
                result.lyrics = std::move(*sp);
                if (!cacheKey.empty() && !diskCache.directory().empty()) {
                    (void)diskCache.savePositive(cacheKey, result.lyrics, {}, nowEpochSec);
                }
                applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, true);
            }
        }
        return result;
    }

    if (result.choice.kind == LyricsChoice::Kind::Source && !result.choice.source.empty()) {
        if (result.choice.source == kSourceSpotify) {
            if (query.spotifyFetcher) {
                const std::string& spotifyId = !query.trackUri.empty() ? query.trackUri : cacheKey;
                if (auto sp = query.spotifyFetcher(spotifyId); sp) {
                    result.found = true;
                    result.lyrics = std::move(*sp);
                }
            }
        } else {
            const auto reply = fetchOnlineProvider(result.choice.source, query, transport);
            if (reply.status == ProviderStatus::Found) {
                result.found = true;
                result.lyrics = reply.lyrics;
            }
        }
        if (result.found) {
            if (!cacheKey.empty() && !diskCache.directory().empty()) {
                (void)diskCache.savePositive(cacheKey, result.lyrics, {}, nowEpochSec);
            }
            applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, true);
        }
        return result;
    }

    // Auto priority 1: local .lrc sidecar or embedded audio tags.
    if (!query.audioPath.empty()) {
        if (auto local = readLocalEmbeddedLyrics(query.audioPath); local) {
            result.found = true;
            result.lyrics = std::move(*local);
            applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, forceRefresh);
            return result;
        }
    }

    // Auto priority 2: positive disk cache hit.
    if (!forceRefresh && !cacheKey.empty()) {
        if (auto cached = diskCache.loadPositive(cacheKey); cached) {
            result.found = true;
            result.fromCache = true;
            result.lyrics = std::move(*cached);
            applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, false);
            return result;
        }
    }

    // Auto priority 3: configured provider waterfall respecting negative 7-day cache.
    const std::vector<std::string> order = query.order.empty() ? defaultLyricsOrder() : query.order;
    std::vector<std::string> tried;
    bool anyTransientFailure = false;

    for (const auto& sourceId : order) {
        if (sourceId.empty()) continue;
        if (!forceRefresh && !cacheKey.empty() && diskCache.isSourceKnownNegative(cacheKey, sourceId, nowEpochSec)) {
            continue;
        }

        if (sourceId == kSourceSpotify) {
            if (!query.spotifyFetcher) continue;
            const std::string& spotifyId = !query.trackUri.empty() ? query.trackUri : cacheKey;
            if (auto sp = query.spotifyFetcher(spotifyId); sp) {
                result.found = true;
                result.lyrics = std::move(*sp);
                if (!cacheKey.empty() && !diskCache.directory().empty()) {
                    (void)diskCache.savePositive(cacheKey, result.lyrics, tried, nowEpochSec);
                }
                applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, forceRefresh);
                return result;
            }
            // Do not permanently poison negative cache if Spotify rate-limited or returned empty cleanly without knowing status.
            anyTransientFailure = true;
            continue;
        }

        const ProviderReply reply = fetchOnlineProvider(sourceId, query, transport);
        if (reply.status == ProviderStatus::Found) {
            result.found = true;
            result.lyrics = reply.lyrics;
            if (!cacheKey.empty() && !diskCache.directory().empty()) {
                (void)diskCache.savePositive(cacheKey, result.lyrics, tried, nowEpochSec);
            }
            applyRomanizationStage(result, cacheKey, romCache, romanizeEnabled, forceRefresh);
            return result;
        }
        if (reply.status == ProviderStatus::NotFound) {
            tried.push_back(sourceId);
        } else {
            anyTransientFailure = true;
        }
    }

    if (!tried.empty() && !cacheKey.empty() && !diskCache.directory().empty()) {
        (void)diskCache.saveNegative(cacheKey, tried, !anyTransientFailure, nowEpochSec);
    }
    return result;
}

} // namespace ot::lyrics
