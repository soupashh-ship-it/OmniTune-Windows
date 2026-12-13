#pragma once
// Full-featured multi-provider lyrics parser, fetcher, matcher, Genius/LRCLIB search, and local tag extractor:
// BetterLyrics/Apple Music TTML, LRCLIB, Spotify color-lyrics, KuGou KRC, NetEase YRC, Enhanced LRC, ID3v2 SYLT/USLT,
// MP4 ©lyr, Windows System.Music.Lyrics, and Genius lyrics-by-line snippet search.
#include "core/Http.h"
#include "lyrics/LyricsSync.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::lyrics {

struct WordSpan {
    int64_t timeMs = 0;
    int64_t endMs = -1;
    std::wstring text;
};

enum class LyricsVoice : uint8_t { One, Two, Both };

struct RichLine {
    int64_t timeMs = -1;
    int64_t endMs = -1;
    std::wstring text;
    std::vector<WordSpan> words;
    LyricsVoice voice = LyricsVoice::One;
    std::wstring bgText;
    std::vector<WordSpan> bgWords;
    std::wstring romanized;
    std::wstring translation;
};

struct RichLyrics {
    bool synced = false;
    bool instrumental = false;
    bool wordSynced = false;
    std::string source;       // "betterlyrics", "apple", "lrclib", "spotify", "kugou", "netease", "file", "tag"
    int64_t lrclibId = 0;
    std::string language;
    std::vector<RichLine> lines;
};

inline constexpr const char* kSourceBetterLyrics = "betterlyrics";
inline constexpr const char* kSourceApple = "apple";
inline constexpr const char* kSourceLrclib = "lrclib";
inline constexpr const char* kSourceSpotify = "spotify";
inline constexpr const char* kSourceKugou = "kugou";
inline constexpr const char* kSourceNetease = "netease";
inline constexpr const char* kSourceFile = "file";
inline constexpr const char* kSourceTag = "tag";
inline constexpr const char* kSourceGenius = "genius";

struct SourceInfo {
    const char* id = "";
    const char* displayName = "";
    bool wordLevel = false;
    bool defaultOn = true;
};

struct SourceSetting {
    std::string id;
    bool on = true;
    bool operator==(const SourceSetting&) const = default;
};

const std::vector<SourceInfo>& knownLyricsSources();
std::vector<SourceSetting> parseSourceOrder(std::string_view setting);
std::string formatSourceOrder(std::span<const SourceSetting> order);
std::vector<std::string> enabledLyricsSources(std::string_view setting);
std::vector<std::string> defaultLyricsOrder();

struct LyricsChoice {
    enum class Kind { Auto, Lrclib, Spotify, Source, None };
    Kind kind = Kind::Auto;
    int64_t lrclibId = 0;
    std::string source;
    bool operator==(const LyricsChoice&) const = default;
};

struct LyricsHit {
    int64_t id = 0;
    std::string title;
    std::string artist;
    std::string album;
    int durationSec = 0;
    bool synced = false;
    bool instrumental = false;
    std::string source;
    std::string preview;
    RichLyrics lyrics;
};

struct GeniusMatch {
    std::string title;
    std::string artist;
    std::string mainArtist;
    std::string imageUrl;
    std::string snippet;
    std::vector<std::pair<uint32_t, uint32_t>> highlights; // UTF-16 [start, end) in snippet
    int exactWords = 0;
    int typos = 0;
    int64_t popularity = 0;
};

struct LyricsQuery {
    std::string cacheKey;
    std::string trackUri;
    std::string title;
    std::string artist;
    std::vector<std::string> artists;
    std::string album;
    int durationSec = 0;
    std::vector<std::string> order;
    std::string appLanguage = "en";
    std::filesystem::path audioPath;
    LyricsChoice choice;
    std::function<std::optional<RichLyrics>(const std::string& trackUriOrKey)> spotifyFetcher;
};

enum class ProviderStatus { Found, NotFound, Failed };

struct ProviderReply {
    ProviderStatus status = ProviderStatus::Failed;
    RichLyrics lyrics;
};

using HttpGetFn = std::function<ot::core::HttpResponse(std::string_view url,
                                                         const std::vector<std::pair<std::string, std::string>>& headers)>;

// Offline format parsers
std::optional<RichLyrics> parseRichLrc(std::string_view utf8, std::string source = kSourceFile);
std::optional<RichLyrics> parseTtml(std::string_view xml, std::string source = kSourceApple, int* durationMs = nullptr);
std::optional<std::string> decryptKrc(std::string_view krcBytes);
std::optional<RichLyrics> parseKrc(std::string_view krcText);
std::optional<RichLyrics> parseYrc(std::string_view yrcText);
std::optional<RichLyrics> parseSpotifyLyricsJson(std::string_view jsonText);
std::string serializeRichLrc(const RichLyrics& lyrics, std::string_view title = {}, std::string_view artist = {},
                             std::string_view album = {});

// Local file sidecar (.lrc) & embedded tag extractor (ID3v2 SYLT/USLT, MP4 ©lyr, Shell System.Music.Lyrics)
std::optional<RichLyrics> readLocalEmbeddedLyrics(const std::filesystem::path& audioPath);
std::optional<RichLyrics> readId3v2Lyrics(std::span<const uint8_t> bytes);
std::optional<RichLyrics> readMp4Lyrics(std::span<const uint8_t> bytes);

// SyncEditor conversion & karaoke timing helpers
std::vector<SyncLine> toSyncLines(const RichLyrics& lyrics);
RichLyrics fromSyncLines(std::span<const SyncLine> lines, std::string source = kSourceFile);
int activeRichLineIndex(const RichLyrics& lyrics, int64_t adjustedPosMs);
float karaokeCharProgress(const RichLyrics& lyrics, std::size_t lineIndex, int64_t adjustedPosMs, bool smooth);

// Matching & Genius/LRCLIB Search
std::string foldLyricsTitle(std::string_view text, bool dropBrackets = true);
bool looksLikeLyricsQuery(std::wstring_view query);
std::pair<std::wstring, std::vector<std::pair<uint32_t, uint32_t>>>
bestLyricsSnippet(std::wstring_view value, const std::vector<std::pair<uint32_t, uint32_t>>& ranges);
std::vector<GeniusMatch> parseGeniusLyricSearch(std::string_view body);
std::optional<std::vector<GeniusMatch>> searchGeniusLyrics(std::string_view query, const HttpGetFn& transport = {});

std::vector<LyricsHit> parseLrclibSearch(std::string_view body);
void rankLyricsHits(std::vector<LyricsHit>& hits, int durationSec);
std::optional<std::vector<LyricsHit>> searchLrclib(std::string_view query, int durationSec = 0,
                                                   const HttpGetFn& transport = {});
ProviderReply fetchLrclibById(int64_t id, const HttpGetFn& transport = {});

ProviderReply fetchOnlineProvider(std::string_view sourceId, const LyricsQuery& query,
                                  const HttpGetFn& transport = {});
std::vector<LyricsHit> searchAllLyricsSources(const LyricsQuery& query, std::string_view customText = {},
                                              const HttpGetFn& transport = {});

} // namespace ot::lyrics
