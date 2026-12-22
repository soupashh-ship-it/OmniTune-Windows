#include "core/I18n.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <string>

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string applyBrand(std::string v) {
    for (std::size_t pos = v.find("ShadeTube"); pos != std::string::npos; pos = v.find("ShadeTube", pos + 9)) {
        v.replace(pos, 9, "OmniTune");
    }
    return v;
}

std::string decodeCppEscape(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            const char nxt = raw[i + 1];
            if (nxt == 'n') { out.push_back('\n'); ++i; }
            else if (nxt == 'r') { out.push_back('\r'); ++i; }
            else if (nxt == 't') { out.push_back('\t'); ++i; }
            else if (nxt == '"' || nxt == '\'' || nxt == '\\') { out.push_back(nxt); ++i; }
            else if (nxt == 'u' && i + 5 < raw.size()) {
                const unsigned long cp = std::stoul(std::string(raw.substr(i + 2, 4)), nullptr, 16);
                if (cp < 0x80) out.push_back(static_cast<char>(cp));
                else if (cp < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                i += 5;
            } else {
                out.push_back(nxt);
                ++i;
            }
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

void testAll11CatalogsParseCleanly(const fs::path& i18nDir) {
    static constexpr std::array<const char*, 11> kFiles{
        "de.json", "en.json", "es.json", "fr.json", "id.json",
        "ja.json", "ko.json", "pt.json", "ru.json", "uk.json", "zh.json"};
    for (const char* name : kFiles) {
        const fs::path p = i18nDir / name;
        EXPECT(fs::exists(p));
        const auto text = ot::core::readFileUtf8(p);
        EXPECT(text.has_value());
        const json j = json::parse(*text, nullptr, false);
        EXPECT(!j.is_discarded());
        EXPECT(j.is_object());
        EXPECT(j.size() >= 2500);
    }
}

void testNonEnglishCatalogParity(const fs::path& i18nDir) {
    const auto enText = ot::core::readFileUtf8(i18nDir / "en.json");
    EXPECT(enText.has_value());
    const json en = json::parse(*enText, nullptr, false);
    EXPECT(!en.is_discarded() && en.is_object());

    static constexpr std::array<const char*, 10> kOther{
        "de.json", "es.json", "fr.json", "id.json", "ja.json",
        "ko.json", "pt.json", "ru.json", "uk.json", "zh.json"};
    for (const char* name : kOther) {
        const auto text = ot::core::readFileUtf8(i18nDir / name);
        EXPECT(text.has_value());
        const json j = json::parse(*text, nullptr, false);
        EXPECT(!j.is_discarded() && j.is_object());
        int extra = 0;
        int sameAsKey = 0;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!en.contains(it.key())) ++extra;
            if (it->is_string() && it->get<std::string>() == it.key()) ++sameAsKey;
        }
        if (extra > 0 || sameAsKey > 80) {
            std::printf("Catalog %s parity mismatch: extra=%d sameAsKey=%d\n", name, extra, sameAsKey);
        }
        EXPECT_EQ(extra, 0);
        EXPECT(sameAsKey <= 80);
    }
}

void testZeroMissingUiKeysInEnJson(const fs::path& repoRoot) {
    const fs::path enPath = repoRoot / "assets" / "i18n" / "en.json";
    const auto enText = ot::core::readFileUtf8(enPath);
    EXPECT(enText.has_value());
    const json en = json::parse(*enText, nullptr, false);
    EXPECT(!en.is_discarded() && en.is_object());

    std::set<std::string> exactSet;
    std::set<std::string> lowerSet;
    for (auto it = en.begin(); it != en.end(); ++it) {
        exactSet.insert(it.key());
        if (it->is_string()) {
            const std::string v = it->get<std::string>();
            const std::string b = applyBrand(v);
            exactSet.insert(v);
            exactSet.insert(b);
            lowerSet.insert(toLowerAscii(v));
            lowerSet.insert(toLowerAscii(b));
        }
    }
    for (const auto& [k, _] : ot::core::I18n::extraEnglishToTurkish()) {
        lowerSet.insert(k);
    }

    const std::array<fs::path, 2> scanDirs{
        repoRoot / "native" / "src" / "ui",
        repoRoot / "native" / "src" / "app"};
    const std::regex trRe(R"re(\btrW?\s*\(\s*L?"((?:\\.|[^"\\])*)"\s*[,)])re");
    int checked = 0;
    int missing = 0;
    std::string firstMissing;
    for (const auto& dir : scanDirs) {
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            const auto ext = entry.path().extension().string();
            if (ext != ".cpp" && ext != ".h") continue;
            const auto src = ot::core::readFileUtf8(entry.path());
            if (!src) continue;
            for (std::sregex_iterator it(src->begin(), src->end(), trRe), end; it != end; ++it) {
                const std::string key = decodeCppEscape((*it)[1].str());
                if (key.empty()) continue;
                ++checked;
                if (!exactSet.count(key) && !lowerSet.count(toLowerAscii(key))) {
                    ++missing;
                    if (firstMissing.empty()) firstMissing = key + " (" + entry.path().filename().string() + ")";
                }
            }
        }
    }
    EXPECT(checked >= 500);
    if (missing > 0) {
        std::printf("Missing i18n keys: %d (first: %s)\n", missing, firstMissing.c_str());
    }
    EXPECT_EQ(missing, 0);
}

void testLiveLocaleSwitchingAndDates(const fs::path& assetsDir) {
    auto& i18n = ot::core::I18n::get();

    i18n.load("en", assetsDir);
    EXPECT_EQ(i18n.current(), std::string("en"));
    EXPECT_EQ(ot::core::trW(L"Settings"), std::wstring(L"Settings"));
    EXPECT_EQ(ot::core::I18n::formatDate("en", 2026, 9, 3), std::wstring(L"September 3, 2026"));
    EXPECT_EQ(ot::core::I18n::formatRelativeTime("en", 1000, 1020), std::wstring(L"just now"));
    EXPECT_EQ(ot::core::I18n::formatRelativeTime("en", 1000, 1300), std::wstring(L"5m ago"));
    EXPECT_EQ(ot::core::I18n::weekdayShort("en", 4), std::wstring(L"Thu"));

    i18n.load("tr", assetsDir);
    EXPECT_EQ(i18n.current(), std::string("tr"));
    EXPECT_EQ(ot::core::trW(L"Settings"), std::wstring(L"Ayarlar"));
    EXPECT_EQ(ot::core::I18n::formatDate("tr", 2026, 9, 3), std::wstring(L"3 Eyl\u00fcl 2026"));
    EXPECT_EQ(ot::core::I18n::formatRelativeTime("tr", 1000, 1020), std::wstring(L"\u015fimdi"));

    i18n.load("de", assetsDir);
    EXPECT_EQ(i18n.current(), std::string("de"));
    EXPECT_EQ(ot::core::trW(L"Settings"), std::wstring(L"Einstellungen"));
    EXPECT_EQ(ot::core::I18n::formatDate("de", 2026, 9, 3), std::wstring(L"3. September 2026"));
    EXPECT_EQ(ot::core::I18n::formatDate("de", 2026, 9, 3, true), std::wstring(L"Do, 3. September 2026"));

    i18n.load("zh", assetsDir);
    EXPECT_EQ(i18n.current(), std::string("zh"));
    EXPECT(ot::core::trW(L"Settings") != std::wstring(L"Settings"));
    EXPECT_EQ(ot::core::I18n::formatDate("zh", 2026, 9, 3), std::wstring(L"2026\u5e749\u67083\u65e5"));
    EXPECT_EQ(ot::core::I18n::formatRelativeTime("zh", 1000, 1300), std::wstring(L"5\u5206\u949f\u524d"));

    // Country names work across all 12 supported locales.
    for (const auto& lang : ot::core::I18n::supported()) {
        EXPECT(!ot::core::I18n::weekdayShort(lang.code, 0).empty());
        EXPECT(!ot::core::I18n::monthNameW(lang.code, 1).empty());
        EXPECT(!ot::core::I18n::formatDate(lang.code, 2026, 12, 20, true).empty());
        EXPECT(!ot::core::I18n::formatRelativeTime(lang.code, 1000, 4700).empty());
        EXPECT(!ot::core::I18n::countryName(lang.code, "US", "United States").empty());
    }

    // Regression: zh and pt must build valid BCP-47 tags (zh-Hans-JP, pt-JP), not double-region tags,
    // and return native localized names instead of falling back to English, raw ISO codes, or "Unknown Region (XX)".
    static constexpr std::array<const char*, 6> kCountries{"US", "JP", "DE", "BR", "CN", "TR"};
    for (const auto& lang : ot::core::I18n::supported()) {
        for (const char* cc : kCountries) {
            const std::wstring name = ot::core::I18n::countryName(lang.code, cc, "");
            EXPECT(!name.empty());
            EXPECT(name.rfind(L"Unknown Region", 0) != 0);
        }
    }
    const std::wstring zhJp = ot::core::I18n::countryName("zh", "JP", "");
    const std::wstring ptJp = ot::core::I18n::countryName("pt", "JP", "");
    const std::wstring zhUs = ot::core::I18n::countryName("zh", "US", "");
    EXPECT_EQ(zhJp, std::wstring(L"\u65e5\u672c"));
    EXPECT_EQ(ptJp, std::wstring(L"Jap\u00e3o"));
    EXPECT_EQ(zhUs, std::wstring(L"\u7f8e\u56fd"));

    // Restore English default.
    i18n.load("en", assetsDir);
}

} // namespace

int main() {
    const fs::path repoRoot = OMNITUNE_REPO_ROOT;
    testAll11CatalogsParseCleanly(repoRoot / "assets" / "i18n");
    testNonEnglishCatalogParity(repoRoot / "assets" / "i18n");
    testZeroMissingUiKeysInEnJson(repoRoot);
    testLiveLocaleSwitchingAndDates(repoRoot / "assets");
    return ottest::report("i18n_test");
}
