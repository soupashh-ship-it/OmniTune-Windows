#include "audio/YouTubeCatalogSearch.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <YoutubeExplode/YoutubeClient.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <utility>

namespace ot::audio {
namespace {

class CancellationBridge {
public:
    explicit CancellationBridge(const std::atomic<bool>* cancellation) : _cancellation(cancellation) {
        if (_cancellation) {
            _watcher = std::thread([this] {
                while (!_stop.load(std::memory_order_relaxed)) {
                    if (_cancellation->load(std::memory_order_relaxed)) {
                        _source.cancel();
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            });
        }
    }

    ~CancellationBridge() {
        _stop.store(true, std::memory_order_relaxed);
        if (_watcher.joinable()) _watcher.join();
    }

    YoutubeExplode::CancellationToken token() const { return _source.token(); }

private:
    const std::atomic<bool>* _cancellation = nullptr;
    std::atomic<bool> _stop{false};
    YoutubeExplode::CancellationTokenSource _source;
    std::thread _watcher;
};

std::vector<CatalogVideoResult> searchYouTube(std::string_view query, const std::atomic<bool>* cancellation,
                                              std::string& error) {
    if (cancellation && cancellation->load(std::memory_order_relaxed)) {
        error = "cancelled";
        return {};
    }
    try {
        YoutubeExplode::YoutubeClient client;
        CancellationBridge bridge(cancellation);
        const auto videos = client.search().getVideos(std::string(query), 20, bridge.token());
        std::vector<CatalogVideoResult> results;
        results.reserve(videos.size());
        for (const auto& video : videos) {
            CatalogVideoResult result;
            result.videoId = video.id().value();
            result.title = video.title();
            result.artist = video.author().channelTitle();
            if (video.duration()) result.durationMs = video.duration()->count();
            results.push_back(std::move(result));
        }
        return results;
    } catch (const std::exception& ex) {
        error = cancellation && cancellation->load(std::memory_order_relaxed) ? "cancelled" : ex.what();
        return {};
    }
}

} // namespace

YouTubeCatalogSearch::YouTubeCatalogSearch(SearchFunction search)
    : _search(std::move(search)), _thread([this] { worker(); }) {}

YouTubeCatalogSearch::~YouTubeCatalogSearch() {
    {
        std::lock_guard lock(_mutex);
        _stopping = true;
        _cancelActive.store(true, std::memory_order_relaxed);
    }
    _wake.notify_all();
    _settled.notify_all();
    if (_thread.joinable()) _thread.join();
}

void YouTubeCatalogSearch::setQuery(std::string query) {
    const auto notSpace = [](unsigned char value) { return !std::isspace(value); };
    const auto first = std::find_if(query.begin(), query.end(), notSpace);
    const auto last = std::find_if(query.rbegin(), query.rend(), notSpace).base();
    query = first < last ? std::string(first, last) : std::string();
    {
        std::lock_guard lock(_mutex);
        if (_query == query) return;
        _query = std::move(query);
        ++_revision;
        _results.clear();
        _error.clear();
        _searching = _query.size() >= 2;
        _cancelActive.store(true, std::memory_order_relaxed);
        if (!_searching) {
            _publishedRevision = _revision;
            _settled.notify_all();
        }
    }
    _wake.notify_all();
}

CatalogSearchSnapshot YouTubeCatalogSearch::snapshot() const {
    std::lock_guard lock(_mutex);
    return {_query, _results, _error, _searching};
}

bool YouTubeCatalogSearch::waitUntilSettled(std::chrono::milliseconds timeout) const {
    std::unique_lock lock(_mutex);
    return _settled.wait_for(lock, timeout,
                             [this] { return _stopping || (!_searching && _publishedRevision == _revision); });
}

void YouTubeCatalogSearch::worker() {
    std::uint64_t consumedRevision = 0;
    for (;;) {
        std::unique_lock lock(_mutex);
        _wake.wait(lock, [this, consumedRevision] { return _stopping || _revision != consumedRevision; });
        if (_stopping) return;

        const std::uint64_t revision = _revision;
        const std::string query = _query;
        consumedRevision = revision;
        if (query.size() < 2) {
            _results.clear();
            _error.clear();
            _searching = false;
            _publishedRevision = revision;
            _settled.notify_all();
            continue;
        }

        // A short pause keeps each keystroke from starting a separate network request.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        if (_wake.wait_until(lock, deadline, [this, revision] { return _stopping || _revision != revision; })) {
            if (_stopping) return;
            continue;
        }
        _cancelActive.store(false, std::memory_order_relaxed);
        lock.unlock();

        std::string error;
        std::vector<CatalogVideoResult> results;
        try {
            results = _search ? _search(query, &_cancelActive, error) : searchYouTube(query, &_cancelActive, error);
        } catch (const std::exception& ex) {
            error = ex.what();
        } catch (...) {
            error = "unknown error while searching YouTube";
        }

        lock.lock();
        if (_stopping) return;
        if (_revision == revision) {
            _results = std::move(results);
            _error = std::move(error);
            _searching = false;
            _publishedRevision = revision;
            _settled.notify_all();
        }
    }
}

} // namespace ot::audio
