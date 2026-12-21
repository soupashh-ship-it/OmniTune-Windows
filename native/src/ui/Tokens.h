#pragma once
// Design tokens for the retained widget toolkit, mapped from the active ot::gfx::Theme.
#include "gfx/Text.h"
#include "gfx/Theme.h"

namespace ot::ui {

struct Palette {
    gfx::Color bgBase, bgRaised, bgOverlay, bgSunken, bgElevated;
    gfx::Color fgPrimary, fgSecondary, fgTertiary, fgDisabled, fgInverse;
    gfx::Color hairSubtle, hairDefault, hairStrong, hairControl;
    gfx::Color overlayHover, overlayPressed, overlaySelected, scrim, scrimHeavy;
    gfx::Color error, warning, success, info;
    gfx::Color skeletonBase, skeletonShine;
    gfx::Color captionHover, closeHover, closeHoverFg;
    gfx::Color shadowCard, shadowMenu, shadowDialog, shadowToast, shadowArt;
};

struct Accent {
    gfx::Color base, onAccent, hover, pressed, muted, subtle, focusRing;
    gfx::Color glow, tint06, tint12, tint25, headerWash;
};

struct Radii {
    float surface = 2, art = 2, badge = 2, tooltip = 2, menu = 2, dialog = 2, toast = 2, field = 2,
          scrollbarThumb = 1;
};

namespace metrics {
inline constexpr float titleBarH = 40, captionW = 40, sidebarW = 240, playerBarH = 88;
inline constexpr float sidebarRailW = 72, compactBreakpoint = 600;
inline constexpr float sectionGap = 32, cardGap = 16, gridGap = 12;
inline constexpr float pillH = 40, pillPadX = 18, ghostH = 36, navIcon = 18, navItemH = 36;
inline constexpr float playlistItemH = 30;
inline constexpr float space1 = 4, space2 = 8, space3 = 12, space4 = 16;
inline constexpr float space6 = 24, space8 = 32, space9 = 40, space10 = 48;
bool compact();
} // namespace metrics

namespace shape {
inline constexpr float cardRadius = 2, controlRadius = 999, pillRadius = 999, hairlinePx = 1;
inline constexpr float focusStrokePx = 2, focusOffsetPx = 2;
} // namespace shape

namespace timing {
inline constexpr double hoverMs = 120, pressMs = 140, transitionMs = 160;
} // namespace timing

// The theme the controls paint with (Stage 3 sets it when the window paints; defaults to the built-in dark palette).
const gfx::Theme& currentTheme();
void setUiTheme(const gfx::Theme& theme);
void setCornerRadius(int px);
int cornerRadius();

const Palette& colors();
const Accent& accent();
const Radii& radii();

} // namespace ot::ui
