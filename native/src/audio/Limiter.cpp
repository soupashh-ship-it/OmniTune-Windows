#include "audio/Limiter.h"

#include <algorithm>
#include <cmath>

namespace ot::audio {

void Limiter::configure(uint32_t sampleRate, uint32_t channels) {
    if (sampleRate == rate_ && channels == channels_ && !delay_.empty()) return;
    rate_ = sampleRate;
    channels_ = channels;
    lookahead_ = std::max<uint32_t>(1, static_cast<uint32_t>(sampleRate * kLookaheadMs / 1000.f));
    releaseStep_ = 1.f / (kReleaseMs / 1000.f * static_cast<float>(std::max<uint32_t>(1, sampleRate)));
    delay_.assign(size_t(lookahead_) * channels, 0.f);
    minRing_.assign(size_t(lookahead_) + 1, {0, 1.f});
    boxRing_.assign(lookahead_, 1.f);
    reset();
}

void Limiter::reset() {
    std::fill(delay_.begin(), delay_.end(), 0.f);
    std::fill(minRing_.begin(), minRing_.end(), std::pair<uint64_t, float>{0, 1.f});
    std::fill(boxRing_.begin(), boxRing_.end(), 1.f);
    boxSum_ = static_cast<double>(lookahead_);
    boxPos_ = pos_ = 0;
    minHead_ = minTail_ = minSize_ = 0;
    frame_ = 0;
    release_ = 1.f;
}

void Limiter::process(float* p, size_t frames) {
    if (delay_.empty() || minRing_.empty() || channels_ == 0 || lookahead_ == 0) return;
    const uint32_t ch = channels_;
    const size_t minCap = minRing_.size();
    for (size_t f = 0; f < frames; ++f, ++frame_) {
        float* s = p + f * ch;
        // Gain this incoming frame needs to stay under the ceiling.
        float peak = 0;
        for (uint32_t c = 0; c < ch; ++c) {
            if (!std::isfinite(s[c])) s[c] = 0.f;
            peak = std::max(peak, std::fabs(s[c]));
        }
        const float need = peak > kCeiling ? kCeiling / peak : 1.f;
        // Sliding minimum over the last lookahead_ + 1 frames (pre-allocated circular monotonic queue).
        while (minSize_ > 0 && minRing_[minHead_].first + lookahead_ < frame_) {
            minHead_ = (minHead_ + 1) % minCap;
            --minSize_;
        }
        while (minSize_ > 0) {
            const size_t back = (minTail_ + minCap - 1) % minCap;
            if (minRing_[back].second >= need) {
                minTail_ = back;
                --minSize_;
            } else {
                break;
            }
        }
        minRing_[minTail_] = {frame_, need};
        minTail_ = (minTail_ + 1) % minCap;
        ++minSize_;
        const float minGain = minRing_[minHead_].second;
        // Release: rise slowly, fall at once (the averaging below turns the fall into a ramp over the window).
        release_ = std::min(minGain, release_ + releaseStep_);
        // Moving average over the window with periodic re-summation to prevent float drift.
        boxSum_ += static_cast<double>(release_) - static_cast<double>(boxRing_[boxPos_]);
        boxRing_[boxPos_] = release_;
        boxPos_ = (boxPos_ + 1) % lookahead_;
        if ((frame_ & 0xFFFFu) == 0u) {
            double s2 = 0.0;
            for (float v : boxRing_) s2 += v;
            boxSum_ = s2;
        }
        boxSum_ = std::clamp(boxSum_, 0.0, static_cast<double>(lookahead_));
        const float gain = static_cast<float>(boxSum_ / lookahead_);
        // Swap the frame with the delayed one and apply the gain.
        float* d = delay_.data() + pos_ * ch;
        for (uint32_t c = 0; c < ch; ++c) {
            const float in = s[c];
            const float out = d[c] * gain;
            s[c] = std::isfinite(out) ? std::clamp(out, -1.f, 1.f) : 0.f;
            d[c] = in;
        }
        pos_ = (pos_ + 1) % lookahead_;
    }
}

} // namespace ot::audio
