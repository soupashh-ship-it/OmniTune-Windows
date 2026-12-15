#include "lyrics/LyricsLanguage.h"
#include "TestHarness.h"

#include <array>
#include <string_view>

namespace {

void testScriptDetectionAndExplicitLanguage() {
    const std::array<std::wstring_view, 1> turkish{L"G\u00F6zlerin \u015Fark\u0131mda, \u00E7ok g\u00FCzel"};
    const std::array<std::wstring_view, 1> ukrainian{L"\u041A\u0438\u0457\u0432 \u043C\u0456\u0441\u0442\u043E"};
    const std::array<std::wstring_view, 1> russian{L"\u0412\u0435\u0447\u0435\u0440\u043E\u043C \u0442\u0438\u0448\u0438\u043D\u0430"};
    const std::array<std::wstring_view, 1> korean{L"\uAC19\uC774 \uAD6D\uBB3C \uC124\uB0A0"};
    EXPECT_EQ(ot::lyrics::detectLanguage(turkish), std::string_view("tr"));
    EXPECT_EQ(ot::lyrics::detectLanguage(ukrainian), std::string_view("uk"));
    EXPECT_EQ(ot::lyrics::detectLanguage(russian), std::string_view("ru"));
    EXPECT_EQ(ot::lyrics::detectLanguage(korean), std::string_view("ko"));
    EXPECT_EQ(ot::lyrics::detectLanguage(turkish, L"de-DE"), std::string_view("de-DE"));
    EXPECT(ot::lyrics::detectScript(korean) == ot::lyrics::RomanizeScript::Korean);
    EXPECT(ot::lyrics::detectScript(ukrainian) == ot::lyrics::RomanizeScript::Cyrillic);
}

void testLatinStopwordsAndEmptyText() {
    const std::array<std::wstring_view, 2> spanish{L"Que las luces brillen para ti", L"Con una voz que quiero"};
    const std::array<std::wstring_view, 1> empty{L"123 !!!"};
    EXPECT_EQ(ot::lyrics::detectLanguage(spanish), std::string_view("es"));
    EXPECT(ot::lyrics::detectLanguage(empty).empty());
}

void testContextualCyrillicAndHangulRomanization() {
    const auto kyiv = ot::lyrics::romanize(L"\u041A\u0438\u0457\u0432 \u043C\u0456\u0441\u0442\u043E");
    EXPECT(kyiv.has_value());
    EXPECT(kyiv && kyiv->find(L"Kyiv") != std::wstring::npos);
    EXPECT(kyiv && kyiv->find(L"misto") != std::wstring::npos);
    const auto korean = ot::lyrics::romanize(L"\uAC19\uC774 \uAD6D\uBB3C \uC124\uB0A0");
    EXPECT(korean.has_value() && !korean->empty());
    const auto japanese = ot::lyrics::romanize(L"\u3055\u304F\u3089 \u30B3\u30FC\u30D2\u30FC");
    EXPECT(japanese && *japanese == L"sakura koohii");
    const auto kanji = ot::lyrics::romanize(L"\u4ECA\u65E5\u306F\u3044\u3044\u5929\u6C17\u3067\u3059", false, true);
    EXPECT(kanji.has_value());
    if (kanji && kanji->find_first_of(L"\u4ECA\u5929") == std::wstring::npos) {
        // Windows JapanesePhoneticAnalyzer can read "今日は" as either "kyouha" or "konnichiha".
        EXPECT(kanji->find(L"kyou") != std::wstring::npos || kanji->find(L"konnichi") != std::wstring::npos);
        EXPECT(kanji->find(L"tenki") != std::wstring::npos);
    } else {
        // Japanese YomiText depends on the installed Japanese Windows language resources.
        EXPECT(kanji && kanji->find(L"\u4ECA") != std::wstring::npos);
        EXPECT(kanji && kanji->find(L"ha") != std::wstring::npos);
    }
    EXPECT(!ot::lyrics::romanize(L"plain English").has_value());
}

} // namespace

int main() {
    testScriptDetectionAndExplicitLanguage();
    testLatinStopwordsAndEmptyText();
    testContextualCyrillicAndHangulRomanization();
    return ottest::report("lyrics_lang_test");
}
