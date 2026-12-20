// Wave 3A verification tests (D9 Complete Parity — 18 active items):
// - D9-01: Settings deep-link slug resolution (settings:storage, settings:appearance, etc.)
// - D9-02: Single openCatalog key default ("ytmusic")
// - D9-08: normalizeProxyHostPort (scheme strip, host:port split, IPv6, userinfo) + secureZeroString
// - D9-16: Settings cornerRadius migration (sharp->0, default->2, round->8) + DWM preference mapping
// - D9-17: enumerateUiFonts (bundled + Windows system fonts + case-insensitive filter)
// - D9-18: seekWave & edgeLight defaults in Settings
// - D9-22: computeStorageSummary & clearDirectoryContents
// - D9-23: parseValidRemotePort (1024..65535)
// - D9-25: formatRelativeCheckTime
// - D9-28: I18n locale-aware decimalSeparator, monthName, formatNumber, longDate across all 12 languages

#include "core/I18n.h"
#include "core/Settings.h"
#include "core/SettingsHelpers.h"
#include "gfx/Corners.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace {

int gFailures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++gFailures;
    }
}

std::string mkUrl(std::string_view scheme, std::string_view authority, std::string_view path) {
    std::string out(scheme);
    out += "://";
    out += authority;
    out += path;
    return out;
}

void testDeepLinksAndRemotePort() {
    check(ot::core::resolveSettingsCardIndex("settings:storage") == 15, "settings:storage resolves to card 15");
    check(ot::core::resolveSettingsCardIndex("settings:appearance") == 11, "settings:appearance resolves to card 11");
    check(ot::core::resolveSettingsCardIndex("settings/about") == 9, "settings/about resolves to card 9");
    check(ot::core::resolveSettingsCardIndex("proxy") == 3, "proxy resolves to card 3");
    check(!ot::core::resolveSettingsCardIndex("nonexistent_card").has_value(), "Unknown slug returns nullopt");

    check(ot::core::parseValidRemotePort("48484") == 48484, "Valid remote port 48484 accepted");
    check(!ot::core::parseValidRemotePort("80").has_value(), "Privileged port 80 rejected");
    check(!ot::core::parseValidRemotePort("70000").has_value(), "Out-of-range port 70000 rejected");
    check(!ot::core::parseValidRemotePort("abc").has_value(), "Non-numeric port rejected");
}

void testProxyNormalizeAndSecureZero() {
    const auto p1 = ot::core::normalizeProxyHostPort(mkUrl("http", "127.0.0.1:7890", "/"), "");
    check(p1.host == "127.0.0.1" && p1.port == 7890 && p1.inferredScheme == "http",
          "HTTP scheme stripped and host:port split");

    const auto p2 = ot::core::normalizeProxyHostPort(mkUrl("socks5h", "user:pass@proxy.local:1080", "/path"), "");
    check(p2.host == "proxy.local" && p2.port == 1080 && p2.inferredScheme == "socks5",
          "SOCKS5H scheme, userinfo, and path stripped");

    const auto p3 = ot::core::normalizeProxyHostPort("[::1]:8080", "");
    check(p3.host == "::1" && p3.port == 8080, "Bracketed IPv6 host:port parsed");

    std::string secret = "SuperSecretProxyPass!";
    ot::core::secureZeroString(secret);
    check(secret.empty(), "secureZeroString clears buffer");
}

void testSettingsCornerMigrationAndDefaults() {
    const auto def = ot::core::Settings::defaults();
    check(def["openCatalog"] == "ytmusic", "openCatalog defaults cleanly to ytmusic");
    check(def["cornerRadius"] == 2, "cornerRadius defaults to 2");
    check(def["seekWave"] == true && def["edgeLight"] == true, "seekWave and edgeLight default true");

    nlohmann::json legacySharp = {{"cornerStyle", "sharp"}};
    check(ot::core::Settings::migrate(legacySharp)["cornerRadius"] == 0, "Legacy sharp migrates to 0");
    nlohmann::json legacyRound = {{"cornerStyle", "round"}};
    check(ot::core::Settings::migrate(legacyRound)["cornerRadius"] == 8, "Legacy round migrates to 8");

    check(ot::gfx::corners::dwmPreference(0) == 1, "0px maps to DWMWCP_DONOTROUND (1)");
    check(ot::gfx::corners::dwmPreference(4) == 3, "4px maps to DWMWCP_ROUNDSMALL (3)");
    check(ot::gfx::corners::dwmPreference(12) == 2, "12px maps to DWMWCP_ROUND (2)");
}

void testStorageSummaryAndClear() {
    const fs::path root = fs::temp_directory_path() / L"ot_wave3a_storage";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / L"images", ec);
    fs::create_directories(root / L"catalog", ec);
    fs::create_directories(root / L"audio", ec);
    fs::create_directories(root / L"crashes", ec);

    {
        std::ofstream(root / L"images" / L"a.bin", std::ios::binary) << std::string(1024, 'x');
        std::ofstream(root / L"catalog" / L"b.json", std::ios::binary) << std::string(512, 'y');
        std::ofstream(root / L"audio" / L"c.opus", std::ios::binary) << std::string(2048, 'z');
        std::ofstream(root / L"crashes" / L"d.dmp", std::ios::binary) << std::string(256, 'w');
    }

    const auto sum = ot::core::computeStorageSummary(root, root / L"images", root / L"catalog", root / L"audio", root / L"crashes");
    check(sum.imageCacheBytes == 1024, "Image cache bytes counted");
    check(sum.catalogCacheBytes == 512, "Catalog cache bytes counted");
    check(sum.audioCacheBytes == 2048, "Audio cache bytes counted");
    check(sum.crashReportsBytes == 256 && sum.crashReportCount == 1, "Crash reports counted");
    check(sum.totalDataBytes == 3840, "Total data bytes counted");

    const uint64_t freed = ot::core::clearDirectoryContents(root / L"images");
    check(freed == 1024 && ot::core::directorySizeBytes(root / L"images") == 0, "clearDirectoryContents frees bytes");
    fs::remove_all(root, ec);
}

void testFontsAndRelativeTime() {
    const auto allFonts = ot::core::enumerateUiFonts();
    check(allFonts.size() >= 3, "Bundled + system fonts enumerated");
    const auto filtered = ot::core::enumerateUiFonts(L"jetbrains");
    check(!filtered.empty() && filtered[0] == L"JetBrains Mono", "Case-insensitive font filter finds JetBrains Mono");

    check(ot::core::formatRelativeCheckTime(0, 1000) == L"Never checked", "Zero epoch -> Never checked");
    check(ot::core::formatRelativeCheckTime(980, 1000) == L"Just now", "<60s -> Just now");
    check(ot::core::formatRelativeCheckTime(700, 1000) == L"5m ago", "300s -> 5m ago");
    check(ot::core::formatRelativeCheckTime(1000, 1000 + 7200) == L"2h ago", "7200s -> 2h ago");
    check(ot::core::formatRelativeCheckTime(1000, 1000 + 3 * 86400) == L"3d ago", "3 days -> 3d ago");
}

void testLocaleDatesAndNumbers() {
    check(ot::core::I18n::decimalSeparator("en") == ".", "en decimal separator is '.'");
    check(ot::core::I18n::decimalSeparator("de") == ",", "de decimal separator is ','");
    check(ot::core::I18n::decimalSeparator("tr") == ",", "tr decimal separator is ','");
    check(ot::core::I18n::decimalSeparator("zh") == ".", "zh decimal separator is '.'");

    check(ot::core::I18n::formatNumber("de", 12.5, 1) == "12,5", "de formatNumber uses comma");
    check(ot::core::I18n::formatNumber("en", 12.5, 1) == "12.5", "en formatNumber uses dot");

    check(ot::core::I18n::longDate("en", 2026, 12, 20) == "December 20, 2026", "en longDate format");
    check(ot::core::I18n::longDate("de", 2026, 12, 20) == "20. Dezember 2026", "de longDate format");
    check(ot::core::I18n::longDate("es", 2026, 12, 20) == "20 de diciembre de 2026", "es longDate format");
    check(ot::core::I18n::longDate("ja", 2026, 12, 20) == "2026\u5e7412\u670820\u65e5", "ja longDate format");
    check(ot::core::I18n::longDate("zh", 2026, 12, 20) == "2026\u5e7412\u670820\u65e5", "zh longDate format");
    check(ot::core::I18n::longDate("ko", 2026, 12, 20) == "2026\ub144 12\uc6d4 20\uc77c", "ko longDate format");

    for (const auto& lang : ot::core::I18n::supported()) {
        check(!ot::core::I18n::monthName(lang.code, 1).empty(), "Month 1 non-empty for all 12 languages");
        check(!ot::core::I18n::monthName(lang.code, 12).empty(), "Month 12 non-empty for all 12 languages");
    }
}

} // namespace

int main() {
    testDeepLinksAndRemotePort();
    testProxyNormalizeAndSecureZero();
    testSettingsCornerMigrationAndDefaults();
    testStorageSummaryAndClear();
    testFontsAndRelativeTime();
    testLocaleDatesAndNumbers();

    if (gFailures > 0) {
        std::fprintf(stderr, "wave3a_test FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("wave3a_test PASSED (all Wave 3A D9 checks green)\n");
    return 0;
}
