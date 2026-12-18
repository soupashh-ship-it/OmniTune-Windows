// Source-independent catalog models shared across Spotify, YouTube Music, MusicBrainz, local library, and UI.
#pragma once

#include "core/ContentFilter.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::catalog {

using ArtistRef = ot::core::ArtistRef;

struct Image {
    std::string url;
    int width = 0;
    int height = 0;
};

// Selects the smallest image with width >= minWidth, else the largest available. Returns nullptr when empty.
const Image* pickImage(const std::vector<Image>& images, int minWidth);

// Standard Cover Art Archive thumbnail URLs (250 / 500 / 1200) for a MusicBrainz release-group MBID.
std::vector<Image> coverArt(const std::string& releaseGroupId);

struct AlbumRef {
    std::string id;
    std::string name;
    std::vector<Image> images;
};

struct Track {
    std::string id;             // spotify:track:<id>, yt:<videoId>, local:<sha256>, or MBID
    std::string videoId;        // resolved/known YouTube video ID if any
    std::string localPath;      // populated ONLY when a verified local audio file exists on disk
    std::string name;
    std::vector<ArtistRef> artists;
    AlbumRef album;
    int durationMs = 0;
    int trackNumber = 0;
    int64_t addedAt = 0;
    int64_t listenCount = 0;
    std::string uid;            // playlist item row UID (needed for removeFromPlaylist / moveItemsInPlaylist)
    bool explicitContent = false;
    bool playable = true;
    bool recommended = false;
    bool queued = false;
    bool isAiMarked = false;

    std::string artistLine() const;
    // Cloud tracks remain non-playable locally until bound to an actual audio file path.
    bool isLocallyPlayable() const { return !localPath.empty(); }
};

struct Artist {
    std::string id;
    std::string name;
    std::string type;
    std::string country;
    std::string disambiguation;
    std::string beginYear;
    std::vector<std::string> tags;
    std::vector<Image> images;
    int64_t listenCount = 0;
};

struct Album {
    std::string id;
    std::string releaseId;
    std::string name;
    std::string primaryType;
    std::vector<std::string> secondaryTypes;
    std::vector<ArtistRef> artists;
    std::vector<Image> images;
    std::string firstReleaseDate;
    std::string label;
    int totalTracks = 0;
    std::vector<Track> tracks;

    std::string year() const { return firstReleaseDate.size() >= 4 ? firstReleaseDate.substr(0, 4) : firstReleaseDate; }
};

struct Playlist {
    std::string id;
    std::string name;
    std::string description;
    std::vector<Image> images;
    int totalTracks = 0;
    int64_t createdAt = 0;
    bool countKnown = true;
    std::string ownerId;
    std::string ownerName;
    bool editable = false;
    bool owned = false;
};

struct PodcastShow {
    std::string id;
    std::string name;
    std::string publisher;
    std::string description;
    std::vector<Image> images;
    std::string mediaType;
    std::string rssUrl;
};

struct Profile {
    std::string id;
    std::string name;
    std::string username;
    std::vector<Image> images;
    int64_t followers = -1;
    int64_t following = -1;
    int publicPlaylists = -1;
    bool verified = false;
};

struct CardItem {
    enum class Kind { Track, Album, Artist, Playlist, Show };
    Kind kind = Kind::Album;
    std::string id;
    std::string title;
    std::string subtitle;
    std::vector<Image> images;
    Track track;
    std::vector<ArtistRef> artists;
};

struct Shelf {
    std::string title;
    std::string label;
    std::vector<CardItem> items;
    std::string id;
};

struct ArtistLink {
    std::string kind;
    std::string url;
};

struct ArtistPick {
    CardItem item;
    std::string comment;
};

struct CityListeners {
    std::string city;
    std::string country;
    int64_t listeners = 0;
};

struct Concert {
    std::string id;
    std::string title;
    std::string startsAt;
    std::string city;
    std::string venue;
    bool festival = false;
    std::vector<std::string> artists;
};

struct ArtistPage {
    Artist artist;
    std::vector<Track> topTracks;
    std::vector<Album> albums;
    std::vector<Album> singles;
    std::vector<Album> other;
    std::vector<Artist> similar;
    std::vector<Album> popular;
    std::vector<Album> appearsOn;
    std::vector<Playlist> playlists;
    Album latest;
    ArtistPick pick;
    std::vector<Image> banner;
    std::vector<Image> gallery;
    std::string bio;
    std::string bioSource;
    std::string bioUrl;
    int64_t monthlyListeners = 0;
    int64_t followers = 0;
    int worldRank = 0;
    std::vector<CityListeners> topCities;
    std::vector<ArtistLink> links;
    bool verified = false;
    int albumsTotal = 0;
    int singlesTotal = 0;
    int otherTotal = 0;
    int appearsOnTotal = 0;
    std::vector<Concert> concerts;
    int concertsTotal = 0;
    Album upcoming;
    std::string upcomingAt;
    std::string spotifyId;
};

enum class ReleaseGroup { Albums, Singles, Compilations, AppearsOn };

struct SearchResults {
    std::vector<Artist> artists;
    std::vector<Album> albums;
    std::vector<Track> tracks;
    std::vector<Track> videos;
    std::vector<Playlist> playlists;
    std::vector<PodcastShow> shows;
    std::vector<Profile> profiles;
    std::string topResult;

    bool empty() const {
        return artists.empty() && albums.empty() && tracks.empty() && videos.empty() && playlists.empty() && shows.empty() &&
               profiles.empty();
    }
};

template <class T>
struct Page {
    std::vector<T> items;
    int total = 0;
    int offset = 0;
    bool hasMore = false;
    int nextOffset = -1;
};

} // namespace ot::catalog
