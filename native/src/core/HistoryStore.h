// history.json parity: an array of play records with v0.2.1's camelCase fields, plus the last.fm/ListenBrainz
// import and per-source removal that v0.2.1's AnalyticsService exposes.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct HistoryEntry {
    std::string trackId;
    std::string trackName;
    std::string artistName;
    std::string artistId;
    std::string albumName;
    std::string albumId;
    std::string coverUrl;
    int64_t startedAtUnix = 0;
    int64_t playedMs = 0;
    int64_t durationMs = 0;
    std::string source;
};

class HistoryStore {
public:
    bool load(const fs::path& file);      // missing file = empty history, not an error
    bool save(const fs::path& file) const;

    void append(HistoryEntry entry);
    const std::vector<HistoryEntry>& entries() const { return _entries; }
    std::size_t size() const { return _entries.size(); }

    // Last.fm export CSV: header artist,album,track,uts (extra columns ignored, quoted fields honoured).
    std::size_t importLastfmCsv(const fs::path& file, std::string_view source = "lastfm-import");
    // Last.fm exports: CSV, TSV/TXT, JSON arrays/objects, JSONL records, or those formats inside ZIP files.
    std::size_t importLastfmExportFiles(const std::vector<fs::path>& files,
                                        std::string_view source = "lastfm-import");
    // ListenBrainz export files: JSON arrays, JSONL, .listens/.txt records, or those formats inside ZIP files.
    std::size_t importListenBrainzExportFiles(const std::vector<fs::path>& files,
                                              std::string_view source = "listenbrainz-import");
    // Public ListenBrainz /user/<name>/listens response (up to 1000 recent listens).
    std::size_t importListenBrainzJson(std::string_view response,
                                       std::string_view source = "listenbrainz-import");
    // Spotify Streaming History JSON exports (Extended: Streaming_History_Audio*.json / endsong*.json;
    // Account Data: StreamingHistory_music_*.json / StreamingHistory<n>.json), standalone or inside ZIP.
    std::size_t importSpotifyHistoryFiles(const std::vector<fs::path>& files,
                                          std::string_view source = "spotify-import");
    std::size_t importSpotifyHistoryJson(std::string_view jsonText,
                                         std::string_view source = "spotify-import");
    std::size_t importedCount(std::string_view source) const;
    void removeImported(std::string_view source);   // only that source's rows

    std::optional<HistoryEntry> last() const;

private:
    std::vector<HistoryEntry> _entries;
};

} // namespace ot::core
