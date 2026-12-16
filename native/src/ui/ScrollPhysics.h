#pragma once

#include <cstdint>

namespace ot::ui {

enum class ScrollFeel {
    Wheel,
    Precision,
    Glide,
    Follow,
};

class ScrollPhysics {
public:
    struct Tuning {
        double wheelOmega = 27, precisionOmega = 120, glideOmega = 22, followOmega = 11;
        double accelWindowMs = 80, accelPerNotch = 0.12, maxAccel = 2.5;
        int freeNotches = 3;
        double precisionHoldMs = 400;
        double settleDistance = 0.2, settleVelocity = 12;
    };

    ScrollPhysics() = default;
    explicit ScrollPhysics(const Tuning& t) : _tuning(t) {}
    const Tuning& tuning() const { return _tuning; }
    void setTuning(const Tuning& t) { _tuning = t; }
    void setInstant(bool on) {
        _instant = on;
        if (_instant) {
            _x = _t;
            _v = 0;
            _moving = false;
        }
    }
    bool instant() const { return _instant; }

    void setBounds(float lo, float hi, double nowMs);
    float lo() const { return static_cast<float>(_lo); }
    float hi() const { return static_cast<float>(_hi); }

    void advance(double nowMs);
    float position() const { return static_cast<float>(_x); }
    float velocity() const { return static_cast<float>(_v); }
    float target() const { return static_cast<float>(_t); }
    bool moving() const { return _moving; }
    ScrollFeel feel() const { return _feel; }

    bool wheel(float notches, float step, double nowMs);
    void glideTo(float y, ScrollFeel feel, double nowMs);
    void snap(float y);
    bool precisionActive(double nowMs) const { return nowMs < _precisionUntil; }
    double baseMs() const { return _base; }
    double accel() const;

private:
    void retarget(double target, double omega, ScrollFeel feel, double nowMs);
    double omegaFor(ScrollFeel f) const;
    void settleCheck();

    Tuning _tuning;
    double _x = 0, _v = 0, _t = 0;
    double _omega = 27;
    double _base = 0;
    double _lo = -1e30, _hi = 1e30;
    bool _moving = false, _instant = false;
    ScrollFeel _feel = ScrollFeel::Wheel;
    double _lastNotchAt = -1e30, _precisionUntil = -1e30;
    int _lastDir = 0;
    double _streak = 0;
};

} // namespace ot::ui
