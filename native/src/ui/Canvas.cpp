#include "ui/Canvas.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace ot::ui {

void Canvas::pushClip(const Rect& r) {
    // Direct2D applies the current transform to the clip: pass the local rect and keep the window-space copy for
    // clip() (which callers read in their own content space).
    _clips.push_back({r.left + _tx, r.top + _ty, r.right + _tx, r.bottom + _ty});
    _r.pushClip(r);
}

void Canvas::popClip() {
    if (_clips.empty()) return;
    _clips.pop_back();
    _r.popClip();
}

Rect Canvas::clip() const {
    Rect c;
    if (!_clips.empty()) {
        c = _clips.back();
    } else {
        const float s = std::max(0.001f, _r.dpiScale());
        c = {0, 0, _r.width() / s, _r.height() / s};
    }
    return {c.left - _tx, c.top - _ty, c.right - _tx, c.bottom - _ty};
}

void Canvas::pushTransform(float dx, float dy) {
    _offsets.emplace_back(_tx, _ty);
    _tx += dx;
    _ty += dy;
    _r.pushTranslation(dx, dy);
}

void Canvas::pushScale(float s, Point center) {
    _offsets.emplace_back(_tx, _ty);
    _r.pushScale(s, center);
}

void Canvas::popTransform() {
    _r.popTransform();
    if (!_offsets.empty()) {
        _tx = _offsets.back().first;
        _ty = _offsets.back().second;
        _offsets.pop_back();
    }
}

void Canvas::pushOpacity(const Rect& bounds, float opacity) { _r.pushOpacityLayer(bounds, opacity); }
void Canvas::popLayer() { _r.popOpacityLayer(); }
void Canvas::pushRoundedClip(const Rect& r, float radius) { _r.pushRoundedClip(r, radius); }
void Canvas::popRoundedClip() { _r.popRoundedClip(); }

void Canvas::fillRect(const Rect& r, const Color& c, float radius) { _r.fillRect(r, c, radius); }

void Canvas::strokeRounded(const Rect& r, float radius, const Color& c, float thickness) {
    _r.strokeRect(r, c, thickness, radius);
}

void Canvas::fillCircle(Point center, float radius, const Color& c) { _r.fillCircle(center.x, center.y, radius, c); }

void Canvas::strokeCircle(Point center, float radius, const Color& c, float thickness) {
    _r.strokeCircle(center.x, center.y, radius, c, thickness);
}

void Canvas::line(Point a, Point b, const Color& c, float thickness) {
    _r.drawLine(a.x, a.y, b.x, b.y, c, thickness);
}

void Canvas::polyline(const Point* pts, size_t count, const Color& c, float thickness, bool closed) {
    if (!pts || count < 2) return;
    for (size_t i = 1; i < count; ++i) _r.drawLine(pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, c, thickness);
    if (closed) _r.drawLine(pts[count - 1].x, pts[count - 1].y, pts[0].x, pts[0].y, c, thickness);
}

void Canvas::arc(Point center, float radius, float startDeg, float sweepDeg, const Color& c, float thickness) {
    _r.drawArc(center, radius, startDeg, sweepDeg, c, thickness);
}

void Canvas::hline(float x1, float x2, float y, const Color& c) { _r.drawLine(x1, y, x2, y, c, 1.0f); }

void Canvas::text(const gfx::Text& t, const Rect& r, const Color& c, gfx::VAlign valign) {
    if (t.empty()) return;
    const gfx::TextStyle& s = t.style();
    const gfx::TextOptions& o = t.options();
    float y = r.top;
    const float lineH = s.size * s.lineHeight;
    if (valign == gfx::VAlign::Center) y = r.cy() - lineH * 0.5f;
    else if (valign == gfx::VAlign::Bottom) y = r.bottom - lineH;
    const Rect box{r.left, y, r.right, y + (o.wrap ? r.height() : lineH)};
    _r.drawTextStyled(t.text(), box, s.size, c, o.align, static_cast<int>(std::lround(s.weight)), lineH, s.tracking,
                      o.wrap, s.mono ? gfx::TextFont::Monospace : gfx::TextFont::Interface, s.opsz, s.italic);
}

void Canvas::text(std::wstring_view s, const gfx::TextStyle& style, const Rect& r, const Color& c,
                  gfx::VAlign valign, gfx::TextAlign align) {
    gfx::Text t{std::wstring(s), style};
    gfx::TextOptions o;
    o.align = align;
    t.setOptions(o);
    text(t, r, c, valign);
}

void Canvas::icon(std::string_view name, const Rect& r, const Color& c) {
    if (name.empty()) return;
    std::wstring res = L"icons/24/";
    for (char ch : name) res.push_back(static_cast<wchar_t>(ch));
    res += L".svg";
    _r.drawEmbeddedSvg(res, r, c);
}

} // namespace ot::ui
