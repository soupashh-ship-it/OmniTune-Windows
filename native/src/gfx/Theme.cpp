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

Theme themeFromText(std::string_view text, bool lightTheme, std::string_view fixedAccent, std::string_view name) {
    Theme theme;
    theme.light = lightTheme;
    theme.name = name.empty() ? (lightTheme ? "light" : "dark") : std::string(name);

    bool hasAccent = false;
    bool hasAccentHover = false;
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
            readColor(document, "skeleton", "base", theme.skeletonBase);
            readColor(document, "skeleton", "shine", theme.skeletonShine);
            readColor(document, "hairline", "subtle", theme.hairlineSubtle);
            readColor(document, "hairline", "default", theme.hairlineDefault);
            hasAccent = readColor(document, "accent", "base", theme.accent);
            hasAccentHover = readColor(document, "accent", "hover", theme.accentHover);
            hasOnAccent = readColor(document, "accent", "onAccent", theme.onAccent);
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

    if (derived || !hasAccentHover) {
        theme.accentHover = {std::min(1.0f, theme.accent.r * 1.08f + 0.02f), std::min(1.0f, theme.accent.g * 1.08f + 0.02f),
                             std::min(1.0f, theme.accent.b * 1.08f + 0.02f), 1.0f};
    }
    if (derived || !hasOnAccent || Theme::contrastRatio(theme.accent, theme.onAccent) < 4.5)
        theme.onAccent = bestContrastText(theme.accent);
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

} // namespace ot::gfx
