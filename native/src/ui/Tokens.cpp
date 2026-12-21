#include "ui/Tokens.h"

#include <algorithm>

namespace ot::ui {

namespace {

gfx::Theme g_theme{};
Palette g_palette{};
Accent g_accent{};
Radii g_radii{};
int g_cornerRadiusPx = 2;

Radii radiiForCornerSetting(int px) {
    const int v = std::clamp(px, 0, 16);
    if (v == 0) return {0, 0, 0, 0, 0, 0, 0, 0, 0};
    auto field = [v](float tok, float prop) {
        const float x = static_cast<float>(v);
        if (v <= 2) return tok * x / 2.0f;
        if (v >= 8) return prop * x;
        return tok + (prop * 8.0f - tok) * (x - 2.0f) / 6.0f;
    };
    Radii r;
    r.surface = field(2.0f, 1.0f);
    r.art = field(2.0f, 0.75f);
    r.badge = field(2.0f, 0.5f);
    r.tooltip = field(2.0f, 0.75f);
    r.menu = field(2.0f, 1.0f);
    r.dialog = field(2.0f, 1.5f);
    r.toast = field(2.0f, 1.0f);
    r.field = field(2.0f, 0.75f);
    r.scrollbarThumb = field(1.0f, 0.375f);
    return r;
}

void rebuild() {
    const gfx::Theme& t = g_theme;
    Palette& p = g_palette;
    p.bgBase = t.bgBase;
    p.bgRaised = t.bgRaised;
    p.bgOverlay = t.bgOverlay;
    p.bgSunken = t.bgSunken;
    p.bgElevated = t.bgElevated;
    p.fgPrimary = t.fgPrimary;
    p.fgSecondary = t.fgSecondary;
    p.fgTertiary = t.fgTertiary;
    p.fgDisabled = t.fgDisabled;
    p.fgInverse = t.fgInverse;
    p.hairSubtle = t.hairlineSubtle;
    p.hairDefault = t.hairlineDefault;
    p.hairStrong = t.hairlineStrong;
    p.hairControl = t.hairlineControl;
    p.overlayHover = t.overlayHover;
    p.overlayPressed = t.overlayPressed;
    p.overlaySelected = t.overlaySelected;
    p.scrim = t.scrim;
    p.scrimHeavy = t.scrimHeavy;
    p.error = t.statusError;
    p.warning = t.statusWarning;
    p.success = t.statusSuccess;
    p.info = t.statusInfo;
    p.skeletonBase = t.skeletonBase;
    p.skeletonShine = t.skeletonShine;
    p.captionHover = t.fgPrimary.withAlpha(0.08f);
    p.closeHover = gfx::Color::rgb(0xC42B1C);
    p.closeHoverFg = gfx::Color::rgb(0xFFFFFF);
    p.shadowCard = t.surfaceShadow;
    p.shadowMenu = t.surfaceShadow;
    p.shadowDialog = t.surfaceShadow;
    p.shadowToast = t.surfaceShadow;
    p.shadowArt = t.surfaceShadow;

    Accent& a = g_accent;
    a.base = t.accent;
    a.onAccent = t.onAccent;
    a.hover = t.accentHover;
    a.pressed = t.accentPressed;
    a.muted = t.accentMuted;
    a.subtle = t.accentSubtle;
    a.focusRing = t.focusRing;
    a.glow = t.accent.withAlpha(0.18f);
    a.tint06 = t.accent.withAlpha(0.06f);
    a.tint12 = t.accent.withAlpha(0.12f);
    a.tint25 = t.accent.withAlpha(0.25f);
    a.headerWash = t.headerWash;

    g_radii = radiiForCornerSetting(g_cornerRadiusPx);
}

struct Init {
    Init() { rebuild(); }
};
Init g_init;

} // namespace

const gfx::Theme& currentTheme() { return g_theme; }

void setUiTheme(const gfx::Theme& theme) {
    g_theme = theme;
    rebuild();
}

void setCornerRadius(int px) {
    g_cornerRadiusPx = std::clamp(px, 0, 16);
    g_radii = radiiForCornerSetting(g_cornerRadiusPx);
}

int cornerRadius() { return g_cornerRadiusPx; }

const Palette& colors() { return g_palette; }
const Accent& accent() { return g_accent; }
const Radii& radii() { return g_radii; }

namespace metrics {
bool compact() { return false; }
} // namespace metrics

} // namespace ot::ui
