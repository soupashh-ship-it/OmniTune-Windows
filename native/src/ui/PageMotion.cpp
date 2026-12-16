#include "ui/PageMotion.h"

#include "ui/Anim.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ot::ui {

namespace {
float clamp01(double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); }
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
} // namespace

gfx::Rect lerpRect(const gfx::Rect& a, const gfx::Rect& b, float t) {
    return {lerpf(a.left, b.left, t), lerpf(a.top, b.top, t), lerpf(a.right, b.right, t), lerpf(a.bottom, b.bottom, t)};
}

void PageMotion::start(PageNav nav, bool shared, double now, double scale) {
    _nav = nav;
    _shared = shared && nav != PageNav::Replace;
    _running = true;
    _start = now;
    _duration = (_shared ? kSharedMs : (nav == PageNav::Replace ? kReplaceMs : kSlideMs)) * std::max(1.0, scale);
}

float PageMotion::progress(double now) const {
    if (!_running || _duration <= 0.0) return 1.0f;
    return clamp01((now - _start) / _duration);
}

PageLayer PageMotion::outgoing(double now) const {
    if (!_running) return {0.0f, 0.0f, 0.0f};
    const float u = clamp01(progress(now) / kOutEnd);
    PageLayer l;
    l.alpha = 1.0f - u;
    if (!_shared && _nav != PageNav::Replace) {
        const float dir = _nav == PageNav::Back ? 1.0f : -1.0f;
        l.dx = dir * kOutShift * ease(Ease::Accelerate, u);
    }
    return l;
}

PageLayer PageMotion::incoming(double now) const {
    const float t = progress(now);
    if (!_running || t >= 1.0f) return {};
    PageLayer l;
    const float delay = _shared ? 0.15f : (_nav == PageNav::Replace ? 0.1f : 0.3f);
    l.alpha = ease(Ease::Standard, clamp01((t - delay) / (1.0f - delay)));
    if (!_shared && _nav != PageNav::Replace) {
        const float dir = _nav == PageNav::Back ? -1.0f : 1.0f;
        l.dx = dir * kInShift * (1.0f - ease(Ease::Decelerate, t));
    }
    return l;
}

void CoverFlight::start(const gfx::Rect& from, float fromRadius, double now, double scale) {
    _phase = Phase::Fly;
    _from = _rect = _landed = from;
    _fromRadius = _radius = fromRadius;
    _alpha = 1.0f;
    _presence = 0.0f;
    _flyE = 0.0f;
    _start = _phaseStart = now;
    _scale = std::max(1.0, scale);
    _seenTarget = false;
    _fadeFrom = 1.0f;
}

void CoverFlight::land(double now) {
    _phase = Phase::Land;
    _phaseStart = now;
    _alpha = 1.0f;
    _presence = 0.0f;
}

void CoverFlight::fade(double now) {
    _phase = Phase::Fade;
    _phaseStart = now;
    _fadeFrom = _alpha;
    _presence = 1.0f;
}

double CoverFlight::wakeAt() const {
    return _phase == Phase::Hold ? _phaseStart + kHoldMaxMs * _scale : std::numeric_limits<double>::infinity();
}

void CoverFlight::update(double now, const std::optional<Target>& target) {
    switch (_phase) {
    case Phase::Idle: return;
    case Phase::Fly: {
        if (!target) {
            fade(now);
            break;
        }
        _seenTarget = true;
        const float t = clamp01((now - _start) / (kFlyMs * _scale));
        _flyE = ease(Ease::Standard, t);
        _rect = lerpRect(_from, target->rect, _flyE);
        _radius = lerpf(_fromRadius, target->radius, _flyE);
        _alpha = 1.0f;
        _presence = 0.0f;
        if (t >= 1.0f) {
            _landed = target->rect;
            if (target->ready) {
                land(now);
            } else {
                _phase = Phase::Hold;
                _phaseStart = now;
            }
        }
        return;
    }
    case Phase::Hold: {
        if (!target) {
            fade(now);
            break;
        }
        const gfx::Rect& r = target->rect;
        const bool moved = std::abs(r.left - _landed.left) > 0.75f || std::abs(r.top - _landed.top) > 0.75f ||
                           std::abs(r.width() - _landed.width()) > 0.75f ||
                           std::abs(r.height() - _landed.height()) > 0.75f;
        _rect = r;
        _radius = target->radius;
        if (target->ready || moved || now >= wakeAt()) land(now);
        else return;
        break;
    }
    case Phase::Land:
    case Phase::Fade: break;
    }

    const float u = clamp01((now - _phaseStart) / (kLandMs * _scale));
    if (_phase == Phase::Land) {
        if (target) {
            _rect = target->rect;
            _radius = target->radius;
        }
        const float e = ease(Ease::Standard, u);
        _alpha = 1.0f - e;
        _presence = e;
    } else if (_phase == Phase::Fade) {
        _alpha = _fadeFrom * (1.0f - u);
        _presence = 1.0f;
    }
    if (u >= 1.0f) {
        _phase = Phase::Idle;
        _alpha = 0.0f;
        _presence = 1.0f;
    }
}

} // namespace ot::ui
