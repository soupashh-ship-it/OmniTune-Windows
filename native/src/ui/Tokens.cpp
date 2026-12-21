#include "ui/Tokens.h"

namespace ot::ui {

namespace {

gfx::Theme g_theme{};
Palette g_palette{};
Accent g_accent{};
Radii g_radii{};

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

    Radii& r = g_radii;
    r.surface = shape::cardRadius;
    r.art = 2.0f;
    r.badge = 2.0f;
    r.tooltip = 2.0f;
    r.menu = 2.0f;
    r.dialog = 2.0f;
    r.toast = 2.0f;
    r.field = 2.0f;
    r.scrollbarThumb = 1.0f;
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

const Palette& colors() { return g_palette; }
const Accent& accent() { return g_accent; }
const Radii& radii() { return g_radii; }

namespace metrics {
bool compact() { return false; }
} // namespace metrics

} // namespace ot::ui
