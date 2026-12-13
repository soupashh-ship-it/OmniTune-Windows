#pragma once
// UI-thread zero-copy GPU video presenter: pairs VideoDecoder + SyncScheduler (SponsorBlock cuts, TimeMap, playback
// rate) + FrameScheduler + ID3D11VideoContext::VideoProcessorBlt (NV12 -> BGRA ID2D1Bitmap1 with no CPU copy).
#include "gfx/Renderer.h"
#include "video/FrameScheduler.h"
#include "video/VideoDecoder.h"
#include "video/VideoSync.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ot::video {

struct VideoPicture {
    ID2D1Bitmap1* bitmap = nullptr;
    ot::gfx::Rect sourceRect{};
};

class VideoPlayer {
public:
    VideoPlayer(VideoSource source, ot::gfx::Renderer& renderer, int64_t startAudioMs, bool software = false);
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    void setSyncParams(const TimeMap& timeMap, std::span<const SponsorCut> cuts, int64_t videoMinusAudioOffsetMs,
                       double playbackRate);

    // Advances scheduler against audioClockMs and converts any newly-due NV12 texture on the GPU to BGRA ID2D1Bitmap1.
    VideoPicture frame(ot::gfx::Renderer& renderer, int64_t audioClockMs, double rate, double nowMs);

    int width() const { return format_.width; }
    int height() const { return format_.height; }
    double fps() const { return format_.fps > 0.0 ? format_.fps : 30.0; }
    double nextFrameInMs(int64_t audioClockMs, double rate) const;

    bool waitingForFrame() const { return sched_.waitingForFirst(); }
    DecoderState state() const;
    bool expired() const { return decoder_ && decoder_->expired(); }
    std::string error() const { return decoder_ ? decoder_->error() : std::string("released"); }
    bool lost() const { return lost_; }
    bool needsSoftware() const { return processorFailed_; }
    bool hardware() const { return format_.hardware; }
    bool gpuConverted() const { return vp_ != nullptr && bitmap_ != nullptr && format_.hardware; }
    const SchedulerStats& stats() const { return sched_.stats(); }
    float bufferedFraction() const { return decoder_ ? decoder_->bufferedFraction() : 0.0f; }

private:
    bool ensureProcessor(ot::gfx::Renderer& renderer);
    bool convert(ot::gfx::Renderer& renderer, const VideoDecoder::Frame& f);
    void releaseAll();

    std::unique_ptr<VideoDecoder> decoder_;
    SyncScheduler sync_;
    FrameScheduler sched_;
    VideoFormat format_{};
    uint64_t generation_ = 0;
    bool lost_ = false;
    bool processorFailed_ = false;
    bool convertFailed_ = false;
    uint64_t slotGen_ = 0;

    std::vector<VideoDecoder::Frame> queue_;
    std::vector<FrameTime> times_;

    Microsoft::WRL::ComPtr<ID3D11VideoDevice> vdev_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> vctx_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> venum_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> vp_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> display_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> outView_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> inViews_[VideoDecoder::kSlots];
    ID3D11Texture2D* inViewTex_[VideoDecoder::kSlots]{};
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap_;
};

} // namespace ot::video
