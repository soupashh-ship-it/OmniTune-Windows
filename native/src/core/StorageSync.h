#pragma once
// Storage Management & Download Auto-Sync Rules (D7-20, D7-24):
// - Download pause/resume state helpers
// - Multi-category disk usage breakdown & per-category cleanup
// - Auto-sync rules (keep Liked Songs, playlists, albums offline with storage cap & eviction)

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct StorageCategoryUsage {
    std::string id;         // "downloads", "audio_cache", "cover_cache", "lyrics_cache", "other"
    std::wstring label;
    std::filesystem::path directory;
    uint64_t bytes = 0;
    uint64_t fileCount = 0;
};

struct StorageUsageReport {
    std::vector<StorageCategoryUsage> categories;
    uint64_t totalBytes = 0;
};

// Scans up to maxFiles per category safely (non-throwing, skips symlinks).
StorageUsageReport scanStorageUsage(const std::filesystem::path& downloadsDir,
                                    const std::filesystem::path& audioCacheDir,
                                    const std::filesystem::path& coverCacheDir,
                                    const std::filesystem::path& lyricsCacheDir);

// Deletes files inside a single validated cache/storage category directory and returns freed bytes.
uint64_t clearStorageCategory(const std::filesystem::path& directory);

std::wstring formatStorageBytes(uint64_t bytes);

struct SyncCandidate {
    std::string trackId;
    std::string sourceId;     // "liked", playlistId, or albumId
    uint64_t estimatedBytes = 0;
    bool alreadyDownloaded = false;
    int64_t addedOrder = 0;
};

struct DownloadSyncRules {
    bool syncLikedSongs = false;
    std::vector<std::string> syncedPlaylistIds;
    std::vector<std::string> syncedAlbumIds;
    std::vector<std::string> excludedTrackIds;
    uint64_t storageCapMb = 2048; // 2 GB default cap
    bool pauseOnMetered = true;
};

struct SyncPlan {
    std::vector<std::string> toDownload;
    std::vector<std::string> toEvict;
    uint64_t projectedBytes = 0;
    bool capReached = false;
};

// Evaluates auto-sync rules against available candidates & currently downloaded track IDs.
SyncPlan computeDownloadSyncPlan(const DownloadSyncRules& rules,
                                 const std::vector<SyncCandidate>& candidates,
                                 uint64_t currentDownloadedBytes);

// Lazy-loaded atomic store for sync.json rules.
class DownloadSyncStore {
public:
    explicit DownloadSyncStore(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    DownloadSyncRules rules();
    void setRules(const DownloadSyncRules& rules);
    bool toggleLikedSync();
    bool togglePlaylistSync(std::string_view playlistId);
    bool toggleAlbumSync(std::string_view albumId);
    void excludeTrack(std::string_view trackId);
    void setStorageCapMb(uint64_t capMb);
    bool save();

private:
    void ensureLoadedLocked();

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    DownloadSyncRules _rules;
};

} // namespace ot::core
