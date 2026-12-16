#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"
#include "ui/Anim.h"

#include <string_view>

namespace ot::gfx {
class Window;
}

namespace ot::ui {

namespace motion {
bool systemAnimations();
void refreshSystemAnimations();
void setSystemAnimations(bool on);
bool micro();
inline double microMs(double ms) { return micro() ? ms : 0.0; }
} // namespace motion

class HoverFade {
public:
    void set(int index);
    void clear();
    int index() const { return _cur; }
    float of(int index) const;
    bool running() const;

private:
    int _cur = -1;
    int _prev = -1;
    Anim _in;
    Anim _out;
};

namespace equalizer {

inline constexpr double kFrameMs = 25.0;

class Clock {
public:
    double advance(double nowMs, bool playing);
    bool moving() const;
    double time() const { return _t; }
    float speed() const { return _speed; }
    void reset();

private:
    float speedAt(double nowMs) const;
    double _t = 0.0;
    double _last = 0.0;
    double _rampStart = 0.0;
    double _rampMs = 0.0;
    float _from = 0.0f;
    float _to = 0.0f;
    float _speed = 0.0f;
    bool _started = false;
    bool _playing = false;
};

Clock& clock();
void levels(double t, float out[4]);

} // namespace equalizer

void paintEqualizer(gfx::Renderer& r, gfx::Window* owner, const gfx::Rect& box, const gfx::Color& color,
                    bool playing);

namespace skeleton {
inline constexpr double kFrameMs = 33.0;
}

void paintSkeleton(gfx::Renderer& r, gfx::Window* owner, const gfx::Rect& rect, float radius, const gfx::Theme& theme);

class HeartPop {
public:
    static constexpr double kLikeMs = 220.0;
    static constexpr double kUnlikeMs = 160.0;

    void start(bool liked);
    bool running() const;

    struct Pose {
        float scale = 1.0f;
        float fill = 1.0f;
        float outline = 0.0f;
        float burst = -1.0f;
    };

    Pose pose(bool liked) const;
    void draw(gfx::Renderer& r, const gfx::Rect& box, bool liked, std::wstring_view outlineSvg,
              std::wstring_view filledSvg, const gfx::Color& outlineColor, const gfx::Color& fillColor) const;

private:
    Anim _t{1.0f};
    bool _liked = false;
};

namespace card {

inline float lift(float hover, float press) { return -2.0f * hover * (1.0f - press); }
inline float pressScale(float press) { return 1.0f - 0.015f * press; }

void paintBack(gfx::Renderer& r, const gfx::Rect& art, float hover, const gfx::Theme& theme, bool circle = false);
void paintEdge(gfx::Renderer& r, const gfx::Rect& art, float hover, const gfx::Theme& theme, bool circle = false);

struct Play {
    float show = 0.0f;
    float hot = 0.0f;
    float press = 0.0f;
    bool pause = false;
    float iconSize = 16.0f;
    float rise = 8.0f;
};

void paintPlay(gfx::Renderer& r, const gfx::Rect& rect, const Play& p, const gfx::Color& fill,
               const gfx::Color& fillHot, const gfx::Color& glyph);

} // namespace card

} // namespace ot::ui
