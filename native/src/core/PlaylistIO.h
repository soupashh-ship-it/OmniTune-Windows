// Playlist file I/O (Wave 1B D3-12 + D3-13):
// Export: M3U8 (#EXTM3U UTF-8), CSV (UTF-8 BOM, CRLF, formula-neutralized), XSPF (XML 1.0), JSON.
// Import: M3U/M3U8, CSV (Exportify, TuneMyMusic, Soundiiz, OmniTune/ShadeTube, generic),
//         XSPF (strictly XXE-free — DOCTYPE/ENTITY declarations rejected), JSON.
// Pure core module: no UI, no network.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core::playlistio {

namespace fs = std::filesystem;

enum class Format { M3U, CSV, XSPF, JSON };

struct TrackRow {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
    std::string spotifyUri;
    std::string musicBrainzId;
    std::string videoId;
    std::string addedAtIso;
    std::string localPath;   // UTF-8 local/downloaded file path if any
    std::string coverUrl;
    bool explicitContent = false;
};

struct Problem {
    int line = 0;
    std::string text;
};

struct ParsedPlaylist {
    Format format = Format::CSV;
    std::string dialect; // "omnitune" | "shadetube" | "exportify" | "tunemymusic" | "soundiiz" | "generic"
    std::string name;
    std::vector<TrackRow> tracks;
    std::vector<Problem> problems;
    std::string error;
    bool ok = true;
};

const char* extension(Format format);
std::optional<Format> formatFromPath(const fs::path& path);
Format sniffFormat(std::string_view text);

// Writing
std::string write(Format format, std::string_view name, const std::vector<TrackRow>& rows);
std::string writeM3u8(std::string_view name, const std::vector<TrackRow>& rows);
std::string writeCsv(const std::vector<TrackRow>& rows);
std::string writeXspf(std::string_view name, const std::vector<TrackRow>& rows);
std::string writeJson(std::string_view name, const std::vector<TrackRow>& rows);
bool writeFile(const fs::path& destination, Format format, std::string_view name,
               const std::vector<TrackRow>& rows, std::string* error = nullptr);

// Reading
ParsedPlaylist parse(std::string_view rawBytes, Format format, const fs::path& baseDir = {});
ParsedPlaylist parseFile(const fs::path& file);

// Helpers exposed for security & unit testing
std::string decodeText(std::string_view bytes);
std::vector<std::vector<std::string>> readCsv(std::string_view text, char delimiter = 0, char* detected = nullptr);
std::string trackUrl(const TrackRow& row);
std::string fileUri(std::string_view path);
std::string pathFromFileUri(std::string_view uri);
std::string sanitizeWindowsFilename(std::string_view name);
std::string importId(std::string_view title, std::string_view artist);
int64_t parseDurationMs(std::string_view text, bool millis);

} // namespace ot::core::playlistio
