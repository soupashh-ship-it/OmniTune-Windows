#include "core/HistoryStore.h"

#include "core/Log.h"
#include "core/Util.h"

#include <miniz.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <unordered_map>

namespace ot::core {

using nlohmann::json;

namespace {

constexpr mz_uint64 kMaxZipEntryBytes = 256ull * 1024 * 1024;
constexpr mz_uint64 kMaxZipExpandedBytes = 1024ull * 1024 * 1024;
constexpr mz_uint kMaxZipEntries = 50'000;

std::string fileExtension(std::string_view filename) {
    const size_t slash = filename.find_last_of("/\\");
    const size_t dot = filename.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
    std::string extension(filename.substr(dot));
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return extension;
}

struct ZipReader {
    mz_zip_archive archive{};
    bool open = false;
    ~ZipReader() { if (open) mz_zip_reader_end(&archive); }
};

// Reads text members directly from a ZIP archive. Nothing is written to disk, so archive paths cannot escape a staging
// directory. Limits bound directory scanning and decompressed data from untrusted or accidentally oversized exports.
template<class Accept, class Visit>
void visitZipTextEntries(const fs::path& file, Accept&& accept, Visit&& visit) {
    const auto path8 = file.u8string();
    const std::string zipPath(reinterpret_cast<const char*>(path8.data()), path8.size());
    ZipReader reader;
    if (!mz_zip_reader_init_file(&reader.archive, zipPath.c_str(), 0)) {
        Log::warn("History", "Skipping an invalid ZIP export archive");
        return;
    }
    reader.open = true;
    const mz_uint entryCount = mz_zip_reader_get_num_files(&reader.archive);
    if (entryCount > kMaxZipEntries) {
        Log::warn("History", "Skipping a ZIP export with too many entries");
        return;
    }

    mz_uint64 expandedBytes = 0;
    for (mz_uint index = 0; index < entryCount; ++index) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&reader.archive, index, &stat) || stat.m_is_directory ||
            stat.m_is_encrypted || !stat.m_is_supported) continue;
        const std::string extension = fileExtension(stat.m_filename);
        if (!accept(extension)) continue;
        if (stat.m_uncomp_size > kMaxZipEntryBytes ||
            stat.m_uncomp_size > kMaxZipExpandedBytes - expandedBytes ||
            stat.m_uncomp_size > static_cast<mz_uint64>(std::numeric_limits<size_t>::max())) {
            Log::warn("History", "Skipping an oversized text member in a ZIP export");
            continue;
        }

        size_t extractedSize = 0;
        void* extracted = mz_zip_reader_extract_to_heap(&reader.archive, index, &extractedSize, 0);
        std::unique_ptr<void, decltype(&mz_free)> data(extracted, &mz_free);
        if (!data || extractedSize != stat.m_uncomp_size) {
            Log::warn("History", "Skipping an unreadable ZIP export member");
            continue;
        }
        expandedBytes += extractedSize;
        if (extractedSize == 0) continue;
        const auto* bytes = static_cast<const char*>(data.get());
        visit(extension, std::string(bytes, bytes + extractedSize));
    }
}

bool isLastfmTextExtension(std::string_view extension) {
    return extension == ".csv" || extension == ".tsv" || extension == ".txt" ||
           extension == ".json" || extension == ".jsonl";
}

bool isListenBrainzTextExtension(std::string_view extension) {
    return extension == ".json" || extension == ".jsonl" || extension == ".listens" || extension == ".txt";
}

// RFC 4180-style delimited field splitter: handles quoted delimiters and doubled quotes.
std::vector<std::string> splitDelimitedLine(std::string_view line, char delimiter) {
    std::vector<std::string> fields;
    std::string current;
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    current.push_back('"');
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                current.push_back(c);
            }
            continue;
        }
        if (c == '"') {
            quoted = true;
        } else if (c == delimiter) {
            fields.push_back(current);
            current.clear();
        } else if (c != '\r') {
            current.push_back(c);
        }
    }
    fields.push_back(current);
    return fields;
}

int fieldIndex(const std::vector<std::string>& header, std::string_view name) {
    for (std::size_t i = 0; i < header.size(); ++i) {
        std::string lowered = header[i];
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lowered == name) return static_cast<int>(i);
    }
    return -1;
}

std::string trim(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c) != 0; });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c) { return std::isspace(c) != 0; }).base();
    if (first >= last) return {};
    return std::string(first, last);
}

std::string normalized(std::string value) {
    value = trim(std::move(value));
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool parseTimestamp(std::string_view value, int64_t& timestamp) {
    const std::string clean = trim(std::string(value));
    const auto result = std::from_chars(clean.data(), clean.data() + clean.size(), timestamp);
    return !clean.empty() && result.ec == std::errc{} && result.ptr == clean.data() + clean.size();
}

bool jsonTimestamp(const json& item, int64_t& timestamp) {
    for (const char* key : {"uts", "date_uts"}) {
        const auto it = item.find(key);
        if (it == item.end()) continue;
        if (it->is_number_integer()) {
            try { timestamp = it->get<int64_t>(); return true; } catch (...) { }
        }
        if (it->is_string() && parseTimestamp(it->get_ref<const std::string&>(), timestamp)) return true;
    }
    return false;
}

std::string jsonText(const json& item, const char* key) {
    const auto it = item.find(key);
    if (it == item.end()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_object()) {
        for (const char* nested : {"#text", "name"}) {
            const auto value = it->find(nested);
            if (value != it->end() && value->is_string()) return value->get<std::string>();
        }
    }
    return {};
}

void appendJsonEntries(const json& value, std::string_view source, std::vector<HistoryEntry>& out) {
    if (value.is_array()) {
        for (const auto& item : value) appendJsonEntries(item, source, out);
        return;
    }
    if (!value.is_object()) return;
    HistoryEntry entry;
    entry.trackName = jsonText(value, "track");
    if (entry.trackName.empty()) entry.trackName = jsonText(value, "name");
    entry.artistName = jsonText(value, "artist");
    entry.albumName = jsonText(value, "album");
    entry.source = std::string(source);
    if (entry.trackName.empty() || !jsonTimestamp(value, entry.startedAtUnix) || entry.startedAtUnix <= 0) return;
    entry.trackId = "import:" + entry.artistName + ":" + entry.trackName;
    entry.playedMs = 210'000;
    out.push_back(std::move(entry));
}

bool listenBrainzTimestamp(const json& item, int64_t& timestamp) {
    const auto value = item.find("listened_at");
    if (value == item.end()) return false;
    if (value->is_number_integer()) {
        try { timestamp = value->get<int64_t>(); return true; } catch (...) { return false; }
    }
    return value->is_string() && parseTimestamp(value->get_ref<const std::string&>(), timestamp);
}

void appendListenBrainzEntries(const json& value, std::string_view source, std::vector<HistoryEntry>& out) {
    if (value.is_array()) {
        for (const auto& item : value) appendListenBrainzEntries(item, source, out);
        return;
    }
    if (!value.is_object()) return;
    const auto metadata = value.find("track_metadata");
    if (metadata == value.end() || !metadata->is_object()) return;
    HistoryEntry entry;
    entry.trackName = jsonText(*metadata, "track_name");
    entry.artistName = jsonText(*metadata, "artist_name");
    entry.albumName = jsonText(*metadata, "release_name");
    entry.source = std::string(source);
    if (entry.trackName.empty() || !listenBrainzTimestamp(value, entry.startedAtUnix) || entry.startedAtUnix <= 0)
        return;
    entry.trackId = "import:" + entry.artistName + ":" + entry.trackName;
    entry.playedMs = 210'000;
    out.push_back(std::move(entry));
}

void appendListenBrainzResponse(const json& value, std::string_view source, std::vector<HistoryEntry>& out) {
    const auto payload = value.find("payload");
    if (payload != value.end() && payload->is_object()) {
        const auto listens = payload->find("listens");
        if (listens != payload->end()) appendListenBrainzEntries(*listens, source, out);
        return;
    }
    const auto listens = value.find("listens");
    if (listens != value.end()) appendListenBrainzEntries(*listens, source, out);
    else appendListenBrainzEntries(value, source, out);
}

std::vector<HistoryEntry> parseListenBrainzText(std::string text, std::string_view extension,
                                                std::string_view source) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    std::vector<HistoryEntry> result;
    if (extension == ".json") {
        const json parsed = json::parse(text, nullptr, false);
        if (!parsed.is_discarded()) appendListenBrainzResponse(parsed, source, result);
        return result;
    }
    for (std::size_t start = 0; start < text.size();) {
        const std::size_t end = text.find('\n', start);
        const std::string_view line(text.data() + start,
                                    (end == std::string::npos ? text.size() : end) - start);
        const json parsed = json::parse(line, nullptr, false);
        if (!parsed.is_discarded()) appendListenBrainzEntries(parsed, source, result);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}

std::vector<HistoryEntry> parseTextExport(std::string text, std::string_view extension, std::string_view source) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    std::vector<HistoryEntry> result;
    if (extension == ".json" || extension == ".jsonl") {
        if (extension == ".json") {
            const json parsed = json::parse(text, nullptr, false);
            if (!parsed.is_discarded()) appendJsonEntries(parsed, source, result);
            return result;
        }
        std::size_t start = 0;
        while (start < text.size()) {
            const std::size_t end = text.find('\n', start);
            const std::string_view line(text.data() + start,
                                        (end == std::string::npos ? text.size() : end) - start);
            const json parsed = json::parse(line, nullptr, false);
            if (!parsed.is_discarded()) appendJsonEntries(parsed, source, result);
            if (end == std::string::npos) break;
            start = end + 1;
        }
        return result;
    }

    std::vector<std::string> lines;
    for (std::size_t start = 0; start < text.size();) {
        const std::size_t end = text.find('\n', start);
        const std::size_t length = (end == std::string::npos ? text.size() : end) - start;
        lines.push_back(text.substr(start, length));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (lines.empty()) return result;

    char delimiter = extension == ".tsv" ? '\t' : ',';
    if (extension == ".txt" && lines.front().find('\t') != std::string::npos) delimiter = '\t';
    std::vector<std::string> header;
    int artist = -1, album = -1, track = -1, timestamp = -1;
    const auto firstFields = splitDelimitedLine(lines.front(), delimiter);
    if (fieldIndex(firstFields, "artist") >= 0 &&
        (fieldIndex(firstFields, "track") >= 0 || fieldIndex(firstFields, "name") >= 0)) {
        header = firstFields;
        artist = fieldIndex(header, "artist");
        album = fieldIndex(header, "album");
        track = fieldIndex(header, "track");
        if (track < 0) track = fieldIndex(header, "name");
        timestamp = fieldIndex(header, "uts");
        if (timestamp < 0) timestamp = fieldIndex(header, "date_uts");
    }

    const std::size_t firstDataLine = header.empty() ? 0 : 1;
    for (std::size_t i = firstDataLine; i < lines.size(); ++i) {
        const std::string cleanLine = trim(lines[i]);
        if (cleanLine.empty()) continue;
        const auto fields = splitDelimitedLine(cleanLine, delimiter);
        auto at = [&](int index) -> std::string {
            return index >= 0 && static_cast<std::size_t>(index) < fields.size()
                       ? trim(fields[static_cast<std::size_t>(index)]) : std::string();
        };

        HistoryEntry entry;
        entry.source = std::string(source);
        bool validTimestamp = false;
        if (!header.empty()) {
            entry.artistName = at(artist);
            entry.albumName = at(album);
            entry.trackName = at(track);
            validTimestamp = parseTimestamp(at(timestamp), entry.startedAtUnix);
        } else if (fields.size() >= 4) {
            int64_t firstTimestamp = 0;
            int64_t lastTimestamp = 0;
            if (parseTimestamp(at(0), firstTimestamp) && firstTimestamp > 900'000'000) {
                entry.trackName = at(1);
                entry.artistName = at(2);
                entry.albumName = at(3);
                entry.startedAtUnix = firstTimestamp;
                validTimestamp = true;
            } else if (parseTimestamp(at(3), lastTimestamp) && lastTimestamp > 900'000'000) {
                entry.artistName = at(0);
                entry.albumName = at(1);
                entry.trackName = at(2);
                entry.startedAtUnix = lastTimestamp;
                validTimestamp = true;
            }
        }
        if (!validTimestamp || entry.startedAtUnix <= 0 || entry.trackName.empty()) continue;
        entry.trackId = "import:" + entry.artistName + ":" + entry.trackName;
        entry.playedMs = 210'000;
        result.push_back(std::move(entry));
    }
    return result;
}

std::string importSongKey(const HistoryEntry& entry) {
    std::string artist = entry.artistName.substr(0, entry.artistName.find(','));
    return normalized(entry.trackName) + "|" + normalized(std::move(artist));
}

using PlayRange = std::pair<int64_t, long double>;

bool duplicateImport(const HistoryEntry& candidate, const std::vector<PlayRange>& existing) {
    const long double candidateEnd = static_cast<long double>(candidate.startedAtUnix) +
                                     static_cast<long double>(candidate.playedMs) / 1000.0L;
    for (const auto& [priorStart, priorEnd] : existing) {
        if (std::abs(static_cast<long double>(priorStart) - candidate.startedAtUnix) <= 90.0L ||
            std::abs(priorEnd - candidateEnd) <= 60.0L) return true;
    }
    return false;
}

std::size_t mergeImportedEntries(std::vector<HistoryEntry>& existing,
                                 std::vector<HistoryEntry> imported) {
    std::unordered_map<std::string, std::vector<PlayRange>> existingBySong;
    existingBySong.reserve(existing.size());
    auto remember = [&](const HistoryEntry& entry) {
        const long double end = static_cast<long double>(entry.startedAtUnix) +
                                static_cast<long double>(entry.playedMs) / 1000.0L;
        existingBySong[importSongKey(entry)].emplace_back(entry.startedAtUnix, end);
    };
    for (const auto& entry : existing) remember(entry);

    std::size_t added = 0;
    for (auto& entry : imported) {
        auto& known = existingBySong[importSongKey(entry)];
        if (duplicateImport(entry, known)) continue;
        const long double end = static_cast<long double>(entry.startedAtUnix) +
                                static_cast<long double>(entry.playedMs) / 1000.0L;
        known.emplace_back(entry.startedAtUnix, end);
        existing.push_back(std::move(entry));
        ++added;
    }
    if (added > 0) {
        std::stable_sort(existing.begin(), existing.end(), [](const auto& a, const auto& b) {
            return a.startedAtUnix < b.startedAtUnix;
        });
    }
    return added;
}

json toJson(const HistoryEntry& entry) {
    return {{"trackId", entry.trackId},       {"trackName", entry.trackName},
            {"artistName", entry.artistName}, {"artistId", entry.artistId},
            {"albumName", entry.albumName},   {"albumId", entry.albumId},
            {"coverUrl", entry.coverUrl},     {"startedAtUnix", entry.startedAtUnix},
            {"playedMs", entry.playedMs},     {"durationMs", entry.durationMs},
            {"source", entry.source}};
}

HistoryEntry fromJson(const json& value) {
    HistoryEntry entry;
    auto text = [&](const char* key) {
        const auto it = value.find(key);
        return it != value.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    auto number = [&](const char* key) -> int64_t {
        const auto it = value.find(key);
        if (it == value.end() || !it->is_number()) return 0;
        if (it->is_number_integer()) return it->get<int64_t>();
        if (it->is_number_unsigned()) {
            const uint64_t u = it->get<uint64_t>();
            return u <= static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())
                       ? static_cast<int64_t>(u)
                       : (std::numeric_limits<int64_t>::max)();
        }
        const double d = it->get<double>();
        if (!std::isfinite(d) || d < static_cast<double>((std::numeric_limits<int64_t>::min)()) ||
            d >= static_cast<double>((std::numeric_limits<int64_t>::max)())) {
            return 0;
        }
        return static_cast<int64_t>(d);
    };
    entry.trackId = text("trackId");
    entry.trackName = text("trackName");
    entry.artistName = text("artistName");
    entry.artistId = text("artistId");
    entry.albumName = text("albumName");
    entry.albumId = text("albumId");
    entry.coverUrl = text("coverUrl");
    entry.startedAtUnix = number("startedAtUnix");
    entry.playedMs = number("playedMs");
    entry.durationMs = number("durationMs");
    entry.source = text("source");
    return entry;
}

} // namespace

bool HistoryStore::load(const fs::path& file) {
    _entries.clear();
    const auto text = readFileUtf8(file);
    if (!text) return false;

    const json parsed = json::parse(*text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_array()) {
        Log::warn("History", "history.json was unreadable; starting empty");
        return false;
    }
    _entries.reserve(parsed.size());
    for (const auto& item : parsed) {
        if (item.is_object()) _entries.push_back(fromJson(item));
    }
    return true;
}

bool HistoryStore::save(const fs::path& file) const {
    json array = json::array();
    for (const auto& entry : _entries) array.push_back(toJson(entry));
    return writeFileUtf8(file, array.dump(2), /*withBom=*/true);
}

void HistoryStore::append(HistoryEntry entry) { _entries.push_back(std::move(entry)); }

std::size_t HistoryStore::importLastfmCsv(const fs::path& file, std::string_view source) {
    return importLastfmExportFiles({file}, source);
}

std::size_t HistoryStore::importLastfmExportFiles(const std::vector<fs::path>& files, std::string_view source) {
    std::vector<HistoryEntry> imported;
    for (const auto& file : files) {
        std::string extension = file.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension == ".zip") {
            visitZipTextEntries(file, isLastfmTextExtension, [&](std::string_view memberExtension, std::string contents) {
                auto parsed = parseTextExport(std::move(contents), memberExtension, source);
                imported.insert(imported.end(), std::make_move_iterator(parsed.begin()),
                                std::make_move_iterator(parsed.end()));
            });
            continue;
        }
        if (!isLastfmTextExtension(extension)) continue;

        std::ifstream in(file, std::ios::binary);
        if (!in) continue;
        const std::string contents{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
        auto parsed = parseTextExport(contents, extension, source);
        imported.insert(imported.end(), std::make_move_iterator(parsed.begin()),
                        std::make_move_iterator(parsed.end()));
    }
    return mergeImportedEntries(_entries, std::move(imported));
}

std::size_t HistoryStore::importListenBrainzExportFiles(const std::vector<fs::path>& files,
                                                        std::string_view source) {
    std::vector<HistoryEntry> imported;
    for (const auto& file : files) {
        std::string extension = file.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension == ".zip") {
            visitZipTextEntries(file, isListenBrainzTextExtension,
                                [&](std::string_view memberExtension, std::string contents) {
                auto parsed = parseListenBrainzText(std::move(contents), memberExtension, source);
                imported.insert(imported.end(), std::make_move_iterator(parsed.begin()),
                                std::make_move_iterator(parsed.end()));
            });
            continue;
        }
        if (!isListenBrainzTextExtension(extension)) continue;
        std::ifstream in(file, std::ios::binary);
        if (!in) continue;
        const std::string contents{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
        auto parsed = parseListenBrainzText(contents, extension, source);
        imported.insert(imported.end(), std::make_move_iterator(parsed.begin()),
                        std::make_move_iterator(parsed.end()));
    }
    return mergeImportedEntries(_entries, std::move(imported));
}

std::size_t HistoryStore::importListenBrainzJson(std::string_view response, std::string_view source) {
    const json parsed = json::parse(response, nullptr, false);
    if (parsed.is_discarded()) return 0;
    std::vector<HistoryEntry> imported;
    appendListenBrainzResponse(parsed, source, imported);
    return mergeImportedEntries(_entries, std::move(imported));
}

std::size_t HistoryStore::importedCount(std::string_view source) const {
    return static_cast<std::size_t>(std::count_if(_entries.begin(), _entries.end(), [&](const HistoryEntry& entry) {
        return entry.source == source;
    }));
}

void HistoryStore::removeImported(std::string_view source) {
    std::erase_if(_entries, [&](const HistoryEntry& entry) { return entry.source == source; });
}

std::optional<HistoryEntry> HistoryStore::last() const {
    if (_entries.empty()) return std::nullopt;
    return _entries.back();
}

} // namespace ot::core
