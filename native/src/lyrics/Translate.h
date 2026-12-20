#pragma once
// Lyrics translation (D5-09): TTML own-translation short-circuit, chunked Google Translate
// (translate.googleapis.com) with binary-split line alignment, language normalization, and
// atomic disk cache.

#include "core/Http.h"
#include "lyrics/LyricsProvider.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ot::lyrics {

struct LanguageOption {
    const char* code = "";
    const char* name = "";
};

struct TranslateResult {
    bool ok = false;
    bool sameLanguage = false;
    bool fromOwnTranslation = false;
    bool fromCache = false;
    std::string detectedLanguage;
    std::string targetLanguage;
    std::vector<std::wstring> lines;
    std::string error;
};

using HttpPostFn = std::function<ot::core::HttpResponse(
    std::string_view url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    std::string_view body)>;

// Supported target languages for the lyrics translation picker.
const std::vector<LanguageOption>& supportedTranslateLanguages();

// Normalizes BCP-47 / legacy tags (pt-BR -> pt, iw -> he, zh-Hans -> zh-CN).
std::string normalizeLanguageCode(std::string_view code);
bool sameLanguage(std::string_view a, std::string_view b);

// Strict HTTPS + exact host allowlist validation (translate.googleapis.com only).
bool isAllowedTranslateUrl(std::string_view url);

// Builds Google Translate chunked endpoint URL and parses response JSON.
std::string buildGoogleTranslateUrl(std::string_view targetLang);
std::optional<std::pair<std::string, std::string>> parseGoogleTranslateResponse(std::string_view jsonBody);

// Translates RichLyrics: uses embedded TTML own translation when matching targetLang,
// otherwise calls chunked Google Translate with binary-split alignment on line-count mismatch.
TranslateResult translateLyrics(const RichLyrics& lyrics,
                                std::string_view targetLang,
                                const HttpPostFn& transport = {});

TranslateResult translateLines(std::span<const std::wstring> lines,
                               std::string_view targetLang,
                               const HttpPostFn& transport = {});

// Lazy-loaded atomic disk cache for lyrics translations (max 400 entries).
class TranslateCache {
public:
    static constexpr std::size_t kMaxEntries = 400;

    explicit TranslateCache(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    std::optional<TranslateResult> find(std::string_view cacheKey, std::string_view targetLang);
    void put(std::string_view cacheKey, std::string_view targetLang, const TranslateResult& result);
    bool save();
    void clear();
    std::size_t size();

private:
    void ensureLoadedLocked();
    static std::string makeKey(std::string_view cacheKey, std::string_view targetLang);

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    std::unordered_map<std::string, TranslateResult> _entries;
    std::vector<std::string> _order;
};

} // namespace ot::lyrics
