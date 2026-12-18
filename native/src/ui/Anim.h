#pragma once

#include "ui/ScrollPhysics.h"

namespace ot::ui {

namespace frame {

double now();
double realNow();
double begunAt();
void begin();
void begin(double ms);
void requestNext();
void requestNextEvery(int vblanks);
int presentInterval();
bool consumeRequest();
double refreshMs();
void setRefreshMs(double ms);
double alignToRefresh(double ms);

class LocalScope {
public:
    LocalScope();
    ~LocalScope();
    LocalScope(const LocalScope&) = delete;
    LocalScope& operator=(const LocalScope&) = delete;
    bool requested() const;

private:
    bool _outer = false;
};

} // namespace frame

namespace motion {

constexpr double fast = 120.0;
constexpr double normal = 180.0;
constexpr double medium = 240.0;
constexpr double slow = 320.0;
constexpr double page = 360.0;
constexpr double lyrics = 420.0;

bool reduced();
void setReduced(bool v);

} // namespace motion

enum class Ease { Standard, Decelerate, Accelerate, Spring, Linear, Emphasized };

float ease(Ease e, float t);

class Anim {
public:
    Anim() = default;
    explicit Anim(float initial) : _from(initial), _to(initial) {}

    void to(float target, double durationMs = motion::normal, Ease e = Ease::Standard);
    void snap(float v);
    bool running() const;
    float value() const;
    operator float() const { return value(); }
    float target() const { return _to; }

private:
    float _from = 0.0f;
    float _to = 0.0f;
    double _start = 0.0;
    double _duration = 0.0;
    Ease _ease = Ease::Standard;
};

namespace wheel {
inline constexpr float kDefaultSpeedMultiplier = 2.5f;
float step(float notchDip, float page = 0.0f, float speedMultiplier = kDefaultSpeedMultiplier);
}

class SmoothScroll {
public:
    explicit SmoothScroll(const ScrollPhysics::Tuning& t = {}) : _p(t) {}

    float value() const;
    operator float() const { return value(); }
    float target() const { return _p.target(); }
    bool moving() const;
    float velocity() const { return _p.velocity(); }
    ScrollFeel feel() const { return _p.feel(); }
    void setBounds(float lo, float hi);
    bool wheel(float notches, float notchDip, float page = 0.0f,
               float speedMultiplier = wheel::kDefaultSpeedMultiplier);
    void glideTo(float y, ScrollFeel feel = ScrollFeel::Glide);
    void scrollBy(float dy, ScrollFeel feel = ScrollFeel::Glide) { glideTo(target() + dy, feel); }
    void snap(float y) { _p.snap(y); }
    ScrollPhysics& physics() { return _p; }
    const ScrollPhysics& physics() const { return _p; }

private:
    mutable ScrollPhysics _p;
};

} // namespace ot::ui
