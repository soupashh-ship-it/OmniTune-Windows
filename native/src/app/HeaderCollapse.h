#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"

namespace ot::app::collapse {

inline constexpr float kBarH = 64.0f;
inline constexpr float kBarCover = 40.0f;
inline constexpr float kBarCoverY = 12.0f;
inline constexpr float kBarTitleGap = 14.0f;
inline constexpr float kSoft = 12.0f;
inline constexpr float kFade = 40.0f;
inline constexpr float kTint = 40.0f;

float soft(float d, float k = kSoft);
float smoothstep(float t);

struct Spec {
    float width = 0.0f;
    float left = 48.0f;
    gfx::Rect cover{};
    gfx::Rect title{};
    float titleScale = 0.25f;
    float contentTop = 0.0f;
    float dockY = 0.0f;
    float columnHeaderH = 0.0f;
    float backdropH = 420.0f;
};

struct Frame {
    float s = 0.0f;
    gfx::Rect cover{};
    float coverProgress = 0.0f;
    float avatar = 0.0f;
    gfx::Point titleAnchor{};
    float titleScale = 1.0f;
    float titleMix = 0.0f;
    float titleProgress = 0.0f;
    float maskTop = -1e9f;
    float maskBottom = -1e9f;
    float backdropBottom = 0.0f;
    float buttons = 0.0f;
    bool docked = false;
    float barBottom = kBarH;
    float hairline = 0.0f;
    float inset = 0.0f;
    float dockOffset = 0.0f;
};

Frame compute(const Spec& spec, float s);

struct Ink {
    gfx::Color bg;
    gfx::Color primary;
    gfx::Color secondary;
};

gfx::Color wash(gfx::Color source, const Ink& ink, float strength);
float contrast(gfx::Color a, gfx::Color b);
gfx::Color over(gfx::Color base, gfx::Color top);

} // namespace ot::app::collapse
