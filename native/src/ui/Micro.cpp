#include "ui/Micro.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>

namespace ot::ui {

namespace {

int g_system = -1;

bool readEnvFlag(const char* name, bool& out) {
    char buf[8] = {};
    size_t len = 0;
    if (getenv_s(&len, buf, sizeof buf, name) == 0 && len > 1) {
        out = buf[0] != '0';
        return true;
    }
    return false;
}

bool readSystem() {
    bool v = true;
    if (readEnvFlag("OT_CLIENT_ANIM", v) || readEnvFlag("SHADETUBE_CLIENT_ANIM", v)) return v;
    BOOL on = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) return true;
    return on != FALSE;
}

} // namespace

namespace motion {

bool systemAnimations() {
    if (g_system < 0) g_system = readSystem() ? 1 : 0;
    return g_system == 1;
}

void refreshSystemAnimations() { g_system = readSystem() ? 1 : 0; }

void setSystemAnimations(bool on) { g_system = on ? 1 : 0; }

bool micro() { return !reduced() && systemAnimations(); }

} // namespace motion

void HoverFade::set(int index) {
    if (index == _cur) return;
    const float from = index >= 0 && index == _prev ? _out.value() : 0.0f;
    _prev = _cur;
    _out.snap(_cur >= 0 ? _in.value() : 0.0f);
    _out.to(0.0f, motion::microMs(motion::fast));
    _cur = index;
    _in.snap(from);
    if (index >= 0) _in.to(1.0f, motion::microMs(motion::fast));
}

void HoverFade::clear() {
    _cur = _prev = -1;
    _in.snap(0.0f);
    _out.snap(0.0f);
}

float HoverFade::of(int index) const {
    if (index < 0) return 0.0f;
    if (index == _cur) return _in.value();
    if (index == _prev) return _out.value();
    return 0.0f;
}

bool HoverFade::running() const { return _in.running() || _out.running(); }

namespace equalizer {

float Clock::speedAt(double nowMs) const {
    if (_rampMs <= 0.0) return _to;
    const double u = (nowMs - _rampStart) / _rampMs;
    if (u >= 1.0) return _to;
    return _from + (_to - _from) * ease(Ease::Standard, static_cast<float>(std::max(0.0, u)));
}

double Clock::advance(double nowMs, bool playing) {
    if (!_started) {
        _started = true;
        _playing = playing;
        _from = _to = _speed = playing ? 1.0f : 0.0f;
        _last = nowMs;
        return _t;
    }
    if (playing != _playing) {
        _playing = playing;
        _from = speedAt(nowMs);
        _to = playing ? 1.0f : 0.0f;
        _rampStart = nowMs;
        _rampMs = motion::microMs(motion::medium);
    }
    const double dt = std::clamp(nowMs - _last, 0.0, 100.0);
    _last = std::max(_last, nowMs);
    _speed = std::clamp(speedAt(nowMs), 0.0f, 1.0f);
    _t += dt * static_cast<double>(_speed);
    if (_speed != _to) frame::requestNext();
    return _t;
}

bool Clock::moving() const { return _playing || _speed > 0.001f; }

void Clock::reset() { *this = Clock{}; }

Clock& clock() {
    static Clock c;
    return c;
}

void levels(double t, float out[4]) {
    static constexpr float kPhase[4] = {0.0f, 0.6f, 1.2f, 1.9f};
    if (!motion::micro()) {
        static constexpr float kStill[4] = {0.55f, 0.85f, 1.0f, 0.7f};
        for (int i = 0; i < 4; ++i) out[i] = kStill[i];
        return;
    }
    constexpr double tau = 2.0 * std::numbers::pi;
    const double a = t / 792.0 * tau;
    const double b = t / 1310.0 * tau;
    for (int i = 0; i < 4; ++i) {
        const double p = kPhase[i];
        const double v = 0.56 + 0.27 * std::sin(a - p) + 0.17 * std::sin(b + 2.3 * p + 0.7 * i);
        out[i] = static_cast<float>(std::clamp(v, 0.08, 1.0));
    }
}

} // namespace equalizer

void HeartPop::start(bool liked) {
    _liked = liked;
    if (!motion::micro()) {
        _t.snap(1.0f);
        return;
    }
    _t.snap(0.0f);
    _t.to(1.0f, liked ? kLikeMs : kUnlikeMs, Ease::Linear);
}

bool HeartPop::running() const { return _t.running(); }

HeartPop::Pose HeartPop::pose(bool liked) const {
    Pose p;
    p.fill = liked ? 1.0f : 0.0f;
    p.outline = liked ? 0.0f : 1.0f;
    if (liked != _liked || !_t.running()) return p;
    const float u = std::clamp(_t.value(), 0.0f, 1.0f);
    constexpr float pi = std::numbers::pi_v<float>;
    if (liked) {
        p.scale = 1.0f + 0.16f * std::sin(pi * std::min(1.0f, u / 0.7f));
        p.fill = ease(Ease::Decelerate, std::min(1.0f, u / 0.55f));
        p.outline = 1.0f - p.fill;
        p.burst = u;
    } else {
        p.scale = 1.0f - 0.08f * std::sin(pi * u);
        p.fill = 1.0f - ease(Ease::Standard, u);
        p.outline = 1.0f - p.fill;
    }
    return p;
}

} // namespace ot::ui
