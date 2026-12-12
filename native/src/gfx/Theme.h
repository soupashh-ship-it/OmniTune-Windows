// Theme tokens: assets/tokens/tokens.dark.json and tokens.light.json (the same files the WPF build ships), plus the
// accent rules from accent-examples.json. Colours are premultiplied-free straight RGBA floats.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace ot::gfx {

namespace fs = std::filesystem;

struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;

    static Color parse(std::string_view text);   // "#RRGGBB", "#AARRGGBB" or "rgba(r,g,b,a)"
    Color withAlpha(float alpha) const { return {r, g, b, alpha}; }
};

struct Theme {
    bool light = false;
    std::string name = "dark";

    Color bgBase{0.031f, 0.031f, 0.039f, 1.0f};
    Color bgRaised{0.063f, 0.063f, 0.075f, 1.0f};
    Color bgOverlay{0.094f, 0.094f, 0.114f, 1.0f};
    Color bgSunken{0.016f, 0.016f, 0.020f, 1.0f};
    Color bgElevated{0.133f, 0.133f, 0.157f, 1.0f};

    Color fgPrimary{0.957f, 0.961f, 0.969f, 1.0f};
    Color fgSecondary{0.631f, 0.639f, 0.667f, 1.0f};
    Color fgTertiary{0.408f, 0.416f, 0.447f, 1.0f};

    Color skeletonBase{0.957f, 0.929f, 0.894f, 0.06f};
    Color skeletonShine{0.957f, 0.929f, 0.894f, 0.12f};

    Color hairlineSubtle{1.0f, 1.0f, 1.0f, 0.06f};
    Color hairlineDefault{1.0f, 1.0f, 1.0f, 0.10f};

    Color accent{0.867f, 1.0f, 0.278f, 1.0f};     // Volt
    Color accentHover{0.890f, 1.0f, 0.400f, 1.0f};
    Color onAccent{0.059f, 0.051f, 0.043f, 1.0f};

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
