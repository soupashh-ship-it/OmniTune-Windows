#pragma once
// Display-synchronized high-resolution frame clock backed by DwmGetCompositionTimingInfo and QPC,
// with VSync frame-interval negotiation and DWM vblank grid alignment.

#include <windows.h>
#include <cstdint>

namespace ot::gfx {

class FrameClock {
public:
    static double nowMs();
    static int displayRefreshHz(HWND hwnd = nullptr);
    static double frameIntervalMs(HWND hwnd = nullptr);
    static UINT timerIntervalMs(HWND hwnd = nullptr);
    static float clampDeltaSeconds(double prevMs, double currMs);

    static void begin();
    static void begin(double ms);
    static double currentFrameMs();
    static double begunAtMs();
    static double alignToRefresh(double ms, double refreshPeriodMs = 0.0);
    static double vblankAlignedFrameTime(double& lastFrameAtMs, double& periodOutMs);

    static void requestNext();
    static void requestNextEvery(int vblanks);
    static int presentInterval();
    static bool consumeRequest();
};

} // namespace ot::gfx
