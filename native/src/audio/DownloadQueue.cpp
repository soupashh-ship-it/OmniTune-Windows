#include "audio/DownloadQueue.h"

#include "audio/AudioCache.h"
#include "audio/StreamResolver.h"
#include "core/Settings.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <utility>

namespace ot::audio::downloads {

struct DownloadQueue::Entry {
    uint64_t id = 0;
    DownloadJobRequest request;
    ot::core::Settings settings;
    std::atomic<bool> cancel{false};
    DownloadQueueStatus status = DownloadQueueStatus::Queued;
    double progress = 0.0;
    DownloadJobResult result;

    Entry(uint64_t itemId, DownloadJobRequest job, const ot::core::Settings& settingsSnapshot)
        : id(itemId), request(std::move(job)), settings(settingsSnapshot) {}
};

DownloadQueue::DownloadQueue(AudioCacheStore* cache, RemoteSourceResolver remoteResolver)
    : _cache(cache), _remoteResolver(std::move(remoteResolver)), _thread([this] { worker(); }) {}

DownloadQueue::~DownloadQueue() {
    {
        std::lock_guard lock(_mutex);
        _stopping = true;
        for (const auto& entry : _entries) {
            if (entry->status == DownloadQueueStatus::Queued) {
                entry->cancel.store(true, std::memory_order_relaxed);
                entry->status = DownloadQueueStatus::Cancelled;
                entry->result.error = "cancelled";
            }
        }
        if (_active) _active->cancel.store(true, std::memory_order_relaxed);
        _pending.clear();
    }
    _wake.notify_all();
    _idle.notify_all();
    if (_thread.joinable()) _thread.join();
}

uint64_t DownloadQueue::enqueue(DownloadJobRequest request, const ot::core::Settings& settings) {
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard lock(_mutex);
        if (_stopping) return 0;
        entry = std::make_shared<Entry>(_nextId++, std::move(request), settings);
        _entries.push_back(entry);
        _pending.push_back(entry);
    }
    _wake.notify_one();
    return entry->id;
}

bool DownloadQueue::cancel(uint64_t id) {
    std::lock_guard lock(_mutex);
    const auto found = std::find_if(_entries.begin(), _entries.end(), [id](const auto& item) {
        return item->id == id;
    });
    if (found == _entries.end()) return false;
    const auto& entry = *found;
    if (entry->status == DownloadQueueStatus::Queued) {
        entry->cancel.store(true, std::memory_order_relaxed);
        entry->status = DownloadQueueStatus::Cancelled;
        entry->result.error = "cancelled";
        std::erase(_pending, entry);
        if (_pending.empty() && !_active) _idle.notify_all();
        return true;
    }
    if (entry->status != DownloadQueueStatus::Running) return false;
    entry->cancel.store(true, std::memory_order_relaxed);
    return true;
}

bool DownloadQueue::retry(uint64_t id) {
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard lock(_mutex);
        if (_stopping) return false;
        const auto found = std::find_if(_entries.begin(), _entries.end(), [id](const auto& item) {
            return item->id == id;
        });
        if (found == _entries.end() || (*found)->status != DownloadQueueStatus::Failed) return false;
        entry = *found;
        entry->cancel.store(false, std::memory_order_relaxed);
        entry->progress = 0.0;
        entry->result = {};
        entry->status = DownloadQueueStatus::Queued;
        _pending.push_back(entry);
    }
    _wake.notify_one();
    return true;
}

std::vector<DownloadQueueItem> DownloadQueue::snapshot() const {
    std::lock_guard lock(_mutex);
    std::vector<DownloadQueueItem> result;
    result.reserve(_entries.size());
    for (const auto& entry : _entries) {
        std::string title = !entry->request.title.empty() ? entry->request.title : entry->request.metadata.title;
        if (title.empty()) title = "Audio file";
        std::string artist = entry->request.artistLine;
        if (artist.empty() && !entry->request.metadata.artists.empty()) artist = entry->request.metadata.artists.front();
        result.push_back({entry->id, entry->status, entry->progress, std::move(title), std::move(artist),
                          entry->request.trackDurationMs, entry->result});
    }
    return result;
}

bool DownloadQueue::waitUntilIdle(std::chrono::milliseconds timeout) {
    std::unique_lock lock(_mutex);
    return _idle.wait_for(lock, timeout, [this] { return _pending.empty() && !_active; });
}

void DownloadQueue::worker() {
    for (;;) {
        std::shared_ptr<Entry> entry;
        {
            std::unique_lock lock(_mutex);
            _wake.wait(lock, [this] { return _stopping || !_pending.empty(); });
            if (_stopping && _pending.empty()) return;
            entry = _pending.front();
            _pending.pop_front();
            if (entry->status != DownloadQueueStatus::Queued) {
                if (_pending.empty() && !_active) _idle.notify_all();
                continue;
            }
            entry->status = DownloadQueueStatus::Running;
            _active = entry;
        }

        DownloadJobRequest request = entry->request;
        const auto userProgress = request.onProgress;
        request.cancel = &entry->cancel;
        const auto publishProgress = [this, entry, userProgress](double value) {
            value = std::clamp(value, 0.0, 1.0);
            {
                std::lock_guard lock(_mutex);
                entry->progress = value;
            }
            if (userProgress) {
                try {
                    userProgress(value);
                } catch (...) {
                    // Observers cannot unwind the queue's worker thread.
                }
            }
        };
        DownloadJobResult result;
        if (request.sourcePath.empty() && !request.videoId.empty()) {
            std::string resolveError;
            const auto remoteProgress = [&](double value) { publishProgress(value * 0.5); };
            std::optional<ResolvedDownloadSource> source;
            try {
                if (_remoteResolver) {
                    source = _remoteResolver(request.videoId, request.highQuality, &entry->cancel, remoteProgress,
                                             resolveError);
                } else {
                    StreamResolver resolver;
                    const auto video = resolver.videoInfo(request.videoId, &resolveError, &entry->cancel);
                    if (video) {
                        int itag = 0;
                        const auto cached = resolver.fetchToCache(video->videoId, request.highQuality, &resolveError,
                                                                  &itag, _cache, &entry->cancel, remoteProgress);
                        if (cached) source = ResolvedDownloadSource{*cached, itag, video->title, video->artist,
                                                                   video->durationMs};
                    }
                }
            } catch (const std::exception& ex) {
                resolveError = ex.what();
            } catch (...) {
                resolveError = "unknown error while resolving the YouTube source";
            }
            if (!source) {
                result.error = resolveError.empty() ? "could not resolve the YouTube audio source" : resolveError;
            } else {
                request.sourcePath = source->sourcePath;
                request.itag = source->itag;
                request.title = source->title.empty() ? request.title : source->title;
                if (!source->artist.empty()) request.artistLine = source->artist;
                if (source->durationMs > 0) request.trackDurationMs = source->durationMs;
                if (request.metadata.title.empty() || request.metadata.title == entry->request.title)
                    request.metadata.title = request.title;
                if (request.metadata.artists.empty() && !request.artistLine.empty())
                    request.metadata.artists.push_back(request.artistLine);
                {
                    std::lock_guard lock(_mutex);
                    entry->request.sourcePath = request.sourcePath;
                    entry->request.itag = request.itag;
                    entry->request.title = request.title;
                    entry->request.artistLine = request.artistLine;
                    entry->request.trackDurationMs = request.trackDurationMs;
                    entry->request.metadata = request.metadata;
                }
                request.onProgress = [publishProgress](double value) { publishProgress(0.5 + value * 0.5); };
            }
        } else {
            request.onProgress = publishProgress;
        }
        if (result.error.empty()) result = runDownloadJob(request, entry->settings, _cache);

        {
            std::lock_guard lock(_mutex);
            entry->result = std::move(result);
            if (entry->result.ok) {
                entry->status = DownloadQueueStatus::Completed;
                entry->progress = 1.0;
            } else if (entry->cancel.load(std::memory_order_relaxed) || entry->result.error == "cancelled") {
                entry->status = DownloadQueueStatus::Cancelled;
            } else {
                entry->status = DownloadQueueStatus::Failed;
            }
            _active.reset();
            if (_pending.empty()) _idle.notify_all();
        }
    }
}

} // namespace ot::audio::downloads
