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

    Color bgBase{0.058824f, 0.050980f, 0.043137f, 1.0f};       // #0F0D0B
    Color bgRaised{0.086275f, 0.074510f, 0.066667f, 1.0f};     // #161311
    Color bgOverlay{0.129412f, 0.113725f, 0.098039f, 1.0f};    // #211D19
    Color bgSunken{0.039216f, 0.035294f, 0.031373f, 1.0f};     // #0A0908
    Color bgElevated{0.164706f, 0.145098f, 0.121569f, 1.0f};   // #2A251F

    Color fgPrimary{0.952941f, 0.929412f, 0.894118f, 1.0f};    // #F3EDE4
    Color fgSecondary{0.650980f, 0.619608f, 0.576471f, 1.0f};  // #A69E93
    Color fgTertiary{0.419608f, 0.392157f, 0.356863f, 1.0f};   // #6B645B
    Color fgDisabled{0.290196f, 0.270588f, 0.247059f, 1.0f};   // #4A453F
    Color fgInverse{0.058824f, 0.050980f, 0.043137f, 1.0f};    // #0F0D0B

    Color skeletonBase{0.952941f, 0.929412f, 0.894118f, 0.06f};
    Color skeletonShine{0.952941f, 0.929412f, 0.894118f, 0.12f};

    Color hairlineSubtle{0.952941f, 0.929412f, 0.894118f, 0.06f};
    Color hairlineDefault{0.952941f, 0.929412f, 0.894118f, 0.10f};
    Color hairlineStrong{0.952941f, 0.929412f, 0.894118f, 0.16f};
    Color hairlineControl{0.952941f, 0.929412f, 0.894118f, 0.20f};

    Color overlayHover{0.952941f, 0.929412f, 0.894118f, 0.05f};
    Color overlayPressed{0.952941f, 0.929412f, 0.894118f, 0.09f};
    Color overlaySelected{0.952941f, 0.929412f, 0.894118f, 0.06f};
    Color scrim{0.058824f, 0.050980f, 0.043137f, 0.55f};
    Color scrimHeavy{0.058824f, 0.050980f, 0.043137f, 0.80f};

    Color accent{0.866667f, 1.0f, 0.278431f, 1.0f};            // #DDFF47 Volt
    Color accentHover{0.890196f, 1.0f, 0.400000f, 1.0f};       // #E3FF66
    Color accentPressed{0.835294f, 1.0f, 0.117647f, 1.0f};     // #D5FF1E
    Color accentMuted{0.498039f, 0.592157f, 0.086275f, 1.0f};  // #7F9716
    Color accentSubtle{0.372549f, 0.439216f, 0.078431f, 1.0f}; // #5F7014
    Color headerWash{0.866667f, 1.0f, 0.278431f, 0.10f};
    Color onAccent{0.058824f, 0.050980f, 0.043137f, 1.0f};     // #0F0D0B

    Color surfaceTopHighlight{0.0f, 0.0f, 0.0f, 0.0f};
    Color surfaceShadow{0.0f, 0.0f, 0.0f, 0.45f};
    Color focusRing{0.866667f, 1.0f, 0.278431f, 0.90f};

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
    // Shift HSL lightness away from bg until contrast against bg reaches >= 3:1 (ShadeTube Theme::adaptAccent).
    static Color adaptAccent(Color base, Color background, bool lightTheme);
};

} // namespace ot::gfx
