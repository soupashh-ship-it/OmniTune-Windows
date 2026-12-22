#include "gfx/FrameClock.h"

#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ot::gfx {

namespace {

thread_local double t_frameNowMs = 0.0;
thread_local double t_frameBegunAtMs = 0.0;
thread_local bool t_nextRequested = false;
thread_local int t_presentInterval = 0;
std::atomic<double> g_cachedRefreshMs{1000.0 / 60.0};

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
        if (rounded >= 24 && rounded <= 480) {
            g_cachedRefreshMs.store(1000.0 / hz, std::memory_order_relaxed);
            return rounded;
        }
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
                g_cachedRefreshMs.store(1000.0 / static_cast<double>(dm.dmDisplayFrequency),
                                          std::memory_order_relaxed);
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

void FrameClock::begin() {
    t_frameNowMs = t_frameBegunAtMs = nowMs();
}

void FrameClock::begin(double ms) {
    t_frameNowMs = ms;
    t_frameBegunAtMs = nowMs();
}

double FrameClock::currentFrameMs() { return t_frameNowMs; }
double FrameClock::begunAtMs() { return t_frameBegunAtMs; }

double FrameClock::alignToRefresh(double ms, double refreshPeriodMs) {
    const double period = refreshPeriodMs >= 2.0 ? refreshPeriodMs : g_cachedRefreshMs.load(std::memory_order_relaxed);
    const double n = (std::max)(1.0, std::ceil(ms / period - 0.05));
    return (std::max)(1.0, n * period - 1.0);
}

double FrameClock::vblankAlignedFrameTime(double& lastFrameAtMs, double& periodOutMs) {
    const double now = nowMs();
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof ti;
    if (FAILED(::DwmGetCompositionTimingInfo(nullptr, &ti)) || ti.qpcRefreshPeriod == 0) {
        return lastFrameAtMs = (std::max)(now, lastFrameAtMs);
    }
    const double ticksPerMs = static_cast<double>(qpcFreq()) / 1000.0;
    const double period = static_cast<double>(ti.qpcRefreshPeriod) / ticksPerMs;
    const double vblank = static_cast<double>(static_cast<int64_t>(ti.qpcVBlank) - qpcOrigin()) / ticksPerMs;
    if (period < 2.0 || period > 60.0 || vblank > now + period || now - vblank > 1000.0) {
        return lastFrameAtMs = (std::max)(now, lastFrameAtMs);
    }
    periodOutMs = period;
    g_cachedRefreshMs.store(period, std::memory_order_relaxed);
    double t = vblank + std::ceil((now - vblank) / period) * period;
    if (t < lastFrameAtMs + period * 0.5) t = (std::min)(lastFrameAtMs + period, t + period);
    return lastFrameAtMs = (std::max)(t, lastFrameAtMs);
}

void FrameClock::requestNext() {
    t_nextRequested = true;
    t_presentInterval = 1;
}

void FrameClock::requestNextEvery(int vblanks) {
    t_nextRequested = true;
    const int clamped = std::clamp(vblanks, 1, 4);
    t_presentInterval = t_presentInterval == 0 ? clamped : (std::min)(t_presentInterval, clamped);
}

int FrameClock::presentInterval() { return t_presentInterval > 0 ? t_presentInterval : 1; }

bool FrameClock::consumeRequest() {
    const bool r = t_nextRequested;
    t_nextRequested = false;
    t_presentInterval = 0;
    return r;
}

} // namespace ot::gfx
