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
}

} // namespace

int main() {
    testAllEmbeddedThemeTokens();
    return ottest::report("theme_tokens_test");
}
