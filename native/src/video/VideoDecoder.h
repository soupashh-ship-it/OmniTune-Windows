#pragma once
// Windows Media Foundation video decoder on its own thread: DXVA2/D3D11 NV12 slot-texture pipeline with
// automatic software RGB32 fallback, fragmented-MP4 sidx segment seeking, and bounded catch-up queue.
#include "audio/Fmp4Index.h"
#include "video/VideoByteStream.h"

#include <d3d11.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ot::video {

enum class DecoderState { Opening, Running, Ended, Failed };

struct VideoFormat {
    int width = 0;
    int height = 0;
    int texWidth = 0;
    int texHeight = 0;
    double fps = 0.0;
    bool hardware = false;
    bool bt709 = true;
    bool fullRange = false;
};

class VideoDecoder {
public:
    static constexpr int kSlots = 4;

    struct Frame {
        int64_t ptsUs = 0;
        int64_t durUs = 0;
        int slot = -1;
        int width = 0;
        int height = 0;
        int texWidth = 0;
        int texHeight = 0;
    };

    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        std::vector<uint8_t> pixels;
        std::size_t bytes = 0;
    };

    VideoDecoder(VideoSource source, ID3D11Device* device, ID2D1Multithread* d2dLock, int64_t startUs);
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    void seek(int64_t us);
    void skipUntil(int64_t us);
    void stop();

    DecoderState state() const { return state_.load(std::memory_order_acquire); }
    bool expired() const { return buffer_ && buffer_->expired(); }
    float bufferedFraction() const { return buffer_ ? buffer_->fraction() : 0.0f; }
    std::size_t bufferedBytes() const { return slotBytes_.load(std::memory_order_acquire); }
    double lastSeekLatencyMs() const { return seekLatencyMs_.load(std::memory_order_relaxed); }
    uint64_t slotGeneration() const { return slotGen_.load(std::memory_order_acquire); }

    std::string error() const;
    VideoFormat format() const;
    void peek(std::vector<Frame>& out) const;
    void take(int count);
    const Slot& slot(int index) const { return slots_[index]; }

private:
    struct Mf;

    void start(int64_t startUs);
    void run();
    bool open();
    bool openReader(bool hardware, int64_t atUs);
    bool decodeOne();
    void flushQueueLocked();
    void releaseSlots();
    void fail(std::string message);

    VideoSource source_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID2D1Multithread> d2dLock_;
    std::shared_ptr<VideoRangeBuffer> buffer_;
    std::unique_ptr<Mf> mf_;

    ot::audio::Fmp4Index index_;
    int64_t viewStartUs_ = 0;
    int64_t ptsOffsetUs_ = 0;
    int64_t lastPtsUs_ = 0;
    bool checkOffset_ = false;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<int> free_;
    std::vector<Frame> ready_;
    Slot slots_[kSlots];
    std::atomic<std::size_t> slotBytes_{0};
    VideoFormat format_{};
    std::string error_;

    bool quit_ = false;
    int64_t seekTo_ = -1;
    int64_t seekTarget_ = 0;
    int64_t discardUntilUs_ = 0;
    uint32_t seekGen_ = 0;
    uint64_t seekStartedAt_ = 0;
    uint64_t seekRequestedAt_ = 0;

    std::atomic<DecoderState> state_{DecoderState::Opening};
    std::atomic<double> seekLatencyMs_{0.0};
    std::atomic<uint64_t> slotGen_{0};
    std::thread thread_;
};

} // namespace ot::video
