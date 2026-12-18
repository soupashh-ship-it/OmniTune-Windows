#include "ui/Anim.h"

#include "gfx/FrameClock.h"
#include "ui/Micro.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ot::ui {
namespace {

int g_local = 0;
bool g_localRequest = false;
bool g_reduced = false;
std::atomic<double> g_overrideNow{-1.0};

float bezier(float x1, float y1, float x2, float y2, float t) {
    auto sample = [](float a1, float a2, float s) {
        const float inv = 1.0f - s;
        return 3.0f * inv * inv * s * a1 + 3.0f * inv * s * s * a2 + s * s * s;
    };
    auto slope = [](float a1, float a2, float s) {
        return 3.0f * (1.0f - s) * (1.0f - s) * a1 + 6.0f * (1.0f - s) * s * (a2 - a1) +
               3.0f * s * s * (1.0f - a2);
    };
    float s = t;
    for (int i = 0; i < 8; ++i) {
        const float x = sample(x1, x2, s) - t;
        const float d = slope(x1, x2, s);
        if (std::abs(x) < 1e-5f) return sample(y1, y2, s);
        if (std::abs(d) < 1e-6f) break;
        s -= x / d;
    }
    float lo = 0.0f, hi = 1.0f;
    s = t;
    for (int i = 0; i < 20; ++i) {
        const float x = sample(x1, x2, s);
        if (std::abs(x - t) < 1e-5f) break;
        if (x < t) lo = s;
        else hi = s;
        s = (lo + hi) * 0.5f;
    }
    return sample(y1, y2, s);
}

} // namespace

namespace frame {

double now() {
    const double ov = g_overrideNow.load(std::memory_order_relaxed);
    return ov >= 0.0 ? ov : gfx::FrameClock::currentFrameMs();
}

double realNow() {
    const double ov = g_overrideNow.load(std::memory_order_relaxed);
    return ov >= 0.0 ? ov : gfx::FrameClock::nowMs();
}

double begunAt() { return gfx::FrameClock::begunAtMs(); }

void begin() {
    g_overrideNow.store(-1.0, std::memory_order_relaxed);
    gfx::FrameClock::begin();
}

void begin(double ms) {
    g_overrideNow.store(ms, std::memory_order_relaxed);
    gfx::FrameClock::begin(ms);
}

void requestNext() {
    if (g_local > 0) {
        g_localRequest = true;
        return;
    }
    gfx::FrameClock::requestNext();
}

void requestNextEvery(int vblanks) {
    if (g_local > 0) {
        g_localRequest = true;
        return;
    }
    gfx::FrameClock::requestNextEvery(vblanks);
}

int presentInterval() { return gfx::FrameClock::presentInterval(); }
bool consumeRequest() { return gfx::FrameClock::consumeRequest(); }
double refreshMs() { return gfx::FrameClock::frameIntervalMs(); }
void setRefreshMs(double ms) { (void)ms; }
double alignToRefresh(double ms) { return gfx::FrameClock::alignToRefresh(ms); }

LocalScope::LocalScope() : _outer(g_localRequest) {
    ++g_local;
    g_localRequest = false;
}

LocalScope::~LocalScope() {
    --g_local;
    g_localRequest = g_local > 0 && (_outer || g_localRequest);
}

bool LocalScope::requested() const { return g_localRequest; }

} // namespace frame

namespace motion {

bool reduced() { return g_reduced; }
void setReduced(bool v) { g_reduced = v; }

} // namespace motion

float ease(Ease e, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (e) {
        case Ease::Standard: return bezier(0.2f, 0.0f, 0.0f, 1.0f, t);
        case Ease::Decelerate: return bezier(0.0f, 0.0f, 0.0f, 1.0f, t);
        case Ease::Accelerate: return bezier(0.3f, 0.0f, 1.0f, 1.0f, t);
        case Ease::Spring: return bezier(0.34f, 1.56f, 0.64f, 1.0f, t);
        case Ease::Emphasized: return bezier(0.05f, 0.7f, 0.1f, 1.0f, t);
        default: return t;
    }
}

void Anim::to(float target, double durationMs, Ease e) {
    if (target == _to && (running() || value() == target)) return;
    _from = value();
    _to = target;
    _start = frame::realNow();
    _duration = !motion::micro() ? 0.0 : durationMs;
    _ease = e;
    frame::requestNext();
}

void Anim::snap(float v) {
    _from = _to = v;
    _duration = 0.0;
}

bool Anim::running() const { return _duration > 0.0 && frame::now() < _start + _duration; }

float Anim::value() const {
    if (_duration <= 0.0) return _to;
    const double t = (frame::now() - _start) / _duration;
    if (t >= 1.0) return _to;
    frame::requestNext();
    if (t <= 0.0) return _from;
    return _from + (_to - _from) * ease(_ease, static_cast<float>(t));
}

float wheel::step(float notchDip, float page, float speedMultiplier) {
    UINT lines = 3;
    if (!::SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
    if (lines == 0) return 0.0f;
    const float fullPage = page > 0.0f ? page : 1e9f;
    if (lines == WHEEL_PAGESCROLL) return page > 0.0f ? page : notchDip;
    const float configuredStep = notchDip * static_cast<float>(lines) / 3.0f;
    const float scale = std::isfinite(speedMultiplier) ? (std::max)(0.0f, speedMultiplier) : 1.0f;
    return (std::min)(fullPage, configuredStep * scale);
}

float SmoothScroll::value() const {
    _p.advance(frame::now());
    if (_p.moving()) frame::requestNext();
    return _p.position();
}

bool SmoothScroll::moving() const {
    _p.advance(frame::now());
    return _p.moving();
}

void SmoothScroll::setBounds(float lo, float hi) { _p.setBounds(lo, hi, frame::now()); }

bool SmoothScroll::wheel(float notches, float notchDip, float page, float speedMultiplier) {
    const float step = wheel::step(notchDip, page, speedMultiplier);
    _p.setInstant(!motion::micro());
    const bool moved = _p.wheel(notches, step, frame::realNow());
    if (_p.moving()) frame::requestNext();
    return moved;
}

void SmoothScroll::glideTo(float y, ScrollFeel feel) {
    _p.setInstant(!motion::micro());
    _p.glideTo(y, feel, frame::realNow());
    if (_p.moving()) frame::requestNext();
}

} // namespace ot::ui
