#pragma once

#include "gfx/Renderer.h"

#include <optional>
#include <string>

namespace ot::ui {

enum class PageNav {
    Push,
    Back,
    Replace,
};

struct PageLayer {
    float alpha = 1.0f;
    float dx = 0.0f;
    float dy = 0.0f;
    bool identity() const { return alpha >= 0.999f && dx == 0.0f && dy == 0.0f; }
};

class PageMotion {
public:
    static constexpr double kSlideMs = 220.0;
    static constexpr double kSharedMs = 240.0;
    static constexpr double kReplaceMs = 180.0;
    static constexpr float kInShift = 24.0f;
    static constexpr float kOutShift = 12.0f;

    void start(PageNav nav, bool shared, double now, double scale = 1.0);
    void stop() { _running = false; }
    bool running(double now) const { return _running && now < _start + _duration; }
    double duration() const { return _duration; }
    PageNav nav() const { return _nav; }
    bool shared() const { return _shared; }

    PageLayer outgoing(double now) const;
    PageLayer incoming(double now) const;
    bool outgoingDone(double now) const { return !_running || progress(now) >= kOutEnd; }

private:
    static constexpr float kOutEnd = 0.4f;
    float progress(double now) const;

    PageNav _nav = PageNav::Replace;
    bool _shared = false;
    bool _running = false;
    double _start = 0.0;
    double _duration = 0.0;
};

class CoverFlight {
public:
    static constexpr double kFlyMs = 240.0;
    static constexpr double kLandMs = 120.0;
    static constexpr double kHoldMaxMs = 1500.0;

    enum class Phase { Idle, Fly, Hold, Land, Fade };

    struct Target {
        gfx::Rect rect;
        float radius = 2.0f;
        bool ready = true;
    };

    // D10-07: Flying cover art metadata (artwork key, elevation shadow, radius interpolation).
    struct Snapshot {
        std::wstring artworkKey;
        float shadowElevation = 18.0f;
        float fromRadius = 8.0f;
        float toRadius = 12.0f;
    };

    void start(const gfx::Rect& from, float fromRadius, double now, double scale = 1.0);
    void setSnapshot(const Snapshot& snap) { _snapshot = snap; }
    const Snapshot& snapshot() const { return _snapshot; }
    float currentShadowElevation() const { return _snapshot.shadowElevation * (1.0f - _flyE * 0.45f) * _alpha; }
    void cancel() { _phase = Phase::Idle; }
    void update(double now, const std::optional<Target>& target);

    Phase phase() const { return _phase; }
    bool active() const { return _phase != Phase::Idle; }
    gfx::Rect rect() const { return _rect; }
    float radius() const { return _radius; }
    float alpha() const { return _alpha; }
    float targetPresence() const { return _presence; }
    bool animating() const { return _phase == Phase::Fly || _phase == Phase::Land || _phase == Phase::Fade; }
    double wakeAt() const;
    float flyProgress() const { return _flyE; }

private:
    void land(double now);
    void fade(double now);

    Phase _phase = Phase::Idle;
    gfx::Rect _from{};
    gfx::Rect _rect{};
    gfx::Rect _landed{};
    float _fromRadius = 0.0f;
    float _radius = 0.0f;
    float _alpha = 0.0f;
    float _presence = 1.0f;
    float _flyE = 0.0f;
    double _start = 0.0;
    double _phaseStart = 0.0;
    double _scale = 1.0;
    bool _seenTarget = false;
    float _fadeFrom = 1.0f;
    Snapshot _snapshot{};
};

gfx::Rect lerpRect(const gfx::Rect& a, const gfx::Rect& b, float t);

} // namespace ot::ui
