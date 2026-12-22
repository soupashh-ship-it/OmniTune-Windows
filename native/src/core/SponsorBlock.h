#pragma once
// SponsorBlock k-anonymity client (matches ShadeTube 0.18.0 privacy & skip semantics):
//   - Only the first 4 lowercase hex chars of SHA-256(videoId) are sent to https://sponsor.ajay.app/api/skipSegments/<prefix>.
//   - Strict HTTPS + exact host validation; never sends full video IDs over the network.
//   - Per-segment armed flag prevents seek loops and honors user "unskip" when seeking into a skipped segment.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::core {

class SponsorBlock {
public:
    struct Segment {
        int64_t startMs = 0;
        int64_t endMs = 0;
        std::string category;
        int64_t videoDurationMs = 0;
    };

    enum class State { Idle, Loading, Ready, Failed };

    SponsorBlock();
    ~SponsorBlock();
    SponsorBlock(const SponsorBlock&) = delete;
    SponsorBlock& operator=(const SponsorBlock&) = delete;

    // UI thread: switch to a YouTube video ("" clears state). Starts async k-anonymity fetch when enabled.
    void setVideo(const std::string& videoId, int64_t videoDurationMs = 0);
    // UI thread: poll every ~200-250 ms. Returns target seek ms when inside an armed segment, else nullopt.
    std::optional<int64_t> check(int64_t positionMs);
    // UI thread: pull completed async fetch results safely.
    void poll();

    void setEnabled(bool enabled);
    bool enabled() const { return _enabled; }
    void setCategoriesCsv(std::string_view csv);
    void setCategories(std::vector<std::string> categories);
    const std::vector<std::string>& categories() const { return _categories; }

    const std::vector<Segment>& segments() const { return _segments; }
    const Segment* lastSkipped() const;
    const std::string& videoId() const { return _videoId; }
    State state() const { return _state; }

    // Inject normalized segments directly (unit tests).
    void setSegmentsForTest(std::vector<Segment> raw, int64_t videoDurationMs = 0);

    // Pure helpers (unit tests + security checks).
    static std::vector<std::string> defaultCategories();
    static std::vector<std::string> parseCategoriesCsv(std::string_view csv);
    static std::string categoriesKey(const std::vector<std::string>& categories);
    static std::string sha256Hex(std::string_view data);
    static std::string buildHashPrefixUrl(std::string_view videoId, const std::vector<std::string>& categories);
    static bool isAllowedEndpointUrl(std::string_view url);
    static std::vector<Segment> parseResponse(std::string_view json, std::string_view videoId);
    static std::vector<Segment> normalize(std::vector<Segment> segments, int64_t videoDurationMs = 0);
    static std::vector<Segment> fetchSegments(const std::string& videoId, const std::vector<std::string>& categories);
    static std::string categoryLabel(std::string_view category);

    // D6-17: Offline SponsorBlock segment sidecar (<mediaPath>.sb.json) for downloaded playback.
    static std::wstring sidecarPathForMedia(std::wstring_view mediaPath);
    static bool saveSegmentsSidecar(std::wstring_view mediaPath, const std::vector<Segment>& segments);
    static std::vector<Segment> loadSegmentsSidecar(std::wstring_view mediaPath);
    // Loads offline sidecar segments first when present; otherwise falls back to setVideo().
    bool setVideoOrOffline(const std::string& videoId, std::wstring_view mediaPath, int64_t videoDurationMs = 0);

private:
    struct CacheEntry {
        std::string key;
        std::vector<Segment> raw;
    };

    struct PendingResult {
        uint64_t generation = 0;
        std::string cacheKey;
        std::string videoId;
        bool ok = false;
        std::vector<Segment> raw;
    };

    struct FetchJob {
        uint64_t generation = 0;
        std::string cacheKey;
        std::string videoId;
        std::vector<std::string> categories;
    };

    struct WorkerState {
        std::atomic<uint64_t> generation{0};
        std::mutex queueMutex;
        std::condition_variable cv;
        std::optional<FetchJob> nextJob;
        bool stopping = false;
        std::mutex pendingMutex;
        std::optional<PendingResult> pending;
    };

    void ensureFetched();
    void ensureWorkerStarted();
    void apply(const std::vector<Segment>& raw);
    const std::vector<Segment>* findCache(const std::string& key) const;
    void storeCache(std::string key, std::vector<Segment> raw);

    bool _enabled = true;
    std::vector<std::string> _categories;
    std::string _videoId;
    int64_t _videoDurationMs = 0;
    std::string _requestKey;
    std::vector<Segment> _segments;
    std::vector<unsigned char> _armed;
    int _lastSkipped = -1;
    int64_t _lastPos = -1;
    State _state = State::Idle;
    int64_t _failedAtMs = 0;
    std::vector<CacheEntry> _cache;

    std::shared_ptr<WorkerState> _workerState;
    std::thread _worker;
};

} // namespace ot::core
