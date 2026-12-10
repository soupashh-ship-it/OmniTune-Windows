#include "audio/MixGains.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ot::audio {

CrossfadeGains crossfadeGains(float position) {
    const float t = std::clamp(position, 0.0f, 1.0f);
    constexpr float kHalfPi = std::numbers::pi_v<float> / 2.0f;
    return {std::cos(t * kHalfPi), std::sin(t * kHalfPi)};
}

PreviewGains previewGains(bool previewActive, float previewGain, float duckLevel) {
    if (!previewActive) return {0.0f, 1.0f};
    const float duck = std::clamp(duckLevel, 0.0f, 1.0f);
    return {std::clamp(previewGain, 0.0f, 4.0f), duck};
}

float dbToLinear(float db, float maxDb) {
    const float clamped = std::clamp(db, -maxDb, maxDb);
    return std::pow(10.0f, clamped / 20.0f);
}

float replayGainLinear(float trackGainDb, float trackPeak, float maxBoostDb) {
    float gainDb = std::min(trackGainDb, maxBoostDb);
    if (trackPeak > 0.0f) {
        // Never let peak * gain exceed full scale: -0.3 dB of headroom for inter-sample peaks.
        const float limitDb = 20.0f * std::log10(0.966f / trackPeak);
        gainDb = std::min(gainDb, limitDb);
    }
    return dbToLinear(gainDb);
}

} // namespace ot::audio
