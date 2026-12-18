// Theme tokens have distinguishable skeleton layers and accessible text on the accent color.
#include "core/Resources.h"
#include "gfx/Theme.h"
#include "TestHarness.h"

#include <array>
#include <cmath>
#include <string_view>

namespace {

bool same(ot::gfx::Color a, ot::gfx::Color b) {
    constexpr float epsilon = 0.001f;
    return std::abs(a.r - b.r) < epsilon && std::abs(a.g - b.g) < epsilon &&
           std::abs(a.b - b.b) < epsilon && std::abs(a.a - b.a) < epsilon;
}

void checkTheme(std::wstring_view resourcePath, bool light, std::string_view name) {
    const auto document = ot::core::resources::load(resourcePath);
    EXPECT(!document.empty());
    const auto theme = ot::gfx::Theme::loadDocument(document, light, {}, name);
    EXPECT(!same(theme.bgBase, theme.skeletonBase));
    EXPECT(!same(theme.bgBase, theme.skeletonShine));
    EXPECT(!same(theme.skeletonBase, theme.skeletonShine));
    EXPECT(ot::gfx::Theme::contrastRatio(theme.accent, theme.onAccent) >= 4.5);
}

void testAllEmbeddedThemeTokens() {
    const auto embeddedDark = ot::gfx::Theme::loadEmbedded(false);
    const auto embeddedLight = ot::gfx::Theme::loadEmbedded(true);
    EXPECT(embeddedDark.name == "dark");
    EXPECT(embeddedLight.name == "light");
    EXPECT(same(embeddedDark.bgBase, ot::gfx::Color::rgb(0x0B0C0E)));
    EXPECT(same(embeddedDark.bgRaised, ot::gfx::Color::rgb(0x121316)));
    EXPECT(same(embeddedDark.bgOverlay, ot::gfx::Color::rgb(0x191B1F)));
    EXPECT(same(embeddedDark.bgSunken, ot::gfx::Color::rgb(0x070709)));
    EXPECT(same(embeddedDark.bgElevated, ot::gfx::Color::rgb(0x22242A)));
    EXPECT(same(embeddedDark.accent, ot::gfx::Color::rgb(0xD1AE70)));
    EXPECT(std::abs(embeddedDark.accentSubtle.a - 0.12f) < 0.001f);
    EXPECT(std::abs(embeddedDark.focusRing.a - 0.90f) < 0.001f);
    EXPECT(ot::gfx::Theme::contrastRatio(embeddedDark.accent, embeddedDark.onAccent) >= 4.5);
    EXPECT(ot::gfx::Theme::contrastRatio(embeddedLight.accent, embeddedLight.onAccent) >= 4.5);

    checkTheme(L"tokens/tokens.dark.json", false, "dark");
    checkTheme(L"tokens/tokens.light.json", true, "light");
    checkTheme(L"themes/amoled.json", false, "amoled");
    checkTheme(L"themes/graphite.json", false, "graphite");
    checkTheme(L"themes/nord.json", false, "nord");
    checkTheme(L"themes/nocturne-volt.json", false, "nocturne-volt");
    checkTheme(L"themes/pastel.json", true, "pastel");
    checkTheme(L"themes/sepia.json", true, "sepia");
    checkTheme(L"themes/snow.json", true, "snow");

    const auto nord = ot::gfx::Theme::loadEmbeddedPreset("nord", false);
    const auto pastel = ot::gfx::Theme::loadEmbeddedPreset("pastel", true);
    EXPECT(nord.name == "Kuzey");
    EXPECT(pastel.name == "Pastel");
    EXPECT(!same(nord.bgBase, embeddedDark.bgBase));
    EXPECT(!same(pastel.bgBase, embeddedLight.bgBase));
    for (const std::string_view preset : {"amoled", "graphite", "nocturne-volt", "nord", "sepia"})
        EXPECT(!same(ot::gfx::Theme::loadEmbeddedPreset(preset, false).bgBase, embeddedDark.bgBase));
    for (const std::string_view preset : {"pastel", "snow"})
        EXPECT(!same(ot::gfx::Theme::loadEmbeddedPreset(preset, true).bgBase, embeddedLight.bgBase));
    EXPECT(ot::gfx::Theme::loadEmbeddedPreset("snow", false).name == "dark");
    EXPECT(ot::gfx::Theme::loadEmbeddedPreset("../tokens/tokens.dark.json", false).name == "dark");

    for (const auto background : {ot::gfx::Color{0, 0, 0, 1}, ot::gfx::Color{0.5f, 0.3f, 0.1f, 1},
                                  ot::gfx::Color{1, 1, 1, 1}}) {
        const auto readable = ot::gfx::Theme::readable(background);
        EXPECT(ot::gfx::Theme::contrastRatio(background, readable) >= 4.5);
    }
}

} // namespace

int main() {
    testAllEmbeddedThemeTokens();
    return ottest::report("theme_tokens_test");
}
