#include "app/CollapsingHeader.h"

#include <algorithm>
#include <cmath>

namespace ot::app {

namespace {

gfx::Color adaptAccentForLight(gfx::Color base, gfx::Color bg, bool light) {
    gfx::Hsl hsl = gfx::toHsl(base);
    if (light) {
        hsl.s = std::clamp(hsl.s, 0.25f, 0.85f);
        hsl.l = std::clamp(hsl.l, 0.22f, 0.48f);
    } else {
        hsl.s = std::clamp(hsl.s, 0.25f, 0.90f);
        hsl.l = std::clamp(hsl.l, 0.45f, 0.78f);
    }
    gfx::Color out = gfx::fromHsl(hsl, 1.0f);
    if (collapse::contrast(out, bg) < 3.0f) {
        hsl.l = light ? 0.28f : 0.68f;
        out = gfx::fromHsl(hsl, 1.0f);
    }
    return out;
}

} // namespace

void HeaderTintAnimator::reset() {
    _sourceKey.clear();
    _from.reset();
    _to.reset();
    _fade.snap(1.0f);
    _painted = false;
}

void HeaderTintAnimator::setSource(std::wstring sourceKey, std::optional<gfx::Color> color) {
    if (sourceKey == _sourceKey && color.has_value() == _to.has_value()) {
        if (!color.has_value() ||
            (std::abs(color->r - _to->r) < 0.002f && std::abs(color->g - _to->g) < 0.002f &&
             std::abs(color->b - _to->b) < 0.002f)) {
            return;
        }
    }
    _sourceKey = std::move(sourceKey);
    applyColor(color);
}

void HeaderTintAnimator::applyColor(std::optional<gfx::Color> c) {
    if (c.has_value() == _to.has_value() &&
        (!c.has_value() || (std::abs(c->r - _to->r) < 0.002f && std::abs(c->g - _to->g) < 0.002f &&
                            std::abs(c->b - _to->b) < 0.002f))) {
        return;
    }
    if (!_painted) {
        _from = _to = c;
        _fade.snap(1.0f);
        return;
    }
    _from = _to;
    _to = c;
    _fade.snap(0.0f);
    _fade.to(1.0f, ui::motion::reduced() ? 0.0 : 600.0, ui::Ease::Standard);
}

void HeaderTintAnimator::paintTint(gfx::Renderer& r, const gfx::Rect& page, const collapse::Frame& f, float amount,
                                   const gfx::Theme& theme) {
    _painted = true;
    if (amount <= 0.001f) return;
    const gfx::Color w = washColor(theme).mulAlpha(amount);
    if (w.a <= 0.001f) return;
    const float h = std::max(1.0f, f.backdropBottom);
    r.fillVerticalGradient({page.left, page.top, page.right, page.top + h}, w, w.withAlpha(0.0f));
}

gfx::Color HeaderTintAnimator::washColor(const gfx::Theme& theme) const {
    const collapse::Ink ink{theme.bgBase, theme.fgPrimary, theme.fgSecondary};
    const float strength = theme.light ? 0.14f : 0.16f;
    auto washOf = [&](const std::optional<gfx::Color>& src) {
        const gfx::Color base =
            src ? (theme.light ? adaptAccentForLight(*src, theme.bgBase, true) : *src) : theme.accent;
        return collapse::wash(base.withAlpha(1.0f), ink, strength);
    };
    const gfx::Color to = washOf(_to);
    const float t = _fade.value();
    return t >= 0.999f ? to : gfx::Color::lerp(washOf(_from), to, t);
}

} // namespace ot::app
