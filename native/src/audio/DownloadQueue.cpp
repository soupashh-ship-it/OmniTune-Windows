#include "audio/DownloadQueue.h"

#include "audio/AudioCache.h"
#include "audio/StreamResolver.h"
#include "core/JsonSafe.h"
#include "core/Settings.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <utility>

namespace ot::audio::downloads {

using nlohmann::json;

namespace {

std::string lowerTrim(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    std::string out(s.substr(a, b - a));
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

const char* statusName(DownloadQueueStatus s) {
    switch (s) {
    case DownloadQueueStatus::Queued: return "queued";
    case DownloadQueueStatus::Running: return "running";
    case DownloadQueueStatus::Paused: return "paused";
    case DownloadQueueStatus::Completed: return "completed";
    case DownloadQueueStatus::Failed: return "failed";
    case DownloadQueueStatus::Cancelled: return "cancelled";
    }
    return "failed";
}

DownloadQueueStatus parseStatus(std::string_view s) {
    if (s == "completed") return DownloadQueueStatus::Completed;
    if (s == "paused") return DownloadQueueStatus::Paused;
    if (s == "queued" || s == "running") return DownloadQueueStatus::Failed; // interrupted across restart
    if (s == "cancelled") return DownloadQueueStatus::Cancelled;
    return DownloadQueueStatus::Failed;
}

} // namespace

struct DownloadQueue::Entry {
    uint64_t id = 0;
    DownloadJobRequest request;
    ot::core::Settings settings;
    std::atomic<bool> cancel{false};
    std::atomic<bool> pauseRequested{false};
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
        saveLocked();
    }
    _wake.notify_all();
    _idle.notify_all();
    if (_thread.joinable()) _thread.join();
}

void DownloadQueue::setLyricsFetcher(LyricsFetcher fetcher) {
    std::lock_guard lock(_mutex);
    _lyricsFetcher = std::move(fetcher);
}

void DownloadQueue::setPersistencePath(std::filesystem::path path) {
    std::lock_guard lock(_mutex);
    _persistencePath = std::move(path);
}

std::string DownloadQueue::dedupKey(std::string_view videoId, std::string_view title, std::string_view artist) {
    const std::string vid = lowerTrim(videoId);
    if (!vid.empty()) return "yt:" + vid;
    const std::string t = lowerTrim(title);
    const std::string a = lowerTrim(artist);
    if (t.empty()) return {};
    return "ta:" + t + "|" + a;
}

bool DownloadQueue::load() {
    std::lock_guard lock(_mutex);
    if (_persistencePath.empty()) return false;
    const auto text = ot::core::readFileUtf8(_persistencePath);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return false;
    uint64_t maxId = 0;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        DownloadJobRequest req;
        req.videoId = ot::core::jsonStr(item, "videoId");
        req.title = ot::core::jsonStr(item, "title");
        req.artistLine = ot::core::jsonStr(item, "artist");
        req.album = ot::core::jsonStr(item, "album");
        req.trackDurationMs = ot::core::jsonInt64(item, "durationMs");
        req.metadata.title = req.title;
        if (!req.artistLine.empty()) req.metadata.artists.push_back(req.artistLine);
        req.metadata.album = req.album;
        const uint64_t id = ot::core::jsonUint64(item, "id");
        if (id == 0) continue;
        auto entry = std::make_shared<Entry>(id, std::move(req), ot::core::Settings{});
        entry->status = parseStatus(ot::core::jsonStr(item, "status", "failed"));
        entry->progress = entry->status == DownloadQueueStatus::Completed ? 1.0 : 0.0;
        entry->result.ok = (entry->status == DownloadQueueStatus::Completed);
        entry->result.transcodedToMp3 = ot::core::jsonBool(item, "transcodedToMp3");
        entry->result.bitrateKbps = ot::core::jsonInt(item, "bitrateKbps");
        entry->result.error = ot::core::jsonStr(item, "error");
        const std::string outStr = ot::core::jsonStr(item, "outputPath");
        if (!outStr.empty()) entry->result.outputPath = std::filesystem::path(ot::core::toWide(outStr));
        // Skip completed records whose files vanished only when marking error; keep record visible.
        if (entry->status == DownloadQueueStatus::Completed && !entry->result.outputPath.empty()) {
            std::error_code ec;
            if (!std::filesystem::exists(entry->result.outputPath, ec)) {
                entry->status = DownloadQueueStatus::Failed;
                entry->result.ok = false;
                entry->result.error = "file missing on disk";
            }
        }
        maxId = (std::max)(maxId, id);
        _entries.push_back(std::move(entry));
    }
    if (maxId >= _nextId) _nextId = maxId + 1;
    return true;
}

void DownloadQueue::saveLocked() const {
    if (_persistencePath.empty()) return;
    json arr = json::array();
    for (const auto& entry : _entries) {
        const auto u8 = entry->result.outputPath.u8string();
        const std::string outPath(reinterpret_cast<const char*>(u8.data()), u8.size());
        arr.push_back({
            {"id", entry->id},
            {"status", statusName(entry->status)},
            {"videoId", entry->request.videoId},
            {"title", entry->request.title},
            {"artist", entry->request.artistLine},
            {"album", entry->request.album},
            {"durationMs", entry->request.trackDurationMs},
            {"outputPath", outPath},
            {"transcodedToMp3", entry->result.transcodedToMp3},
            {"bitrateKbps", entry->result.bitrateKbps},
            {"error", entry->result.error},
        });
    }
    ot::core::writeFileUtf8(_persistencePath, arr.dump(2), /*withBom=*/false);
}

bool DownloadQueue::save() const {
    std::lock_guard lock(_mutex);
    if (_persistencePath.empty()) return false;
    saveLocked();
    return true;
}

bool DownloadQueue::hasDuplicate(std::string_view videoId, std::string_view title, std::string_view artist) const {
    const std::string key = dedupKey(videoId, title, artist);
    if (key.empty()) return false;
    std::lock_guard lock(_mutex);
    for (const auto& e : _entries) {
        if (e->status == DownloadQueueStatus::Failed || e->status == DownloadQueueStatus::Cancelled) continue;
        if (dedupKey(e->request.videoId, e->request.title, e->request.artistLine) == key) return true;
    }
    return false;
}

std::optional<std::filesystem::path> DownloadQueue::findCompletedPath(std::string_view videoId,
                                                                      std::string_view title,
                                                                      std::string_view artist) const {
    const std::string key = dedupKey(videoId, title, artist);
    if (key.empty()) return std::nullopt;
    std::lock_guard lock(_mutex);
    for (const auto& e : _entries) {
        if (e->status != DownloadQueueStatus::Completed || e->result.outputPath.empty()) continue;
        if (dedupKey(e->request.videoId, e->request.title, e->request.artistLine) == key) {
            std::error_code ec;
            if (std::filesystem::exists(e->result.outputPath, ec)) return e->result.outputPath;
        }
    }
    return std::nullopt;
}

uint64_t DownloadQueue::enqueue(DownloadJobRequest request, const ot::core::Settings& settings) {
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard lock(_mutex);
        if (_stopping) return 0;
        entry = std::make_shared<Entry>(_nextId++, std::move(request), settings);
        _entries.push_back(entry);
        _pending.push_back(entry);
        saveLocked();
    }
    _wake.notify_one();
    return entry->id;
}

BulkEnqueueResult DownloadQueue::enqueueBulk(std::vector<DownloadJobRequest> requests,
                                             const ot::core::Settings& settings) {
    BulkEnqueueResult res;
    {
        std::lock_guard lock(_mutex);
        if (_stopping) return res;
        for (auto& req : requests) {
            const std::string key = dedupKey(req.videoId, req.title, req.artistLine);
            bool dup = false;
            if (!key.empty()) {
                for (const auto& e : _entries) {
                    if (e->status == DownloadQueueStatus::Failed || e->status == DownloadQueueStatus::Cancelled)
                        continue;
                    if (dedupKey(e->request.videoId, e->request.title, e->request.artistLine) == key) {
                        dup = true;
                        break;
                    }
                }
            }
            if (dup) {
                ++res.skippedDuplicate;
                continue;
            }
            auto entry = std::make_shared<Entry>(_nextId++, std::move(req), settings);
            _entries.push_back(entry);
            _pending.push_back(entry);
            ++res.enqueued;
        }
        if (res.enqueued > 0) saveLocked();
    }
    if (res.enqueued > 0) _wake.notify_all();
    return res;
}

bool DownloadQueue::cancel(uint64_t id) {
    std::lock_guard lock(_mutex);
    const auto found = std::find_if(_entries.begin(), _entries.end(), [id](const auto& item) {
        return item->id == id;
    });
    if (found == _entries.end()) return false;
    const auto& entry = *found;
    if (entry->status == DownloadQueueStatus::Queued || entry->status == DownloadQueueStatus::Paused) {
        entry->pauseRequested.store(false, std::memory_order_relaxed);
        entry->cancel.store(true, std::memory_order_relaxed);
        entry->status = DownloadQueueStatus::Cancelled;
        entry->result.error = "cancelled";
        std::erase(_pending, entry);
        saveLocked();
        if (_pending.empty() && !_active) _idle.notify_all();
        return true;
    }
    if (entry->status != DownloadQueueStatus::Running) return false;
    entry->pauseRequested.store(false, std::memory_order_relaxed);
    entry->cancel.store(true, std::memory_order_relaxed);
    return true;
}

bool DownloadQueue::pause(uint64_t id) {
    std::lock_guard lock(_mutex);
    const auto found = std::find_if(_entries.begin(), _entries.end(), [id](const auto& item) {
        return item->id == id;
    });
    if (found == _entries.end()) return false;
    const auto& entry = *found;
    if (entry->status == DownloadQueueStatus::Queued) {
        entry->pauseRequested.store(true, std::memory_order_relaxed);
        entry->cancel.store(true, std::memory_order_relaxed);
        entry->status = DownloadQueueStatus::Paused;
        std::erase(_pending, entry);
        saveLocked();
        if (_pending.empty() && !_active) _idle.notify_all();
        return true;
    }
    if (entry->status == DownloadQueueStatus::Running) {
        entry->pauseRequested.store(true, std::memory_order_relaxed);
        entry->cancel.store(true, std::memory_order_relaxed);
        return true;
    }
    return false;
}

bool DownloadQueue::resume(uint64_t id) {
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard lock(_mutex);
        if (_stopping) return false;
        const auto found = std::find_if(_entries.begin(), _entries.end(), [id](const auto& item) {
            return item->id == id;
        });
        if (found == _entries.end() || (*found)->status != DownloadQueueStatus::Paused) return false;
        entry = *found;
        entry->pauseRequested.store(false, std::memory_order_relaxed);
        entry->cancel.store(false, std::memory_order_relaxed);
        entry->result = {};
        entry->status = DownloadQueueStatus::Queued;
        _pending.push_back(entry);
        saveLocked();
    }
    _wake.notify_one();
    return true;
}

bool DownloadQueue::pauseAll() {
    bool changed = false;
    std::lock_guard lock(_mutex);
    for (const auto& entry : _entries) {
        if (entry->status == DownloadQueueStatus::Queued) {
            entry->pauseRequested.store(true, std::memory_order_relaxed);
            entry->cancel.store(true, std::memory_order_relaxed);
            entry->status = DownloadQueueStatus::Paused;
            changed = true;
        } else if (entry->status == DownloadQueueStatus::Running) {
            entry->pauseRequested.store(true, std::memory_order_relaxed);
            entry->cancel.store(true, std::memory_order_relaxed);
            changed = true;
        }
    }
    if (changed) {
        _pending.clear();
        saveLocked();
        if (!_active) _idle.notify_all();
    }
    return changed;
}

bool DownloadQueue::resumeAll() {
    bool changed = false;
    {
        std::lock_guard lock(_mutex);
        if (_stopping) return false;
        for (const auto& entry : _entries) {
            if (entry->status == DownloadQueueStatus::Paused) {
                entry->pauseRequested.store(false, std::memory_order_relaxed);
                entry->cancel.store(false, std::memory_order_relaxed);
                entry->result = {};
                entry->status = DownloadQueueStatus::Queued;
                _pending.push_back(entry);
                changed = true;
            }
        }
        if (changed) saveLocked();
    }
    if (changed) _wake.notify_all();
    return changed;
}

bool DownloadQueue::allPaused() const {
    std::lock_guard lock(_mutex);
    bool hasPaused = false;
    for (const auto& entry : _entries) {
        if (entry->status == DownloadQueueStatus::Queued || entry->status == DownloadQueueStatus::Running) {
            return false;
        }
        if (entry->status == DownloadQueueStatus::Paused) hasPaused = true;
    }
    return hasPaused;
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
        saveLocked();
    }
    _wake.notify_one();
    return true;
}

bool DownloadQueue::removeRecord(uint64_t id, bool deleteFile) {
    std::filesystem::path toDelete;
    {
        std::lock_guard lock(_mutex);
        const auto found = std::find_if(_entries.begin(), _entries.end(), [id](const auto& item) {
            return item->id == id;
        });
        if (found == _entries.end()) return false;
        if ((*found)->status == DownloadQueueStatus::Running) return false;
        std::erase(_pending, *found);
        if (deleteFile && !(*found)->result.outputPath.empty()) toDelete = (*found)->result.outputPath;
        _entries.erase(found);
        saveLocked();
    }
    if (!toDelete.empty()) {
        std::error_code ec;
        std::filesystem::remove(toDelete, ec);
        std::filesystem::path lrc = toDelete;
        lrc.replace_extension(L".lrc");
        std::filesystem::remove(lrc, ec);
    }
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
        result.push_back({entry->id, entry->status, entry->progress, entry->request.videoId,
                          std::move(title), std::move(artist), entry->request.album,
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
        LyricsFetcher lyricsFetcher;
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
            lyricsFetcher = _lyricsFetcher;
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

        // Best-effort off-thread synced lyrics fetch so offline downloads carry an atomic .lrc sidecar (D7-23).
        if (result.error.empty() && request.writeLrcSidecar && request.metadata.syncedLyrics.empty() &&
            lyricsFetcher && entry->settings.flag("lyricsInDownloads") && !request.title.empty()) {
            try {
                auto fetched = lyricsFetcher(request.title, request.artistLine, request.album,
                                             request.trackDurationMs, &entry->cancel);
                if (!fetched.empty()) request.metadata.syncedLyrics = std::move(fetched);
            } catch (...) {
                // Best effort — never fail a download because lyrics lookup failed.
            }
        }

        if (result.error.empty()) result = runDownloadJob(request, entry->settings, _cache);

        {
            std::lock_guard lock(_mutex);
            entry->result = std::move(result);
            if (entry->result.ok) {
                entry->status = DownloadQueueStatus::Completed;
                entry->progress = 1.0;
                entry->pauseRequested.store(false, std::memory_order_relaxed);
            } else if (entry->pauseRequested.load(std::memory_order_relaxed)) {
                entry->status = DownloadQueueStatus::Paused;
                entry->pauseRequested.store(false, std::memory_order_relaxed);
                entry->result.error = "paused";
            } else if (entry->cancel.load(std::memory_order_relaxed) || entry->result.error == "cancelled") {
                entry->status = DownloadQueueStatus::Cancelled;
            } else {
                entry->status = DownloadQueueStatus::Failed;
            }
            _active.reset();
            saveLocked();
            if (_pending.empty()) _idle.notify_all();
        }
    }
}

} // namespace ot::audio::downloads
