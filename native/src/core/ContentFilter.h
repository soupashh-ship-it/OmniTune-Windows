// AI artist blocklist, ETag weekly community refresh, and per-artist user corrections matching v0.2.1 ContentFilterService.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct ArtistRef {
    std::string id;     // e.g. "spotify:artist:4uLU6hMCjMI75M1A2tKUQC" or bare id / channel id
    std::string name;
};

struct AiListSource {
    const char* name;
    const char* url;
    const char* license;
};
// Sources tried in order; the first usable list wins.
const std::vector<AiListSource>& aiListSources();

using SpotifyId = std::array<char, 22>;

struct AiList {
    std::vector<SpotifyId> ids;           // sorted unique Spotify base62 artist IDs
    std::vector<std::string> weakNames;   // sorted folded names (>= 3 chars) uniquely owned by 1 ID
    std::vector<std::string> nameOnly;    // sorted folded names for list rows lacking a Spotify ID
    size_t entries = 0;

    bool hasId(std::string_view spotifyArtistId) const;
    bool hasWeakName(std::string_view folded) const;
    bool hasNameOnly(std::string_view folded) const;
};

// Parses CSV, line-based URLs/URIs/IDs, or JSON community blocklists into sorted match tables.
AiList parseAiList(std::string_view text, size_t* skipped = nullptr);

// Extracts a 22-char Spotify base62 artist ID from a URI, open.spotify.com URL, or bare ID; "" otherwise.
std::string spotifyArtistId(std::string_view raw);

// Case-, accent-, and Turkish dotless-i folded name with collapsed spaces.
std::string foldArtistName(std::string_view name);

struct AiListMeta {
    int64_t fetchedAt = 0;   // unix seconds of cached copy in use
    int64_t checkedAt = 0;   // unix seconds of last refresh attempt
    std::string source;
    std::string etag;
    size_t entries = 0;
    std::string error;
};

inline constexpr int64_t kAiRefreshEverySec = 7 * 86'400;   // weekly
inline constexpr int64_t kAiRetryAfterSec = 6 * 3'600;      // 6 h retry backoff after failure
inline constexpr size_t kMinAiListEntries = 50;

bool aiRefreshDue(const AiListMeta& meta, int64_t nowSec);
bool acceptableAiList(const AiList& fresh, size_t entriesInUse);

bool saveAiListText(const fs::path& listFile, std::string_view text);
std::optional<std::string> loadAiListText(const fs::path& listFile);
bool saveAiListMeta(const fs::path& metaFile, const AiListMeta& meta);
AiListMeta loadAiListMeta(const fs::path& metaFile);

struct AiHttpAnswer {
    int status = 0;
    std::string body;
    std::string etag;
    std::string error;
};

struct AiFetchResult {
    enum class Kind : uint8_t { Updated, Unchanged, Failed };
    Kind kind = Kind::Failed;
    std::string text;
    std::shared_ptr<const AiList> list;
    AiListMeta meta;
};

using AiListGetter = std::function<AiHttpAnswer(const std::string& url, const std::string& ifNoneMatch)>;
AiFetchResult fetchAiList(const AiListMeta& current, size_t entriesInUse, int64_t nowSec,
                          const AiListGetter& getter = {});

enum class AiVerdict : uint8_t {
    No,
    Name,          // weak name-only match for non-Spotify tracks when unambiguously associated with one ID
    Listed,        // Spotify ID match or un-ID'd list row name match
    MarkedAi,      // user explicitly marked as AI
    MarkedNotAi,   // user explicitly cleared ("Not AI"): overrides community list
};

inline bool isCertainAiVerdict(AiVerdict v) { return v == AiVerdict::Listed || v == AiVerdict::MarkedAi; }

enum class AiMode : uint8_t { Off, Mark, Hide };
AiMode aiModeFrom(std::string_view setting);
const char* aiModeName(AiMode mode);

struct AiArtistCorrection {
    std::string id;
    std::string name;
    bool isAi = false;
    int64_t addedAt = 0;
};

struct ContentFilterPolicy {
    AiMode aiMode = AiMode::Off;
    bool skipExplicit = false;
    bool operator==(const ContentFilterPolicy&) const = default;
};

// Thread-safe AI artist list cache, user corrections store (content-filters.json), and policy evaluator.
class ContentFilterStore {
public:
    ContentFilterStore() = default;
    ContentFilterStore(fs::path listFile, fs::path metaFile, fs::path correctionsFile);

    static ContentFilterStore& current();

    // Loads cached ai-artists.txt / ai-artists.json and content-filters.json. Damaged corrections JSON is backed up
    // via backupCorrupt() while preserving cached blocklist usability.
    void load();
    bool damaged() const;

    AiListMeta meta() const;
    size_t listEntryCount() const;
    std::shared_ptr<const AiList> list() const;

    AiVerdict listVerdict(const ArtistRef& artist) const;
    AiVerdict verdict(const ArtistRef& artist) const;
    bool isCertainAi(const ArtistRef& artist) const;

    std::vector<AiArtistCorrection> corrections() const;
    bool setCorrection(const ArtistRef& artist, std::optional<bool> isAi, int64_t nowSec = 0);
    bool clearCorrections();

    void setPolicy(ContentFilterPolicy policy);
    ContentFilterPolicy policy() const;
    bool shouldMarkArtist(const ArtistRef& artist) const;
    bool shouldHideArtist(const ArtistRef& artist) const;

    // Fetches updated community list (skipping unless `force` or `aiRefreshDue`) and persists cache atomically.
    AiFetchResult refresh(bool force, int64_t nowSec, const AiListGetter& getter = {});

private:
    AiVerdict listVerdictLocked(const ArtistRef& artist) const;
    AiVerdict verdictLocked(const ArtistRef& artist) const;
    bool saveCorrectionsLocked() const;
    static bool correctionMatches(const AiArtistCorrection& correction, const ArtistRef& artist);

    mutable std::mutex _mutex;
    fs::path _listFile;
    fs::path _metaFile;
    fs::path _correctionsFile;
    std::shared_ptr<const AiList> _list;
    AiListMeta _meta;
    std::vector<AiArtistCorrection> _corrections;
    ContentFilterPolicy _policy{};
    bool _loaded = false;
    bool _damaged = false;
};

} // namespace ot::core
