#include "ui/ScrollPhysics.h"

#include <algorithm>
#include <cmath>

namespace ot::ui {

double ScrollPhysics::omegaFor(ScrollFeel f) const {
    switch (f) {
        case ScrollFeel::Wheel: return _tuning.wheelOmega;
        case ScrollFeel::Precision: return _tuning.precisionOmega;
        case ScrollFeel::Follow: return _tuning.followOmega;
        default: return _tuning.glideOmega;
    }
}

double ScrollPhysics::accel() const {
    const double over = (std::max)(0.0, _streak - _tuning.freeNotches);
    return (std::min)(_tuning.maxAccel, 1.0 + _tuning.accelPerNotch * over);
}

void ScrollPhysics::settleCheck() {
    if (std::abs(_x - _t) <= _tuning.settleDistance && std::abs(_v) <= _tuning.settleVelocity) {
        _x = _t;
        _v = 0;
        _moving = false;
    } else {
        _moving = true;
    }
}

void ScrollPhysics::advance(double nowMs) {
    if (!_moving) {
        _base = (std::max)(_base, nowMs);
        return;
    }
    if (nowMs <= _base) return;
    const double dt = (nowMs - _base) * 0.001;
    _base = nowMs;
    const double w = _omega, e0 = _x - _t, c = _v + w * e0, k = std::exp(-w * dt);
    _x = _t + (e0 + c * dt) * k;
    _v = (_v - w * c * dt) * k;
    if (_x < _lo) {
        _x = _lo;
        _v = 0;
    } else if (_x > _hi) {
        _x = _hi;
        _v = 0;
    }
    settleCheck();
}

void ScrollPhysics::setBounds(float lo, float hi, double nowMs) {
    if (hi < lo) hi = lo;
    if (lo == _lo && hi == _hi) return;
    advance(nowMs);
    _lo = lo;
    _hi = hi;
    if (_x < _lo || _x > _hi) {
        _x = std::clamp(_x, _lo, _hi);
        _v = 0;
    }
    _t = std::clamp(_t, _lo, _hi);
    if (_moving || _x != _t) settleCheck();
}

void ScrollPhysics::retarget(double target, double omega, ScrollFeel feel, double nowMs) {
    advance(nowMs);
    _t = std::clamp(target, _lo, _hi);
    _omega = omega;
    _feel = feel;
    if (_instant) {
        _x = _t;
        _v = 0;
        _moving = false;
        return;
    }
    settleCheck();
}

bool ScrollPhysics::wheel(float notches, float step, double nowMs) {
    if (notches == 0.0f || !(step > 0.0f)) return false;
    advance(nowMs);
    const double n = notches;
    const bool fractional = std::abs(n - std::round(n)) > 1e-3;
    const bool precise = fractional || nowMs < _precisionUntil;
    const double delta = -n * step;
    const double before = _t;
    if (precise) {
        _precisionUntil = nowMs + _tuning.precisionHoldMs;
        _lastDir = 0;
        _streak = 0;
        retarget(_t + delta, _tuning.precisionOmega, ScrollFeel::Precision, nowMs);
        return _t != before;
    }
    const int dir = delta > 0 ? 1 : -1;
    const bool reversing = (_t - _x) * dir < -0.5;
    if (dir == _lastDir && !reversing && nowMs - _lastNotchAt <= _tuning.accelWindowMs) {
    } else {
        _streak = 0;
    }
    const double factor = accel();
    _streak += std::abs(std::round(n));
    _lastDir = dir;
    _lastNotchAt = nowMs;
    retarget((reversing ? _x : _t) + delta * factor, _tuning.wheelOmega, ScrollFeel::Wheel, nowMs);
    return _t != before;
}

void ScrollPhysics::glideTo(float y, ScrollFeel feel, double nowMs) { retarget(y, omegaFor(feel), feel, nowMs); }

void ScrollPhysics::snap(float y) {
    _x = _t = std::clamp(static_cast<double>(y), _lo, _hi);
    _v = 0;
    _moving = false;
}

} // namespace ot::ui
