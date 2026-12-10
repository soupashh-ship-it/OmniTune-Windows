#include "core/HistoryStore.h"

#include "core/Log.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace ot::core {

using nlohmann::json;

namespace {

// Minimal RFC 4180 field splitter: handles quoted fields with embedded commas and doubled quotes.
std::vector<std::string> splitCsvLine(std::string_view line) {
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
        } else if (c == ',') {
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
    auto number = [&](const char* key) {
        const auto it = value.find(key);
        return it != value.end() && it->is_number() ? it->get<int64_t>() : 0;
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
    std::ifstream in(file, std::ios::binary);
    if (!in) return 0;

    const auto bom = [](std::string line) {
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);
        return line;
    };

    std::string headerLine;
    if (!std::getline(in, headerLine)) return 0;
    const std::vector<std::string> header = splitCsvLine(bom(headerLine));

    int artistColumn = fieldIndex(header, "artist");
    int albumColumn = fieldIndex(header, "album");
    int trackColumn = fieldIndex(header, "track");
    int timeColumn = fieldIndex(header, "uts");
    if (artistColumn < 0 || trackColumn < 0) return 0;   // not a last.fm export

    std::size_t added = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line == "\r") continue;
        const std::vector<std::string> fields = splitCsvLine(line);
        auto at = [&](int index) -> std::string {
            return index >= 0 && index < static_cast<int>(fields.size()) ? fields[static_cast<std::size_t>(index)]
                                                                        : std::string();
        };

        HistoryEntry entry;
        entry.artistName = at(artistColumn);
        entry.albumName = at(albumColumn);
        entry.trackName = at(trackColumn);
        entry.source = std::string(source);
        if (const std::string timestamp = at(timeColumn); !timestamp.empty()) {
            try {
                entry.startedAtUnix = std::stoll(timestamp);
            } catch (...) {
                entry.startedAtUnix = 0;
            }
        }
        // v0.2.1 keys imported rows by source so a re-import can be removed as a unit.
        entry.trackId = "import:" + entry.source + ":" + std::to_string(entry.startedAtUnix);
        _entries.push_back(std::move(entry));
        ++added;
    }
    return added;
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
