#pragma once
// Random-access media buffer + Media Foundation IMFByteStream (supporting local files, SSRF-guarded HTTP ranged
// reads with read-ahead throttling, and fragmented MP4 ByteStreamView header/offset remapping for sidx seeking).
#include <mfidl.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ot::video {

struct VideoSource {
    std::string url;
    std::wstring localPath;
    int64_t contentLength = 0;          // 0 = probed on open
    std::string mimeType = "video/mp4"; // "video/mp4" | "video/webm"
    int64_t readAheadBytes = 6LL << 20; // download window ahead of reader (0 = full stream)
};

struct ByteStreamView {
    std::vector<uint8_t> head;
    int64_t bodyOffset = 0;
};

class VideoRangeBuffer {
public:
    enum class ReadStatus { Ok, Interrupted, Cancelled, Failed };

    explicit VideoRangeBuffer(VideoSource source);
    ~VideoRangeBuffer();
    VideoRangeBuffer(const VideoRangeBuffer&) = delete;
    VideoRangeBuffer& operator=(const VideoRangeBuffer&) = delete;

    void start();
    void cancel();
    void release();

    int64_t waitForLength();
    int64_t length() const { return length_.load(std::memory_order_acquire); }
    ReadStatus read(int64_t offset, void* dst, std::size_t size);
    void interruptWaiters();

    float fraction() const;
    int64_t downloadedBytes() const { return downloaded_.load(std::memory_order_acquire); }
    bool failed() const { return failed_.load(std::memory_order_acquire); }
    bool expired() const { return expired_.load(std::memory_order_acquire); }
    bool finished() const { return finished_.load(std::memory_order_acquire); }
    std::string errorMessage() const;

private:
    struct Span {
        int64_t start = 0;
        int64_t end = 0;
    };

    void runHttp();
    bool hasRangeLocked(int64_t start, int64_t end) const;
    std::optional<int64_t> missingInWindowLocked(int64_t start, int64_t end) const;
    void recordSpanLocked(int64_t start, int64_t end);
    bool writeTempAtLocked(int64_t offset, const void* data, std::size_t size);
    bool readBackingAtLocked(int64_t offset, void* dst, std::size_t size);

    VideoSource source_;
    void* fileHandle_ = nullptr; // HANDLE
    std::filesystem::path tempPath_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Span> spans_;
    int64_t desiredOffset_ = -1;
    int64_t lastReadEnd_ = 0;
    bool interrupt_ = false;
    std::string error_;

    std::atomic<int64_t> length_{-1};
    std::atomic<int64_t> downloaded_{0};
    std::atomic<bool> started_{false};
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> failed_{false};
    std::atomic<bool> expired_{false};
    std::atomic<bool> finished_{false};
    std::thread thread_;
};

HRESULT createVideoByteStream(std::shared_ptr<VideoRangeBuffer> buffer, const std::string& mimeType,
                              IMFByteStream** out, std::shared_ptr<const ByteStreamView> view = nullptr);

} // namespace ot::video
