#include "core/CustomTheme.h"
#include "core/JsonSafe.h"

#include <nlohmann/json.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace ot::core {

namespace {

using Json = nlohmann::json;

double linearizeChannel(uint8_t c8) {
    const double s = static_cast<double>(c8) / 255.0;
    return s <= 0.03928 ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
}

bool atomicWriteUtf8(const std::filesystem::path& path, const std::string& content) {
    if (path.empty()) return false;
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out.good()) return false;
    }
    return ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace

std::optional<uint32_t> parseHexRgb(std::string_view hex) {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 6) return std::nullopt;
    uint32_t val = 0;
    for (char ch : hex) {
        val <<= 4;
        if (ch >= '0' && ch <= '9') val |= static_cast<uint32_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') val |= static_cast<uint32_t>(10 + (ch - 'a'));
        else if (ch >= 'A' && ch <= 'F') val |= static_cast<uint32_t>(10 + (ch - 'A'));
        else return std::nullopt;
    }
    return val;
}

std::string formatHexRgb(uint32_t rgb) {
    char buf[16] = {};
    std::snprintf(buf, sizeof(buf), "#%06X", rgb & 0xFFFFFFu);
    return std::string(buf);
}

double wcagRelativeLuminance(uint32_t rgb) {
    const double r = linearizeChannel(static_cast<uint8_t>((rgb >> 16) & 0xFF));
    const double g = linearizeChannel(static_cast<uint8_t>((rgb >> 8) & 0xFF));
    const double b = linearizeChannel(static_cast<uint8_t>(rgb & 0xFF));
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

double wcagContrastRatio(uint32_t rgbA, uint32_t rgbB) {
    const double l1 = wcagRelativeLuminance(rgbA);
    const double l2 = wcagRelativeLuminance(rgbB);
    const double hi = (std::max)(l1, l2);
    const double lo = (std::min)(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

ThemeContrastReport evaluateThemeContrast(const CustomThemeSpec& theme) {
    ThemeContrastReport r;
    r.primaryOnBase = wcagContrastRatio(theme.fgPrimary, theme.bgBase);
    r.primaryOnRaised = wcagContrastRatio(theme.fgPrimary, theme.bgRaised);
    r.secondaryOnBase = wcagContrastRatio(theme.fgSecondary, theme.bgBase);
    r.accentOnBase = wcagContrastRatio(theme.accent, theme.bgBase);
    r.passesAaPrimary = (r.primaryOnBase >= 4.5 && r.primaryOnRaised >= 4.5);
    r.passesAaSecondary = (r.secondaryOnBase >= 4.5);
    r.passesAaLargeAccent = (r.accentOnBase >= 3.0);
    return r;
}

std::string serializeCustomThemeJson(const CustomThemeSpec& theme) {
    Json root = {
        {"schema", "omnitune.theme.v1"},
        {"id", theme.id},
        {"name", theme.name},
        {"isLight", theme.isLight},
        {"colors", {
            {"bgBase", formatHexRgb(theme.bgBase)},
            {"bgRaised", formatHexRgb(theme.bgRaised)},
            {"fgPrimary", formatHexRgb(theme.fgPrimary)},
            {"fgSecondary", formatHexRgb(theme.fgSecondary)},
            {"accent", formatHexRgb(theme.accent)},
        }},
    };
    return root.dump(2);
}

std::optional<CustomThemeSpec> parseCustomThemeJson(std::string_view jsonText, std::string* error) {
    if (jsonText.size() > 64 * 1024) {
        if (error) *error = "Theme JSON exceeds 64 KB limit";
        return std::nullopt;
    }
    const Json root = Json::parse(jsonText, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        if (error) *error = "Invalid theme JSON";
        return std::nullopt;
    }
    const Json& colors = root.contains("colors") && root["colors"].is_object() ? root["colors"] : root;
    auto readColor = [&](const char* key, uint32_t& dst) -> bool {
        if (!colors.contains(key) || !colors[key].is_string()) return false;
        const auto parsed = parseHexRgb(colors[key].get<std::string>());
        if (!parsed) return false;
        dst = *parsed;
        return true;
    };

    CustomThemeSpec out;
    out.id = jsonStr(root, "id", "custom");
    out.name = jsonStr(root, "name", "Imported Theme");
    if (out.name.size() > 64) out.name.resize(64);
    out.isLight = jsonBool(root, "isLight", false);

    if (!readColor("bgBase", out.bgBase) ||
        !readColor("bgRaised", out.bgRaised) ||
        !readColor("fgPrimary", out.fgPrimary) ||
        !readColor("fgSecondary", out.fgSecondary) ||
        !readColor("accent", out.accent)) {
        if (error) *error = "Theme JSON must contain valid #RRGGBB hex for bgBase, bgRaised, fgPrimary, fgSecondary, accent";
        return std::nullopt;
    }
    return out;
}

CustomThemeStore::CustomThemeStore(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void CustomThemeStore::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _themes.clear();
}

void CustomThemeStore::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty() || !std::filesystem::exists(_path)) return;
    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 512 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (!root.is_array()) return;
    for (const auto& item : root) {
        if (auto parsed = parseCustomThemeJson(item.dump())) {
            _themes.push_back(std::move(*parsed));
        }
    }
}

std::vector<CustomThemeSpec> CustomThemeStore::themes() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _themes;
}

void CustomThemeStore::upsert(const CustomThemeSpec& theme) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    for (auto& existing : _themes) {
        if (existing.id == theme.id) {
            existing = theme;
            return;
        }
    }
    _themes.push_back(theme);
}

bool CustomThemeStore::remove(std::string_view id) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    const auto oldSize = _themes.size();
    _themes.erase(std::remove_if(_themes.begin(), _themes.end(),
                                 [&](const CustomThemeSpec& t) { return t.id == id; }),
                  _themes.end());
    return _themes.size() != oldSize;
}

bool CustomThemeStore::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    if (_path.empty()) return false;
    Json arr = Json::array();
    for (const auto& t : _themes) {
        arr.push_back(Json::parse(serializeCustomThemeJson(t)));
    }
    return atomicWriteUtf8(_path, arr.dump(2));
}

} // namespace ot::core
