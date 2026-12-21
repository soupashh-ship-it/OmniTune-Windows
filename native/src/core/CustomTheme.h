#pragma once
// Custom Theme Editor (D9-14):
// 5 editable hex colors (bgBase, bgRaised, fgPrimary, fgSecondary, accent),
// WCAG 2.1 contrast ratio calculation (>= 4.5:1 AA check), validated JSON import/export,
// and lazy-loaded atomic custom-themes.json store.

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct CustomThemeSpec {
    std::string id;
    std::string name = "Custom Theme";
    bool isLight = false;
    uint32_t bgBase = 0x0D0D10;      // Obsidian Base (from app icon)
    uint32_t bgRaised = 0x14151A;    // Raised Obsidian
    uint32_t fgPrimary = 0xF2F3F6;   // Cool Silver White
    uint32_t fgSecondary = 0xA7ABB6; // Muted Chrome
    uint32_t accent = 0xE8E8EB;      // Chrome (from app icon)
};

struct ThemeContrastReport {
    double primaryOnBase = 0.0;
    double primaryOnRaised = 0.0;
    double secondaryOnBase = 0.0;
    double accentOnBase = 0.0;
    bool passesAaPrimary = false;   // >= 4.5:1
    bool passesAaSecondary = false; // >= 4.5:1
    bool passesAaLargeAccent = false; // >= 3.0:1
};

// Parses "#RRGGBB" or "RRGGBB" into 0xRRGGBB; returns nullopt on invalid hex.
std::optional<uint32_t> parseHexRgb(std::string_view hex);
std::string formatHexRgb(uint32_t rgb);

// WCAG 2.1 relative luminance and contrast ratio (1.0 .. 21.0).
double wcagRelativeLuminance(uint32_t rgb);
double wcagContrastRatio(uint32_t rgbA, uint32_t rgbB);
ThemeContrastReport evaluateThemeContrast(const CustomThemeSpec& theme);

// Validated JSON export/import (strict hex & size bounds).
std::string serializeCustomThemeJson(const CustomThemeSpec& theme);
std::optional<CustomThemeSpec> parseCustomThemeJson(std::string_view jsonText, std::string* error = nullptr);

// Lazy-loaded atomic store for user custom themes.
class CustomThemeStore {
public:
    explicit CustomThemeStore(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    std::vector<CustomThemeSpec> themes();
    void upsert(const CustomThemeSpec& theme);
    bool remove(std::string_view id);
    bool save();

private:
    void ensureLoadedLocked();

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    std::vector<CustomThemeSpec> _themes;
};

} // namespace ot::core
