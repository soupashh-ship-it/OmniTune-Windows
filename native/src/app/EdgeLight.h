#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"

#include <vector>

namespace ot::app::edgelight {

inline constexpr double kLapMs = 24000.0;
inline constexpr double kFadeMs = 500.0;
inline constexpr double kFrameMs = 50.0;
inline constexpr double kMaxStepMs = 100.0;
inline constexpr double kGapMs = 250.0;
inline constexpr float kHeadFrac = 0.08f;

struct Sample {
    gfx::Point point{};
    gfx::Point tangent{};
    int segment = 0;
    float t = 0.0f;
};

struct Piece {
    int segment = 0;
    float s0 = 0.0f;
    float s1 = 0.0f;
    float t0 = 0.0f;
    float t1 = 0.0f;
};

struct CornerArc {
    gfx::Point center{};
    float radius = 0.0f;
    float startDeg = 0.0f;
};

class Perimeter {
public:
    Perimeter(const gfx::Rect& r, float radius);
    const gfx::Rect& rect() const { return _r; }
    float radius() const { return _radius; }
    float length() const { return _length; }
    static bool isCorner(int segment) { return (segment & 1) != 0; }
    float segmentStart(int segment) const { return _start[segment]; }
    float segmentLength(int segment) const { return _len[segment]; }

    Sample at(float s, float inset = 0.0f) const;
    std::vector<Piece> pieces(float from, float to) const;
    CornerArc arc(int segment, float inset) const;
    gfx::Rect cornerBox(int segment) const;
    bool squareBand(float inset1) const { return _radius < inset1; }
    gfx::Rect band(const Piece& piece, float inset0, float inset1) const;
    std::vector<gfx::Rect> areas(float from, float to, float depth) const;

private:
    gfx::Rect plainBand(const Piece& piece, float inset0, float inset1) const;
    gfx::Rect _r{};
    float _radius = 0.0f;
    float _length = 0.0f;
    float _start[8] = {};
    float _len[8] = {};
};

float beamLength(float perimeter);
float tailAlpha(float d);

struct Band {
    float inset0;
    float inset1;
    float alpha;
};

inline constexpr Band kBands[] = {
    {0.0f, 1.75f, 1.0f},
    {1.75f, 3.5f, 0.28f},
    {3.5f, 5.5f, 0.09f},
};
inline constexpr float kDepth = 5.5f;

float peakAlpha(bool lightTheme);
gfx::Color beamColor(const gfx::Color& accent, float alpha);

struct Inputs {
    bool enabled = true;
    bool playing = false;
    bool shown = true;
    bool fullscreen = false;
    bool animations = true;
    bool reducedMotion = false;
};

enum class Mode { Off, Rest, Run };
Mode decide(const Inputs& in);

class Light {
public:
    void step(double nowMs, Mode mode);
    float visibility() const;
    double phase() const { return _phase; }
    bool visible() const { return _v > 0.0f; }
    bool animating() const { return _mode == Mode::Run || (_mode == Mode::Rest && _v > 0.0f); }
    static float maxStep(float perimeter);

private:
    double _last = -1.0;
    double _phase = 0.0;
    float _v = 0.0f;
    Mode _mode = Mode::Off;
};

} // namespace ot::app::edgelight
