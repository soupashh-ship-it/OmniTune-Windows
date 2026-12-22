// Progressive media buffer backed by CreateFileMappingW + MapViewOfFile (v0.2.1 above 1 MB, always for us), with
// the same publish granularity and seek-restart threshold so prefetch/seek behaviour matches.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <shared_mutex>
#include <span>

namespace ot::audio {

namespace fs = std::filesystem;

class ProgressiveBuffer {
public:
    static constexpr int kChunkSize = 1 << 20;             // 1 MB per range request
    static constexpr int kTailSize = 64 * 1024;            // 64 KB parallel tail fetch
    static constexpr int kPieceSize = 64 * 1024;           // publish granularity
    static constexpr int64_t kRestartDistance = 128 * 1024; // seek ahead beyond this restarts the request
    static constexpr int64_t kMapThreshold = 1LL << 20;    // file-mapping backing above 1 MB

    explicit ProgressiveBuffer(int64_t initialCapacity = 4 * 1024 * 1024);
    ~ProgressiveBuffer();

    ProgressiveBuffer(const ProgressiveBuffer&) = delete;
    ProgressiveBuffer& operator=(const ProgressiveBuffer&) = delete;

    bool valid() const;
    bool mapped() const;
    int64_t size() const;
    int64_t capacity() const;
    const fs::path& backingFile() const { return _path; }

    // Appends at the current end, growing the mapping as needed.
    bool append(std::span<const std::byte> data);
    std::size_t readAt(int64_t offset, std::span<std::byte> destination) const;

    // Remote experiment hooks (no dependencies yet): where the next range request should start.
    void publish(int64_t bytesAvailable) { _published.store(bytesAvailable, std::memory_order_release); }
    int64_t published() const { return _published.load(std::memory_order_acquire); }
    bool shouldRestartActiveRequest(int64_t seekTarget) const {
        return seekTarget - _published.load(std::memory_order_acquire) > kRestartDistance;
    }

private:
    bool ensureCapacityLocked(int64_t required);
    void releaseLocked();

    mutable std::shared_mutex _mutex;
    fs::path _path;
    void* _file = nullptr;   // HANDLE
    void* _mapping = nullptr;
    unsigned char* _view = nullptr;
    int64_t _capacity = 0;
    int64_t _size = 0;
    std::atomic<int64_t> _published{0};
};

} // namespace ot::audio
