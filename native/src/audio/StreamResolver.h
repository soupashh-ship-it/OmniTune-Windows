// YouTube stream resolution + audio cache reuse.
//
// Resolution goes through the vendored C++ YoutubeExplode (signature cipher and n-parameter handled there), so the
// URL we get is directly playable. Downloads land in %LOCALAPPDATA%\OmniTune\cache\audio under v0.2.1's naming
// ("{videoId}-{itag}.webm") with an index.json fingerprinted by the sampled FNV-1a hash, so a re-fetch is a reuse.
#pragma once

#include "audio/AudioCache.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::audio {

namespace fs = std::filesystem;

struct ResolvedAudioStream {
    bool ok = false;
    std::string error;

    std::string videoId;
    std::string matchedTitle;
    std::string matchedArtist;
    std::string url;
    std::string mimeType;
    std::string audioCodec;
    std::string extension;      // ".webm" (opus/vorbis) or ".m4a" (aac)
    int itag = 0;
    int64_t sizeBytes = 0;
    int sampleRate = 0;
    int channels = 0;
    double loudnessDb = 0.0;
    bool hasLoudness = false;
    bool drc = false;
};

struct TrackResolveRequest {
    std::string trackId;
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
};

struct ResolvedVideoInfo {
    std::string videoId;
    std::string title;
    std::string artist;
    int64_t durationMs = 0;
};

struct MatchCandidate {
    std::string videoId;
    std::string title;
    std::string channel;
    int64_t durationMs = 0;
    double score = 0.0;
    bool pinned = false;
};

// One entry of cache/audio/index.json (v0.2.1 AudioCacheEntry, academic fields kept for migration parity).
struct CacheRecord {
    std::string key;            // "videoId:itag"
    std::string fileName;
    int itag = 0;
    int64_t bytes = 0;
    std::string fnv1a64;        // uppercase hex, 16 digits
    int64_t createdMs = 0;
    int64_t usedMs = 0;
};

class AudioCacheStore {
public:
    explicit AudioCacheStore(fs::path directory);

    // Returns the cached file when it exists, has the recorded length and hash; touches usedMs on a hit.
    std::optional<fs::path> tryGet(std::string_view videoId, int itag);
    std::optional<fs::path> tryGetAny(std::string_view videoId, bool allowWebm);
    bool removeAny(std::string_view videoId);
    // Registers a file that is already on disk under the v0.2.1 name.
    bool put(std::string_view videoId, int itag, const fs::path& file, std::string* error = nullptr);
    bool storeBytes(std::string_view videoId, int itag, std::string_view extension, const uint8_t* data,
                    int64_t length, std::string* error = nullptr);
    const fs::path& directory() const { return _directory; }
    void setMaxBytes(uint64_t maxBytes);
    uint64_t maxBytes() const;
    std::vector<CacheRecord> records() const;
    static fs::path indexPathFor(const fs::path& directory);

private:
    bool load();
    bool save() const;
    void evictLocked();
    const CacheRecord* find(std::string_view key) const;
    void upsert(CacheRecord record);

    mutable std::mutex _mutex;
    fs::path _directory;
    uint64_t _maxBytes = 1024ULL * 1024ULL * 1024ULL;
    std::vector<CacheRecord> _records;
};

class StreamResolver {
public:
    StreamResolver();
    ~StreamResolver();
    StreamResolver(const StreamResolver&) = delete;
    StreamResolver& operator=(const StreamResolver&) = delete;

    void setSignedInCookie(std::string cookieHeader, bool enabled);
    // highQuality picks the highest-bitrate audio-only stream; otherwise the medium (itag 251/140 class) one.
    static std::optional<std::string> normalizeVideoId(std::string_view videoIdOrUrl);
    std::optional<ResolvedVideoInfo> videoInfo(std::string_view videoIdOrUrl, std::string* error = nullptr,
                                               const std::atomic<bool>* cancellation = nullptr);
    ResolvedAudioStream resolve(std::string_view videoId, bool highQuality,
                                const std::atomic<bool>* cancellation = nullptr);
    ResolvedAudioStream resolveStream(std::string_view videoId, bool highQuality, bool allowWebm, bool bypassCache,
                                      const std::atomic<bool>* cancellation = nullptr);
    ResolvedAudioStream resolveTrack(const TrackResolveRequest& request, bool highQuality, bool allowWebm,
                                     bool bypassCache, const std::atomic<bool>* cancellation = nullptr);
    void forgetStream(std::string_view videoId);
    void resetSession();
    // Pinned YouTube override API for "Wrong match? / Change YouTube source" (MatchPicker).
    std::vector<MatchCandidate> findCandidates(const TrackResolveRequest& request, std::size_t maxResults = 6,
                                               std::string* error = nullptr,
                                               const std::atomic<bool>* cancellation = nullptr);
    void pinMatch(std::string_view trackId, std::string_view videoId, std::string_view title,
                  std::string_view artist);
    bool unpinMatch(std::string_view trackId);
    std::optional<std::string> pinnedMatchId(std::string_view trackId);

    // Resolve + download into the cache, reusing a verified cached file. Returns its path.
    std::optional<fs::path> fetchToCache(std::string_view videoId, bool highQuality, std::string* error = nullptr,
                                         int* resolvedItag = nullptr, AudioCacheStore* cache = nullptr,
                                         const std::atomic<bool>* cancellation = nullptr,
                                         const std::function<void(double)>& onProgress = {});

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::audio
