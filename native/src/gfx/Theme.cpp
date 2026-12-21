#include "gfx/Theme.h"

#include "core/Resources.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <array>
#include <span>

namespace ot::gfx {

using nlohmann::json;

namespace {

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Reads theme.color.<section>.<key> when present; leaves the fallback untouched otherwise.
bool readColor(const json& document, const char* section, const char* key, Color& target) {
    const auto colorNode = document.find("color");
    if (colorNode == document.end() || !colorNode->is_object()) return false;
    const auto sectionNode = colorNode->find(section);
    if (sectionNode == colorNode->end() || !sectionNode->is_object()) return false;
    const auto valueNode = sectionNode->find(key);
    if (valueNode == sectionNode->end() || !valueNode->is_string()) return false;

    const Color parsed = Color::parse(valueNode->get<std::string>());
    if (parsed.a <= 0.0f && parsed.r <= 0.0f && parsed.g <= 0.0f && parsed.b <= 0.0f) return false;
    target = parsed;
    return true;
}

double linearChannel(float value) {
    const double c = std::clamp(static_cast<double>(value), 0.0, 1.0);
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double luminance(Color color) {
    return 0.2126 * linearChannel(color.r) + 0.7152 * linearChannel(color.g) + 0.0722 * linearChannel(color.b);
}

Color bestContrastText(Color background) {
    const Color black{0.0f, 0.0f, 0.0f, 1.0f};
    const Color white{1.0f, 1.0f, 1.0f, 1.0f};
    return Theme::contrastRatio(background, black) >= Theme::contrastRatio(background, white) ? black : white;
}

bool validPreset(std::string_view preset, bool lightTheme) {
    static constexpr std::array<std::string_view, 6> dark{"dark", "amoled", "graphite", "nocturne-volt", "nord", "sepia"};
    static constexpr std::array<std::string_view, 3> light{"light", "pastel", "snow"};
    const auto options = lightTheme ? std::span<const std::string_view>(light) : std::span<const std::string_view>(dark);
    return std::find(options.begin(), options.end(), preset) != options.end();
}

std::string_view presetDocument(std::string_view preset, bool lightTheme) {
    if (!validPreset(preset, lightTheme) || preset == (lightTheme ? "light" : "dark")) return {};
    std::wstring resource = L"themes/";
    for (char ch : preset) resource.push_back(static_cast<wchar_t>(ch));
    resource += L".json";
    return ot::core::resources::load(resource);
}

Color blendColors(Color a, Color b, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k};
}

void seedThemeDefaults(Theme& theme, bool lightTheme) {
    theme = Theme{};
    theme.light = lightTheme;
    theme.name = lightTheme ? "light" : "dark";
    if (!lightTheme) return;

    theme.bgBase = {0.952941f, 0.956863f, 0.964706f, 1.0f};     // #F3F4F6
    theme.bgRaised = {1.0f, 1.0f, 1.0f, 1.0f};                  // #FFFFFF
    theme.bgOverlay = {1.0f, 1.0f, 1.0f, 1.0f};                 // #FFFFFF
    theme.bgSunken = {0.905882f, 0.913725f, 0.933333f, 1.0f};   // #E7E9EE
    theme.bgElevated = {1.0f, 1.0f, 1.0f, 1.0f};                // #FFFFFF

    theme.fgPrimary = {0.070588f, 0.074510f, 0.086275f, 1.0f};  // #121316
    theme.fgSecondary = {0.337255f, 0.352941f, 0.400000f, 1.0f};// #565A66
    theme.fgTertiary = {0.490196f, 0.509804f, 0.564706f, 1.0f}; // #7D8290
    theme.fgDisabled = {0.682353f, 0.701961f, 0.745098f, 1.0f}; // #AEB3BE
    theme.fgInverse = {0.949020f, 0.952941f, 0.964706f, 1.0f};  // #F2F3F6

    theme.skeletonBase = {0.070588f, 0.074510f, 0.086275f, 0.06f};
    theme.skeletonShine = {0.070588f, 0.074510f, 0.086275f, 0.12f};

    theme.hairlineSubtle = {0.070588f, 0.074510f, 0.086275f, 0.06f};
    theme.hairlineDefault = {0.070588f, 0.074510f, 0.086275f, 0.10f};
    theme.hairlineStrong = {0.070588f, 0.074510f, 0.086275f, 0.16f};
    theme.hairlineControl = {0.070588f, 0.074510f, 0.086275f, 0.22f};

    theme.overlayHover = {0.070588f, 0.074510f, 0.086275f, 0.05f};
    theme.overlayPressed = {0.070588f, 0.074510f, 0.086275f, 0.09f};
    theme.overlaySelected = {0.070588f, 0.074510f, 0.086275f, 0.06f};
    theme.scrim = {0.952941f, 0.956863f, 0.964706f, 0.55f};
    theme.scrimHeavy = {0.952941f, 0.956863f, 0.964706f, 0.85f};

    theme.accent = {0.172549f, 0.184314f, 0.211765f, 1.0f};     // #2C2F36 Graphite (from app icon)
    theme.accentHover = {0.101961f, 0.109804f, 0.129412f, 1.0f};// #1A1C21
    theme.accentPressed = {0.258824f, 0.274510f, 0.313725f, 1.0f}; // #424650
    theme.accentMuted = {0.356863f, 0.376471f, 0.423529f, 1.0f};   // #5B606C
    theme.accentSubtle = {0.117647f, 0.125490f, 0.149020f, 0.12f};
    theme.headerWash = {0.172549f, 0.184314f, 0.211765f, 0.08f};
    theme.onAccent = {0.956863f, 0.960784f, 0.968627f, 1.0f};   // #F4F5F7

    theme.surfaceTopHighlight = {0.0f, 0.0f, 0.0f, 0.0f};
    theme.surfaceShadow = {0.070588f, 0.074510f, 0.086275f, 0.08f};
    theme.focusRing = {0.172549f, 0.184314f, 0.211765f, 0.90f};

    theme.statusError = {0.784f, 0.196f, 0.122f, 1.0f};
    theme.statusWarning = {0.710f, 0.451f, 0.039f, 1.0f};
    theme.statusSuccess = {0.118f, 0.541f, 0.333f, 1.0f};
    theme.statusInfo = {0.039f, 0.478f, 0.651f, 1.0f};
}

void ensureReadableTextOn(Color surface, Color targetTargetFg, Color& color, double minContrast) {
    if (Theme::contrastRatio(surface, color) >= minContrast) return;
    for (int step = 1; step <= 20; ++step) {
        const Color candidate = blendColors(color, targetTargetFg, static_cast<float>(step) * 0.05f);
        if (Theme::contrastRatio(surface, candidate) >= minContrast) {
            color = candidate;
            return;
        }
    }
}

Theme themeFromText(std::string_view text, bool lightTheme, std::string_view fixedAccent, std::string_view name) {
    Theme theme;
    seedThemeDefaults(theme, lightTheme);
    if (!name.empty()) theme.name = std::string(name);

    bool hasAccent = false;
    bool hasAccentHover = false;
    bool hasAccentPressed = false;
    bool hasAccentMuted = false;
    bool hasAccentSubtle = false;
    bool hasHeaderWash = false;
    bool hasOnAccent = false;
    if (!text.empty()) {
        const json document = json::parse(text.begin(), text.end(), nullptr, false);
        if (!document.is_discarded() && document.is_object()) {
            if (name.empty()) {
                const auto documentName = document.find("name");
                const auto themeName = document.find("theme");
                if (documentName != document.end() && documentName->is_string()) theme.name = documentName->get<std::string>();
                else if (themeName != document.end() && themeName->is_string()) theme.name = themeName->get<std::string>();
            }
            readColor(document, "bg", "base", theme.bgBase);
            readColor(document, "bg", "raised", theme.bgRaised);
            readColor(document, "bg", "overlay", theme.bgOverlay);
            readColor(document, "bg", "sunken", theme.bgSunken);
            readColor(document, "bg", "elevated", theme.bgElevated);
            readColor(document, "fg", "primary", theme.fgPrimary);
            readColor(document, "fg", "secondary", theme.fgSecondary);
            readColor(document, "fg", "tertiary", theme.fgTertiary);
            readColor(document, "fg", "disabled", theme.fgDisabled);
            readColor(document, "fg", "inverse", theme.fgInverse);
            readColor(document, "skeleton", "base", theme.skeletonBase);
            readColor(document, "skeleton", "shine", theme.skeletonShine);
            readColor(document, "hairline", "subtle", theme.hairlineSubtle);
            readColor(document, "hairline", "default", theme.hairlineDefault);
            readColor(document, "hairline", "strong", theme.hairlineStrong);
            readColor(document, "hairline", "control", theme.hairlineControl);
            readColor(document, "overlay", "hover", theme.overlayHover);
            readColor(document, "overlay", "pressed", theme.overlayPressed);
            readColor(document, "overlay", "selected", theme.overlaySelected);
            readColor(document, "overlay", "scrim", theme.scrim);
            readColor(document, "overlay", "scrimHeavy", theme.scrimHeavy);
            hasAccent = readColor(document, "accent", "base", theme.accent);
            hasAccentHover = readColor(document, "accent", "hover", theme.accentHover);
            hasAccentPressed = readColor(document, "accent", "pressed", theme.accentPressed);
            hasAccentMuted = readColor(document, "accent", "muted", theme.accentMuted);
            hasAccentSubtle = readColor(document, "accent", "tint12", theme.accentSubtle);
            hasHeaderWash = readColor(document, "accent", "headerWash", theme.headerWash);
            hasOnAccent = readColor(document, "accent", "onAccent", theme.onAccent);
            readColor(document, "status", "error", theme.statusError);
            readColor(document, "status", "warning", theme.statusWarning);
            readColor(document, "status", "success", theme.statusSuccess);
            readColor(document, "status", "info", theme.statusInfo);
        }
    }

    bool derived = !hasAccent;
    if (!fixedAccent.empty()) {
        const Color chosen = Color::parse(fixedAccent);
        if (chosen.r > 0.0f || chosen.g > 0.0f || chosen.b > 0.0f) {
            theme.accent = chosen;
            derived = true;
        }
    }

    // Match ShadeTube's Theme::adaptAccent: darken light-theme accents (or lighten dark-theme ones) so UI
    // strokes and accent labels always clear >= 3:1 against bg.base.
    const Color adapted = Theme::adaptAccent(theme.accent, theme.bgBase, lightTheme);
    if (std::abs(adapted.r - theme.accent.r) > 0.002f || std::abs(adapted.g - theme.accent.g) > 0.002f ||
        std::abs(adapted.b - theme.accent.b) > 0.002f) {
        theme.accent = adapted;
        derived = true;
    }

    if (derived || !hasAccentHover) {
        if (lightTheme) {
            theme.accentHover = {std::max(0.0f, theme.accent.r * 0.85f), std::max(0.0f, theme.accent.g * 0.85f),
                                 std::max(0.0f, theme.accent.b * 0.85f), 1.0f};
        } else {
            theme.accentHover = {std::min(1.0f, theme.accent.r * 1.08f + 0.02f),
                                 std::min(1.0f, theme.accent.g * 1.08f + 0.02f),
                                 std::min(1.0f, theme.accent.b * 1.08f + 0.02f), 1.0f};
        }
    }
    if (derived || !hasAccentPressed)
        theme.accentPressed = blendColors(theme.accent, theme.bgBase, 0.22f);
    if (derived || !hasAccentMuted)
        theme.accentMuted = blendColors(theme.accent, theme.fgSecondary, 0.45f);
    if (derived || !hasAccentSubtle)
        theme.accentSubtle = theme.accent.withAlpha(0.12f);
    if (derived || !hasHeaderWash)
        theme.headerWash = theme.accent.withAlpha(lightTheme ? 0.07f : 0.09f);
    if (derived || !hasOnAccent || Theme::contrastRatio(theme.accent, theme.onAccent) < 4.5)
        theme.onAccent = bestContrastText(theme.accent);

    theme.focusRing = theme.accent.withAlpha(0.90f);
    ensureReadableTextOn(theme.bgRaised, theme.fgPrimary, theme.fgTertiary, 4.5);
    ensureReadableTextOn(theme.bgBase, theme.fgPrimary, theme.fgTertiary, 4.5);
    ensureReadableTextOn(theme.bgRaised, theme.fgPrimary, theme.fgSecondary, 6.0);
    return theme;
}

} // namespace

Color Color::parse(std::string_view text) {
    Color color;
    if (text.empty()) return color;

    if (text.size() > 5 && text.substr(0, 4) == "rgba") {
        const auto open = text.find('(');
        const auto close = text.find(')');
        if (open == std::string_view::npos || close == std::string_view::npos || close <= open) return color;
        std::string body(text.substr(open + 1, close - open - 1));
        std::replace(body.begin(), body.end(), ',', ' ');
        float values[4]{0, 0, 0, 1};
        int index = 0;
        std::size_t at = 0;
        while (at < body.size() && index < 4) {
            while (at < body.size() && std::isspace(static_cast<unsigned char>(body[at]))) ++at;
            if (at >= body.size()) break;
            char* end = nullptr;
            const float value = std::strtof(body.c_str() + at, &end);
            if (end == body.c_str() + at) break;
            values[index++] = value;
            at = static_cast<std::size_t>(end - body.c_str());
        }
        color.r = std::clamp(values[0] / 255.0f, 0.0f, 1.0f);
        color.g = std::clamp(values[1] / 255.0f, 0.0f, 1.0f);
        color.b = std::clamp(values[2] / 255.0f, 0.0f, 1.0f);
        color.a = std::clamp(values[3], 0.0f, 1.0f);
        return color;
    }

    if (text.front() != '#') return color;
    std::string hex(text.substr(1));
    if (hex.size() == 3) hex = {hex[0], hex[0], hex[1], hex[1], hex[2], hex[2]};
    if (hex.size() == 8) {   // #AARRGGBB, as some tokens write alpha first
        const int a = hexDigit(hex[0]) * 16 + hexDigit(hex[1]);
        color.a = static_cast<float>(a) / 255.0f;
        hex.erase(0, 2);
    }
    if (hex.size() != 6) return color;
    const int r = hexDigit(hex[0]) * 16 + hexDigit(hex[1]);
    const int g = hexDigit(hex[2]) * 16 + hexDigit(hex[3]);
    const int b = hexDigit(hex[4]) * 16 + hexDigit(hex[5]);
    if (r < 0 || g < 0 || b < 0) return color;
    color.r = static_cast<float>(r) / 255.0f;
    color.g = static_cast<float>(g) / 255.0f;
    color.b = static_cast<float>(b) / 255.0f;
    return color;
}

Theme Theme::load(const fs::path& assetsDir, bool lightTheme, std::string_view fixedAccent) {
    const fs::path file = assetsDir / "tokens" / (lightTheme ? "tokens.light.json" : "tokens.dark.json");
    if (const auto text = ot::core::readFileUtf8(file)) return themeFromText(*text, lightTheme, fixedAccent, {});
    return themeFromText({}, lightTheme, fixedAccent, {});
}

Theme Theme::loadEmbedded(bool lightTheme, std::string_view fixedAccent) {
    const std::string_view text = ot::core::resources::load(lightTheme ? L"tokens/tokens.light.json" : L"tokens/tokens.dark.json");
    return themeFromText(text, lightTheme, fixedAccent, {});
}

Theme Theme::loadPreset(const fs::path& assetsDir, std::string_view preset, bool lightTheme,
                        std::string_view fixedAccent) {
    if (!validPreset(preset, lightTheme) || preset == (lightTheme ? "light" : "dark"))
        return load(assetsDir, lightTheme, fixedAccent);
    const fs::path file = assetsDir / "themes" / (std::string(preset) + ".json");
    if (const auto text = ot::core::readFileUtf8(file)) return themeFromText(*text, lightTheme, fixedAccent, {});
    return load(assetsDir, lightTheme, fixedAccent);
}

Theme Theme::loadEmbeddedPreset(std::string_view preset, bool lightTheme, std::string_view fixedAccent) {
    if (!validPreset(preset, lightTheme) || preset == (lightTheme ? "light" : "dark"))
        return loadEmbedded(lightTheme, fixedAccent);
    const auto text = presetDocument(preset, lightTheme);
    if (!text.empty()) return themeFromText(text, lightTheme, fixedAccent, {});
    return loadEmbedded(lightTheme, fixedAccent);
}

Theme Theme::loadDocument(std::string_view document, bool lightTheme, std::string_view fixedAccent, std::string_view name) {
    return themeFromText(document, lightTheme, fixedAccent, name);
}

double Theme::contrastRatio(Color first, Color second) {
    const double a = luminance(first);
    const double b = luminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

Color Theme::readable(Color background) { return bestContrastText(background); }

Color Theme::adaptAccent(Color base, Color background, bool lightTheme) {
    const Color opaqueBase{base.r, base.g, base.b, 1.0f};
    const Color opaqueBg{background.r, background.g, background.b, 1.0f};
    if (contrastRatio(opaqueBase, opaqueBg) >= 3.0) return base;
    const Hsl h = toHsl(opaqueBase);
    const float step = lightTheme ? -0.01f : 0.01f;
    for (float l = h.l + step; l > 0.0f && l < 1.0f; l += step) {
        const Color candidate = fromHsl({h.h, h.s, l}, base.a);
        if (contrastRatio({candidate.r, candidate.g, candidate.b, 1.0f}, opaqueBg) >= 3.0) return candidate;
    }
    return fromHsl({h.h, h.s, lightTheme ? 0.0f : 1.0f}, base.a);
}

float Color::luminance() const { return static_cast<float>(ot::gfx::luminance(*this)); }

Hsl toHsl(const Color& c) {
    const float mx = (std::max)({c.r, c.g, c.b});
    const float mn = (std::min)({c.r, c.g, c.b});
    Hsl o;
    o.l = (mx + mn) * 0.5f;
    const float d = mx - mn;
    if (d < 1e-6f) return o;
    o.s = o.l > 0.5f ? d / (2.0f - mx - mn) : d / (mx + mn);
    if (mx == c.r) o.h = (c.g - c.b) / d + (c.g < c.b ? 6.0f : 0.0f);
    else if (mx == c.g) o.h = (c.b - c.r) / d + 2.0f;
    else o.h = (c.r - c.g) / d + 4.0f;
    o.h *= 60.0f;
    return o;
}

static float hue2rgb(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

Color fromHsl(const Hsl& in, float alpha) {
    const float s = std::clamp(in.s, 0.0f, 1.0f);
    const float l = std::clamp(in.l, 0.0f, 1.0f);
    if (s < 1e-6f) return {l, l, l, alpha};
    const float q = l < 0.5f ? l * (1.0f + s) : l + s - l * s;
    const float p = 2.0f * l - q;
    const float h = std::fmod(in.h + 360.0f, 360.0f) / 360.0f;
    return {hue2rgb(p, q, h + 1.0f / 3.0f), hue2rgb(p, q, h), hue2rgb(p, q, h - 1.0f / 3.0f), alpha};
}

} // namespace ot::gfx
