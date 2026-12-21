#pragma once

#include "audio/DownloadJob.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::audio {
class AudioCacheStore;
}

namespace ot::core {
class Settings;
}

namespace ot::audio::downloads {

enum class DownloadQueueStatus { Queued, Running, Paused, Completed, Failed, Cancelled };

struct DownloadQueueItem {
    uint64_t id = 0;
    DownloadQueueStatus status = DownloadQueueStatus::Queued;
    double progress = 0.0;
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
    DownloadJobResult result;
};

struct BulkEnqueueResult {
    size_t enqueued = 0;
    size_t skippedDuplicate = 0;
};

struct ResolvedDownloadSource {
    std::filesystem::path sourcePath;
    int itag = 0;
    std::string title;
    std::string artist;
    int64_t durationMs = 0;
};

// Serial background caller for DownloadJob. Settings are copied at enqueue time so the worker never races UI edits.
// Supports atomic disk persistence across restarts, duplicate-skip bulk enqueue, and best-effort synced .lrc fetching.
class DownloadQueue {
public:
    using RemoteSourceResolver = std::function<std::optional<ResolvedDownloadSource>(
        std::string_view videoId, bool highQuality, const std::atomic<bool>* cancellation,
        const std::function<void(double)>& onProgress, std::string& error)>;
    using LyricsFetcher = std::function<std::vector<LyricLine>(
        std::string_view title, std::string_view artist, std::string_view album, int64_t durationMs,
        const std::atomic<bool>* cancellation)>;

    explicit DownloadQueue(AudioCacheStore* cache = nullptr, RemoteSourceResolver remoteResolver = {});
    ~DownloadQueue();
    DownloadQueue(const DownloadQueue&) = delete;
    DownloadQueue& operator=(const DownloadQueue&) = delete;

    void setLyricsFetcher(LyricsFetcher fetcher);
    void setPersistencePath(std::filesystem::path path);
    bool load();
    bool save() const;

    uint64_t enqueue(DownloadJobRequest request, const ot::core::Settings& settings);
    BulkEnqueueResult enqueueBulk(std::vector<DownloadJobRequest> requests, const ot::core::Settings& settings);
    bool cancel(uint64_t id);
    bool pause(uint64_t id);
    bool resume(uint64_t id);
    bool pauseAll();
    bool resumeAll();
    bool allPaused() const;
    bool retry(uint64_t id);
    bool removeRecord(uint64_t id, bool deleteFile);
    bool hasDuplicate(std::string_view videoId, std::string_view title, std::string_view artist) const;
    std::optional<std::filesystem::path> findCompletedPath(std::string_view videoId, std::string_view title,
                                                           std::string_view artist) const;
    std::vector<DownloadQueueItem> snapshot() const;
    bool waitUntilIdle(std::chrono::milliseconds timeout);

private:
    struct Entry;
    void worker();
    void saveLocked() const;
    static std::string dedupKey(std::string_view videoId, std::string_view title, std::string_view artist);

    AudioCacheStore* _cache = nullptr; // non-owning; must outlive the queue
    RemoteSourceResolver _remoteResolver;
    LyricsFetcher _lyricsFetcher;
    std::filesystem::path _persistencePath;
    mutable std::mutex _mutex;
    std::condition_variable _wake;
    std::condition_variable _idle;
    std::deque<std::shared_ptr<Entry>> _pending;
    std::vector<std::shared_ptr<Entry>> _entries;
    std::shared_ptr<Entry> _active;
    std::thread _thread;
    uint64_t _nextId = 1;
    bool _stopping = false;
};

} // namespace ot::audio::downloads
