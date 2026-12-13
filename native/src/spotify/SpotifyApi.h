// Blocking, thread-safe Spotify Pathfinder GraphQL & spclient Web API client matching v0.2.1 SpotifyService.
#pragma once

#include "catalog/Credits.h"
#include "catalog/Models.h"
#include "core/Http.h"
#include "spotify/SpotifyHashRegistry.h"
#include "spotify/SpotifyPlaylistTree.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ot::spotify {

struct ApiError : std::runtime_error {
    int status = 0;
    int retryAfterSec = 0;
    ApiError(int statusCode, const std::string& message, int retryAfter = 0)
        : std::runtime_error(message), status(statusCode), retryAfterSec(retryAfter) {}
};

struct FriendActivity {
    std::string userUri;
    std::string userName;
    std::string imageUrl;
    catalog::Track track;
    std::string contextUri;
    std::string contextName;
    int64_t timestampMs = 0;
};

struct UserProfile {
    std::string id;
    std::string name;
    std::string username;
    std::string imageUrl;
    bool valid() const { return !id.empty(); }
};

struct PlaylistPosition {
    enum class Kind { Top, Bottom, BeforeUid, AfterUid };
    Kind kind = Kind::Bottom;
    std::string uid;
};

struct PlaylistDetailsChange {
    std::optional<std::string> name;
    std::optional<std::string> description;
    enum class Cover { Keep, Set, Remove };
    Cover cover = Cover::Keep;
    std::vector<uint8_t> jpeg;
    bool empty() const { return !name && !description && cover == Cover::Keep; }
};

struct LibraryEntry {
    int64_t addedAt = 0;
    int64_t playedAt = 0;
    bool pinned = false;
};
using LibraryEntries = std::unordered_map<std::string, LibraryEntry>;

enum class SearchKind { Tracks, Albums, Artists, Playlists, Shows, Profiles };

struct SearchBatch {
    catalog::SearchResults results;
    int total = 0;
    int nextOffset = -1;
    bool hasMore() const { return nextOffset >= 0; }
};

struct ProfilePlaylists {
    std::vector<catalog::Playlist> playlists;
    int total = 0;
    int nextOffset = -1;
};

class SpotifyApi {
public:
    static constexpr const char* kLikedSongsUri = "spotify:collection:tracks";

    using Transport = std::function<core::HttpResponse(std::string_view method, std::string_view url,
                                                         const std::vector<std::pair<std::string, std::string>>& headers,
                                                         std::string_view body)>;
    using TokenRenewer = std::function<std::string(const std::string& staleToken)>;

    void setCredentials(std::string accessToken, std::string spDc);
    void setAccessToken(std::string accessToken);
    void clearCredentials();
    bool hasCredentials() const;
    void setTokenRenewer(TokenRenewer renew);
    void setTransport(Transport transport);
    void setHashTextFetcher(TextFetcher fetcher);

    UserProfile me(const std::function<bool()>& shouldStop = {});
    std::string username() const;
    void setUsername(std::string username);

    std::vector<catalog::Playlist> libraryPlaylists(PlaylistTree* outTree = nullptr,
                                                    LibraryEntries* outEntries = nullptr,
                                                    const std::function<bool()>& shouldStop = {});
    std::vector<catalog::Album> libraryAlbums(LibraryEntries* outEntries = nullptr,
                                              const std::function<bool()>& shouldStop = {});
    std::vector<catalog::Artist> libraryArtists(LibraryEntries* outEntries = nullptr,
                                                const std::function<bool()>& shouldStop = {});
    std::vector<catalog::PodcastShow> libraryShows(const std::function<bool()>& shouldStop = {});

    catalog::Page<catalog::Track> savedTracks(int offset = 0, int limit = 100,
                                              catalog::Playlist* outMeta = nullptr,
                                              const std::function<bool()>& shouldStop = {});
    catalog::Page<catalog::Track> playlistTracks(const std::string& uri, int offset = 0, int limit = 100,
                                                 catalog::Playlist* outMeta = nullptr,
                                                 std::string* outOwner = nullptr,
                                                 const std::function<bool()>& shouldStop = {});
    catalog::Album album(const std::string& uri, const std::function<bool()>& shouldStop = {});
    catalog::PodcastShow show(const std::string& uri, const std::function<bool()>& shouldStop = {});
    catalog::ArtistPage artistPage(const std::string& uri, const std::function<bool()>& shouldStop = {});
    std::vector<catalog::Album> artistReleases(const std::string& artistUri, catalog::ReleaseGroup group,
                                               int max = 100, const std::function<bool()>& shouldStop = {});

    catalog::SearchResults search(const std::string& query, int limit = 12,
                                  const std::function<bool()>& shouldStop = {});
    SearchBatch searchMore(SearchKind kind, const std::string& query, int offset, int limit = 30,
                           const std::function<bool()>& shouldStop = {});
    std::vector<catalog::Shelf> home(const std::function<bool()>& shouldStop = {});

    catalog::Profile profile(const std::string& userUri, const std::function<bool()>& shouldStop = {});
    ProfilePlaylists profilePlaylists(const std::string& userUri, int offset = 0, int limit = 50,
                                      const std::function<bool()>& shouldStop = {});
    catalog::Credits trackCredits(const std::string& trackUri, const std::function<bool()>& shouldStop = {});
    std::optional<nlohmann::json> trackLyricsJson(std::string_view trackIdOrUri,
                                                  const std::function<bool()>& shouldStop = {});
    std::vector<FriendActivity> friendActivity(const std::function<bool()>& shouldStop = {});
    std::vector<catalog::Album> whatsNewReleases(int limit = 50, const std::function<bool()>& shouldStop = {});
    std::vector<catalog::Album> artistLatestReleases(const std::string& artistUri,
                                                     const std::function<bool()>& shouldStop = {});
    std::string radioPlaylist(const std::string& seedUri, const std::function<bool()>& shouldStop = {});

    std::vector<bool> tracksSaved(const std::vector<std::string>& ids,
                                  const std::function<bool()>& shouldStop = {});
    bool setTracksSaved(const std::vector<std::string>& ids, bool saved,
                        const std::function<bool()>& shouldStop = {});
    bool setAlbumsSaved(const std::vector<std::string>& ids, bool saved,
                        const std::function<bool()>& shouldStop = {});
    bool setArtistsFollowed(const std::vector<std::string>& ids, bool follow,
                            const std::function<bool()>& shouldStop = {});

    std::string createPlaylist(const std::string& name, const std::string& description = {},
                               const std::function<bool()>& shouldStop = {});
    bool renamePlaylist(const std::string& playlistUri, const std::string& name,
                        const std::function<bool()>& shouldStop = {});
    bool updatePlaylistDetails(const std::string& playlistUri, const PlaylistDetailsChange& change,
                               const std::function<bool()>& shouldStop = {});
    bool deletePlaylist(const std::string& playlistUri, const std::function<bool()>& shouldStop = {});
    bool addToPlaylist(const std::string& playlistUri, const std::vector<std::string>& trackUris,
                       const std::function<bool()>& shouldStop = {});
    bool insertIntoPlaylist(const std::string& playlistUri, const std::vector<std::string>& trackUris,
                            const PlaylistPosition& position, const std::function<bool()>& shouldStop = {});
    bool moveInPlaylist(const std::string& playlistUri, const std::vector<std::string>& uids,
                        const PlaylistPosition& to, const std::function<bool()>& shouldStop = {});
    bool removeFromPlaylist(const std::string& playlistUri, const std::vector<std::string>& uids,
                            const std::function<bool()>& shouldStop = {});

    // Pure parsers exposed for deterministic offline unit tests.
    static catalog::SearchResults parseSearch(const nlohmann::json& searchV2);
    static SearchBatch parseSearchBatch(SearchKind kind, const nlohmann::json& data);
    static catalog::PodcastShow parseShow(const nlohmann::json& podcastData);
    static std::vector<catalog::PodcastShow> parseLibraryShows(const nlohmann::json& data, int* totalCount = nullptr);
    static catalog::Profile parseProfile(const nlohmann::json& j);
    static ProfilePlaylists parseProfilePlaylists(const nlohmann::json& j, int offset, int limit);
    static std::vector<catalog::Shelf> parseHome(const nlohmann::json& data);
    static catalog::ArtistPage parseArtistOverview(const nlohmann::json& data);
    static std::vector<catalog::Album> parseArtistReleasePage(const nlohmann::json& data, catalog::ReleaseGroup group,
                                                              int* total = nullptr);
    static catalog::Credits parseTrackCredits(const nlohmann::json& data);
    static catalog::Credits parseLegacyCredits(const nlohmann::json& j);
    static std::vector<FriendActivity> parseBuddylist(const nlohmann::json& j);
    static std::vector<catalog::Album> parseWhatsNewFeed(const nlohmann::json& data);
    static std::vector<catalog::Album> parseArtistReleases(const nlohmann::json& data);

    // Direct GraphQL invocation exposed cleanly for diagnostics and test seams.
    nlohmann::json query(const std::string& operationName, const nlohmann::json& variables,
                         const std::function<bool()>& shouldStop = {}, const char* acceptLanguage = nullptr);

private:
    core::HttpResponse send(std::string_view method, std::string_view url,
                            const std::vector<std::pair<std::string, std::string>>& headers,
                            std::string_view body);
    std::string renewToken(const std::string& stale);
    nlohmann::json spclient(const char* method, const std::string& url, const nlohmann::json* body = nullptr,
                            const std::function<bool()>& shouldStop = {}, int quietStatus = 0);
    nlohmann::json playlistService(const char* method, const std::string& path, const nlohmann::json* body = nullptr,
                                   const std::function<bool()>& shouldStop = {});
    nlohmann::json rootlist(const std::function<bool()>& shouldStop);
    void rootlistChanges(const nlohmann::json& ops, const std::function<bool()>& shouldStop);
    std::string uploadPlaylistImage(const std::vector<uint8_t>& jpeg, const std::function<bool()>& shouldStop);

    mutable std::mutex _mutex;
    std::string _accessToken;
    std::string _spDc;
    std::string _username;
    TokenRenewer _renewer;
    Transport _transport;
    TextFetcher _hashTextFetcher;
};

} // namespace ot::spotify
