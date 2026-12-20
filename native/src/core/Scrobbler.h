#pragma once
// Live Scrobbling (D9-04) & PrivateSession Gating (D1-05):
// - Last.fm API 2.0 (ws.audioscrobbler.com, MD5 api_sig via Windows CNG, updateNowPlaying & scrobble)
// - ListenBrainz API v1 (api.listenbrainz.org, validate-token & submit-listens)
// - Offline retry queue persisted atomically via MoveFileExW
// - Strict HTTPS + exact host allowlist + PrivateSession suppression

#include "core/Http.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::core {

struct ScrobbleTrack {
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
    int64_t playedMs = 0;
    int64_t startedAtUnix = 0;
};

struct ScrobbleConfig {
    bool lastfmEnabled = false;
    std::string lastfmApiKey;
    std::string lastfmApiSecret;
    std::string lastfmSessionKey;
    std::string lastfmUsername;

    bool listenBrainzEnabled = false;
    std::string listenBrainzToken;
    std::string listenBrainzUsername;
};

struct ScrobbleOutcome {
    bool ok = false;
    bool suppressedByPrivateSession = false;
    bool queuedOffline = false;
    int submittedCount = 0;
    std::string error;
};

using ScrobblePostFn = std::function<HttpResponse(
    std::string_view url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    std::string_view body)>;

// Strict HTTPS + exact host allowlist (ws.audioscrobbler.com, api.listenbrainz.org).
bool isAllowedScrobbleUrl(std::string_view url);

// Standard Last.fm scrobble eligibility: track >= 30s and played >= 50% or >= 240s.
bool isScrobbleEligible(int64_t durationMs, int64_t playedMs);

// Computes lowercase 32-char MD5 hex signature for Last.fm API 2.0 params + shared secret.
std::string computeLastfmApiSig(const std::vector<std::pair<std::string, std::string>>& params,
                                std::string_view apiSecret);

// Builds ListenBrainz JSON payload for "playing_now" or "single" listen.
std::string buildListenBrainzPayload(const ScrobbleTrack& track, bool playingNow);

using ScrobbleGetFn = std::function<HttpResponse(
    std::string_view url,
    const std::vector<std::pair<std::string, std::string>>& headers)>;

// Validates a ListenBrainz user token via /1/validate-token and returns username if valid.
std::optional<std::string> validateListenBrainzToken(std::string_view token,
                                                     const ScrobbleGetFn& getTransport = {});

// Lazy-loaded atomic scrobbler + offline retry queue (max 500 queued items).
class Scrobbler {
public:
    static constexpr std::size_t kMaxQueued = 500;

    explicit Scrobbler(std::filesystem::path queuePath = {});
    void setQueuePath(std::filesystem::path queuePath);
    void setConfig(const ScrobbleConfig& cfg);
    ScrobbleConfig config() const;

    ScrobbleOutcome updateNowPlaying(const ScrobbleTrack& track,
                                     bool privateSessionActive = false,
                                     const ScrobblePostFn& transport = {});

    ScrobbleOutcome scrobble(const ScrobbleTrack& track,
                             bool privateSessionActive = false,
                             const ScrobblePostFn& transport = {});

    ScrobbleOutcome flushQueue(bool privateSessionActive = false,
                               const ScrobblePostFn& transport = {});

    std::size_t queuedCount();
    bool saveQueue();

private:
    void ensureLoadedLocked();
    bool saveQueueLocked();

    mutable std::mutex _mutex;
    std::filesystem::path _queuePath;
    bool _loaded = false;
    ScrobbleConfig _cfg;
    std::vector<ScrobbleTrack> _queue;
};

} // namespace ot::core
