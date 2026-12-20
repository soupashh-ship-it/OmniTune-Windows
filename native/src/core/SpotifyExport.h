// Spotify Data Export ZIP / JSON importer (Wave 1B D3-09).
// Parses official `my_spotify_data.zip` documents in memory via SafeZip (zero disk extraction):
//   - YourLibrary.json  (tracks, albums, artists)
//   - Playlist*.json    (name, description, track items, spotify:local:... URIs)
//   - Follow.json       (followed artists / userFollows)
// Pure core module: no UI, no network.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core::spotify_export {

namespace fs = std::filesystem;

struct Song {
    std::string id;        // spotify:track:... or import:<fnv1a>
    std::string spotifyUri;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
    std::string addedDate;
    bool isLocal = false;
};

struct Playlist {
    std::string name;
    std::string description;
    std::vector<Song> songs;
    int skipped = 0;
};

struct Album {
    std::string title;
    std::string artist;
    std::string uri;
};

struct Artist {
    std::string name;
    std::string uri;
};

struct Library {
    std::vector<Song> liked;
    std::vector<Playlist> playlists;
    std::vector<Album> albums;
    std::vector<Artist> artists;
    int documents = 0;
    int otherFiles = 0;
    int rejectedZipPaths = 0;
    bool ok = true;
    std::string error;

    bool empty() const {
        return liked.empty() && playlists.empty() && albums.empty() && artists.empty();
    }
    size_t playlistSongs() const {
        size_t n = 0;
        for (const auto& p : playlists) n += p.songs.size();
        return n;
    }
};

// Decodes "spotify:local:Daft+Punk:Discovery:One+More+Time:320" -> Song.
std::optional<Song> parseLocalSongUri(std::string_view uri);

// Parses a single Spotify export JSON document identified by its file/entry name.
bool parseDocument(std::string_view fileName, std::string_view jsonText, Library& into);

// Reads one or more picked files (.zip, .json, or directory) safely in memory.
Library readFiles(const std::vector<fs::path>& files);

// Reads from an in-memory ZIP buffer (used by tests).
Library readZipBuffer(const void* data, size_t size);

// Deduplicates songs by Spotify URI (or normalized title|artist for local/unnamed rows).
std::vector<Song> distinctSongs(const Library& lib, std::vector<size_t>& likedIdx,
                                std::vector<std::vector<size_t>>& playlistIdx);

// Canonical idempotency key for deduplicating tracks on re-import.
std::string dedupKey(const Song& song);

// D3-09: Upfront catalog pre-matching before import finalization.
struct PreMatchResult {
    std::string songId;
    std::string matchedVideoId;
    std::string matchedTitle;
    int confidence = 0; // 0..100
    bool matched = false;
};

struct PreMatchSummary {
    std::size_t total = 0;
    std::size_t matched = 0;
    std::size_t unmatched = 0;
    std::vector<PreMatchResult> results;
};

using CatalogMatcher = std::function<std::optional<PreMatchResult>(const Song&)>;

PreMatchSummary preMatchCatalog(const Library& lib, const CatalogMatcher& matcher, std::size_t maxItems = 500);

// D3-09: Dedicated atomic store for imported saved albums & followed artists.
class SavedLibraryCatalogStore {
public:
    explicit SavedLibraryCatalogStore(fs::path path = {});

    bool load();
    bool save() const;
    std::size_t mergeFrom(const Library& lib);

    const std::vector<Album>& albums() const { return _albums; }
    const std::vector<Artist>& artists() const { return _artists; }
    void clear();

private:
    fs::path _path;
    std::vector<Album> _albums;
    std::vector<Artist> _artists;
};

} // namespace ot::core::spotify_export
