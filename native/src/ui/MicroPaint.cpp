#include "ui/Micro.h"

#include "gfx/Window.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ot::ui {

namespace {

float snapPx(float v, float scale) {
    if (scale <= 0.0f) return std::round(v);
    return std::round(v * scale) / scale;
}

} // namespace

void paintEqualizer(gfx::Renderer& r, gfx::Window* owner, const gfx::Rect& box, const gfx::Color& color,
                    bool playing) {
    auto& clk = equalizer::clock();
    const double t = clk.advance(frame::now(), playing && motion::micro());
    float lv[4];
    equalizer::levels(t, lv);

    const float w = box.width();
    const float h = box.height();
    const float s = r.dpiScale();
    const float barW = std::max(2.0f, std::round(std::min(w, h) / 7.0f));
    const float gap = std::clamp((w - 4.0f * barW) / 3.0f, 1.0f, barW);
    const float total = 4.0f * barW + 3.0f * gap;
    const float maxH = std::round(h * 0.8f);
    const float minH = std::max(2.0f, std::round(h * 0.2f));
    const float cx = (box.left + box.right) * 0.5f;
    const float cy = (box.top + box.bottom) * 0.5f;
    float x = snapPx(cx - total * 0.5f, s);
    const float bottom = snapPx(cy + maxH * 0.5f, s);

    for (int i = 0; i < 4; ++i) {
        const float bh = minH + (maxH - minH) * lv[i];
        r.fillRect({x, bottom - bh, x + barW, bottom}, color, barW * 0.5f);
        x += barW + gap;
    }

    if (clk.moving() && motion::micro() && owner && owner->isShown()) {
        owner->invalidateAfter(equalizer::kFrameMs);
    }
}

void paintSkeleton(gfx::Renderer& r, gfx::Window* owner, const gfx::Rect& rect, float radius,
                   const gfx::Theme& theme) {
    if (rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    const bool moving = motion::micro();
    r.drawSkeleton(rect, radius, moving ? frame::now() : -1.0, theme.skeletonBase, theme.skeletonShine);
    if (moving && owner) owner->invalidateAfter(skeleton::kFrameMs);
}

void HeartPop::draw(gfx::Renderer& r, const gfx::Rect& box, bool liked, std::wstring_view outlineSvg,
                    std::wstring_view filledSvg, const gfx::Color& outlineColor, const gfx::Color& fillColor) const {
    const Pose p = pose(liked);
    const gfx::Point center{(box.left + box.right) * 0.5f, (box.top + box.bottom) * 0.5f};
    const bool scaled = std::abs(p.scale - 1.0f) > 0.001f;
    if (scaled) r.pushScale(p.scale, center);
    if (p.outline > 0.001f) {
        const gfx::Color c =
            (liked ? gfx::Color::lerp(outlineColor, fillColor, p.fill) : outlineColor).mulAlpha(p.outline);
        r.drawEmbeddedSvg(outlineSvg, box, c);
    }
    if (p.fill > 0.001f) {
        const float fs = 0.35f + 0.65f * p.fill;
        if (fs < 0.999f) {
            r.pushScale(fs, center);
            r.drawEmbeddedSvg(filledSvg, box, fillColor.mulAlpha(p.fill));
            r.popTransform();
        } else {
            r.drawEmbeddedSvg(filledSvg, box, fillColor);
        }
    }
    if (scaled) r.popTransform();

    if (p.burst >= 0.0f && p.burst < 1.0f) {
        const float e = ease(Ease::Decelerate, p.burst);
        const float size = std::min(box.width(), box.height());
        const float r0 = size * (0.62f + 0.34f * e);
        const float len = size * 0.2f * (1.0f - e) + 0.5f;
        const float fade = 1.0f - p.burst;
        const gfx::Color tick = fillColor.mulAlpha(0.9f * fade * fade);
        for (int k = 0; k < 6; ++k) {
            const float a = (-90.0f + 60.0f * static_cast<float>(k)) * std::numbers::pi_v<float> / 180.0f;
            const float dx = std::cos(a);
            const float dy = std::sin(a);
            r.drawLine(center.x + dx * r0, center.y + dy * r0, center.x + dx * (r0 + len), center.y + dy * (r0 + len),
                       tick, 1.25f);
        }
    }
}

namespace card {

void paintBack(gfx::Renderer& r, const gfx::Rect& art, float hover, const gfx::Theme& theme, bool circle) {
    if (hover <= 0.01f) return;
    r.fillElevationShadow(art, circle ? art.width() * 0.5f : 2.0f, theme.surfaceShadow.mulAlpha(hover), 24.0f, 12.0f);
}

void paintEdge(gfx::Renderer& r, const gfx::Rect& art, float hover, const gfx::Theme& theme, bool circle) {
    if (hover <= 0.01f) return;
    if (circle) {
        r.strokeCircle((art.left + art.right) * 0.5f, (art.top + art.bottom) * 0.5f, art.width() * 0.5f,
                       theme.accent.mulAlpha(hover * 0.8f), 1.5f);
    } else {
        r.strokeRect({art.left + 0.5f, art.top + 0.5f, art.right - 0.5f, art.bottom - 0.5f},
                     theme.hairlineStrong.mulAlpha(hover), 1.0f, 2.0f);
    }
}

void paintPlay(gfx::Renderer& r, const gfx::Rect& rect, const Play& p, const gfx::Color& fill,
               const gfx::Color& fillHot, const gfx::Color& glyph) {
    if (p.show <= 0.01f) return;
    const float e = ease(Ease::Decelerate, std::clamp(p.show, 0.0f, 1.0f));
    const float dy = p.rise * (1.0f - e);
    const gfx::Rect pr{rect.left, rect.top + dy, rect.right, rect.bottom + dy};
    const gfx::Point center{(pr.left + pr.right) * 0.5f, (pr.top + pr.bottom) * 0.5f};
    const float s = (0.9f + 0.1f * e) * (1.0f + 0.04f * p.hot) * (1.0f - 0.08f * p.press);
    const bool faded = p.show < 0.999f;
    if (faded) r.pushOpacityLayer(pr, p.show);
    r.pushScale(s, center);
    r.fillCircle(center.x, center.y, pr.width() * 0.5f,
                 gfx::Color::lerp(fill, fillHot, std::clamp(p.hot, 0.0f, 1.0f)));
    const float half = p.iconSize * 0.5f;
    const float ox = p.pause ? 0.0f : 1.0f;
    const std::wstring_view svg = p.pause ? L"icons/16/pause.svg" : L"icons/16/play.svg";
    r.drawEmbeddedSvg(svg, {center.x - half + ox, center.y - half, center.x + half + ox, center.y + half}, glyph);
    r.popTransform();
    if (faded) r.popOpacityLayer();
}

} // namespace card

} // namespace ot::ui
