// Theme tokens: assets/tokens/tokens.dark.json and tokens.light.json (the same files the WPF build ships), plus the
// accent rules from accent-examples.json. Colours are premultiplied-free straight RGBA floats.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ot::gfx {

namespace fs = std::filesystem;

struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;

    static Color parse(std::string_view text);   // "#RRGGBB", "#AARRGGBB" or "rgba(r,g,b,a)"
    static constexpr Color rgb(uint32_t hex, float alpha = 1.0f) {
        return {((hex >> 16) & 0xFF) / 255.0f, ((hex >> 8) & 0xFF) / 255.0f, (hex & 0xFF) / 255.0f, alpha};
    }
    Color withAlpha(float alpha) const { return {r, g, b, alpha}; }
    Color mulAlpha(float factor) const { return {r, g, b, a * factor}; }
    static Color lerp(const Color& first, const Color& second, float t) {
        return {first.r + (second.r - first.r) * t,
                first.g + (second.g - first.g) * t,
                first.b + (second.b - first.b) * t,
                first.a + (second.a - first.a) * t};
    }
    float luminance() const;
};

struct Hsl {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
};

Hsl toHsl(const Color& c);
Color fromHsl(const Hsl& hsl, float alpha = 1.0f);

struct Theme {
    bool light = false;
    std::string name = "dark";

    Color bgBase{0.055f, 0.063f, 0.082f, 1.0f};
    Color bgRaised{0.090f, 0.102f, 0.129f, 1.0f};
    Color bgOverlay{0.125f, 0.141f, 0.180f, 1.0f};
    Color bgSunken{0.031f, 0.035f, 0.047f, 1.0f};
    Color bgElevated{0.165f, 0.184f, 0.235f, 1.0f};

    Color fgPrimary{0.957f, 0.965f, 0.980f, 1.0f};
    Color fgSecondary{0.718f, 0.745f, 0.788f, 1.0f};
    Color fgTertiary{0.569f, 0.600f, 0.659f, 1.0f};
    Color fgDisabled{0.400f, 0.431f, 0.490f, 1.0f};
    Color fgInverse{0.055f, 0.063f, 0.082f, 1.0f};

    Color skeletonBase{0.957f, 0.929f, 0.894f, 0.06f};
    Color skeletonShine{0.957f, 0.929f, 0.894f, 0.12f};

    Color hairlineSubtle{0.957f, 0.965f, 0.980f, 0.065f};
    Color hairlineDefault{0.957f, 0.965f, 0.980f, 0.11f};
    Color hairlineStrong{0.957f, 0.965f, 0.980f, 0.18f};
    Color hairlineControl{0.957f, 0.965f, 0.980f, 0.24f};

    Color overlayHover{0.957f, 0.965f, 0.980f, 0.06f};
    Color overlayPressed{0.957f, 0.965f, 0.980f, 0.11f};
    Color overlaySelected{0.957f, 0.965f, 0.980f, 0.09f};
    Color scrim{0.031f, 0.035f, 0.047f, 0.64f};
    Color scrimHeavy{0.031f, 0.035f, 0.047f, 0.86f};

    Color accent{0.863f, 0.894f, 0.949f, 1.0f};
    Color accentHover{0.949f, 0.965f, 0.992f, 1.0f};
    Color accentPressed{0.737f, 0.776f, 0.855f, 1.0f};
    Color accentMuted{0.580f, 0.620f, 0.698f, 1.0f};
    Color accentSubtle{0.863f, 0.894f, 0.949f, 0.14f};
    Color headerWash{0.863f, 0.894f, 0.949f, 0.10f};
    Color onAccent{0.043f, 0.051f, 0.067f, 1.0f};

    Color surfaceTopHighlight{1.0f, 1.0f, 1.0f, 0.055f};
    Color surfaceShadow{0.0f, 0.0f, 0.0f, 0.42f};
    Color focusRing{0.863f, 0.894f, 0.949f, 0.90f};

    Color statusError{1.0f, 0.361f, 0.361f, 1.0f};
    Color statusWarning{1.0f, 0.710f, 0.278f, 1.0f};
    Color statusSuccess{0.486f, 0.878f, 0.651f, 1.0f};
    Color statusInfo{0.486f, 0.878f, 1.0f, 1.0f};

    // Missing or unreadable token files fall back to the built-in dark palette above, never to an exception.
    static Theme load(const fs::path& assetsDir, bool lightTheme, std::string_view fixedAccent = {});
    static Theme loadEmbedded(bool lightTheme, std::string_view fixedAccent = {});
    // Loads one of the built-in theme presets. Unknown or wrong-variant names fall back to dark/light tokens.
    static Theme loadPreset(const fs::path& assetsDir, std::string_view preset, bool lightTheme,
                            std::string_view fixedAccent = {});
    static Theme loadEmbeddedPreset(std::string_view preset, bool lightTheme, std::string_view fixedAccent = {});
    static Theme loadDocument(std::string_view document, bool lightTheme, std::string_view fixedAccent = {},
                             std::string_view name = {});
    static double contrastRatio(Color first, Color second);
    static Color readable(Color background);
};

} // namespace ot::gfx
