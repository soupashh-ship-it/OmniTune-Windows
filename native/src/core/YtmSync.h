#pragma once
// YouTube Music History Scrobbling (D9-05) & Likes/Playlist One-Way Sync (D9-06):
// - Strict HTTPS allowlist (music.youtube.com, www.youtube.com)
// - SAPISIDHASH authorization header builder from pasted cookie
// - History playback reporting strictly gated by PrivateSession
// - One-way Likes & Playlist sync preview + idempotent atomic sync ledger

#include "core/Http.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ot::core {

struct YtmSyncTrack {
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
};

struct YtmSyncPlaylist {
    std::string playlistId;
    std::string title;
    std::vector<YtmSyncTrack> tracks;
    bool selected = true;
};

struct YtmSyncPreview {
    int newLikedCount = 0;
    int alreadySyncedLikedCount = 0;
    int selectedPlaylistCount = 0;
    int newPlaylistTracksCount = 0;
    std::vector<YtmSyncTrack> likedToImport;
    std::vector<YtmSyncPlaylist> playlistsToImport;
};

struct YtmHistoryOutcome {
    bool ok = false;
    bool suppressedByPrivateSession = false;
    std::string error;
};

using YtmPostFn = std::function<HttpResponse(
    std::string_view url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    std::string_view body)>;

// Strict HTTPS + exact host allowlist (music.youtube.com, www.youtube.com).
bool isAllowedYtmSyncUrl(std::string_view url);

// Extracts SAPISID / __Secure-3PAPISID cookie value from a raw Cookie header string.
std::optional<std::string> extractSapisidFromCookie(std::string_view cookieHeader);

// Computes "SAPISIDHASH <unix>_<sha1hex>" authorization header value for music.youtube.com.
std::string buildSapisidHashHeader(std::string_view sapisid,
                                   int64_t unixSec,
                                   std::string_view origin = "https://music.youtube.com");

// Reports a track play to YouTube Music watch history (gated by PrivateSession).
YtmHistoryOutcome reportYtmHistoryPlay(std::string_view videoId,
                                       std::string_view cookieHeader,
                                       bool privateSessionActive = false,
                                       const YtmPostFn& transport = {});

// Parses simplified YTM library JSON payload (liked + playlists) into sync structures.
bool parseYtmLibrarySyncPayload(std::string_view jsonBody,
                                std::vector<YtmSyncTrack>& outLiked,
                                std::vector<YtmSyncPlaylist>& outPlaylists);

struct YtmRemoteLibraryResult {
    bool ok = false;
    std::string error;
    std::vector<YtmSyncTrack> liked;
    std::vector<YtmSyncPlaylist> playlists;
};

// Fetches liked songs & user playlists from music.youtube.com browse API using SAPISIDHASH cookie auth.
YtmRemoteLibraryResult fetchRemoteYtmLibrary(std::string_view cookieHeader,
                                             const YtmPostFn& transport = {});

// Lazy-loaded atomic idempotency ledger tracking synced YTM videoIds & playlist tracks.
class YtmSyncLedger {
public:
    explicit YtmSyncLedger(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    bool hasLiked(std::string_view videoId);
    bool hasPlaylistTrack(std::string_view playlistId, std::string_view videoId);

    void markLiked(std::string_view videoId);
    void markPlaylistTrack(std::string_view playlistId, std::string_view videoId);

    YtmSyncPreview buildPreview(const std::vector<YtmSyncTrack>& remoteLiked,
                                const std::vector<YtmSyncPlaylist>& remotePlaylists);

    bool save();
    std::size_t syncedLikedCount();

private:
    void ensureLoadedLocked();
    static std::string makePlaylistKey(std::string_view playlistId, std::string_view videoId);

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    std::unordered_set<std::string> _likedIds;
    std::unordered_set<std::string> _playlistKeys;
};

// D6-02: YouTube Premium Max (256 kbps AAC itag 141 / Opus itag 774) auth cookie validator & MaxCheck batch scanner.
struct MaxCheckTrackResult {
    std::string videoId;
    bool hasMax256 = false;
    int bestBitrateKbps = 128;
    int matchedItag = 0; // 141 (AAC 256k), 774 (Opus 256k), 251 (Opus 160k), 140 (AAC 128k)
};

struct MaxCheckSummary {
    bool cookieValid = false;
    std::size_t scannedCount = 0;
    std::size_t maxAvailableCount = 0;
    std::vector<MaxCheckTrackResult> results;
};

using FormatProbeFn = std::function<std::vector<int>(std::string_view videoId)>;

bool isValidYouTubePremiumCookie(std::string_view cookieHeader);
MaxCheckTrackResult evaluateMaxItags(std::string_view videoId, const std::vector<int>& itags);
MaxCheckSummary runMaxQualityBatchCheck(const std::vector<std::string>& videoIds,
                                        std::string_view cookieHeader,
                                        const FormatProbeFn& probeFn);

} // namespace ot::core
