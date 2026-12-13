#include "gfx/FrameClock.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace ot::gfx {

namespace {

int64_t qpcFreq() {
    static const int64_t freq = [] {
        LARGE_INTEGER f{};
        ::QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? f.QuadPart : 10'000'000LL;
    }();
    return freq;
}

int64_t qpcOrigin() {
    static const int64_t origin = [] {
        LARGE_INTEGER c{};
        ::QueryPerformanceCounter(&c);
        return c.QuadPart;
    }();
    return origin;
}

} // namespace

double FrameClock::nowMs() {
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - qpcOrigin()) * 1000.0 / static_cast<double>(qpcFreq());
}

int FrameClock::displayRefreshHz(HWND hwnd) {
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof(timing);
    if (SUCCEEDED(::DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.rateCompose.uiDenominator > 0 &&
        timing.rateCompose.uiNumerator > 0) {
        const double hz =
            static_cast<double>(timing.rateCompose.uiNumerator) / static_cast<double>(timing.rateCompose.uiDenominator);
        const int rounded = static_cast<int>(std::lround(hz));
        if (rounded >= 24 && rounded <= 480) return rounded;
    }
    if (hwnd) {
        HMONITOR mon = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (::GetMonitorInfoW(mon, &mi)) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (::EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 24 &&
                dm.dmDisplayFrequency <= 480) {
                return static_cast<int>(dm.dmDisplayFrequency);
            }
        }
    }
    return 60;
}

double FrameClock::frameIntervalMs(HWND hwnd) {
    const int hz = displayRefreshHz(hwnd);
    return std::clamp(1000.0 / static_cast<double>(hz), 1000.0 / 240.0, 33.34);
}

UINT FrameClock::timerIntervalMs(HWND hwnd) {
    const int ms = static_cast<int>(std::floor(frameIntervalMs(hwnd)));
    return static_cast<UINT>(std::clamp(ms, 4, 16));
}

float FrameClock::clampDeltaSeconds(double prevMs, double currMs) {
    const double delta = (currMs > prevMs) ? (currMs - prevMs) : frameIntervalMs(nullptr);
    return static_cast<float>(std::clamp(delta / 1000.0, 0.001, 0.050));
}

} // namespace ot::gfx
