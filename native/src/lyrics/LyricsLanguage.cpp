#include "lyrics/LyricsLanguage.h"

#include <algorithm>
#include <array>
#include <cwctype>
#include <string>
#include <thread>
#include <unordered_set>
#include <windows.h>
#include <elscore.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/base.h>

namespace ot::lyrics {

namespace {

bool isHangul(wchar_t c) { return c >= L'\uAC00' && c <= L'\uD7A3'; }
bool isKana(wchar_t c) {
    return (c >= L'\u3041' && c <= L'\u3096') || (c >= L'\u30A1' && c <= L'\u30FA') ||
           (c >= L'\u31F0' && c <= L'\u31FF') || c == L'\u30FC' || c == L'\uFF70';
}
bool isHan(wchar_t c) { return c >= L'\u4E00' && c <= L'\u9FFF'; }
bool isCyrillic(wchar_t c) { return c >= L'\u0400' && c <= L'\u04FF'; }
bool isUkrainianLetter(wchar_t c) {
    return c == L'\u0456' || c == L'\u0457' || c == L'\u0454' || c == L'\u0491' ||
           c == L'\u0406' || c == L'\u0407' || c == L'\u0404' || c == L'\u0490';
}
bool isLatin(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
           (c >= L'\u00C0' && c <= L'\u024F');
}
bool isTurkishLetter(wchar_t c) {
    return c == L'\u011F' || c == L'\u011E' || c == L'\u015F' || c == L'\u015E' ||
           c == L'\u0131' || c == L'\u0130';
}

wchar_t lowerCyrillic(wchar_t c) {
    if (c >= L'\u0410' && c <= L'\u042F') return static_cast<wchar_t>(c + 0x20);
    switch (c) {
        case L'\u0401': return L'\u0451';
        case L'\u0404': return L'\u0454';
        case L'\u0406': return L'\u0456';
        case L'\u0407': return L'\u0457';
        case L'\u0490': return L'\u0491';
        default: return c;
    }
}

bool upperCyrillic(wchar_t c) {
    return (c >= L'\u0410' && c <= L'\u042F') || c == L'\u0401' || c == L'\u0404' ||
           c == L'\u0406' || c == L'\u0407' || c == L'\u0490';
}

std::wstring_view cyrillicRomanization(wchar_t c) {
    switch (c) {
        case L'\u0430': return L"a";  case L'\u0431': return L"b";  case L'\u0432': return L"v";
        case L'\u0433': return L"g";  case L'\u0491': return L"g";  case L'\u0434': return L"d";
        case L'\u0435': return L"e";  case L'\u0451': return L"yo"; case L'\u0436': return L"zh";
        case L'\u0437': return L"z";  case L'\u0438': return L"i";  case L'\u0439': return L"y";
        case L'\u043A': return L"k";  case L'\u043B': return L"l";  case L'\u043C': return L"m";
        case L'\u043D': return L"n";  case L'\u043E': return L"o";  case L'\u043F': return L"p";
        case L'\u0440': return L"r";  case L'\u0441': return L"s";  case L'\u0442': return L"t";
        case L'\u0443': return L"u";  case L'\u0444': return L"f";  case L'\u0445': return L"kh";
        case L'\u0446': return L"ts"; case L'\u0447': return L"ch"; case L'\u0448': return L"sh";
        case L'\u0449': return L"shch"; case L'\u044A': return L""; case L'\u044B': return L"y";
        case L'\u044C': return L""; case L'\u044D': return L"e"; case L'\u044E': return L"yu";
        case L'\u044F': return L"ya"; case L'\u0456': return L"i"; case L'\u0457': return L"yi";
        case L'\u0454': return L"ye";
        default: return {};
    }
}

bool isWordLetter(wchar_t c) { return isLatin(c) || isCyrillic(c); }

std::wstring_view hangulInitial(int index) {
    static constexpr std::array<std::wstring_view, 19> values{
        L"g", L"kk", L"n", L"d", L"tt", L"r", L"m", L"b", L"pp", L"s", L"ss", L"",
        L"j", L"jj", L"ch", L"k", L"t", L"p", L"h"};
    return values[static_cast<std::size_t>(index)];
}

std::wstring_view hangulVowel(int index) {
    static constexpr std::array<std::wstring_view, 21> values{
        L"a", L"ae", L"ya", L"yae", L"eo", L"e", L"yeo", L"ye", L"o", L"wa", L"wae",
        L"oe", L"yo", L"u", L"wo", L"we", L"wi", L"yu", L"eu", L"ui", L"i"};
    return values[static_cast<std::size_t>(index)];
}

std::wstring_view hangulFinal(int index) {
    static constexpr std::array<std::wstring_view, 28> values{
        L"", L"k", L"k", L"k", L"n", L"n", L"n", L"t", L"l", L"k", L"m", L"p", L"l", L"l",
        L"p", L"l", L"m", L"p", L"p", L"t", L"t", L"ng", L"t", L"t", L"k", L"t", L"p", L"t"};
    return values[static_cast<std::size_t>(index)];
}

std::wstring romanizeHangul(std::wstring_view run) {
    std::wstring output;
    output.reserve(run.size() * 3);
    for (const wchar_t syllable : run) {
        const int value = static_cast<int>(syllable - L'\uAC00');
        output.append(hangulInitial(value / 588));
        output.append(hangulVowel((value % 588) / 28));
        output.append(hangulFinal(value % 28));
    }
    return output;
}

wchar_t toHiragana(wchar_t c) {
    return c >= L'\u30A1' && c <= L'\u30F6' ? static_cast<wchar_t>(c - 0x60) : c;
}

std::wstring_view kanaRomanization(wchar_t c) {
    switch (c) {
        case L'\u3042': return L"a";  case L'\u3044': return L"i";  case L'\u3046': return L"u";
        case L'\u3048': return L"e";  case L'\u304A': return L"o";
        case L'\u304B': return L"ka"; case L'\u304D': return L"ki"; case L'\u304F': return L"ku";
        case L'\u3051': return L"ke"; case L'\u3053': return L"ko";
        case L'\u304C': return L"ga"; case L'\u304E': return L"gi"; case L'\u3050': return L"gu";
        case L'\u3052': return L"ge"; case L'\u3054': return L"go";
        case L'\u3055': return L"sa"; case L'\u3057': return L"shi"; case L'\u3059': return L"su";
        case L'\u305B': return L"se"; case L'\u305D': return L"so";
        case L'\u3056': return L"za"; case L'\u3058': return L"ji"; case L'\u305A': return L"zu";
        case L'\u305C': return L"ze"; case L'\u305E': return L"zo";
        case L'\u305F': return L"ta"; case L'\u3061': return L"chi"; case L'\u3064': return L"tsu";
        case L'\u3066': return L"te"; case L'\u3068': return L"to";
        case L'\u3060': return L"da"; case L'\u3062': return L"ji"; case L'\u3065': return L"zu";
        case L'\u3067': return L"de"; case L'\u3069': return L"do";
        case L'\u306A': return L"na"; case L'\u306B': return L"ni"; case L'\u306C': return L"nu";
        case L'\u306D': return L"ne"; case L'\u306E': return L"no";
        case L'\u306F': return L"ha"; case L'\u3072': return L"hi"; case L'\u3075': return L"fu";
        case L'\u3078': return L"he"; case L'\u307B': return L"ho";
        case L'\u3070': return L"ba"; case L'\u3073': return L"bi"; case L'\u3076': return L"bu";
        case L'\u3079': return L"be"; case L'\u307C': return L"bo";
        case L'\u3071': return L"pa"; case L'\u3074': return L"pi"; case L'\u3077': return L"pu";
        case L'\u307A': return L"pe"; case L'\u307D': return L"po";
        case L'\u307E': return L"ma"; case L'\u307F': return L"mi"; case L'\u3080': return L"mu";
        case L'\u3081': return L"me"; case L'\u3082': return L"mo";
        case L'\u3084': return L"ya"; case L'\u3086': return L"yu"; case L'\u3088': return L"yo";
        case L'\u3089': return L"ra"; case L'\u308A': return L"ri"; case L'\u308B': return L"ru";
        case L'\u308C': return L"re"; case L'\u308D': return L"ro";
        case L'\u308F': return L"wa"; case L'\u3092': return L"o"; case L'\u3093': return L"n";
        case L'\u3041': return L"a"; case L'\u3043': return L"i"; case L'\u3045': return L"u";
        case L'\u3047': return L"e"; case L'\u3049': return L"o"; case L'\u3094': return L"vu";
        default: return {};
    }
}

std::wstring romanizeKana(std::wstring_view run) {
    std::wstring output;
    output.reserve(run.size() * 2);
    wchar_t lastVowel = 0;
    bool geminate = false;
    for (std::size_t i = 0; i < run.size(); ++i) {
        const wchar_t kana = toHiragana(run[i]);
        if (kana == L'\u3063') {
            geminate = true;
            continue;
        }
        if (kana == L'\u30FC' || kana == L'\uFF70') {
            if (lastVowel != 0) output.push_back(lastVowel);
            continue;
        }

        std::wstring_view syllable = kanaRomanization(kana);
        if (syllable.empty()) {
            output.push_back(run[i]);
            geminate = false;
            continue;
        }
        if (i + 1 < run.size()) {
            const wchar_t small = toHiragana(run[i + 1]);
            if ((small == L'\u3083' || small == L'\u3085' || small == L'\u3087') &&
                syllable.size() >= 2 && syllable.back() == L'i') {
                std::wstring combined(syllable.substr(0, syllable.size() - 1));
                if (syllable == L"shi") combined = L"sh";
                else if (syllable == L"chi") combined = L"ch";
                else if (syllable == L"ji") combined = L"j";
                combined.push_back(small == L'\u3083' ? L'a' : small == L'\u3085' ? L'u' : L'o');
                if (geminate && !combined.empty()) output.push_back(combined.front());
                output += combined;
                lastVowel = combined.back();
                geminate = false;
                ++i;
                continue;
            }
        }
        if (geminate && !syllable.empty()) output.push_back(syllable.starts_with(L"ch") ? L't' : syllable.front());
        output.append(syllable);
        lastVowel = syllable.back();
        geminate = false;
    }
    return output;
}

std::wstring romanizeJapaneseReading(std::wstring_view reading) {
    std::wstring output;
    output.reserve(reading.size() * 2);
    for (std::size_t i = 0; i < reading.size();) {
        if (!isKana(reading[i])) {
            output.push_back(reading[i++]);
            continue;
        }
        const std::size_t begin = i++;
        while (i < reading.size() && isKana(reading[i])) ++i;
        output += romanizeKana(reading.substr(begin, i - begin));
    }
    return output;
}

std::optional<std::wstring> japaneseKanjiReading(std::wstring_view text) {
    std::wstring output;
    bool failed = false;
    try {
        std::thread worker([&] {
            bool apartmentInitialized = false;
            try {
                winrt::init_apartment(winrt::apartment_type::single_threaded);
                apartmentInitialized = true;
                for (std::size_t begin = 0; begin < text.size();) {
                    std::size_t count = std::min<std::size_t>(100, text.size() - begin);
                    const std::size_t end = begin + count;
                    if (end < text.size() && count > 1 && text[end - 1] >= 0xD800 && text[end - 1] <= 0xDBFF &&
                        text[end] >= 0xDC00 && text[end] <= 0xDFFF)
                        --count;
                    const std::wstring chunk(text.substr(begin, count));
                    const auto words = winrt::Windows::Globalization::JapanesePhoneticAnalyzer::GetWords(
                        winrt::hstring(chunk));
                    for (uint32_t index = 0; index < words.Size(); ++index) {
                        const auto word = words.GetAt(index);
                        const auto yomi = word.YomiText();
                        if (yomi.empty()) {
                            const auto display = word.DisplayText();
                            output.append(display.c_str(), display.size());
                        } else {
                            output += romanizeJapaneseReading(std::wstring_view(yomi.c_str(), yomi.size()));
                        }
                    }
                    begin += count;
                }
            } catch (...) {
                failed = true;
            }
            if (apartmentInitialized) winrt::uninit_apartment();
        });
        worker.join();
    } catch (...) {
        return std::nullopt;
    }
    if (failed || output.empty() || std::any_of(output.begin(), output.end(), isHan)) return std::nullopt;
    return output;
}

wchar_t lowerLatin(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c + (L'a' - L'A'));
    if (c >= L'\u00C0' && c <= L'\u00DE' && c != L'\u00D7') return static_cast<wchar_t>(c + 0x20);
    return static_cast<wchar_t>(std::towlower(c));
}

bool stopwordDelimiter(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L',' || c == L'.' || c == L'!' ||
           c == L'?' || c == L'\'' || c == L'"' || c == L'(' || c == L')';
}

struct StopProfile {
    std::string_view language;
    std::array<std::wstring_view, 12> words;
};

std::string detectLatinStopwords(std::wstring_view sample) {
    static constexpr std::array<StopProfile, 10> profiles{{
        {"en", {L"the", L"and", L"you", L"that", L"for", L"with", L"this", L"have", L"from", L"just", L"know", L"love"}},
        {"es", {L"que", L"las", L"los", L"por", L"para", L"con", L"una", L"como", L"pero", L"todo", L"amor", L"quiero"}},
        {"fr", {L"les", L"des", L"une", L"que", L"pour", L"dans", L"avec", L"tout", L"mais", L"je", L"tu", L"nous"}},
        {"de", {L"und", L"der", L"die", L"das", L"nicht", L"ich", L"ein", L"mit", L"auf", L"wie", L"mein", L"f\u00FCr"}},
        {"pt", {L"que", L"nao", L"n\u00E3o", L"com", L"para", L"uma", L"mais", L"como", L"voc\u00EA", L"voce", L"tudo", L"meu"}},
        {"it", {L"che", L"non", L"per", L"con", L"una", L"sono", L"tutto", L"come", L"pi\u00F9", L"mia", L"amore", L"ti"}},
        {"nl", {L"het", L"een", L"van", L"dat", L"niet", L"voor", L"met", L"zijn", L"maar", L"mijn", L"ik", L"je"}},
        {"tr", {L"bir", L"ve", L"bu", L"ben", L"sen", L"ile", L"gibi", L"daha", L"\u00E7ok", L"cok", L"yok", L"var"}},
        {"id", {L"yang", L"dan", L"itu", L"aku", L"kamu", L"tidak", L"untuk", L"dengan", L"akan", L"bisa", L"kita", L"hati"}},
        {"pl", {L"nie", L"si\u0119", L"sie", L"jak", L"jest", L"dla", L"czy", L"ale", L"tylko", L"mnie", L"ju\u017C", L"moje"}},
    }};

    std::unordered_set<std::wstring> words;
    std::wstring word;
    for (const wchar_t c : sample) {
        if (stopwordDelimiter(c)) {
            if (!word.empty()) words.insert(std::move(word));
            word.clear();
        } else {
            word.push_back(lowerLatin(c));
        }
    }
    if (!word.empty()) words.insert(std::move(word));
    if (words.size() < 4) return {};

    std::string bestLanguage;
    int bestHits = 1;
    for (const auto& profile : profiles) {
        int hits = 0;
        for (const auto stopword : profile.words) hits += words.contains(std::wstring(stopword)) ? 1 : 0;
        if (hits > bestHits) {
            bestHits = hits;
            bestLanguage = profile.language;
        }
    }
    return bestLanguage;
}

std::string normalizeDetectedLanguage(std::wstring_view code) {
    std::wstring lowered;
    lowered.reserve(code.size());
    for (const wchar_t c : code) lowered.push_back(lowerLatin(c == L'_' ? L'-' : c));
    const std::size_t dash = lowered.find(L'-');
    const std::wstring_view primary = lowered.substr(0, dash);
    const std::wstring_view rest = dash == std::wstring::npos ? std::wstring_view{} : std::wstring_view(lowered).substr(dash + 1);
    if (primary == L"iw") return "he";
    if (primary == L"jw") return "jv";
    if (primary == L"in") return "id";
    if (primary == L"ji") return "yi";
    if (primary == L"nb" || primary == L"nn") return "no";
    if (primary == L"fil") return "tl";
    if (primary == L"zh") {
        if (rest.find(L"hant") != std::wstring_view::npos || rest.find(L"tw") != std::wstring_view::npos ||
            rest.find(L"hk") != std::wstring_view::npos || rest.find(L"mo") != std::wstring_view::npos) return "zh-tw";
        if (!rest.empty()) return "zh-cn";
    }
    std::string result;
    result.reserve(primary.size());
    for (const wchar_t c : primary) {
        if (c > 0x7F) return {};
        result.push_back(static_cast<char>(c));
    }
    return result;
}

std::string detectWithEls(std::wstring_view sample) {
    if (sample.empty() || sample.size() > MAXDWORD) return {};
    static constexpr GUID kLanguageDetectionService{
        0xCF7E00B1, 0x909B, 0x4D95, {0xA8, 0xF4, 0x61, 0x1F, 0x7C, 0x37, 0xB7, 0x02}};
    MAPPING_ENUM_OPTIONS options{};
    options.Size = sizeof options;
    options.pGuid = const_cast<GUID*>(&kLanguageDetectionService);
    options.OnlineService = OFFLINE_SERVICES;

    PMAPPING_SERVICE_INFO services = nullptr;
    DWORD serviceCount = 0;
    if (FAILED(::MappingGetServices(&options, &services, &serviceCount)) || !services || serviceCount == 0) {
        if (services) ::MappingFreeServices(services);
        return {};
    }

    std::string language;
    for (DWORD i = 0; i < serviceCount && language.empty(); ++i) {
        MAPPING_PROPERTY_BAG bag{};
        bag.Size = sizeof bag;
        if (SUCCEEDED(::MappingRecognizeText(&services[i], sample.data(), static_cast<DWORD>(sample.size()),
                                             0, nullptr, &bag)) && bag.prgResultRanges) {
            for (DWORD rangeIndex = 0; rangeIndex < bag.dwRangesCount && language.empty(); ++rangeIndex) {
                const auto& range = bag.prgResultRanges[rangeIndex];
                if (!range.pData || range.dwDataSize < sizeof(wchar_t)) continue;
                const auto* data = static_cast<const wchar_t*>(range.pData);
                const std::size_t units = range.dwDataSize / sizeof(wchar_t);
                std::size_t end = 0;
                while (end < units && data[end] != L'\0' && data[end] != L'\r' && data[end] != L'\n') ++end;
                if (end > 0) language = normalizeDetectedLanguage(std::wstring_view(data, end));
            }
        }
        if (bag.prgResultRanges || bag.pServiceData || bag.pCallerData || bag.pContext)
            ::MappingFreePropertyBag(&bag);
    }
    ::MappingFreeServices(services);
    return language;
}

} // namespace

std::string detectLanguage(std::span<const std::wstring_view> lines, std::wstring_view explicitLanguage) {
    if (!explicitLanguage.empty()) {
        std::string result;
        for (wchar_t c : explicitLanguage) result.push_back(c <= 0x7F ? static_cast<char>(c) : '?');
        return result;
    }

    int hangul = 0, kana = 0, han = 0, cyrillic = 0, ukrainian = 0, arabic = 0, devanagari = 0;
    int thai = 0, greek = 0, hebrew = 0, latin = 0, turkish = 0;
    std::wstring sample;
    for (const auto line : lines) {
        if (sample.size() > 6'000) break;
        sample.append(line);
        sample.push_back(L'\n');
        for (const wchar_t c : line) {
            if (c >= L'\uAC00' && c <= L'\uD7A3') ++hangul;
            else if (c >= L'\u3040' && c <= L'\u30FF') ++kana;
            else if (c >= L'\u4E00' && c <= L'\u9FFF') ++han;
            else if (c >= L'\u0400' && c <= L'\u04FF') {
                ++cyrillic;
                if (isUkrainianLetter(c)) ++ukrainian;
            } else if (c >= L'\u0600' && c <= L'\u06FF') ++arabic;
            else if (c >= L'\u0900' && c <= L'\u097F') ++devanagari;
            else if (c >= L'\u0E00' && c <= L'\u0E7F') ++thai;
            else if (c >= L'\u0370' && c <= L'\u03FF') ++greek;
            else if (c >= L'\u0590' && c <= L'\u05FF') ++hebrew;
            else if (isLatin(c)) {
                ++latin;
                if (isTurkishLetter(c)) ++turkish;
            }
        }
    }

    const int total = hangul + kana + han + cyrillic + arabic + devanagari + thai + greek + hebrew + latin;
    if (total == 0) return {};
    const auto most = [total](int count) { return count * 2 > total; };
    if (most(hangul)) return "ko";
    if (kana > 0 && most(kana + han)) return "ja";
    if (most(han)) return "zh";
    if (most(cyrillic)) return ukrainian > 0 ? "uk" : "ru";
    if (most(arabic)) return "ar";
    if (most(devanagari)) return "hi";
    if (most(thai)) return "th";
    if (most(greek)) return "el";
    if (most(hebrew)) return "he";
    if (most(latin) && turkish * 50 >= latin) return "tr";
    if (most(latin)) {
        const std::string els = detectWithEls(sample);
        return !els.empty() ? els : detectLatinStopwords(sample);
    }
    return {};
}

RomanizeScript detectScript(std::span<const std::wstring_view> lines) {
    int hangul = 0, kana = 0, cyrillic = 0;
    for (const auto line : lines) {
        for (const wchar_t c : line) {
            if (isHangul(c)) ++hangul;
            else if (isKana(c)) ++kana;
            else if (isCyrillic(c)) ++cyrillic;
        }
    }
    if (kana > 0 && kana >= hangul && kana >= cyrillic) return RomanizeScript::Japanese;
    if (hangul > 0 && hangul >= cyrillic) return RomanizeScript::Korean;
    if (cyrillic > 0) return RomanizeScript::Cyrillic;
    return RomanizeScript::None;
}

std::optional<std::wstring> romanize(std::wstring_view text, bool ukrainianCyrillic, bool japanese) {
    if (text.empty()) return std::nullopt;
    if (japanese && std::any_of(text.begin(), text.end(), isHan)) {
        if (auto reading = japaneseKanjiReading(text); reading && *reading != text) return reading;
    }
    if (!ukrainianCyrillic)
        ukrainianCyrillic = std::any_of(text.begin(), text.end(), isUkrainianLetter);

    std::wstring output;
    output.reserve(text.size() * 2);
    bool changed = false;
    for (std::size_t i = 0; i < text.size();) {
        if (isHangul(text[i])) {
            const std::size_t begin = i;
            while (i < text.size() && isHangul(text[i])) ++i;
            output += romanizeHangul(text.substr(begin, i - begin));
            changed = true;
            continue;
        }
        if (isKana(text[i])) {
            const std::size_t begin = i;
            while (i < text.size() && isKana(text[i])) ++i;
            output += romanizeKana(text.substr(begin, i - begin));
            changed = true;
            continue;
        }

        const wchar_t original = text[i];
        const wchar_t lower = lowerCyrillic(original);
        const std::wstring_view base = cyrillicRomanization(lower);
        if (base.empty() && lower != L'\u044A' && lower != L'\u044C') {
            output.push_back(original);
            ++i;
            continue;
        }

        const bool atWordStart = i == 0 || !isWordLetter(text[i - 1]);
        std::wstring_view roman = base;
        if (ukrainianCyrillic) {
            switch (lower) {
                case L'\u0433': roman = L"h"; break;
                case L'\u0438': roman = L"y"; break;
                case L'\u0439': roman = atWordStart ? L"y" : L"i"; break;
                case L'\u0454': roman = atWordStart ? L"ye" : L"ie"; break;
                case L'\u0457': roman = atWordStart ? L"yi" : L"i"; break;
                case L'\u044E': roman = atWordStart ? L"yu" : L"iu"; break;
                case L'\u044F': roman = atWordStart ? L"ya" : L"ia"; break;
                default: break;
            }
        } else if (lower == L'\u0435' && atWordStart) {
            roman = L"ye";
        } else if (lower == L'\u0435' && i > 0) {
            const wchar_t previous = lowerCyrillic(text[i - 1]);
            constexpr std::wstring_view softOrBoundary = L"\u0430\u0435\u0451\u0438\u043E\u0443\u044B\u044D\u044E\u044F\u0456\u0457\u0454\u044A\u044C";
            if (softOrBoundary.find(previous) != std::wstring_view::npos) roman = L"ye";
        }

        if (upperCyrillic(original) && !roman.empty()) {
            output.push_back(static_cast<wchar_t>(std::towupper(roman.front())));
            output.append(roman.substr(1));
        } else {
            output.append(roman);
        }
        changed = true;
        ++i;
    }
    return changed ? std::optional<std::wstring>(std::move(output)) : std::nullopt;
}

} // namespace ot::lyrics
