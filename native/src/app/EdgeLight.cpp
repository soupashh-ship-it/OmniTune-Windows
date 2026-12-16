#include "app/EdgeLight.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ot::app::edgelight {

namespace {

constexpr float kHalfPi = std::numbers::pi_v<float> * 0.5f;

float rectArea(const gfx::Rect& r) { return std::max(0.0f, r.width()) * std::max(0.0f, r.height()); }

gfx::Rect unite(const gfx::Rect& a, const gfx::Rect& b) {
    return {std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right),
            std::max(a.bottom, b.bottom)};
}

} // namespace

Perimeter::Perimeter(const gfx::Rect& r, float radius) {
    const float w = std::max(0.0f, r.width());
    const float h = std::max(0.0f, r.height());
    _r = {r.left, r.top, r.left + w, r.top + h};
    _radius = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    const float sx = w - 2.0f * _radius;
    const float sy = h - 2.0f * _radius;
    const float quarter = _radius * kHalfPi;
    const float lens[8] = {sx, quarter, sy, quarter, sx, quarter, sy, quarter};
    float at = 0.0f;
    for (int i = 0; i < 8; ++i) {
        _start[i] = at;
        _len[i] = lens[i];
        at += lens[i];
    }
    _length = at;
}

Sample Perimeter::at(float s, float inset) const {
    Sample out;
    out.tangent = {1.0f, 0.0f};
    if (!(_length > 0.0f)) {
        out.point = {_r.left, _r.top};
        return out;
    }
    float m = std::fmod(s, _length);
    if (m < 0.0f) m += _length;
    int i = 0;
    while (i < 7 && !(m < _start[i] + _len[i])) ++i;
    const float t = _len[i] > 0.0f ? std::clamp((m - _start[i]) / _len[i], 0.0f, 1.0f) : 0.0f;
    out.segment = i;
    out.t = t;
    const float R = _radius;
    const float L = _r.left;
    const float T = _r.top;
    const float Rt = _r.right;
    const float B = _r.bottom;
    const float sx = _r.width() - 2.0f * R;
    const float sy = _r.height() - 2.0f * R;
    switch (i) {
    case 0:
        out.point = {L + R + t * sx, T + inset};
        out.tangent = {1.0f, 0.0f};
        return out;
    case 2:
        out.point = {Rt - inset, T + R + t * sy};
        out.tangent = {0.0f, 1.0f};
        return out;
    case 4:
        out.point = {Rt - R - t * sx, B - inset};
        out.tangent = {-1.0f, 0.0f};
        return out;
    case 6:
        out.point = {L + inset, B - R - t * sy};
        out.tangent = {0.0f, -1.0f};
        return out;
    default: break;
    }
    const CornerArc a = arc(i, inset);
    const float phi = (a.startDeg - 90.0f) * std::numbers::pi_v<float> / 180.0f + t * kHalfPi;
    out.point = {a.center.x + a.radius * std::cos(phi), a.center.y + a.radius * std::sin(phi)};
    out.tangent = {-std::sin(phi), std::cos(phi)};
    return out;
}

std::vector<Piece> Perimeter::pieces(float from, float to) const {
    std::vector<Piece> out;
    if (!(_length > 0.0f) || !(to > from)) return out;
    to = std::min(to, from + _length);
    float base = std::floor(from / _length) * _length;
    int i = 0;
    while (i < 7 && !(from - base < _start[i] + _len[i])) ++i;
    for (int guard = 0; guard < 18; ++guard) {
        const float s0 = base + _start[i];
        const float s1 = s0 + _len[i];
        const float a = std::max(from, s0);
        const float b = std::min(to, s1);
        if (b > a && _len[i] > 0.0f) out.push_back({i, a, b, (a - s0) / _len[i], (b - s0) / _len[i]});
        if (s1 >= to) break;
        if (++i == 8) {
            i = 0;
            base += _length;
        }
    }
    return out;
}

CornerArc Perimeter::arc(int segment, float inset) const {
    const int k = std::clamp((segment - 1) / 2, 0, 3);
    const float R = _radius;
    const gfx::Point centers[4] = {
        {_r.right - R, _r.top + R},
        {_r.right - R, _r.bottom - R},
        {_r.left + R, _r.bottom - R},
        {_r.left + R, _r.top + R},
    };
    return {centers[k], std::max(0.0f, R - inset), 90.0f * static_cast<float>(k)};
}

gfx::Rect Perimeter::cornerBox(int segment) const {
    const int k = std::clamp((segment - 1) / 2, 0, 3);
    const float R = _radius;
    switch (k) {
    case 0: return {_r.right - R, _r.top, _r.right, _r.top + R};
    case 1: return {_r.right - R, _r.bottom - R, _r.right, _r.bottom};
    case 2: return {_r.left, _r.bottom - R, _r.left + R, _r.bottom};
    default: return {_r.left, _r.top, _r.left + R, _r.top + R};
    }
}

gfx::Rect Perimeter::plainBand(const Piece& piece, float inset0, float inset1) const {
    const gfx::Point a = at(piece.s0).point;
    const gfx::Point b = at(piece.s1).point;
    const float x0 = std::min(a.x, b.x);
    const float x1 = std::max(a.x, b.x);
    const float y0 = std::min(a.y, b.y);
    const float y1 = std::max(a.y, b.y);
    switch (piece.segment) {
    case 0: return {x0, _r.top + inset0, x1, _r.top + inset1};
    case 2: return {_r.right - inset1, y0, _r.right - inset0, y1};
    case 4: return {x0, _r.bottom - inset1, x1, _r.bottom - inset0};
    case 6: return {_r.left + inset0, y0, _r.left + inset1, y1};
    default: return {};
    }
}

gfx::Rect Perimeter::band(const Piece& piece, float inset0, float inset1) const {
    gfx::Rect r = plainBand(piece, inset0, inset1);
    if (!squareBand(inset1) || r.empty()) return r;
    const bool fromStart = piece.t0 <= 1e-4f;
    const float L = _r.left;
    const float T = _r.top;
    const float Rt = _r.right;
    const float B = _r.bottom;
    float lo = 0.0f;
    float hi = 0.0f;
    switch (piece.segment) {
    case 0:
        lo = fromStart ? L + inset0 : std::max(r.left, L + inset0);
        hi = std::min(r.right, Rt - inset1);
        return hi > lo ? gfx::Rect{lo, r.top, hi, r.bottom} : gfx::Rect{};
    case 2:
        lo = fromStart ? T + inset0 : std::max(r.top, T + inset0);
        hi = std::min(r.bottom, B - inset1);
        return hi > lo ? gfx::Rect{r.left, lo, r.right, hi} : gfx::Rect{};
    case 4:
        hi = fromStart ? Rt - inset0 : std::min(r.right, Rt - inset0);
        lo = std::max(r.left, L + inset1);
        return hi > lo ? gfx::Rect{lo, r.top, hi, r.bottom} : gfx::Rect{};
    default:
        hi = fromStart ? B - inset0 : std::min(r.bottom, B - inset0);
        lo = std::max(r.top, T + inset1);
        return hi > lo ? gfx::Rect{r.left, lo, r.right, hi} : gfx::Rect{};
    }
}

std::vector<gfx::Rect> Perimeter::areas(float from, float to, float depth) const {
    std::vector<gfx::Rect> out;
    for (const Piece& p : pieces(from, to)) {
        gfx::Rect r;
        if (isCorner(p.segment)) {
            const gfx::Rect box = cornerBox(p.segment);
            const float g = std::max(0.0f, depth - _radius);
            const int k = (p.segment - 1) / 2;
            const float wl = box.left - ((k == 2 || k == 3) ? 0.0f : g);
            const float wt = box.top - ((k == 1 || k == 2) ? g : 0.0f);
            r = {wl, wt, wl + box.width() + g, wt + box.height() + g};
        } else {
            r = plainBand(p, 0.0f, depth);
            if (squareBand(depth) && p.t0 <= 1e-4f && !r.empty()) {
                switch (p.segment) {
                case 0: r = {_r.left, r.top, r.right, r.bottom}; break;
                case 2: r = {r.left, _r.top, r.right, r.bottom}; break;
                case 4: r = {r.left, r.top, _r.right, r.bottom}; break;
                default: r = {r.left, r.top, r.right, _r.bottom}; break;
                }
            }
        }
        if (r.empty()) continue;
        if (!out.empty()) {
            const gfx::Rect u = unite(out.back(), r);
            if (rectArea(u) <= 1.6f * (rectArea(out.back()) + rectArea(r))) {
                out.back() = u;
                continue;
            }
        }
        out.push_back(r);
    }
    return out;
}

float beamLength(float perimeter) {
    if (!(perimeter > 0.0f)) return 0.0f;
    return std::min(std::clamp(perimeter * 0.12f, 160.0f, 480.0f), perimeter * 0.4f);
}

float tailAlpha(float d) {
    if (!(d >= 0.0f) || d > 1.0f) return 0.0f;
    if (d < kHeadFrac) {
        const float x = d / kHeadFrac;
        return x * x * (3.0f - 2.0f * x);
    }
    const float x = (d - kHeadFrac) / (1.0f - kHeadFrac);
    return (1.0f - x) * (1.0f - x);
}

float peakAlpha(bool lightTheme) { return lightTheme ? 0.6f : 0.55f; }

gfx::Color beamColor(const gfx::Color& accent, float alpha) {
    return accent.withAlpha(std::clamp(alpha, 0.0f, 1.0f) * accent.a);
}

Mode decide(const Inputs& in) {
    if (!in.enabled || !in.shown || in.fullscreen || !in.animations || in.reducedMotion) return Mode::Off;
    return in.playing ? Mode::Run : Mode::Rest;
}

void Light::step(double nowMs, Mode mode) {
    const bool gap = _last < 0.0 || nowMs - _last > kGapMs;
    const double dt = gap ? 0.0 : std::clamp(nowMs - _last, 0.0, kMaxStepMs);
    _last = nowMs;
    _mode = mode;
    if (mode == Mode::Off || (mode == Mode::Rest && gap)) {
        _v = 0.0f;
    } else {
        const float target = mode == Mode::Run ? 1.0f : 0.0f;
        const float dv = static_cast<float>(dt / kFadeMs);
        _v = target > _v ? std::min(target, _v + dv) : std::max(target, _v - dv);
    }
    _phase = std::fmod(_phase + dt / kLapMs * visibility(), 1.0);
}

float Light::visibility() const {
    const float x = std::clamp(_v, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

float Light::maxStep(float perimeter) { return static_cast<float>(perimeter * kMaxStepMs / kLapMs); }

} // namespace ot::app::edgelight
