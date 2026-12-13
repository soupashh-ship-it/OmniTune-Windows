#pragma once
// Display-synchronized high-resolution frame clock backed by DwmGetCompositionTimingInfo and QPC.
// Auto-detects monitor composition refresh cadence (60-240+ Hz) and eliminates coarse 15.6 ms system clock jitter.

#include <windows.h>
#include <cstdint>

namespace ot::gfx {

class FrameClock {
public:
    static double nowMs();
    static int displayRefreshHz(HWND hwnd = nullptr);
    static double frameIntervalMs(HWND hwnd = nullptr);
    static UINT timerIntervalMs(HWND hwnd = nullptr);
    // Clamps QPC frame delta to [1 ms, 50 ms] and incorporates DWM vblank composition period when available.
    static float clampDeltaSeconds(double prevMs, double currMs);
};

} // namespace ot::gfx
