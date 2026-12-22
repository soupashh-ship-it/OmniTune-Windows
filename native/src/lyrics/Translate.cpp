#include "lyrics/Translate.h"

#include "core/JsonSafe.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include <windows.h>

namespace ot::lyrics {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxChunkBytes = 3000;
constexpr std::size_t kMaxTranslateResponseBytes = 2 * 1024 * 1024;
constexpr std::size_t kMaxTranslateCacheBytes = 8 * 1024 * 1024;
constexpr std::size_t kMaxTranslateCacheLines = 5'000;
constexpr int kMaxTranslateRequests = 24;

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3 / 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::vector<std::wstring> splitLines(std::wstring_view text) {
    std::vector<std::wstring> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t pos = text.find(L'\n', start);
        std::wstring_view part = (pos == std::wstring_view::npos) ? text.substr(start) : text.substr(start, pos - start);
        if (!part.empty() && part.back() == L'\r') part.remove_suffix(1);
        out.emplace_back(part);
        if (pos == std::wstring_view::npos) break;
        start = pos + 1;
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

bool translateChunkRecursive(std::span<const std::wstring> chunk,
                             std::string_view targetLang,
                             const HttpPostFn& transport,
                             std::vector<std::wstring>& outLines,
                             std::string& detectedOut,
                             std::string& errorOut,
                             int depth,
                             int& requestBudget) {
    if (chunk.empty()) return true;
    if (requestBudget <= 0) {
        errorOut = "Translate request budget exceeded";
        return false;
    }
    --requestBudget;

    std::string joinedUtf8;
    for (std::size_t i = 0; i < chunk.size(); ++i) {
        if (i > 0) joinedUtf8.push_back('\n');
        std::string lineUtf8 = ot::core::toUtf8(chunk[i]);
        // Replace embedded newlines so line boundaries stay 1:1.
        for (char& ch : lineUtf8) {
            if (ch == '\n' || ch == '\r') ch = ' ';
        }
        joinedUtf8 += lineUtf8;
    }

    const std::string url = buildGoogleTranslateUrl(targetLang);
    if (!isAllowedTranslateUrl(url)) {
        errorOut = "Blocked translate URL";
        return false;
    }

    const std::string body = "q=" + urlEncode(joinedUtf8);
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"Content-Type", "application/x-www-form-urlencoded; charset=UTF-8"},
        {"Accept", "application/json"},
    };

    ot::core::HttpResponse resp = transport
        ? transport(url, headers, body)
        : ot::core::HttpClient::get().request("POST", url, headers, body);

    if (!resp.ok()) {
        errorOut = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
        return false;
    }
    if (resp.body.size() > kMaxTranslateResponseBytes) {
        errorOut = "Translate response too large";
        return false;
    }

    auto parsed = parseGoogleTranslateResponse(resp.body);
    if (!parsed) {
        errorOut = "Invalid translate JSON";
        return false;
    }
    if (detectedOut.empty() && !parsed->second.empty()) {
        detectedOut = parsed->second;
    }

    std::wstring translatedWide = ot::core::toWide(parsed->first);
    std::vector<std::wstring> parts = splitLines(translatedWide);

    if (parts.size() == chunk.size()) {
        for (auto& p : parts) outLines.push_back(std::move(p));
        return true;
    }

    // Binary-split chunk when Google merges or splits lines.
    if (chunk.size() > 1 && depth < 8 && requestBudget > 0) {
        const std::size_t mid = chunk.size() / 2;
        if (translateChunkRecursive(chunk.subspan(0, mid), targetLang, transport, outLines, detectedOut, errorOut, depth + 1, requestBudget) &&
            translateChunkRecursive(chunk.subspan(mid), targetLang, transport, outLines, detectedOut, errorOut, depth + 1, requestBudget)) {
            return true;
        }
        return false;
    }

    // Single-line fallback: join all returned pieces.
    std::wstring merged;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) merged.push_back(L' ');
        merged += parts[i];
    }
    outLines.push_back(std::move(merged));
    return true;
}

} // namespace

const std::vector<LanguageOption>& supportedTranslateLanguages() {
    static const std::vector<LanguageOption> kLangs = {
        {"en", "English"},
        {"es", "Spanish"},
        {"fr", "French"},
        {"de", "German"},
        {"it", "Italian"},
        {"pt", "Portuguese"},
        {"ja", "Japanese"},
        {"ko", "Korean"},
        {"zh-CN", "Chinese (Simplified)"},
        {"zh-TW", "Chinese (Traditional)"},
        {"hi", "Hindi"},
        {"ar", "Arabic"},
        {"ru", "Russian"},
        {"tr", "Turkish"},
        {"pl", "Polish"},
        {"nl", "Dutch"},
        {"sv", "Swedish"},
        {"id", "Indonesian"},
        {"vi", "Vietnamese"},
        {"th", "Thai"},
        {"uk", "Ukrainian"},
        {"he", "Hebrew"},
    };
    return kLangs;
}

std::string normalizeLanguageCode(std::string_view code) {
    std::string c = toLowerAscii(trimAscii(code));
    for (char& ch : c) {
        if (ch == '_') ch = '-';
    }
    if (c == "iw") return "he";
    if (c == "zh-hans" || c == "zh-sg" || c == "zh") return "zh-CN";
    if (c == "zh-hant" || c == "zh-hk" || c == "zh-mo" || c == "zh-tw") return "zh-TW";
    if (c == "zh-cn") return "zh-CN";
    if (auto dash = c.find('-'); dash != std::string::npos) {
        return c.substr(0, dash);
    }
    return c;
}

bool sameLanguage(std::string_view a, std::string_view b) {
    const std::string na = normalizeLanguageCode(a);
    const std::string nb = normalizeLanguageCode(b);
    return !na.empty() && !nb.empty() && na == nb;
}

bool isAllowedTranslateUrl(std::string_view url) {
    constexpr std::string_view kPrefix = "https://";
    if (url.size() <= kPrefix.size()) return false;
    if (toLowerAscii(url.substr(0, kPrefix.size())) != kPrefix) return false;
    const std::size_t hostStart = kPrefix.size();
    const std::size_t hostEnd = url.find_first_of("/?#", hostStart);
    const std::string_view authority =
        (hostEnd == std::string_view::npos) ? url.substr(hostStart) : url.substr(hostStart, hostEnd - hostStart);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
    // Strip optional :443 port
    std::string host = toLowerAscii(authority);
    if (auto colon = host.find(':'); colon != std::string::npos) {
        if (host.substr(colon) != ":443") return false;
        host.resize(colon);
    }
    return host == "translate.googleapis.com";
}

std::string buildGoogleTranslateUrl(std::string_view targetLang) {
    const std::string norm = normalizeLanguageCode(targetLang);
    const std::string tl = norm.empty() ? "en" : norm;
    return "https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl=" + urlEncode(tl) + "&dt=t";
}

std::optional<std::pair<std::string, std::string>> parseGoogleTranslateResponse(std::string_view jsonBody) {
    if (jsonBody.empty() || jsonBody.size() > kMaxTranslateResponseBytes) return std::nullopt;
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_array() || root.empty() || !root[0].is_array()) {
        return std::nullopt;
    }
    std::string combined;
    for (const auto& segment : root[0]) {
        if (segment.is_array() && !segment.empty() && segment[0].is_string()) {
            combined += segment[0].get<std::string>();
        }
    }
    std::string detected;
    if (root.size() > 2 && root[2].is_string()) {
        detected = root[2].get<std::string>();
    }
    return std::make_pair(std::move(combined), std::move(detected));
}

TranslateResult translateLines(std::span<const std::wstring> lines,
                               std::string_view targetLang,
                               const HttpPostFn& transport) {
    TranslateResult res;
    res.targetLanguage = normalizeLanguageCode(targetLang);
    if (res.targetLanguage.empty()) res.targetLanguage = "en";

    if (lines.empty()) {
        res.ok = true;
        return res;
    }

    int requestBudget = kMaxTranslateRequests;
    res.lines.reserve(lines.size());
    std::size_t idx = 0;
    while (idx < lines.size()) {
        std::size_t end = idx;
        std::size_t bytes = 0;
        while (end < lines.size()) {
            const std::size_t nextBytes = ot::core::toUtf8(lines[end]).size() + 1;
            if (end > idx && bytes + nextBytes > kMaxChunkBytes) break;
            bytes += nextBytes;
            ++end;
        }
        std::string err;
        if (!translateChunkRecursive(lines.subspan(idx, end - idx), res.targetLanguage, transport,
                                     res.lines, res.detectedLanguage, err, 0, requestBudget)) {
            res.ok = false;
            res.error = std::move(err);
            return res;
        }
        idx = end;
    }

    res.sameLanguage = sameLanguage(res.detectedLanguage, res.targetLanguage);
    res.ok = true;
    return res;
}

TranslateResult translateLyrics(const RichLyrics& lyrics,
                                std::string_view targetLang,
                                const HttpPostFn& transport) {
    TranslateResult res;
    res.targetLanguage = normalizeLanguageCode(targetLang);
    if (res.targetLanguage.empty()) res.targetLanguage = "en";

    if (lyrics.lines.empty()) {
        res.ok = true;
        return res;
    }

    // 1. Short-circuit if lyrics already carry TTML own translations.
    bool hasOwnTranslation = false;
    for (const auto& line : lyrics.lines) {
        if (!line.translation.empty()) {
            hasOwnTranslation = true;
            break;
        }
    }
    if (hasOwnTranslation && (res.targetLanguage == "en" || sameLanguage(lyrics.language, res.targetLanguage))) {
        res.ok = true;
        res.fromOwnTranslation = true;
        res.detectedLanguage = lyrics.language;
        res.lines.reserve(lyrics.lines.size());
        for (const auto& line : lyrics.lines) {
            res.lines.push_back(line.translation.empty() ? line.text : line.translation);
        }
        return res;
    }

    // 2. Short-circuit if lyrics language already matches target.
    if (!lyrics.language.empty() && sameLanguage(lyrics.language, res.targetLanguage)) {
        res.ok = true;
        res.sameLanguage = true;
        res.detectedLanguage = lyrics.language;
        res.lines.reserve(lyrics.lines.size());
        for (const auto& line : lyrics.lines) res.lines.push_back(line.text);
        return res;
    }

    // 3. Translate non-empty lines via chunked Google Translate, preserving empty line positions.
    std::vector<std::wstring> nonEmpty;
    std::vector<std::size_t> indices;
    nonEmpty.reserve(lyrics.lines.size());
    indices.reserve(lyrics.lines.size());
    for (std::size_t i = 0; i < lyrics.lines.size(); ++i) {
        if (!lyrics.lines[i].text.empty()) {
            nonEmpty.push_back(lyrics.lines[i].text);
            indices.push_back(i);
        }
    }

    TranslateResult sub = translateLines(nonEmpty, res.targetLanguage, transport);
    if (!sub.ok) return sub;

    res.ok = true;
    res.sameLanguage = sub.sameLanguage;
    res.detectedLanguage = sub.detectedLanguage;
    res.lines.resize(lyrics.lines.size());
    for (std::size_t i = 0; i < indices.size() && i < sub.lines.size(); ++i) {
        res.lines[indices[i]] = std::move(sub.lines[i]);
    }
    return res;
}

TranslateCache::TranslateCache(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void TranslateCache::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _entries.clear();
    _order.clear();
}

std::string TranslateCache::makeKey(std::string_view cacheKey, std::string_view targetLang) {
    return std::string(cacheKey) + "|" + normalizeLanguageCode(targetLang);
}

void TranslateCache::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty()) return;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(_path, ec) || ec) return;
    const auto sz = std::filesystem::file_size(_path, ec);
    if (ec || sz == 0 || sz > kMaxTranslateCacheBytes) return;

    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw(static_cast<std::size_t>(sz), '\0');
    in.read(raw.data(), static_cast<std::streamsize>(sz));
    raw.resize(static_cast<std::size_t>((std::max<std::streamsize>)(0, in.gcount())));
    if (raw.empty()) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return;

    for (const auto& item : root["entries"]) {
        if (!item.is_object()) continue;
        const std::string key = ot::core::jsonStr(item, "key");
        if (key.empty()) continue;
        TranslateResult r;
        r.ok = true;
        r.fromCache = true;
        r.sameLanguage = ot::core::jsonBool(item, "sameLanguage", false);
        r.detectedLanguage = ot::core::jsonStr(item, "detected");
        r.targetLanguage = ot::core::jsonStr(item, "target");
        if (item.contains("lines") && item["lines"].is_array()) {
            for (const auto& l : item["lines"]) {
                if (r.lines.size() >= kMaxTranslateCacheLines) break;
                if (l.is_string()) r.lines.push_back(ot::core::toWide(l.get<std::string>()));
            }
        }
        const bool inserted = _entries.find(key) == _entries.end();
        _entries[key] = std::move(r);
        if (inserted) _order.push_back(key);
        if (_order.size() >= kMaxEntries) break;
    }
}

std::optional<TranslateResult> TranslateCache::find(std::string_view cacheKey, std::string_view targetLang) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    const std::string key = makeKey(cacheKey, targetLang);
    auto it = _entries.find(key);
    if (it == _entries.end()) return std::nullopt;
    TranslateResult copy = it->second;
    copy.fromCache = true;
    return copy;
}

void TranslateCache::put(std::string_view cacheKey, std::string_view targetLang, const TranslateResult& result) {
    if (!result.ok || cacheKey.empty()) return;
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    const std::string key = makeKey(cacheKey, targetLang);
    if (_entries.find(key) == _entries.end()) {
        if (_order.size() >= kMaxEntries) {
            _entries.erase(_order.front());
            _order.erase(_order.begin());
        }
        _order.push_back(key);
    }
    _entries[key] = result;
}

bool TranslateCache::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_path.empty()) return false;
    ensureLoadedLocked();

    Json root;
    root["version"] = 1;
    Json arr = Json::array();
    for (const auto& key : _order) {
        auto it = _entries.find(key);
        if (it == _entries.end()) continue;
        Json lines = Json::array();
        for (const auto& l : it->second.lines) lines.push_back(ot::core::toUtf8(l));
        arr.push_back({
            {"key", key},
            {"sameLanguage", it->second.sameLanguage},
            {"detected", it->second.detectedLanguage},
            {"target", it->second.targetLanguage},
            {"lines", std::move(lines)},
        });
    }
    root["entries"] = std::move(arr);
    return ot::core::writeFileUtf8(_path, root.dump(), false);
}

void TranslateCache::clear() {
    std::lock_guard<std::mutex> lock(_mutex);
    _entries.clear();
    _order.clear();
    _loaded = true;
}

std::size_t TranslateCache::size() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _entries.size();
}

} // namespace ot::lyrics
