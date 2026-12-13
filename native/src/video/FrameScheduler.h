#pragma once
// Video frame presentation scheduler pairing frame-queue selection with SyncScheduler clock/SponsorBlock mapping.
#include <cstdint>
#include <vector>

namespace ot::video {

struct FrameTime {
    int64_t ptsUs = 0;
    int64_t durUs = 0;
};

struct SchedulerStats {
    uint64_t shown = 0;
    uint64_t dropped = 0;
    uint64_t resyncs = 0;
    int64_t lastErrorUs = 0;
};

class FrameScheduler {
public:
    static constexpr int64_t kToleranceUs = 8'000;
    static constexpr int64_t kJumpUs = 400'000;
    static constexpr int64_t kCatchUpUs = 250'000;
    static constexpr int64_t kCatchUpLeadUs = 100'000;
    static constexpr int64_t kFarBehindUs = 5'000'000;
    static constexpr int64_t kAheadUs = 3'000'000;
    static constexpr double kResyncCooldownMs = 2000.0;
    static constexpr int64_t kSeekLeadUs = 150'000;

    struct Pick {
        int show = -1;
        int consume = 0;
        bool resync = false;
        int64_t resyncUs = 0;
        int64_t catchUpUs = -1;
    };

    Pick pick(const std::vector<FrameTime>& queue, int64_t clockUs, double rate, double nowMs, bool decoderEnded);
    void restart(int64_t targetUs);
    void setSeekLatency(double ms) { seekLatencyMs_ = ms; }
    bool waitingForFirst() const { return awaitFirst_; }
    bool hasShown() const { return shownPts_ != kNone; }
    int64_t shownPts() const { return shownPts_; }
    const SchedulerStats& stats() const { return stats_; }

private:
    static constexpr int64_t kNone = INT64_MIN;
    Pick resyncTo(int64_t clockUs, double rate, double nowMs, int queued);

    int64_t shownPts_ = kNone;
    int64_t shownDur_ = 0;
    bool awaitFirst_ = true;
    int64_t targetUs_ = 0;
    bool haveClock_ = false;
    int64_t lastClockUs_ = 0;
    double lastRate_ = 0.0;
    double lastNowMs_ = 0.0;
    double lastResyncMs_ = -1e18;
    double seekLatencyMs_ = 0.0;
    SchedulerStats stats_;
};

} // namespace ot::video
