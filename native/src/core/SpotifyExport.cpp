#include "core/SpotifyExport.h"

#include "core/PlaylistIO.h"
#include "core/SafeZip.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace ot::core::spotify_export {

using nlohmann::json;

namespace {

constexpr size_t kMaxJsonBytes = 64ull * 1024 * 1024;
constexpr size_t kMaxDirFiles = 4'000;

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view baseName(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string trim(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string formDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexVal(s[i + 1]);
            const int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(s[i]);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string jsonText(const json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

bool isPlaylistFilename(std::string_view baseLower) {
    return baseLower.starts_with("playlist") && baseLower.ends_with(".json");
}

void parseYourLibrary(const json& doc, Library& into) {
    if (const auto it = doc.find("tracks"); it != doc.end() && it->is_array()) {
        for (const auto& t : *it) {
            if (!t.is_object()) continue;
            Song s;
            s.title = trim(jsonText(t, "track"));
            s.artist = trim(jsonText(t, "artist"));
            s.album = trim(jsonText(t, "album"));
            s.spotifyUri = trim(jsonText(t, "uri"));
            if (s.title.empty() && s.spotifyUri.empty()) continue;
            s.id = s.spotifyUri.starts_with("spotify:track:") ? s.spotifyUri
                                                              : playlistio::importId(s.title, s.artist);
            into.liked.push_back(std::move(s));
        }
    }
    if (const auto it = doc.find("albums"); it != doc.end() && it->is_array()) {
        for (const auto& a : *it) {
            if (!a.is_object()) continue;
            Album alb;
            alb.title = trim(jsonText(a, "album"));
            alb.artist = trim(jsonText(a, "artist"));
            alb.uri = trim(jsonText(a, "uri"));
            if (!alb.title.empty() || !alb.uri.empty()) into.albums.push_back(std::move(alb));
        }
    }
    if (const auto it = doc.find("artists"); it != doc.end() && it->is_array()) {
        for (const auto& a : *it) {
            if (!a.is_object()) continue;
            Artist art;
            art.name = trim(jsonText(a, "name"));
            art.uri = trim(jsonText(a, "uri"));
            if (!art.name.empty() || !art.uri.empty()) into.artists.push_back(std::move(art));
        }
    }
}

void parsePlaylistDoc(const json& doc, Library& into) {
    const auto listIt = doc.find("playlists");
    if (listIt == doc.end() || !listIt->is_array()) return;
    for (const auto& pl : *listIt) {
        if (!pl.is_object()) continue;
        Playlist p;
        p.name = trim(jsonText(pl, "name"));
        if (p.name.empty()) p.name = "Imported Playlist";
        p.description = trim(jsonText(pl, "description"));
        if (const auto items = pl.find("items"); items != pl.end() && items->is_array()) {
            for (const auto& item : *items) {
                if (!item.is_object()) {
                    ++p.skipped;
                    continue;
                }
                const std::string addedDate = jsonText(item, "addedDate");
                if (const auto trIt = item.find("track"); trIt != item.end() && trIt->is_object()) {
                    Song s;
                    s.title = trim(jsonText(*trIt, "trackName"));
                    s.artist = trim(jsonText(*trIt, "artistName"));
                    s.album = trim(jsonText(*trIt, "albumName"));
                    s.spotifyUri = trim(jsonText(*trIt, "trackUri"));
                    s.addedDate = addedDate;
                    if (s.title.empty()) {
                        ++p.skipped;
                        continue;
                    }
                    s.id = s.spotifyUri.starts_with("spotify:track:") ? s.spotifyUri
                                                                      : playlistio::importId(s.title, s.artist);
                    p.songs.push_back(std::move(s));
                } else if (const auto locIt = item.find("localTrack"); locIt != item.end() && locIt->is_object()) {
                    const std::string uri = jsonText(*locIt, "uri");
                    if (auto song = parseLocalSongUri(uri)) {
                        song->addedDate = addedDate;
                        p.songs.push_back(std::move(*song));
                    } else {
                        ++p.skipped;
                    }
                } else {
                    // Podcast episodes / audiobooks / unknown entries are counted as skipped.
                    ++p.skipped;
                }
            }
        }
        into.playlists.push_back(std::move(p));
    }
}

void parseFollowDoc(const json& doc, Library& into) {
    // Spotify export Follow.json has "userFollows" / "artists" array of strings or objects.
    std::unordered_set<std::string> seen;
    for (const auto& a : into.artists) seen.insert(lowerAscii(a.name));
    auto consume = [&](const json& arr) {
        for (const auto& entry : arr) {
            std::string name;
            std::string uri;
            if (entry.is_string()) name = trim(entry.get<std::string>());
            else if (entry.is_object()) {
                name = trim(jsonText(entry, "name"));
                uri = trim(jsonText(entry, "uri"));
            }
            if (name.empty()) continue;
            const std::string key = lowerAscii(name);
            if (seen.insert(key).second) into.artists.push_back({std::move(name), std::move(uri)});
        }
    };
    if (const auto it = doc.find("userFollows"); it != doc.end() && it->is_array()) consume(*it);
    if (const auto it = doc.find("artists"); it != doc.end() && it->is_array()) consume(*it);
}

void collectJsonFiles(const fs::path& dir, std::vector<fs::path>& out, size_t maxDepth) {
    if (maxDepth == 0 || out.size() >= kMaxDirFiles) return;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && out.size() < kMaxDirFiles; it.increment(ec)) {
        if (ec) break;
        const auto& p = it->path();
        std::error_code typeEc;
        if (it->is_directory(typeEc) && !typeEc) {
            collectJsonFiles(p, out, maxDepth - 1);
        } else if (it->is_regular_file(typeEc) && !typeEc) {
            if (lowerAscii(p.extension().string()) == ".json") out.push_back(p);
        }
    }
}

} // namespace

std::optional<Song> parseLocalSongUri(std::string_view uri) {
    if (!uri.starts_with("spotify:local:")) return std::nullopt;
    std::string_view rest = uri.substr(14);
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (parts.size() < 5) {
        const size_t colon = rest.find(':', start);
        if (colon == std::string_view::npos) {
            parts.push_back(rest.substr(start));
            break;
        }
        parts.push_back(rest.substr(start, colon - start));
        start = colon + 1;
    }
    if (parts.size() < 3) return std::nullopt;
    Song s;
    s.artist = trim(formDecode(parts[0]));
    s.album = trim(formDecode(parts[1]));
    s.title = trim(formDecode(parts[2]));
    if (s.title.empty()) return std::nullopt;
    if (parts.size() >= 4) {
        int64_t sec = 0;
        const auto r = std::from_chars(parts[3].data(), parts[3].data() + parts[3].size(), sec);
        if (r.ec == std::errc{} && sec > 0) s.durationMs = sec * 1000;
    }
    s.isLocal = true;
    s.id = playlistio::importId(s.title, s.artist);
    return s;
}

bool parseDocument(std::string_view fileName, std::string_view jsonText, Library& into) {
    const std::string base = lowerAscii(baseName(fileName));
    const bool isLibrary = (base == "yourlibrary.json");
    const bool isPlaylist = isPlaylistFilename(base);
    const bool isFollow = (base == "follow.json");
    if (!isLibrary && !isPlaylist && !isFollow) {
        if (base.ends_with(".json")) ++into.otherFiles;
        return false;
    }
    if (jsonText.size() > kMaxJsonBytes) return false;
    const std::string clean = playlistio::decodeText(jsonText);
    const json doc = json::parse(clean, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;

    if (isLibrary) {
        if (!doc.contains("tracks") && !doc.contains("albums") && !doc.contains("artists")) return false;
        parseYourLibrary(doc, into);
        ++into.documents;
        return true;
    }
    if (isPlaylist) {
        if (!doc.contains("playlists")) return false;
        parsePlaylistDoc(doc, into);
        ++into.documents;
        return true;
    }
    if (isFollow) {
        if (!doc.contains("userFollows") && !doc.contains("artists")) return false;
        parseFollowDoc(doc, into);
        ++into.documents;
        return true;
    }
    return false;
}

Library readZipBuffer(const void* data, size_t size) {
    Library lib;
    const SafeZipStats stats = visitSafeZipBuffer(
        data, size,
        [](std::string_view name) { return lowerAscii(name).ends_with(".json"); },
        [&](std::string_view name, std::string contents) { parseDocument(name, contents, lib); });
    lib.rejectedZipPaths += static_cast<int>(stats.rejectedPaths);
    if (stats.openFailed) {
        lib.ok = false;
        lib.error = stats.error;
    }
    return lib;
}

Library readFiles(const std::vector<fs::path>& files) {
    Library lib;
    for (const auto& file : files) {
        std::error_code ec;
        if (!fs::exists(file, ec)) continue;
        if (fs::is_directory(file, ec)) {
            std::vector<fs::path> jsons;
            collectJsonFiles(file, jsons, 4);
            for (const auto& jp : jsons) {
                std::error_code szEc;
                if (fs::file_size(jp, szEc) > kMaxJsonBytes || szEc) continue;
                std::ifstream in(jp, std::ios::binary);
                if (!in) continue;
                const std::string contents{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                const auto name = jp.filename().u8string();
                parseDocument(std::string_view(reinterpret_cast<const char*>(name.data()), name.size()), contents, lib);
            }
            continue;
        }
        const std::string ext = lowerAscii(file.extension().string());
        if (ext == ".zip") {
            const SafeZipStats stats = visitSafeZipEntries(
                file,
                [](std::string_view name) { return lowerAscii(name).ends_with(".json"); },
                [&](std::string_view name, std::string contents) { parseDocument(name, contents, lib); });
            lib.rejectedZipPaths += static_cast<int>(stats.rejectedPaths);
            if (stats.openFailed) {
                lib.ok = false;
                lib.error = stats.error;
                return lib;
            }
        } else if (ext == ".json") {
            std::error_code szEc;
            if (fs::file_size(file, szEc) > kMaxJsonBytes || szEc) continue;
            std::ifstream in(file, std::ios::binary);
            if (!in) continue;
            const std::string contents{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            const auto name = file.filename().u8string();
            parseDocument(std::string_view(reinterpret_cast<const char*>(name.data()), name.size()), contents, lib);
        }
    }
    if (lib.documents == 0 && lib.ok) {
        lib.ok = false;
        lib.error = "No Spotify library documents (YourLibrary.json / Playlist*.json) were found.";
    }
    return lib;
}

std::string dedupKey(const Song& song) {
    if (!song.spotifyUri.empty() && song.spotifyUri.starts_with("spotify:track:")) {
        return lowerAscii(song.spotifyUri);
    }
    return playlistio::importId(song.title, song.artist);
}

std::vector<Song> distinctSongs(const Library& lib, std::vector<size_t>& likedIdx,
                                std::vector<std::vector<size_t>>& playlistIdx) {
    std::vector<Song> out;
    std::unordered_map<std::string, size_t> seen;
    auto indexOf = [&](const Song& s) -> size_t {
        const std::string k = dedupKey(s);
        if (const auto it = seen.find(k); it != seen.end()) return it->second;
        const size_t idx = out.size();
        seen.emplace(k, idx);
        out.push_back(s);
        return idx;
    };
    likedIdx.clear();
    likedIdx.reserve(lib.liked.size());
    for (const auto& s : lib.liked) likedIdx.push_back(indexOf(s));

    playlistIdx.clear();
    playlistIdx.reserve(lib.playlists.size());
    for (const auto& p : lib.playlists) {
        std::vector<size_t> indices;
        indices.reserve(p.songs.size());
        for (const auto& s : p.songs) indices.push_back(indexOf(s));
        playlistIdx.push_back(std::move(indices));
    }
    return out;
}

} // namespace ot::core::spotify_export
