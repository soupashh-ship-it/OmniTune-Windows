#pragma once

#include <algorithm>

namespace ot::gfx::corners {

constexpr int kMin = 0;
constexpr int kMax = 16;
constexpr int kSharp = 0;
constexpr int kDefault = 2;
constexpr int kRound = 8;

struct Radii {
    float card = 0.0f;
    float overlay = 0.0f;
    float control = 0.0f;
    float tile = 0.0f;
    float pill = 0.0f;
};

inline int clampSetting(int px) { return std::clamp(px, kMin, kMax); }

inline Radii radiiFor(int px) {
    const float base = static_cast<float>(clampSetting(px));
    if (base <= 0.0f) return {};
    return {
        base * 6.0f,
        base * 7.0f,
        base * 4.0f,
        base * 5.0f,
        999.0f,
    };
}

// DWMWA_WINDOW_CORNER_PREFERENCE: 1 = DWMWCP_DONOTROUND, 2 = DWMWCP_ROUND, 3 = DWMWCP_ROUNDSMALL.
inline int dwmPreference(int px) {
    const int c = clampSetting(px);
    if (c == 0) return 1;
    if (c <= 5) return 3;
    return 2;
}

inline float dwmRadius(int px) {
    const int c = clampSetting(px);
    if (c == 0) return 0.0f;
    if (c <= 5) return 4.0f;
    return 8.0f;
}

} // namespace ot::gfx::corners
