#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::audio {

struct CatalogVideoResult {
    std::string videoId;
    std::string title;
    std::string artist;
    int64_t durationMs = 0;

    friend bool operator==(const CatalogVideoResult&, const CatalogVideoResult&) = default;
};

struct CatalogSearchSnapshot {
    std::string query;
    std::vector<CatalogVideoResult> results;
    std::string error;
    bool searching = false;
};

// Debounced YouTube video catalog search. Network work runs on one background thread, and a newer
// query cancels the in-flight request before it can publish stale results.
class YouTubeCatalogSearch {
public:
    using SearchFunction = std::function<std::vector<CatalogVideoResult>(
        std::string_view query, const std::atomic<bool>* cancellation, std::string& error)>;

    explicit YouTubeCatalogSearch(SearchFunction search = {});
    ~YouTubeCatalogSearch();
    YouTubeCatalogSearch(const YouTubeCatalogSearch&) = delete;
    YouTubeCatalogSearch& operator=(const YouTubeCatalogSearch&) = delete;

    void setQuery(std::string query);
    CatalogSearchSnapshot snapshot() const;
    bool waitUntilSettled(std::chrono::milliseconds timeout) const;

private:
    void worker();

    SearchFunction _search;
    mutable std::mutex _mutex;
    mutable std::condition_variable _settled;
    std::condition_variable _wake;
    std::string _query;
    std::vector<CatalogVideoResult> _results;
    std::string _error;
    std::uint64_t _revision = 0;
    std::uint64_t _publishedRevision = 0;
    bool _searching = false;
    bool _stopping = false;
    std::atomic<bool> _cancelActive{false};
    std::thread _thread;
};

} // namespace ot::audio
