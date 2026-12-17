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

enum class DownloadQueueStatus { Queued, Running, Completed, Failed, Cancelled };

struct DownloadQueueItem {
    uint64_t id = 0;
    DownloadQueueStatus status = DownloadQueueStatus::Queued;
    double progress = 0.0;
    std::string title;
    std::string artist;
    int64_t durationMs = 0;
    DownloadJobResult result;
};

struct ResolvedDownloadSource {
    std::filesystem::path sourcePath;
    int itag = 0;
    std::string title;
    std::string artist;
    int64_t durationMs = 0;
};

// Serial background caller for DownloadJob. Settings are copied at enqueue time so the worker never races UI edits.
class DownloadQueue {
public:
    using RemoteSourceResolver = std::function<std::optional<ResolvedDownloadSource>(
        std::string_view videoId, bool highQuality, const std::atomic<bool>* cancellation,
        const std::function<void(double)>& onProgress, std::string& error)>;

    explicit DownloadQueue(AudioCacheStore* cache = nullptr, RemoteSourceResolver remoteResolver = {});
    ~DownloadQueue();
    DownloadQueue(const DownloadQueue&) = delete;
    DownloadQueue& operator=(const DownloadQueue&) = delete;

    uint64_t enqueue(DownloadJobRequest request, const ot::core::Settings& settings);
    bool cancel(uint64_t id);
    bool retry(uint64_t id);
    std::vector<DownloadQueueItem> snapshot() const;
    bool waitUntilIdle(std::chrono::milliseconds timeout);

private:
    struct Entry;
    void worker();

    AudioCacheStore* _cache = nullptr; // non-owning; must outlive the queue
    RemoteSourceResolver _remoteResolver;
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
