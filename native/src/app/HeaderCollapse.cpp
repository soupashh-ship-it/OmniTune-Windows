#include "app/HeaderCollapse.h"

#include <algorithm>
#include <cmath>

namespace ot::app::collapse {

using gfx::Color;

namespace {
float clamp01(float t) { return std::clamp(t, 0.0f, 1.0f); }
} // namespace

float soft(float d, float k) { return d >= k ? d : k * std::exp(d / k - 1.0f); }

float smoothstep(float t) {
    t = clamp01(t);
    return t * t * (3.0f - 2.0f * t);
}

static bool stacked(const Spec& sp) { return !sp.cover.empty() && sp.title.left < sp.cover.right; }

Frame compute(const Spec& sp, float s) {
    Frame f;
    s = std::max(0.0f, s);
    f.s = s;
    const float barCy = kBarH * 0.5f;
    const float compactX = sp.left + kBarCover + kBarTitleGap;
    const bool hasCover = !sp.cover.empty();

    if (hasCover) {
        const float ch = sp.cover.height();
        const float top = kBarCoverY + soft(sp.cover.top - s - kBarCoverY);
        const float bottom = kBarCoverY + kBarCover + soft(sp.cover.bottom - s - (kBarCoverY + kBarCover));
        const float size = std::clamp(bottom - top, kBarCover, std::max(kBarCover, ch));
        f.coverProgress = ch > kBarCover ? clamp01((ch - size) / (ch - kBarCover)) : 1.0f;
        const float x = stacked(sp) ? sp.cover.left + (sp.left - sp.cover.left) * f.coverProgress : sp.cover.left;
        f.cover = {x, top, x + size, top + size};
    } else {
        f.cover = {sp.left, kBarCoverY, sp.left + kBarCover, kBarCoverY + kBarCover};
    }

    const float cy0 = sp.title.top + sp.title.height() * 0.5f;
    const float travel = std::max(1.0f, cy0 - barCy);
    const float q = clamp01(s / travel);
    const float e = smoothstep(q);
    f.titleProgress = q;
    f.titleAnchor.y = barCy + soft(cy0 - s - barCy);
    f.titleScale = 1.0f + (sp.titleScale - 1.0f) * e;
    const float remaining = f.titleScale / std::max(0.01f, sp.titleScale) - 1.0f;
    const float maxRem = std::min(0.35f, std::max(0.0f, 1.0f / std::max(0.01f, sp.titleScale) - 1.0f));
    f.titleMix = maxRem <= 1e-4f ? 1.0f : 1.0f - smoothstep(remaining / maxRem);
    if (hasCover && !stacked(sp)) {
        const float gap0 = sp.title.left - sp.cover.right;
        f.titleAnchor.x = f.cover.right + gap0 + (kBarTitleGap - gap0) * f.coverProgress;
    } else {
        if (!hasCover) f.avatar = smoothstep((q - 0.35f) / 0.65f);
        f.titleAnchor.x = sp.title.left + (compactX - sp.title.left) * e;
    }

    f.maskTop = std::min(kBarH - 8.0f, sp.contentTop - kFade - 8.0f + s);
    f.maskBottom = f.maskTop + kFade;

    f.dockOffset = sp.dockY - kBarH;
    f.docked = s >= f.dockOffset - 0.25f;
    f.barBottom = kBarH + sp.columnHeaderH;
    f.hairline = sp.columnHeaderH > 0.0f ? 0.0f : clamp01((s - f.dockOffset) / 24.0f);
    f.buttons = smoothstep((s - (f.dockOffset - 110.0f)) / 80.0f);
    f.inset = std::min(s, f.barBottom);

    const float settled = f.barBottom + kTint;
    f.backdropBottom = settled + soft(sp.backdropH - s - settled, 24.0f);
    return f;
}

float contrast(Color a, Color b) {
    const float la = a.luminance();
    const float lb = b.luminance();
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

Color over(Color base, Color top) {
    const float t = clamp01(top.a);
    return {base.r + (top.r - base.r) * t, base.g + (top.g - base.g) * t, base.b + (top.b - base.b) * t, 1.0f};
}

Color wash(Color source, const Ink& ink, float strength) {
    const float needPrimary = std::min(7.0f, contrast(ink.primary, ink.bg) * 0.94f);
    const float needSecondary = std::min(4.5f, contrast(ink.secondary, ink.bg) * 0.94f);
    float a = std::max(0.0f, strength);
    for (; a > 0.0f; a -= 0.005f) {
        const Color bg = over(ink.bg, source.withAlpha(a));
        if (contrast(ink.primary, bg) >= needPrimary && contrast(ink.secondary, bg) >= needSecondary) break;
    }
    return source.withAlpha(std::max(0.0f, a));
}

} // namespace ot::app::collapse
