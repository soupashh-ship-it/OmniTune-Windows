#include "video/FrameScheduler.h"

#include <algorithm>
#include <cmath>

namespace ot::video {

void FrameScheduler::restart(int64_t targetUs) {
    awaitFirst_ = true;
    targetUs_ = (std::max<int64_t>)(0, targetUs);
}

FrameScheduler::Pick FrameScheduler::resyncTo(int64_t clockUs, double rate, double nowMs, int queued) {
    lastResyncMs_ = nowMs;
    ++stats_.resyncs;
    Pick p;
    p.resync = true;
    const double leadUs = std::clamp(seekLatencyMs_ * 1000.0 * 1.2, static_cast<double>(kSeekLeadUs), 3'000'000.0);
    p.resyncUs = (std::max<int64_t>)(0, clockUs + static_cast<int64_t>(leadUs * std::clamp(rate, 0.0, 3.0)));
    p.consume = queued;
    restart(p.resyncUs);
    return p;
}

FrameScheduler::Pick FrameScheduler::pick(const std::vector<FrameTime>& q, int64_t clockUs, double rate, double nowMs,
                                          bool decoderEnded) {
    const int n = static_cast<int>(q.size());
    if (haveClock_) {
        const double elapsedUs = (std::max)(0.0, nowMs - lastNowMs_) * 1000.0;
        const double lo = static_cast<double>(lastClockUs_) + elapsedUs * (std::min)(rate, lastRate_);
        const double hi = static_cast<double>(lastClockUs_) + elapsedUs * (std::max)(rate, lastRate_);
        const double c = static_cast<double>(clockUs);
        lastClockUs_ = clockUs;
        lastRate_ = rate;
        lastNowMs_ = nowMs;
        if (c < lo - kJumpUs || c > hi + kJumpUs) return resyncTo(clockUs, rate, nowMs, n);
    } else {
        haveClock_ = true;
        lastClockUs_ = clockUs;
        lastRate_ = rate;
        lastNowMs_ = nowMs;
    }

    const bool cooled = nowMs - lastResyncMs_ >= kResyncCooldownMs;
    auto show = [&](int i) {
        Pick p;
        p.show = i;
        p.consume = i + 1;
        shownPts_ = q[static_cast<std::size_t>(i)].ptsUs;
        shownDur_ = q[static_cast<std::size_t>(i)].durUs;
        ++stats_.shown;
        stats_.lastErrorUs = q[static_cast<std::size_t>(i)].ptsUs - clockUs;
        return p;
    };

    const double scale = (std::max)(1.0, rate);
    const int64_t newest = n > 0 ? q.back().ptsUs : (shownPts_ != kNone && !awaitFirst_ ? shownPts_ : targetUs_);
    const int64_t behind = decoderEnded ? 0 : clockUs - newest;
    const bool farBehind =
        cooled && (n > 0 || (!awaitFirst_ && shownPts_ != kNone)) && behind > static_cast<int64_t>(kFarBehindUs * scale);
    const int64_t catchUp =
        behind > static_cast<int64_t>(kCatchUpUs * scale) ? clockUs + static_cast<int64_t>(kCatchUpLeadUs * scale) : -1;

    if (awaitFirst_) {
        int first = 0;
        while (first < n &&
               q[static_cast<std::size_t>(first)].ptsUs + (std::max<int64_t>)(q[static_cast<std::size_t>(first)].durUs, 1) <=
                   targetUs_) {
            ++first;
        }
        if (first < n) {
            int i = first;
            while (i + 1 < n && q[static_cast<std::size_t>(i + 1)].ptsUs <= clockUs + kToleranceUs) ++i;
            stats_.dropped += static_cast<uint64_t>(i - first);
            awaitFirst_ = false;
            Pick p = show(i);
            p.catchUpUs = catchUp;
            return p;
        }
        Pick p;
        p.consume = first;
        p.catchUpUs = catchUp;
        return p;
    }

    if (farBehind) return resyncTo(clockUs, rate, nowMs, n);
    int due = -1;
    for (int i = 0; i < n && q[static_cast<std::size_t>(i)].ptsUs <= clockUs + kToleranceUs; ++i) due = i;
    if (due >= 0) {
        stats_.dropped += static_cast<uint64_t>(due);
        Pick p = show(due);
        p.catchUpUs = catchUp;
        return p;
    }
    if (n > 0 && cooled && q.front().ptsUs - clockUs > kAheadUs) return resyncTo(clockUs, rate, nowMs, n);

    Pick p;
    p.catchUpUs = catchUp;
    return p;
}

} // namespace ot::video
