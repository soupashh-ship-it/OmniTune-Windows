#pragma once

#include "gfx/Theme.h"

#include <array>
#include <cstdint>

namespace ot::app::cover {

inline constexpr int kPaletteSize = 5;

struct Palette {
    std::array<gfx::Color, kPaletteSize> colors{};
    int count = 0;
};

Palette extractPalette(const uint8_t* bgra, int width, int height, int stride);
Palette paletteFrom(gfx::Color base);

float luminance(gfx::Color c);
float contrast(float y1, float y2);

struct Band {
    float minY = 0.0f;
    float maxY = 1.0f;
    bool lightText = true;
};

Band textBand(gfx::Color fgPrimary, gfx::Color fgSecondary, gfx::Color bgBase);
gfx::Color readable(gfx::Color text, gfx::Color toward, const Band& band, float ratio);

struct Linear {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct Fitted {
    std::array<Linear, kPaletteSize> c{};
};

Fitted fit(const Palette& p, const Band& band, gfx::Color bgBase);
Fitted mix(const Fitted& a, const Fitted& b, float t);

void renderField(uint32_t* out, int width, int height, const Fitted& colors, double t);
float texelLuminance(uint32_t texel);

} // namespace ot::app::cover
