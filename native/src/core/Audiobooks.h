// LibriVox public-domain Audiobooks client, models, and atomic Your Books / resume store (Wave 1C D7-11).
// Strict HTTPS + exact-host validation (librivox.org / archive.org only).
// Audiobook playback MUST be excluded from music Listening Stats via isAudiobookFeed().
#pragma once

#include "core/Http.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core::audiobook {

namespace fs = std::filesystem;

struct Summary {
    std::string id;          // LibriVox numeric project id
    std::string title;
    std::string author;
    std::string language;    // English name (e.g. "English", "German")
    std::string identifier;  // archive.org item id
    std::string coverUrl;    // verified HTTPS URL (RSS cover or archive.org tile)
    int64_t totalMs = 0;
    int64_t downloads = 0;

    std::string effectiveCoverUrl() const;
    std::string feedUrl() const;
    bool operator==(const Summary&) const = default;
};

struct Section {
    int number = 0;
    std::string title;
    std::string url;         // verified HTTPS MP3 URL (archive.org)
    int64_t durationMs = 0;
    std::vector<std::string> readers;
    bool played = false;
    bool operator==(const Section&) const = default;
};

struct Book : Summary {
    std::string description;
    std::vector<std::string> authors;
    std::vector<std::string> genres;
    std::string year;
    std::string librivoxUrl;
    std::vector<Section> sections;

    std::vector<std::string> uniqueReaders() const;
};

struct SavedBook {
    Summary summary;
    int currentChapter = 0;      // 0-based index
    int64_t positionMs = 0;      // resume timestamp within current chapter
    int chapterCount = 0;
    int64_t lastPlayedUnix = 0;
    std::vector<int> playedChapters;

    double progressFraction() const;
};

using HttpGetFn = std::function<HttpResponse(std::string_view url)>;

// Strict HTTPS + exact-host validation helpers (S1/S2).
bool isAllowedAudiobookApiUrl(std::string_view url);
bool isAllowedAudiobookMediaUrl(std::string_view url);
bool isAudiobookFeed(std::string_view urlOrId);
std::string sanitizePlainText(std::string_view input, size_t maxLen = 4096);

// Curated genre chips matching ShadeTube 0.18.0 LibriVox browse taxonomy.
const std::vector<std::string_view>& browseGenres();

// Parsers exposed for unit tests.
std::vector<Summary> parseLibriVoxFeedJson(std::string_view jsonText);
std::optional<Book> parseLibriVoxBookJson(std::string_view jsonText);
std::vector<Summary> parseArchiveSearchJson(std::string_view jsonText);

// High-level async-safe blocking API calls (call from worker thread only).
std::vector<Summary> fetchBrowse(std::string_view genre = {}, std::string_view language = "English",
                                 int limit = 24, const HttpGetFn& transport = {});
std::vector<Summary> searchBooks(std::string_view query, std::string_view language = {},
                                 int limit = 24, const HttpGetFn& transport = {});
std::optional<Book> fetchBookDetail(std::string_view bookId, const HttpGetFn& transport = {});

// Atomic persistent store for Your Books & chapter resume positions (audiobooks.json).
class AudiobookStore {
public:
    bool load(const fs::path& file);
    bool save(const fs::path& file) const;

    void upsertSaved(SavedBook entry);
    bool removeSaved(std::string_view bookId);
    void updateResume(const Summary& summary, int chapterIndex, int64_t positionMs,
                      int totalChapters, bool markPlayed, int64_t nowUnix);
    std::optional<SavedBook> find(std::string_view bookId) const;
    std::vector<SavedBook> savedBooks() const;
    size_t size() const;

private:
    mutable std::mutex _mutex;
    std::vector<SavedBook> _books;
};

} // namespace ot::core::audiobook
