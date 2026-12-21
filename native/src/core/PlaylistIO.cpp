#include "core/PlaylistIO.h"

#include "core/MatchOverrides.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

namespace ot::core::playlistio {

using nlohmann::json;

namespace {

constexpr size_t kMaxImportBytes = 64ull * 1024 * 1024;
constexpr size_t kMaxPlaylistTracks = 50'000;

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string stripLineBreaks(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\r' || c == '\n') out.push_back(' ');
        else out.push_back(c);
    }
    return out;
}

std::string escapeXml(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default:
            if (static_cast<unsigned char>(c) >= 0x20 || c == '\t' || c == '\n' || c == '\r')
                out.push_back(c);
            break;
        }
    }
    return out;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string unescapeXml(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        const size_t semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(s[i]);
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (ent.size() >= 2 && ent[0] == '#') {
            uint32_t cp = 0;
            bool ok = false;
            if (ent[1] == 'x' || ent[1] == 'X') {
                const auto r = std::from_chars(ent.data() + 2, ent.data() + ent.size(), cp, 16);
                ok = r.ec == std::errc{} && r.ptr == ent.data() + ent.size();
            } else {
                const auto r = std::from_chars(ent.data() + 1, ent.data() + ent.size(), cp, 10);
                ok = r.ec == std::errc{} && r.ptr == ent.data() + ent.size();
            }
            if (ok && cp > 0 && cp <= 0x10FFFF) appendUtf8(out, cp);
            else out.append(s.substr(i, semi - i + 1));
        } else {
            // Unknown named entity: preserve literally without resolving anything external.
            out.append(s.substr(i, semi - i + 1));
        }
        i = semi;
    }
    return out;
}

std::string percentEncode(std::string_view s, bool keepSlashes) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                          c == '-' || c == '_' || c == '.' || c == '~' || (keepSlashes && (c == '/' || c == ':'));
        if (safe) out.push_back(static_cast<char>(c));
        else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string percentDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexVal(s[i + 1]);
            const int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string csvEscape(std::string_view cell) {
    std::string value(cell);
    // Neutralize spreadsheet formula injection (=, +, -, @, leading tab/CR).
    if (!value.empty() && (value[0] == '=' || value[0] == '+' || value[0] == '-' ||
                           value[0] == '@' || value[0] == '\t' || value[0] == '\r')) {
        value.insert(value.begin(), '\'');
    }
    bool quote = false;
    for (char c : value) {
        if (c == ',' || c == '"' || c == '\r' || c == '\n') {
            quote = true;
            break;
        }
    }
    if (!quote) return value;
    std::string out;
    out.reserve(value.size() + 4);
    out.push_back('"');
    for (char c : value) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string formatDurationShort(int64_t ms) {
    if (ms <= 0) return {};
    const int64_t sec = ms / 1000;
    const int64_t h = sec / 3600;
    const int64_t m = (sec % 3600) / 60;
    const int64_t s = sec % 60;
    char buf[32];
    if (h > 0) std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", static_cast<long long>(h),
                             static_cast<long long>(m), static_cast<long long>(s));
    else std::snprintf(buf, sizeof(buf), "%lld:%02lld", static_cast<long long>(m), static_cast<long long>(s));
    return buf;
}

std::string extractSpotifyUri(std::string_view text) {
    if (text.starts_with("spotify:track:") && text.size() > 14) return std::string(text);
    const std::string lower = lowerAscii(text);
    const size_t pos = lower.find("open.spotify.com/track/");
    if (pos == std::string::npos) return {};
    size_t start = pos + std::string_view("open.spotify.com/track/").size();
    size_t end = start;
    while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])))) ++end;
    if (end == start) return {};
    return "spotify:track:" + std::string(text.substr(start, end - start));
}

bool isHttpUrl(std::string_view s) {
    const std::string l = lowerAscii(s);
    return l.starts_with("https://") || l.starts_with("http://");
}

void assignBestId(TrackRow& row) {
    if (!row.id.empty()) return;
    if (!row.spotifyUri.empty()) row.id = row.spotifyUri;
    else if (!row.musicBrainzId.empty()) row.id = "mb:" + row.musicBrainzId;
    else if (!row.videoId.empty()) row.id = "yt:" + row.videoId;
    else if (!row.localPath.empty()) row.id = "local:" + importId(row.title.empty() ? row.localPath : row.title, row.artist);
    else if (!row.title.empty()) row.id = importId(row.title, row.artist);
}

std::string shorten(std::string_view s) {
    std::string out = stripLineBreaks(trim(s));
    if (out.size() > 96) out.resize(96);
    return out;
}

bool isReservedWindowsName(std::string_view stem) {
    const std::string l = lowerAscii(stem);
    if (l == "con" || l == "prn" || l == "aux" || l == "nul") return true;
    if (l.size() == 4 && (l.starts_with("com") || l.starts_with("lpt")) && l[3] >= '1' && l[3] <= '9')
        return true;
    return false;
}

std::string extractXmlTagValue(std::string_view block, std::string_view tag) {
    const std::string open = "<" + std::string(tag);
    const std::string close = "</" + std::string(tag) + ">";
    const std::string lowerBlock = lowerAscii(block);
    const std::string lowerOpen = lowerAscii(open);
    const std::string lowerClose = lowerAscii(close);
    size_t pos = lowerBlock.find(lowerOpen);
    if (pos == std::string::npos) return {};
    // Ensure exact tag name boundary.
    const size_t afterName = pos + lowerOpen.size();
    if (afterName >= block.size()) return {};
    const char next = block[afterName];
    if (next != '>' && next != ' ' && next != '\t' && next != '\r' && next != '\n' && next != '/') return {};
    const size_t gt = block.find('>', afterName);
    if (gt == std::string_view::npos || (gt > 0 && block[gt - 1] == '/')) return {};
    const size_t end = lowerBlock.find(lowerClose, gt + 1);
    if (end == std::string_view::npos) return {};
    return unescapeXml(trim(block.substr(gt + 1, end - (gt + 1))));
}

std::string jsonString(const json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

int64_t jsonInt64(const json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end()) return 0;
    if (it->is_number_integer()) return it->get<int64_t>();
    if (it->is_number_unsigned()) {
        const uint64_t v = it->get<uint64_t>();
        return v <= static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())
                   ? static_cast<int64_t>(v) : 0;
    }
    if (it->is_string()) return parseDurationMs(it->get_ref<const std::string&>(), true);
    return 0;
}

} // namespace

const char* extension(Format format) {
    switch (format) {
    case Format::M3U: return ".m3u8";
    case Format::CSV: return ".csv";
    case Format::XSPF: return ".xspf";
    case Format::JSON: return ".json";
    }
    return ".m3u8";
}

std::optional<Format> formatFromPath(const fs::path& path) {
    const std::string ext = lowerAscii(path.extension().string());
    if (ext == ".m3u" || ext == ".m3u8") return Format::M3U;
    if (ext == ".csv" || ext == ".tsv") return Format::CSV;
    if (ext == ".xspf") return Format::XSPF;
    if (ext == ".json") return Format::JSON;
    return std::nullopt;
}

Format sniffFormat(std::string_view text) {
    const std::string t = trim(text.substr(0, (std::min)(text.size(), size_t{512})));
    const std::string l = lowerAscii(t);
    if (l.starts_with("{") || l.starts_with("[")) return Format::JSON;
    if (l.starts_with("<?xml") || l.find("<playlist") != std::string::npos) return Format::XSPF;
    if (l.starts_with("#extm3u") || l.starts_with("#extinf")) return Format::M3U;
    return Format::CSV;
}

std::string decodeText(std::string_view bytes) {
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        return std::string(bytes.substr(3));
    }
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        // UTF-16 LE -> UTF-8
        std::string out;
        out.reserve(bytes.size());
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
            uint32_t u = static_cast<unsigned char>(bytes[i]) | (uint32_t(static_cast<unsigned char>(bytes[i + 1])) << 8);
            if (u >= 0xD800 && u <= 0xDBFF && i + 3 < bytes.size()) {
                uint32_t lo = static_cast<unsigned char>(bytes[i + 2]) |
                              (uint32_t(static_cast<unsigned char>(bytes[i + 3])) << 8);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    u = 0x10000 + (((u - 0xD800) << 10) | (lo - 0xDC00));
                    i += 2;
                }
            }
            appendUtf8(out, u);
        }
        return out;
    }
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFE &&
        static_cast<unsigned char>(bytes[1]) == 0xFF) {
        // UTF-16 BE -> UTF-8
        std::string out;
        out.reserve(bytes.size());
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
            uint32_t u = (uint32_t(static_cast<unsigned char>(bytes[i])) << 8) | static_cast<unsigned char>(bytes[i + 1]);
            if (u >= 0xD800 && u <= 0xDBFF && i + 3 < bytes.size()) {
                uint32_t lo = (uint32_t(static_cast<unsigned char>(bytes[i + 2])) << 8) |
                              static_cast<unsigned char>(bytes[i + 3]);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    u = 0x10000 + (((u - 0xD800) << 10) | (lo - 0xDC00));
                    i += 2;
                }
            }
            appendUtf8(out, u);
        }
        return out;
    }
    return std::string(bytes);
}

std::string importId(std::string_view title, std::string_view artist) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&h](std::string_view s) {
        for (unsigned char c : s) {
            h ^= static_cast<uint64_t>(std::tolower(c));
            h *= 1099511628211ull;
        }
    };
    mix(trim(title));
    mix("|");
    mix(trim(artist));
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string("import:") + buf;
}

std::string sanitizeWindowsFilename(std::string_view name) {
    std::string out;
    out.reserve(name.size() + 4);
    for (unsigned char c : name) {
        if (c < 0x20 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "playlist";
    // Check base name before first dot for Windows reserved device names.
    const size_t dot = out.find('.');
    const std::string_view stem = dot == std::string::npos ? std::string_view(out) : std::string_view(out).substr(0, dot);
    if (isReservedWindowsName(stem)) out.insert(out.begin(), '_');
    if (out.size() > 180) out.resize(180);
    return out;
}

std::string fileUri(std::string_view path) {
    if (path.empty()) return {};
    std::string normalized(path);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    if (!normalized.starts_with('/')) normalized.insert(normalized.begin(), '/');
    return "file://" + percentEncode(normalized, true);
}

std::string pathFromFileUri(std::string_view uri) {
    if (!lowerAscii(uri).starts_with("file://")) return {};
    std::string_view rest = uri.substr(7);
    if (lowerAscii(rest).starts_with("localhost/")) rest = rest.substr(9);
    std::string decoded = percentDecode(rest);
    // Strip leading slash on Windows drive letter paths: /C:/Music -> C:/Music
    if (decoded.size() >= 3 && decoded[0] == '/' &&
        std::isalpha(static_cast<unsigned char>(decoded[1])) && decoded[2] == ':') {
        decoded.erase(decoded.begin());
    }
    std::replace(decoded.begin(), decoded.end(), '/', '\\');
    return decoded;
}

std::string trackUrl(const TrackRow& row) {
    if (!row.spotifyUri.empty() && row.spotifyUri.starts_with("spotify:track:")) {
        return "https://open.spotify.com/track/" + row.spotifyUri.substr(14);
    }
    if (!row.musicBrainzId.empty()) {
        return "https://musicbrainz.org/recording/" + row.musicBrainzId;
    }
    if (!row.videoId.empty() && isValidYouTubeVideoId(row.videoId)) {
        return "https://www.youtube.com/watch?v=" + row.videoId;
    }
    if (row.id.starts_with("yt:") && isValidYouTubeVideoId(row.id.substr(3))) {
        return "https://www.youtube.com/watch?v=" + row.id.substr(3);
    }
    return {};
}

int64_t parseDurationMs(std::string_view text, bool millis) {
    const std::string t = trim(text);
    if (t.empty()) return 0;
    if (t.find(':') != std::string::npos) {
        std::vector<int64_t> parts;
        size_t start = 0;
        while (start < t.size()) {
            const size_t colon = t.find(':', start);
            const std::string_view seg = t.substr(start, colon == std::string::npos ? t.size() - start : colon - start);
            int64_t v = 0;
            const auto r = std::from_chars(seg.data(), seg.data() + seg.size(), v);
            if (r.ec != std::errc{} || r.ptr != seg.data() + seg.size() || v < 0) return 0;
            parts.push_back(v);
            if (colon == std::string::npos) break;
            start = colon + 1;
        }
        int64_t sec = 0;
        for (int64_t p : parts) sec = sec * 60 + p;
        return sec * 1000;
    }
    int64_t value = 0;
    const auto r = std::from_chars(t.data(), t.data() + t.size(), value);
    if (r.ec != std::errc{} || r.ptr != t.data() + t.size() || value <= 0) return 0;
    return millis ? value : value * 1000;
}

std::string writeM3u8(std::string_view name, const std::vector<TrackRow>& rows) {
    std::string out = "#EXTM3U\n";
    if (!name.empty()) out += "#PLAYLIST:" + stripLineBreaks(name) + "\n";
    for (const auto& row : rows) {
        const int64_t sec = row.durationMs > 0 ? (row.durationMs + 500) / 1000 : -1;
        const std::string label = row.artist.empty() ? stripLineBreaks(row.title)
                                                     : stripLineBreaks(row.artist) + " - " + stripLineBreaks(row.title);
        out += "#EXTINF:" + std::to_string(sec) + "," + label + "\n";
        if (!row.album.empty()) out += "#EXTALB:" + stripLineBreaks(row.album) + "\n";
        std::string loc = !row.localPath.empty() ? stripLineBreaks(row.localPath) : trackUrl(row);
        if (loc.empty()) {
            const std::string q = row.artist.empty() ? row.title : (row.artist + " " + row.title);
            loc = "https://music.youtube.com/search?q=" + percentEncode(q, false);
        }
        out += loc + "\n";
    }
    return out;
}

std::string writeCsv(const std::vector<TrackRow>& rows) {
    std::string out = "\xEF\xBB\xBF";
    out += "Title,Artists,Album,Duration,Duration (ms),Spotify URI,MusicBrainz ID,YouTube video ID,Added at,File\r\n";
    for (const auto& row : rows) {
        out += csvEscape(row.title) + ",";
        out += csvEscape(row.artist) + ",";
        out += csvEscape(row.album) + ",";
        out += csvEscape(formatDurationShort(row.durationMs)) + ",";
        out += csvEscape(row.durationMs > 0 ? std::to_string(row.durationMs) : "") + ",";
        out += csvEscape(row.spotifyUri) + ",";
        out += csvEscape(row.musicBrainzId) + ",";
        out += csvEscape(row.videoId) + ",";
        out += csvEscape(row.addedAtIso) + ",";
        out += csvEscape(row.localPath) + "\r\n";
    }
    return out;
}

std::string writeXspf(std::string_view name, const std::vector<TrackRow>& rows) {
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n";
    if (!name.empty()) out += "  <title>" + escapeXml(name) + "</title>\n";
    out += "  <trackList>\n";
    for (const auto& row : rows) {
        out += "    <track>\n";
        const std::string loc = !row.localPath.empty() ? fileUri(row.localPath) : trackUrl(row);
        if (!loc.empty()) out += "      <location>" + escapeXml(loc) + "</location>\n";
        if (!row.id.empty()) out += "      <identifier>" + escapeXml(row.id) + "</identifier>\n";
        if (!row.title.empty()) out += "      <title>" + escapeXml(row.title) + "</title>\n";
        if (!row.artist.empty()) out += "      <creator>" + escapeXml(row.artist) + "</creator>\n";
        if (!row.album.empty()) out += "      <album>" + escapeXml(row.album) + "</album>\n";
        if (row.durationMs > 0) out += "      <duration>" + std::to_string(row.durationMs) + "</duration>\n";
        out += "    </track>\n";
    }
    out += "  </trackList>\n</playlist>\n";
    return out;
}

std::string writeJson(std::string_view name, const std::vector<TrackRow>& rows) {
    json doc;
    doc["format"] = "omnitune.playlist";
    doc["version"] = 1;
    doc["name"] = name;
    json arr = json::array();
    for (const auto& row : rows) {
        json t;
        t["id"] = row.id;
        t["title"] = row.title;
        t["artist"] = row.artist;
        t["album"] = row.album;
        t["durationMs"] = row.durationMs;
        if (!row.spotifyUri.empty()) t["spotifyUri"] = row.spotifyUri;
        if (!row.musicBrainzId.empty()) t["musicBrainzId"] = row.musicBrainzId;
        if (!row.videoId.empty()) t["videoId"] = row.videoId;
        if (!row.addedAtIso.empty()) t["addedAt"] = row.addedAtIso;
        if (!row.localPath.empty()) t["file"] = row.localPath;
        if (!row.coverUrl.empty()) t["coverUrl"] = row.coverUrl;
        if (row.explicitContent) t["explicit"] = true;
        arr.push_back(std::move(t));
    }
    doc["tracks"] = std::move(arr);
    return doc.dump(2);
}

std::string write(Format format, std::string_view name, const std::vector<TrackRow>& rows) {
    switch (format) {
    case Format::M3U: return writeM3u8(name, rows);
    case Format::CSV: return writeCsv(rows);
    case Format::XSPF: return writeXspf(name, rows);
    case Format::JSON: return writeJson(name, rows);
    }
    return writeM3u8(name, rows);
}

bool writeFile(const fs::path& destination, Format format, std::string_view name,
               const std::vector<TrackRow>& rows, std::string* error) {
    const std::string data = write(format, name, rows);
    if (!writeFileUtf8(destination, data, /*withBom=*/false)) {
        if (error) *error = "Could not write playlist file";
        return false;
    }
    return true;
}

std::vector<std::vector<std::string>> readCsv(std::string_view text, char delimiter, char* detected) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }
    if (delimiter == 0) {
        const size_t eol = text.find('\n');
        const std::string_view first = text.substr(0, eol == std::string_view::npos ? text.size() : eol);
        auto countOutsideQuotes = [&](char delim) {
            bool q = false;
            size_t n = 0;
            for (char c : first) {
                if (c == '"') q = !q;
                else if (!q && c == delim) ++n;
            }
            return n;
        };
        const size_t commas = countOutsideQuotes(',');
        const size_t semis = countOutsideQuotes(';');
        const size_t tabs = countOutsideQuotes('\t');
        if (tabs > commas && tabs >= semis) delimiter = '\t';
        else if (semis > commas) delimiter = ';';
        else delimiter = ',';
    }
    if (detected) *detected = delimiter;

    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    field.push_back('"');
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                field.push_back(c);
            }
        } else {
            if (c == '"' && field.empty()) {
                quoted = true;
            } else if (c == delimiter) {
                row.push_back(std::move(field));
                field.clear();
            } else if (c == '\n') {
                row.push_back(std::move(field));
                field.clear();
                rows.push_back(std::move(row));
                row.clear();
            } else if (c != '\r') {
                field.push_back(c);
            }
        }
    }
    if (!field.empty() || !row.empty()) {
        row.push_back(std::move(field));
        rows.push_back(std::move(row));
    }
    return rows;
}

namespace {

ParsedPlaylist parseM3u(std::string_view text, const fs::path& baseDir) {
    ParsedPlaylist result;
    result.format = Format::M3U;
    result.dialect = "m3u8";
    bool hasExtInf = false;
    std::string pendingTitle;
    std::string pendingArtist;
    std::string pendingAlbum;
    int64_t pendingDurationMs = 0;
    int lineNo = 0;
    size_t start = 0;
    while (start < text.size() && result.tracks.size() < kMaxPlaylistTracks) {
        const size_t nl = text.find('\n', start);
        const std::string line = trim(text.substr(start, nl == std::string_view::npos ? text.size() - start : nl - start));
        ++lineNo;
        start = nl == std::string_view::npos ? text.size() : nl + 1;
        if (line.empty()) continue;
        if (line.starts_with("#PLAYLIST:")) {
            result.name = trim(line.substr(10));
            continue;
        }
        if (line.starts_with("#EXTALB:")) {
            pendingAlbum = trim(line.substr(8));
            continue;
        }
        if (line.starts_with("#EXTINF:")) {
            hasExtInf = true;
            pendingTitle.clear();
            pendingArtist.clear();
            pendingDurationMs = 0;
            const size_t comma = line.find(',');
            if (comma != std::string::npos) {
                const std::string_view durPart = std::string_view(line).substr(8, comma - 8);
                // Stop before any key="val" attribute
                const size_t sp = durPart.find(' ');
                const std::string_view secStr = sp == std::string_view::npos ? durPart : durPart.substr(0, sp);
                int64_t sec = 0;
                if (std::from_chars(secStr.data(), secStr.data() + secStr.size(), sec).ec == std::errc{} && sec > 0)
                    pendingDurationMs = sec * 1000;
                const std::string label = trim(line.substr(comma + 1));
                const size_t dash = label.find(" - ");
                if (dash != std::string::npos) {
                    pendingArtist = trim(label.substr(0, dash));
                    pendingTitle = trim(label.substr(dash + 3));
                } else {
                    pendingTitle = label;
                }
            }
            continue;
        }
        if (line.starts_with("#")) continue;

        TrackRow row;
        row.title = pendingTitle;
        row.artist = pendingArtist;
        row.album = pendingAlbum;
        row.durationMs = pendingDurationMs;
        if (const auto vid = parseYouTubeVideoId(line)) {
            row.videoId = *vid;
        } else if (const auto sp = extractSpotifyUri(line); !sp.empty()) {
            row.spotifyUri = sp;
        } else if (lowerAscii(line).starts_with("file://")) {
            row.localPath = pathFromFileUri(line);
        } else if (isHttpUrl(line)) {
            const std::string l = lowerAscii(line);
            if (l.find("musicbrainz.org/recording/") != std::string::npos) {
                const size_t p = l.find("/recording/") + 11;
                row.musicBrainzId = line.substr(p, 36);
            } else if (!hasExtInf) {
                result.problems.push_back({lineNo, shorten(line)});
                pendingTitle.clear(); pendingArtist.clear(); pendingAlbum.clear(); pendingDurationMs = 0; hasExtInf = false;
                continue;
            }
        } else {
            fs::path p(ot::core::toWide(line));
            if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
            const auto u8 = p.u8string();
            row.localPath.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
            if (row.title.empty()) {
                const auto stem = p.stem().u8string();
                row.title.assign(reinterpret_cast<const char*>(stem.data()), stem.size());
            }
        }
        if (row.title.empty() && row.videoId.empty() && row.spotifyUri.empty() &&
            row.musicBrainzId.empty() && row.localPath.empty()) {
            result.problems.push_back({lineNo, shorten(line)});
        } else {
            assignBestId(row);
            result.tracks.push_back(std::move(row));
        }
        pendingTitle.clear(); pendingArtist.clear(); pendingAlbum.clear(); pendingDurationMs = 0; hasExtInf = false;
    }
    return result;
}

ParsedPlaylist parseCsv(std::string_view text) {
    ParsedPlaylist result;
    result.format = Format::CSV;
    const auto table = readCsv(text);
    if (table.empty()) return result;

    auto normHeader = [](std::string_view s) {
        std::string out;
        for (unsigned char c : s) {
            if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
        }
        return out;
    };

    const auto& hdr = table.front();
    int colTitle = -1, colArtist = -1, colAlbum = -1, colDurMs = -1, colDur = -1;
    int colSpotify = -1, colMb = -1, colYt = -1, colAdded = -1, colFile = -1;
    bool hasExportifyUri = false, hasTuneMyMusicId = false, hasOmniTuneCols = false;
    for (size_t i = 0; i < hdr.size(); ++i) {
        const std::string h = normHeader(hdr[i]);
        const int idx = static_cast<int>(i);
        if (colTitle < 0 && (h == "title" || h == "trackname" || h == "track" || h == "song" || h == "name")) colTitle = idx;
        else if (colArtist < 0 && (h == "artists" || h == "artist" || h == "artistname" || h == "artistnames" || h == "creator")) colArtist = idx;
        else if (colAlbum < 0 && (h == "album" || h == "albumname" || h == "release")) colAlbum = idx;
        else if (colDurMs < 0 && (h == "durationms" || h == "trackdurationms" || h == "lengthms")) colDurMs = idx;
        else if (colDur < 0 && (h == "duration" || h == "length" || h == "time")) colDur = idx;
        else if (colSpotify < 0 && (h == "spotifyuri" || h == "trackuri" || h == "spotifyid" || h == "uri" || h == "spotifytrackuri")) {
            colSpotify = idx;
            if (h == "trackuri") hasExportifyUri = true;
            if (h == "spotifyid") hasTuneMyMusicId = true;
        } else if (colMb < 0 && (h == "musicbrainzid" || h == "mbid")) {
            colMb = idx;
            hasOmniTuneCols = true;
        } else if (colYt < 0 && (h == "youtubevideoid" || h == "videoid" || h == "youtubeid" || h == "youtube")) {
            colYt = idx;
            hasOmniTuneCols = true;
        } else if (colAdded < 0 && (h == "addedat" || h == "dateadded")) colAdded = idx;
        else if (colFile < 0 && (h == "file" || h == "filepath" || h == "path" || h == "localpath")) colFile = idx;
    }

    if (hasOmniTuneCols) result.dialect = "omnitune";
    else if (hasExportifyUri) result.dialect = "exportify";
    else if (hasTuneMyMusicId) result.dialect = "tunemymusic";
    else if (colTitle >= 0 && colArtist >= 0 && hdr.size() <= 5) result.dialect = "soundiiz";
    else result.dialect = "generic";

    auto cell = [](const std::vector<std::string>& r, int idx) -> std::string {
        if (idx < 0 || static_cast<size_t>(idx) >= r.size()) return {};
        std::string v = trim(r[static_cast<size_t>(idx)]);
        // Strip leading apostrophe added by formula neutralization on export.
        if (v.size() >= 2 && v[0] == '\'' && (v[1] == '=' || v[1] == '+' || v[1] == '-' || v[1] == '@')) {
            v.erase(v.begin());
        }
        return v;
    };

    for (size_t i = 1; i < table.size() && result.tracks.size() < kMaxPlaylistTracks; ++i) {
        const auto& r = table[i];
        bool allEmpty = true;
        for (const auto& c : r) if (!trim(c).empty()) { allEmpty = false; break; }
        if (allEmpty) continue;

        TrackRow row;
        row.title = cell(r, colTitle);
        row.artist = cell(r, colArtist);
        // Normalize Exportify multi-artist ';' separator visually only when keeping raw is fine.
        row.album = cell(r, colAlbum);
        if (colDurMs >= 0) row.durationMs = parseDurationMs(cell(r, colDurMs), true);
        if (row.durationMs <= 0 && colDur >= 0) row.durationMs = parseDurationMs(cell(r, colDur), false);
        const std::string spRaw = cell(r, colSpotify);
        if (!spRaw.empty()) {
            const auto uri = extractSpotifyUri(spRaw);
            if (!uri.empty()) row.spotifyUri = uri;
            else if (spRaw.size() == 22 && std::all_of(spRaw.begin(), spRaw.end(),
                     [](unsigned char c) { return std::isalnum(c); })) {
                row.spotifyUri = "spotify:track:" + spRaw;
            }
        }
        row.musicBrainzId = cell(r, colMb);
        const std::string ytRaw = cell(r, colYt);
        if (!ytRaw.empty()) {
            if (const auto vid = parseYouTubeVideoId(ytRaw)) row.videoId = *vid;
        }
        row.addedAtIso = cell(r, colAdded);
        row.localPath = cell(r, colFile);

        if (row.title.empty() && row.spotifyUri.empty() && row.videoId.empty() && row.localPath.empty()) {
            result.problems.push_back({static_cast<int>(i + 1), shorten(r.empty() ? "" : r.front())});
            continue;
        }
        assignBestId(row);
        result.tracks.push_back(std::move(row));
    }
    return result;
}

ParsedPlaylist parseXspf(std::string_view text) {
    ParsedPlaylist result;
    result.format = Format::XSPF;
    result.dialect = "xspf";

    // Strict XXE-free security gate: reject any DOCTYPE or ENTITY declarations outright.
    const std::string lower = lowerAscii(text);
    if (lower.find("<!doctype") != std::string::npos || lower.find("<!entity") != std::string::npos) {
        result.ok = false;
        result.error = "Rejected XSPF file containing DOCTYPE or ENTITY declaration";
        return result;
    }

    // Extract optional playlist-level title before <trackList>.
    const size_t trackListPos = lower.find("<tracklist");
    if (trackListPos != std::string::npos) {
        result.name = extractXmlTagValue(text.substr(0, trackListPos), "title");
    }

    size_t search = trackListPos == std::string::npos ? 0 : trackListPos;
    int trackNum = 0;
    while (search < text.size() && result.tracks.size() < kMaxPlaylistTracks) {
        const size_t open = lower.find("<track", search);
        if (open == std::string::npos) break;
        const size_t after = open + 6;
        if (after >= text.size() || (text[after] != '>' && text[after] != ' ' && text[after] != '\t' &&
                                     text[after] != '\r' && text[after] != '\n')) {
            search = after;
            continue;
        }
        const size_t gt = text.find('>', after);
        if (gt == std::string::npos) break;
        const size_t close = lower.find("</track>", gt + 1);
        if (close == std::string::npos) break;
        ++trackNum;
        const std::string_view block = text.substr(gt + 1, close - (gt + 1));
        search = close + 8;

        TrackRow row;
        row.title = extractXmlTagValue(block, "title");
        row.artist = extractXmlTagValue(block, "creator");
        row.album = extractXmlTagValue(block, "album");
        row.durationMs = parseDurationMs(extractXmlTagValue(block, "duration"), true);
        const std::string ident = extractXmlTagValue(block, "identifier");
        const std::string loc = extractXmlTagValue(block, "location");
        for (const std::string& ref : {ident, loc}) {
            if (ref.empty()) continue;
            if (row.spotifyUri.empty()) row.spotifyUri = extractSpotifyUri(ref);
            if (row.videoId.empty()) {
                if (const auto vid = parseYouTubeVideoId(ref)) row.videoId = *vid;
            }
            if (row.localPath.empty() && lowerAscii(ref).starts_with("file://"))
                row.localPath = pathFromFileUri(ref);
        }
        if (row.title.empty() && row.spotifyUri.empty() && row.videoId.empty() && row.localPath.empty()) {
            result.problems.push_back({trackNum, shorten(loc.empty() ? ident : loc)});
            continue;
        }
        assignBestId(row);
        result.tracks.push_back(std::move(row));
    }
    return result;
}

ParsedPlaylist parseJson(std::string_view text) {
    ParsedPlaylist result;
    result.format = Format::JSON;
    const json parsed = json::parse(text, nullptr, false);
    if (parsed.is_discarded()) {
        result.ok = false;
        result.error = "Invalid JSON playlist file";
        return result;
    }

    const json* arr = nullptr;
    if (parsed.is_object()) {
        const std::string fmt = jsonString(parsed, "format");
        if (fmt == "shadetube.playlist") result.dialect = "shadetube";
        else if (fmt == "omnitune.playlist") result.dialect = "omnitune";
        else result.dialect = "generic";
        result.name = jsonString(parsed, "name");
        if (result.name.empty()) result.name = jsonString(parsed, "title");
        const auto it = parsed.find("tracks");
        if (it != parsed.end() && it->is_array()) arr = &(*it);
    } else if (parsed.is_array()) {
        result.dialect = "generic";
        arr = &parsed;
    }
    if (!arr) {
        result.ok = false;
        result.error = "JSON playlist does not contain a tracks array";
        return result;
    }

    int idx = 0;
    for (const auto& item : *arr) {
        ++idx;
        if (!item.is_object() || result.tracks.size() >= kMaxPlaylistTracks) continue;
        TrackRow row;
        row.id = jsonString(item, "id");
        row.title = jsonString(item, "title");
        if (row.title.empty()) row.title = jsonString(item, "name");
        row.artist = jsonString(item, "artist");
        if (row.artist.empty()) {
            const auto artistsIt = item.find("artists");
            if (artistsIt != item.end() && artistsIt->is_array()) {
                for (const auto& a : *artistsIt) {
                    std::string name = a.is_string() ? a.get<std::string>() : jsonString(a, "name");
                    if (name.empty()) continue;
                    if (!row.artist.empty()) row.artist += ", ";
                    row.artist += name;
                }
            }
        }
        row.album = jsonString(item, "album");
        row.durationMs = jsonInt64(item, "durationMs");
        if (row.durationMs <= 0) row.durationMs = jsonInt64(item, "duration");
        row.spotifyUri = jsonString(item, "spotifyUri");
        if (row.spotifyUri.empty() && row.id.starts_with("spotify:track:")) row.spotifyUri = row.id;
        row.musicBrainzId = jsonString(item, "musicBrainzId");
        const std::string vidRaw = jsonString(item, "videoId");
        if (!vidRaw.empty()) {
            if (const auto vid = parseYouTubeVideoId(vidRaw)) row.videoId = *vid;
        }
        row.addedAtIso = jsonString(item, "addedAt");
        row.localPath = jsonString(item, "file");
        if (row.localPath.empty()) row.localPath = jsonString(item, "localPath");
        row.coverUrl = jsonString(item, "coverUrl");
        if (const auto ex = item.find("explicit"); ex != item.end() && ex->is_boolean())
            row.explicitContent = ex->get<bool>();
        if (row.title.empty() && row.spotifyUri.empty() && row.videoId.empty() && row.localPath.empty()) {
            result.problems.push_back({idx, shorten(row.id)});
            continue;
        }
        assignBestId(row);
        result.tracks.push_back(std::move(row));
    }
    return result;
}

} // namespace

ParsedPlaylist parse(std::string_view rawBytes, Format format, const fs::path& baseDir) {
    if (rawBytes.size() > kMaxImportBytes) {
        ParsedPlaylist err;
        err.ok = false;
        err.format = format;
        err.error = "Playlist file exceeds maximum size limit";
        return err;
    }
    const std::string text = decodeText(rawBytes);
    switch (format) {
    case Format::M3U: return parseM3u(text, baseDir);
    case Format::CSV: return parseCsv(text);
    case Format::XSPF: return parseXspf(text);
    case Format::JSON: return parseJson(text);
    }
    return parseCsv(text);
}

ParsedPlaylist parseFile(const fs::path& file) {
    ParsedPlaylist err;
    std::error_code ec;
    const auto sz = fs::file_size(file, ec);
    if (ec) {
        err.ok = false;
        err.error = "Could not stat playlist file";
        return err;
    }
    if (sz > kMaxImportBytes) {
        err.ok = false;
        err.error = "Playlist file exceeds maximum size limit";
        return err;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        err.ok = false;
        err.error = "Could not open playlist file";
        return err;
    }
    const std::string raw{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const std::string decoded = decodeText(raw);
    const Format fmt = formatFromPath(file).value_or(sniffFormat(decoded));
    auto parsed = parse(decoded, fmt, file.parent_path());
    if (parsed.name.empty()) {
        const auto stem = file.stem().u8string();
        parsed.name.assign(reinterpret_cast<const char*>(stem.data()), stem.size());
    }
    return parsed;
}

} // namespace ot::core::playlistio
