#include "audio/HttpMediaBuffer.h"

#include "core/Log.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <new>

namespace ot::audio {

namespace {

constexpr int64_t kChunk = 1 << 20;
constexpr int64_t kTail = 64 * 1024;
constexpr int64_t kPiece = 64 * 1024;
constexpr int64_t kRestartDistance = 128 * 1024;
constexpr int kMaxRetries = 3;
constexpr uint32_t kBackoffMs[kMaxRetries] = {400, 1200, 3000};

int64_t contentLengthFromUrl(const std::string& url) {
    for (const char* key : {"?clen=", "&clen="}) {
        const auto p = url.find(key);
        if (p == std::string::npos) continue;
        int64_t v = 0;
        bool overflow = false;
        for (size_t i = p + 6; i < url.size() && url[i] >= '0' && url[i] <= '9'; ++i) {
            const int64_t d = url[i] - '0';
            if (v > ((std::numeric_limits<int64_t>::max)() - d) / 10) {
                overflow = true;
                break;
            }
            v = v * 10 + d;
        }
        if (!overflow && v > 0) return v;
    }
    return -1;
}

} // namespace

HttpMediaBuffer::HttpMediaBuffer(std::string url, std::wstring localPath, int64_t contentLength,
                                 std::atomic<int64_t>* memCounter)
    : _url(std::move(url)), _localPath(std::move(localPath)), _memCounter(memCounter) {
    _attention = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    _cancelEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (contentLength > 0) _length.store(contentLength);
}

HttpMediaBuffer::~HttpMediaBuffer() {
    cancel();
    release();
    if (_attention) ::CloseHandle(static_cast<HANDLE>(_attention));
    if (_cancelEvent) ::CloseHandle(static_cast<HANDLE>(_cancelEvent));
}

void HttpMediaBuffer::start() {
    _thread = std::thread([this] { run(); });
}

void HttpMediaBuffer::cancel() {
    _cancelled.store(true, std::memory_order_release);
    if (_attention) ::SetEvent(static_cast<HANDLE>(_attention));
    if (_cancelEvent) ::SetEvent(static_cast<HANDLE>(_cancelEvent));
    std::lock_guard lock(_mutex);
    _cv.notify_all();
}

void HttpMediaBuffer::release() {
    if (_thread.joinable()) _thread.join();
    std::lock_guard lock(_mutex);
    if (_memCounter && _counted) _memCounter->fetch_sub(_allocated);
    _counted = false;
    _heap.reset();
    unmap();
    _data = nullptr;
    _allocated = 0;
}

int64_t HttpMediaBuffer::waitForLength() {
    std::unique_lock lock(_mutex);
    _cv.wait(lock, [&] { return _allocated > 0 || _failed.load() || _cancelled.load(); });
    return _allocated > 0 && !_cancelled.load() ? _allocated : -1;
}

HttpMediaBuffer::ReadStatus HttpMediaBuffer::read(int64_t offset, void* dst, size_t size) {
    if (size == 0) return ReadStatus::Ok;
    if (offset < 0 || !dst || size > static_cast<size_t>((std::numeric_limits<int64_t>::max)() - offset)) {
        return ReadStatus::Failed;
    }
    const int64_t end = offset + static_cast<int64_t>(size);
    std::unique_lock lock(_mutex);
    const uint64_t gen = _interruptGen;
    for (;;) {
        if (_cancelled.load()) return ReadStatus::Cancelled;
        if (_data && end <= _allocated && availableLocked(offset, end)) {
            if (_readAhead.load(std::memory_order_relaxed) > 0) {
                _readPos = end;
                if (_windowWait && _attention) ::SetEvent(static_cast<HANDLE>(_attention));
            }
            if (!_mapped) {
                std::memcpy(dst, _data + offset, size);
                return ReadStatus::Ok;
            }
            if (copyMapped(dst, _data + offset, size)) return ReadStatus::Ok;
            _error = "read error (stream buffer mapping unreadable)";
            _failed.store(true, std::memory_order_release);
            _cv.notify_all();
            return ReadStatus::Failed;
        }
        if (_failed.load()) return ReadStatus::Failed;
        if (_interruptGen != gen) return ReadStatus::Interrupted;
        if (_allocated > 0) {
            if (end > _allocated) return ReadStatus::Failed;
            const int64_t missing = firstMissingLocked(offset);
            if (missing >= 0 && missing < end) {
                _priority = missing;
                if (_readAhead.load(std::memory_order_relaxed) > 0) _readPos = missing;
                if (_reqPos < 0 || missing < _reqPos || missing - _reqPos > kRestartDistance) {
                    if (_reqPos >= 0) _restart = true;
                    if (_attention) ::SetEvent(static_cast<HANDLE>(_attention));
                }
            }
        }
        _waiters.fetch_add(1);
        _cv.wait(lock);
        _waiters.fetch_sub(1);
    }
}

void HttpMediaBuffer::interruptWaiters() {
    std::lock_guard lock(_mutex);
    ++_interruptGen;
    _cv.notify_all();
}

float HttpMediaBuffer::fraction() const {
    const int64_t len = _length.load(std::memory_order_acquire);
    if (len <= 0) return 0.f;
    return std::clamp(static_cast<float>(static_cast<double>(_downloaded.load()) / static_cast<double>(len)), 0.f, 1.f);
}

std::string HttpMediaBuffer::errorMessage() const {
    std::lock_guard lock(_mutex);
    return _error;
}

void HttpMediaBuffer::addRangeLocked(int64_t begin, int64_t end) {
    if (end <= begin) return;
    auto it = std::lower_bound(_ranges.begin(), _ranges.end(), std::pair{begin, begin});
    if (it != _ranges.begin() && std::prev(it)->second >= begin) --it;
    auto last = it;
    while (last != _ranges.end() && last->first <= end) {
        begin = std::min(begin, last->first);
        end = std::max(end, last->second);
        ++last;
    }
    it = _ranges.erase(it, last);
    _ranges.insert(it, {begin, end});
}

bool HttpMediaBuffer::availableLocked(int64_t begin, int64_t end) const {
    auto it = std::upper_bound(_ranges.begin(), _ranges.end(), std::pair{begin, INT64_MAX});
    if (it == _ranges.begin()) return false;
    --it;
    return it->first <= begin && it->second >= end;
}

int64_t HttpMediaBuffer::firstMissingLocked(int64_t from) const {
    const int64_t len = _allocated;
    for (;;) {
        if (from >= len) return -1;
        for (const auto& [b, e] : _ranges) {
            if (e <= from) continue;
            if (b > from) break;
            from = e;
        }
        if (from >= len) return -1;
        if (_reservedBegin >= 0 && from >= _reservedBegin && from < _reservedEnd) {
            from = _reservedEnd;
            continue;
        }
        return from;
    }
}

int64_t HttpMediaBuffer::nextRangeStartLocked(int64_t pos) const {
    int64_t next = _allocated;
    for (const auto& [b, e] : _ranges) {
        if (b > pos) {
            next = b;
            break;
        }
    }
    if (_reservedBegin > pos) next = std::min(next, _reservedBegin);
    return next;
}

void HttpMediaBuffer::run() {
    ::SetThreadDescription(::GetCurrentThread(), L"ot-audio-download");
    try {
        if (!_localPath.empty()) runLocal();
        else runHttp();
    } catch (const std::exception& e) {
        fail(std::string("download: ") + e.what(), false);
    } catch (...) {
        fail("download: unknown error", false);
    }
    _finished.store(true, std::memory_order_release);
    std::lock_guard lock(_mutex);
    _cv.notify_all();
}

bool HttpMediaBuffer::allocate(int64_t length) {
    if (length <= 0 || length > (int64_t(1) << 32)) {
        fail("invalid content length " + std::to_string(length), false);
        return false;
    }
    if (length > kMapThreshold && mapTemporary(length)) return true;
    if (length > (int64_t(1) << 31)) {
        fail("content too large for memory (" + std::to_string(length) + " bytes)", false);
        return false;
    }
    std::unique_ptr<uint8_t[]> block(new (std::nothrow) uint8_t[static_cast<size_t>(length)]);
    if (!block) {
        fail("out of memory", false);
        return false;
    }
    std::lock_guard lock(_mutex);
    _heap = std::move(block);
    _data = _heap.get();
    _allocated = length;
    _length.store(length, std::memory_order_release);
    if (_memCounter) {
        _memCounter->fetch_add(length);
        _counted = true;
    }
    _cv.notify_all();
    return true;
}

void HttpMediaBuffer::fail(std::string message, bool expired) {
    ot::core::Log::warn("HttpMediaBuffer", message);
    std::lock_guard lock(_mutex);
    _error = std::move(message);
    _expired.store(expired);
    _failed.store(true, std::memory_order_release);
    _cv.notify_all();
}

bool HttpMediaBuffer::backoff(int attempt) {
    const uint64_t deadline = ::GetTickCount64() + kBackoffMs[std::clamp(attempt - 1, 0, kMaxRetries - 1)];
    while (!_cancelled.load()) {
        const uint64_t now = ::GetTickCount64();
        if (now >= deadline) return true;
        ::WaitForSingleObject(static_cast<HANDLE>(_attention), static_cast<DWORD>(deadline - now));
    }
    return false;
}

void HttpMediaBuffer::runHttp() {
    std::shared_ptr<HttpState> http = connect();
    if (!http) return;

    int64_t known = _length.load();
    if (known <= 0) known = contentLengthFromUrl(_url);
    if (known > 0 && !allocate(known)) return;

    std::thread side;
    struct JoinSide {
        std::thread& t;
        ~JoinSide() {
            if (t.joinable()) t.join();
        }
    } joinSide{side};
    {
        std::lock_guard lock(_mutex);
        if (_allocated > 4 * kTail) {
            _reservedBegin = _allocated - kTail;
            _reservedEnd = _allocated;
        }
    }
    if (_reservedBegin >= 0) {
        side = std::thread([this, state = http, begin = _reservedBegin, end = _reservedEnd] {
            int64_t got = 0;
            std::string error;
            for (int attempt = 0; attempt < 2 && !_cancelled.load(); ++attempt)
                if (fetch(*state, begin, end, true, got, error) != Fetch::Retry) break;
            std::lock_guard lock(_mutex);
            _reservedBegin = _reservedEnd = -1;
            if (_attention) ::SetEvent(static_cast<HANDLE>(_attention));
        });
    }

    int attempt = 0;
    bool complete = false;
    while (!_cancelled.load()) {
        if (stale(*http)) {
            ot::core::Log::info("HttpMediaBuffer", "proxy setting changed: reconnecting");
            http = connect();
            if (!http) return;
        }
        int64_t start = 0, end = -1;
        bool waitForSide = false, waitForReader = false;
        {
            std::lock_guard lock(_mutex);
            if (_allocated > 0) {
                start = firstMissingLocked(_priority);
                if (start < 0) start = firstMissingLocked(0);
                if (start < 0) {
                    if (_reservedBegin < 0) {
                        complete = true;
                        break;
                    }
                    waitForSide = true;
                } else {
                    end = std::min(start + kChunk, nextRangeStartLocked(start));
                    if (const int64_t ahead = _readAhead.load(std::memory_order_relaxed); ahead > 0) {
                        const int64_t windowEnd = _readPos + ahead;
                        if (start >= windowEnd) waitForReader = true;
                        else end = std::min(end, std::max(windowEnd, start + kPiece * 4));
                    }
                }
            }
            _restart = false;
            _windowWait = waitForReader;
            _reqPos = waitForSide || waitForReader ? -1 : start;
        }
        if (waitForSide || waitForReader) {
            ::WaitForSingleObject(static_cast<HANDLE>(_attention), waitForReader ? 1000 : 200);
            continue;
        }
        int64_t got = 0;
        std::string error;
        const Fetch result = fetch(*http, start, end, false, got, error);
        {
            std::lock_guard lock(_mutex);
            _reqPos = -1;
        }
        switch (result) {
        case Fetch::Ok:
        case Fetch::Restart:
            attempt = 0;
            break;
        case Fetch::Cancelled:
            return;
        case Fetch::Fatal:
            fail(error, _expired.load());
            return;
        case Fetch::Retry:
            if (got > 0) attempt = 0;
            if (++attempt > kMaxRetries) {
                fail(error, false);
                return;
            }
            ot::core::Log::warn("HttpMediaBuffer", "range failed (" + error + "), retry " + std::to_string(attempt));
            if (!backoff(attempt)) return;
            break;
        }
    }

    if (complete && _onComplete && !_cancelled.load()) {
        if (side.joinable()) side.join();
        const uint8_t* data = nullptr;
        int64_t length = 0;
        {
            std::lock_guard lock(_mutex);
            data = _data;
            length = _allocated;
        }
        try {
            if (data && length > 0) _onComplete(data, length);
        } catch (const std::exception& e) {
            ot::core::Log::warn("HttpMediaBuffer", std::string("onComplete failed: ") + e.what());
        } catch (...) {
            ot::core::Log::warn("HttpMediaBuffer", "onComplete failed");
        }
    }
}

} // namespace ot::audio
