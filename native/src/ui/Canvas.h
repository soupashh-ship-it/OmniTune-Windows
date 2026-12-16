#pragma once
// Drawing helpers over ot::gfx::Renderer: the small API the retained widgets paint with.
#include "gfx/Renderer.h"
#include "gfx/Text.h"

#include <string_view>
#include <utility>
#include <vector>

namespace ot::ui {

using gfx::Color;
using gfx::Point;
using gfx::Rect;

class Canvas {
public:
    explicit Canvas(gfx::Renderer& r) : _r(r) {}
    gfx::Renderer& renderer() { return _r; }

    // --- state stack ------------------------------------------------------------------------------
    void pushClip(const Rect& r);
    void popClip();
    Rect clip() const;
    void pushTransform(float dx, float dy);
    void pushScale(float s, Point center);
    void popTransform();
    void pushOpacity(const Rect& bounds, float opacity);
    void popLayer();
    void pushRoundedClip(const Rect& r, float radius);
    void popRoundedClip();
    float scale() const { return _r.dpiScale(); }
    void shadow(const Rect& r, float radius, float spread, float offsetY, const Color& c) {
        _r.fillElevationShadow(r, radius, c, spread, offsetY);
    }

    // --- shapes -----------------------------------------------------------------------------------
    void fillRect(const Rect& r, const Color& c, float radius = 0);
    void fillRounded(const Rect& r, float radius, const Color& c) { fillRect(r, c, radius); }
    void strokeRounded(const Rect& r, float radius, const Color& c, float thickness = 1);
    void strokeRect(const Rect& r, const Color& c, float thickness = 1) { strokeRounded(r, 0, c, thickness); }
    void fillPill(const Rect& r, const Color& c) { fillRounded(r, r.height() * 0.5f, c); }
    void strokePill(const Rect& r, const Color& c, float thickness = 1) {
        strokeRounded(r, r.height() * 0.5f, c, thickness);
    }
    void fillCircle(Point center, float radius, const Color& c);
    void strokeCircle(Point center, float radius, const Color& c, float thickness = 1);
    void line(Point a, Point b, const Color& c, float thickness = 1);
    void polyline(const Point* pts, size_t count, const Color& c, float thickness = 1, bool closed = false);
    void arc(Point center, float radius, float startDeg, float sweepDeg, const Color& c, float thickness = 1.5f);
    void hline(float x1, float x2, float y, const Color& c);

    // --- text / icons -----------------------------------------------------------------------------
    void text(const gfx::Text& t, const Rect& r, const Color& c, gfx::VAlign valign = gfx::VAlign::Top);
    void text(std::wstring_view s, const gfx::TextStyle& style, const Rect& r, const Color& c,
              gfx::VAlign valign = gfx::VAlign::Top, gfx::TextAlign align = gfx::TextAlign::Left);
    void icon(std::string_view name, const Rect& r, const Color& c);

private:
    gfx::Renderer& _r;
    float _tx = 0, _ty = 0;
    std::vector<Rect> _clips;                 // in window DIPs
    std::vector<std::pair<float, float>> _offsets;
};

} // namespace ot::ui
