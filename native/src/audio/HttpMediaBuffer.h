#pragma once
// Async WinHTTP range-request progressive buffer with random access (ported from ShadeTube ProgressiveBuffer).
//
// Fills a contiguous stream (or memory-mapped temporary file above kMapThreshold) using 1 MB range requests and a
// parallel 64 KB tail probe so decoders can open headers/cues/moov and start playing in ~250 ms while the rest of the
// song downloads in the background. When the full download completes, onComplete is called once so AudioCacheStore can
// persist the verified stream.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ot::audio {

class HttpMediaBuffer {
public:
    enum class ReadStatus { Ok, Interrupted, Cancelled, Failed };
    static constexpr int64_t kMapThreshold = 1LL << 20;

    bool mapped() const { return _mapped; }

    HttpMediaBuffer(std::string url, std::wstring localPath = {}, int64_t contentLength = 0,
                    std::atomic<int64_t>* memCounter = nullptr);
    ~HttpMediaBuffer();
    HttpMediaBuffer(const HttpMediaBuffer&) = delete;
    HttpMediaBuffer& operator=(const HttpMediaBuffer&) = delete;

    void setReadAhead(int64_t bytes) { _readAhead.store(bytes, std::memory_order_release); }
    void setOnComplete(std::function<void(const uint8_t* data, int64_t length)> fn) { _onComplete = std::move(fn); }
    void setUserAgent(std::wstring userAgent) { _userAgent = std::move(userAgent); }

    void start();
    void cancel();
    void release();
    bool finished() const { return _finished.load(std::memory_order_acquire); }
    bool cancelled() const { return _cancelled.load(std::memory_order_acquire); }

    int64_t waitForLength();
    int64_t length() const { return _length.load(std::memory_order_acquire); }

    ReadStatus read(int64_t offset, void* dst, size_t size);

    void interruptWaiters();
    bool hasWaiters() const { return _waiters.load(std::memory_order_acquire) > 0; }

    float fraction() const;
    bool failed() const { return _failed.load(std::memory_order_acquire); }
    bool expired() const { return _expired.load(std::memory_order_acquire); }
    std::string errorMessage() const;

private:
    enum class Fetch { Ok, Restart, Cancelled, Retry, Fatal };
    struct HttpState;

    void run();
    void runLocal();
    void runHttp();
    std::shared_ptr<HttpState> connect();
    static bool stale(const HttpState& http);
    static bool copyMapped(void* dst, const uint8_t* src, size_t n);
    Fetch fetch(HttpState& http, int64_t start, int64_t end, bool side, int64_t& got, std::string& error);
    int waitOp(void* doneEvent, bool side);
    bool allocate(int64_t length);
    bool mapTemporary(int64_t length);
    bool mapLocal(void* file, int64_t length);
    void unmap();
    void fail(std::string message, bool expired);
    bool backoff(int attempt);

    void addRangeLocked(int64_t begin, int64_t end);
    bool availableLocked(int64_t begin, int64_t end) const;
    int64_t firstMissingLocked(int64_t from) const;
    int64_t nextRangeStartLocked(int64_t pos) const;

    const std::string _url;
    const std::wstring _localPath;
    std::atomic<int64_t>* _memCounter = nullptr;
    bool _counted = false;
    std::function<void(const uint8_t*, int64_t)> _onComplete;
    std::wstring _userAgent;

    mutable std::mutex _mutex;
    std::condition_variable _cv;
    std::unique_ptr<uint8_t[]> _heap;
    uint8_t* _data = nullptr;
    void* _file = nullptr;
    void* _mapping = nullptr;
    bool _mapped = false;
    int64_t _allocated = 0;
    std::atomic<int64_t> _length{0};
    std::atomic<int64_t> _downloaded{0};
    std::vector<std::pair<int64_t, int64_t>> _ranges;

    int64_t _priority = 0;
    int64_t _reqPos = -1;
    bool _restart = false;
    int64_t _reservedBegin = -1;
    int64_t _reservedEnd = -1;
    std::atomic<int64_t> _readAhead{0};
    int64_t _readPos = 0;
    bool _windowWait = false;

    uint64_t _interruptGen = 0;
    std::atomic<int> _waiters{0};
    std::atomic<bool> _cancelled{false};
    std::atomic<bool> _failed{false};
    std::atomic<bool> _expired{false};
    std::atomic<bool> _finished{false};
    std::string _error;

    void* _attention = nullptr;
    void* _cancelEvent = nullptr;
    std::thread _thread;
};

} // namespace ot::audio
