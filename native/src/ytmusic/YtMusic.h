#pragma once
// YouTube Music anonymous web catalog client (WEB_REMIX via YoutubeExplode::Music::MusicClient):
// search, albums, artists, playlists, Home/Explore/Charts shelves, Moods & Genres, and radio queues.
// Every track carries "yt:<id>" (videoId set) and localPath empty (isLocallyPlayable() == false until downloaded).
// Blocking and thread-safe; call from worker threads.

#include "catalog/Models.h"
#include "ytmusic/Parse.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <YoutubeExplode/Music/MusicClient.hpp>
#include <YoutubeExplode/YoutubeClient.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace ot::ytm {

using CT = YoutubeExplode::CancellationToken;

struct ApiError : std::runtime_error {
    int status = 0;
    ApiError(int s, const std::string& what) : std::runtime_error(what), status(s) {}
};

using MusicTransport = std::function<std::string(const YoutubeExplode::Music::MusicRequest&, const CT&)>;

void setClient(YoutubeExplode::YoutubeClient client);
void setSignedInCookie(std::string cookieHeader, bool enabled);
void setTransport(MusicTransport transport);   // empty restores default YoutubeClient::music()
void setDiskCacheDir(const std::filesystem::path& dir);
void shutdown();

enum class SearchKind { Songs, Albums, Artists, Playlists, Videos };

using SearchProgressCallback = std::function<void(const catalog::SearchResults&)>;
catalog::SearchResults search(const std::string& query, int limit = 20, const CT& ct = {},
                              std::chrono::milliseconds timeout = std::chrono::milliseconds(5500),
                              SearchProgressCallback onPartial = {});
catalog::SearchResults searchQuick(const std::string& query, int limit = 6, const CT& ct = {});

struct SearchBatch {
    catalog::SearchResults results;
    bool hasMore = false;
};
SearchBatch searchMore(const std::string& query, SearchKind kind, int offset, int count, const CT& ct = {});
catalog::SearchResults searchKind(const std::string& query, SearchKind kind, const CT& ct = {});

catalog::Album album(const std::string& id, const CT& ct = {});
catalog::ArtistPage artistPage(const std::string& id, const CT& ct = {});
std::vector<catalog::Album> artistReleases(const std::string& id, catalog::ReleaseGroup group, const CT& ct = {});

PlaylistPage playlist(const std::string& id, const CT& ct = {});
PlaylistPage playlistMore(const PlaylistPage& previous, const CT& ct = {});
std::vector<catalog::Track> playlistTracks(const std::string& id, size_t maxTracks = 5000, const CT& ct = {});

std::vector<catalog::Shelf> home(const CT& ct = {});
std::vector<catalog::Shelf> charts(const CT& ct = {});
std::vector<catalog::Shelf> newReleases(const CT& ct = {});
std::vector<Mood> moods(const CT& ct = {});
std::vector<catalog::Shelf> moodShelves(const std::string& params, const CT& ct = {});
std::vector<catalog::Track> radio(const std::string& seedId, size_t maxTracks = 100, const CT& ct = {});

struct Stats {
    int requests = 0;
    int cacheHits = 0;
    int diskHits = 0;
};
Stats stats();
void resetStatsForTests();
void clearCache();
void clearDiskCache();
uint64_t diskCacheBytes();

} // namespace ot::ytm
