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

    Color bgBase{0.050980f, 0.050980f, 0.062745f, 1.0f};       // #0D0D10 Obsidian
    Color bgRaised{0.078431f, 0.082353f, 0.101961f, 1.0f};     // #14151A
    Color bgOverlay{0.113725f, 0.121569f, 0.149020f, 1.0f};    // #1D1F26
    Color bgSunken{0.031373f, 0.035294f, 0.043137f, 1.0f};     // #08090B
    Color bgElevated{0.149020f, 0.160784f, 0.196078f, 1.0f};   // #262932

    Color fgPrimary{0.949020f, 0.952941f, 0.964706f, 1.0f};    // #F2F3F6
    Color fgSecondary{0.654902f, 0.670588f, 0.713725f, 1.0f};  // #A7ABB6
    Color fgTertiary{0.431373f, 0.450980f, 0.501961f, 1.0f};   // #6E7380
    Color fgDisabled{0.290196f, 0.305882f, 0.349020f, 1.0f};   // #4A4E59
    Color fgInverse{0.050980f, 0.050980f, 0.062745f, 1.0f};    // #0D0D10

    Color skeletonBase{0.949020f, 0.952941f, 0.964706f, 0.06f};
    Color skeletonShine{0.949020f, 0.952941f, 0.964706f, 0.12f};

    Color hairlineSubtle{0.949020f, 0.952941f, 0.964706f, 0.06f};
    Color hairlineDefault{0.949020f, 0.952941f, 0.964706f, 0.10f};
    Color hairlineStrong{0.949020f, 0.952941f, 0.964706f, 0.16f};
    Color hairlineControl{0.949020f, 0.952941f, 0.964706f, 0.20f};

    Color overlayHover{0.949020f, 0.952941f, 0.964706f, 0.05f};
    Color overlayPressed{0.949020f, 0.952941f, 0.964706f, 0.09f};
    Color overlaySelected{0.949020f, 0.952941f, 0.964706f, 0.06f};
    Color scrim{0.050980f, 0.050980f, 0.062745f, 0.55f};
    Color scrimHeavy{0.050980f, 0.050980f, 0.062745f, 0.80f};

    Color accent{0.909804f, 0.909804f, 0.921569f, 1.0f};       // #E8E8EB Chrome (from app icon)
    Color accentHover{1.0f, 1.0f, 1.0f, 1.0f};                 // #FFFFFF
    Color accentPressed{0.788235f, 0.796078f, 0.819608f, 1.0f};// #C9CBD1
    Color accentMuted{0.556863f, 0.568627f, 0.603922f, 1.0f};  // #8E919A
    Color accentSubtle{0.345098f, 0.356863f, 0.392157f, 1.0f}; // #585B64
    Color headerWash{0.909804f, 0.909804f, 0.921569f, 0.09f};
    Color onAccent{0.050980f, 0.050980f, 0.062745f, 1.0f};     // #0D0D10

    Color surfaceTopHighlight{0.0f, 0.0f, 0.0f, 0.0f};
    Color surfaceShadow{0.0f, 0.0f, 0.0f, 0.45f};
    Color focusRing{0.909804f, 0.909804f, 0.921569f, 0.90f};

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
