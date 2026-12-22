#pragma once
// Persistent per-track lyrics disk cache (7-day negative TTL + provider tracking),
// per-track offset & user choice store (lyrics-offsets.json), and romanization cache.
#include "lyrics/LyricsLanguage.h"
#include "lyrics/LyricsProvider.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::lyrics {

// Maps arbitrary track URIs / IDs into bounded, collision-resistant ASCII filenames.
std::string sanitizeCacheKey(std::string_view key);

class LyricsOffsetStore {
public:
    explicit LyricsOffsetStore(std::filesystem::path file = {});

    void setPath(std::filesystem::path file);
    std::filesystem::path path() const;

    bool load();
    bool save() const;

    int offsetMs(std::string_view key) const;
    void setOffsetMs(std::string_view key, int ms);

    LyricsChoice choice(std::string_view key) const;
    void setChoice(std::string_view key, const LyricsChoice& choice);

    void clear(std::string_view key);

private:
    struct Entry {
        int offsetMs = 0;
        LyricsChoice choice;
    };

    mutable std::mutex _mutex;
    mutable std::mutex _writeMutex;
    std::filesystem::path _path;
    std::unordered_map<std::string, Entry> _entries;
};

class LyricsDiskCache {
public:
    static constexpr int64_t kNegativeTtlSec = 7LL * 24 * 3600;

    struct CachedEntry {
        bool found = false;
        bool exhausted = false;
        int64_t updatedEpochSec = 0;
        std::vector<std::string> triedSources;
        RichLyrics lyrics;
    };

    explicit LyricsDiskCache(std::filesystem::path cacheDir = {});

    void setDirectory(std::filesystem::path cacheDir);
    std::filesystem::path directory() const;

    std::filesystem::path pathForKey(std::string_view key) const;
    std::optional<CachedEntry> loadEntry(std::string_view key) const;
    std::optional<RichLyrics> loadPositive(std::string_view key) const;
    bool isSourceKnownNegative(std::string_view key, std::string_view sourceId, int64_t nowEpochSec = 0) const;

    bool savePositive(std::string_view key, const RichLyrics& lyrics,
                      std::span<const std::string> triedSources = {}, int64_t nowEpochSec = 0) const;
    bool saveNegative(std::string_view key, std::span<const std::string> triedSources, bool exhausted,
                      int64_t nowEpochSec = 0) const;
    void erase(std::string_view key) const;

private:
    mutable std::mutex _mutex;
    std::filesystem::path _dir;
};

struct RomanizationResult {
    std::string language;
    RomanizeScript script = RomanizeScript::None;
    std::string source;
    std::vector<std::wstring> lines;
};

class RomanizationCache {
public:
    explicit RomanizationCache(std::filesystem::path cacheDir = {});

    void setDirectory(std::filesystem::path cacheDir);
    std::filesystem::path directory() const;

    std::filesystem::path pathForKey(std::string_view key) const;
    std::optional<RomanizationResult> load(std::string_view key) const;
    bool save(std::string_view key, const RomanizationResult& result) const;
    void erase(std::string_view key) const;

private:
    mutable std::mutex _mutex;
    std::filesystem::path _dir;
};

RomanizationResult detectAndRomanizeLyrics(const RichLyrics& lyrics);
void applyRomanization(RichLyrics& lyrics, const RomanizationResult& rom);
std::string scriptDisplayLabel(RomanizeScript script, std::string_view language = {});

struct LyricsLoadResult {
    bool found = false;
    bool noneChosen = false;
    bool fromCache = false;
    RichLyrics lyrics;
    int offsetMs = 0;
    LyricsChoice choice;
    RomanizeScript script = RomanizeScript::None;
};

// Synchronously resolves lyrics following local -> choice -> disk cache -> provider waterfall -> romanization.
LyricsLoadResult fetchOrLoadTrackLyrics(const LyricsQuery& query, const LyricsDiskCache& diskCache,
                                        const RomanizationCache& romCache, const LyricsOffsetStore& offsets,
                                        bool romanizeEnabled, const HttpGetFn& transport = {},
                                        int64_t nowEpochSec = 0, bool forceRefresh = false);

} // namespace ot::lyrics
