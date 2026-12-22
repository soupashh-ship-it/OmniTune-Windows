#include "core/I18n.h"

#include "core/Log.h"
#include "core/Resources.h"
#include "core/Util.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <nlohmann/json.hpp>

namespace ot::core {

using nlohmann::json;

namespace {

#include "core/I18nDates.inc"

const DateData& findDateData(std::string_view language) {
    for (const auto& d : kDateData) {
        if (language == d.code) return d;
    }
    return kDateData[1]; // "en"
}

int dayOfWeekSun0(int year, int month1to12, int day) {
    static constexpr int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int y = year - (month1to12 < 3 ? 1 : 0);
    return (y + y / 4 - y / 100 + y / 400 + t[month1to12 - 1] + day) % 7;
}

const std::vector<Language> kLanguages = {
    {"en", "English"}, {"tr", "T\u00fcrk\u00e7e"}, {"de", "Deutsch"}, {"es", "Espa\u00f1ol"},
    {"fr", "Fran\u00e7ais"}, {"pt", "Portugu\u00eas (BR)"}, {"ru", "\u0420\u0443\u0441\u0441\u043a\u0438\u0439"},
    {"uk", "\u0423\u043a\u0440\u0430\u0457\u043d\u0441\u044c\u043a\u0430"}, {"id", "Bahasa Indonesia"},
    {"ja", "\u65e5\u672c\u8a9e"}, {"ko", "\ud55c\uad6d\uc5b4"}, {"zh", "\u7b80\u4f53\u4e2d\u6587"},
};

bool isSupported(std::string_view code) {
    return std::any_of(kLanguages.begin(), kLanguages.end(), [&](const Language& l) { return l.code == code; });
}

// v0.2.1 reads a flat JSON object whose values are either strings or {one,few,many,other} plural objects.
void parseCatalog(std::string_view text, std::map<std::string, std::string, std::less<>>& strings,
                  std::map<std::string, PluralEntry, std::less<>>& plurals) {
    const json parsed = json::parse(text.begin(), text.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return;

    for (auto it = parsed.begin(); it != parsed.end(); ++it) {
        if (it->is_string()) {
            strings[it.key()] = it->get<std::string>();
            continue;
        }
        if (!it->is_object()) continue;
        auto form = [&](const char* name) -> std::string {
            const auto found = it->find(name);
            return found != it->end() && found->is_string() ? found->get<std::string>() : std::string();
        };
        PluralEntry entry;
        entry.other = form("other");
        if (entry.other.empty()) continue;
        entry.one = form("one");
        entry.few = form("few");
        entry.many = form("many");
        plurals[it.key()] = entry;
    }
}

void loadCatalog(const fs::path& file, std::map<std::string, std::string, std::less<>>& strings,
                 std::map<std::string, PluralEntry, std::less<>>& plurals) {
    const auto text = readFileUtf8(file);
    if (text) parseCatalog(*text, strings, plurals);
}

// {} is filled left to right (v0.2.1's primary path); {0},{1},... are also honoured for compatibility.
std::string formatPlaceholders(std::string templateText, const std::vector<std::string>& args) {
    if (args.empty() || templateText.empty()) return templateText;

    std::string out;
    out.reserve(templateText.size() + 16);
    std::size_t argIndex = 0;
    for (std::size_t pos = 0; pos < templateText.size();) {
        if (templateText.compare(pos, 2, "{}") == 0) {
            if (argIndex < args.size()) out += args[argIndex];
            else out += "{}";
            ++argIndex;
            pos += 2;
            continue;
        }
        out.push_back(templateText[pos]);
        ++pos;
    }

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string token = "{" + std::to_string(i) + "}";
        for (std::size_t at = out.find(token); at != std::string::npos; at = out.find(token, at + args[i].size()))
            out.replace(at, token.size(), args[i]);
    }
    return out;
}

} // namespace

// Curated English UI phrase -> Turkish catalog key, ported from v0.2.1 I18n.ExtraEnToTr (matched case-insensitively).
const std::map<std::string, std::string, std::less<>>& I18n::extraEnglishToTurkish() {
    static const std::map<std::string, std::string, std::less<>> table = [] {
        static const std::pair<const char*, const char*> kPairs[] = {
            {"Local Files", "Yerel dosyalar"},
            {"New Releases", "Yeni \u00e7\u0131kanlar"},
            {"Rule Playlists", "Ak\u0131ll\u0131 listeler"},
            {"PLAYLISTS", "\u00c7alma listeleri"},
            {"MORE", "Daha fazla"},
            {"Now Playing", "\u015eimdi \u00e7al\u0131yor"},
            {"Listen Together", "Birlikte dinle"},
            {"Sleep Timer", "Uyku zamanlay\u0131c\u0131"},
            {"Video Mode", "Video"},
            {"Mini Player", "Mini oynat\u0131c\u0131"},
            {"Minimize", "K\u00fc\u00e7\u00fclt"},
            {"Expand Now Playing", "Geni\u015flet"},
            {"Audio & Output", "Ses"},
            {"Appearance & Theme", "G\u00f6r\u00fcn\u00fcm"},
            {"Spotify account", "Spotify hesab\u0131"},
            {"Connections", "Ba\u011flant\u0131lar"},
            {"Window and system", "Pencere ve sistem"},
            {"Keyboard shortcuts", "Klavye k\u0131sayollar\u0131"},
            {"Downloads and offline", "\u0130ndirilenler"},
            {"Local music", "Yerel m\u00fczik"},
            {"Library and storage", "Kitapl\u0131k ve depolama"},
            {"Content filters", "\u0130\u00e7erik filtreleri"},
            {"Blocklist", "Engellenenler"},
            {"Theme preset", "Tema"},
            {"Accent color", "Vurgu rengi"},
            {"UI scale", "Aray\u00fcz \u00f6l\u00e7e\u011fi"},
            {"Compact lists", "S\u0131k\u0131\u015f\u0131k g\u00f6r\u00fcn\u00fcm"},
            {"Page transitions", "Sayfa ge\u00e7i\u015fleri"},
            {"Reduce motion", "Hareketleri azalt"},
            {"Check for updates", "G\u00fcncellemeleri denetle"},
            {"Release notes", "Notlar"},
            {"Skip this version", "Bu s\u00fcr\u00fcm\u00fc atla"},
            {"Download and install", "\u0130ndir ve kur"},
            {"Cancel", "Vazge\u00e7"},
            {"Uninstall", "Uygulamay\u0131 kald\u0131r"},
            {"Phone remote server", "Telefondan kumanda"},
            {"Pair your phone", "Telefonunla tara"},
            {"Copy link", "Ba\u011flant\u0131y\u0131 kopyala"},
            {"Revoke", "Ba\u011flant\u0131y\u0131 kes"},
            {"Port", "Ba\u011flant\u0131 noktas\u0131"},
            {"Connect Spotify", "Spotify'a ba\u011flan"},
            {"Follow", "Takip et"},
            {"Following", "Takip ediliyor"},
            {"Start Radio", "Radyo ba\u015flat"},
            {"Popular", "Pop\u00fcler"},
            {"Songs", "\u015eark\u0131lar"},
            {"Albums", "Alb\u00fcmler"},
            {"Artists", "Sanat\u00e7\u0131lar"},
            {"Playlists", "\u00c7alma listeleri"},
            {"Play next", "Sonra \u00e7al"},
            {"Add to queue", "S\u0131raya ekle"},
            {"Preview 20s", "20 sn \u00f6nizleme"},
            {"Block Song", "\u015eark\u0131y\u0131 engelle"},
            {"Open", "A\u00e7"},
            {"Pin to Home", "Ana sayfaya sabitle"},
            {"Unpin from Home", "Sabitlemeyi kald\u0131r"},
            {"System", "Sistem"},
            {"Restart required", "De\u011fi\u015fiklik yeniden ba\u015flatmada tam uygulan\u0131r"},
            {"Off", "Kapal\u0131"},
            {"Mark", "\u0130\u015faretle"},
            {"Hide", "Gizle"},
            {"Clear blocklist", "Listeyi temizle"},
            {"Save", "Kaydet"},
            {"Close", "Kapat"},
            {"Retry", "Tekrar dene"},
            {"Try again", "Tekrar dene"},
            {"Update now", "\u015eimdi g\u00fcncelle"},
            {"Expand all", "T\u00fcm\u00fcn\u00fc a\u00e7"},
            {"Collapse all", "T\u00fcm\u00fcn\u00fc kapat"},
            {"Show lyrics", "\u015eark\u0131 s\u00f6zleri"},
            {"Hide lyrics", "S\u00f6zleri gizle"},
            {"Turn off sleep timer", "Uyku zamanlay\u0131c\u0131y\u0131 kapat"},
            {"End of current track", "Bu par\u00e7a bitince durdur"},
            {"End of chapter", "Bu b\u00f6l\u00fcm bitince durdur"},
            {"Sleep timer cancelled", "Uyku zamanlay\u0131c\u0131 kapat\u0131ld\u0131"},
        };
        std::map<std::string, std::string, std::less<>> built;
        for (const auto& [english, turkish] : kPairs) {
            std::string key(english);
            std::transform(key.begin(), key.end(), key.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            built.emplace(key, turkish);
        }
        return built;
    }();
    return table;
}

namespace {
std::string lowercaseAscii(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}
} // namespace

std::string PluralEntry::pick(std::string_view category) const {
    if (category == "one" && !one.empty()) return one;
    if (category == "few" && !few.empty()) return few;
    if (category == "many" && !many.empty()) return many;
    return other;
}

const std::vector<Language>& I18n::supported() { return kLanguages; }

std::string I18n::applyBrand(std::string value) {
    for (std::size_t at = value.find("ShadeTube"); at != std::string::npos; at = value.find("ShadeTube", at + 9))
        value.replace(at, 9, "OmniTune");
    return value;
}

std::string I18n::resolveSystemLanguage() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
    if (::GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) > 0) {
        std::wstring wide(name);
        const auto dash = wide.find(L'-');
        std::string iso = toUtf8(dash == std::wstring::npos ? wide : wide.substr(0, dash));
        std::transform(iso.begin(), iso.end(), iso.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (isSupported(iso)) return iso;
    }
    return "en";
}

std::string I18n::cldrCategory(std::string_view language, long long count) {
    const long long a = count < 0 ? -count : count;
    if (language == "ru" || language == "uk") {
        const long long m10 = a % 10;
        const long long m100 = a % 100;
        if (m10 == 1 && m100 != 11) return "one";
        if (m10 >= 2 && m10 <= 4 && !(m100 >= 12 && m100 <= 14)) return "few";
        return "many";
    }
    if (language == "fr" || language == "pt") return a <= 1 ? "one" : "other";
    if (language == "ja" || language == "ko" || language == "id" || language == "tr" || language == "zh") return "other";
    return a == 1 ? "one" : "other";
}

std::string I18n::decimalSeparator(std::string_view language) {
    if (language == "tr" || language == "de" || language == "es" || language == "fr" ||
        language == "pt" || language == "ru" || language == "uk" || language == "id") {
        return ",";
    }
    return ".";
}

std::string I18n::monthName(std::string_view language, int month1to12) {
    if (month1to12 < 1 || month1to12 > 12) return {};
    const int idx = month1to12 - 1;
    static constexpr const char* kEn[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"};
    static constexpr const char* kTr[12] = {
        "Ocak", "\u015eubat", "Mart", "Nisan", "May\u0131s", "Haziran",
        "Temmuz", "A\u011fustos", "Eyl\u00fcl", "Ekim", "Kas\u0131m", "Aral\u0131k"};
    static constexpr const char* kDe[12] = {
        "Januar", "Februar", "M\u00e4rz", "April", "Mai", "Juni",
        "Juli", "August", "September", "Oktober", "November", "Dezember"};
    static constexpr const char* kEs[12] = {
        "enero", "febrero", "marzo", "abril", "mayo", "junio",
        "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"};
    static constexpr const char* kFr[12] = {
        "janvier", "f\u00e9vrier", "mars", "avril", "mai", "juin",
        "juillet", "ao\u00fbt", "septembre", "octobre", "novembre", "d\u00e9cembre"};
    static constexpr const char* kPt[12] = {
        "janeiro", "fevereiro", "mar\u00e7o", "abril", "maio", "junho",
        "julho", "agosto", "setembro", "outubro", "novembro", "dezembro"};
    static constexpr const char* kRu[12] = {
        "\u044f\u043d\u0432\u0430\u0440\u044f", "\u0444\u0435\u0432\u0440\u0430\u043b\u044f", "\u043c\u0430\u0440\u0442\u0430",
        "\u0430\u043f\u0440\u0435\u043b\u044f", "\u043c\u0430\u044f", "\u0438\u044e\u043d\u044f",
        "\u0438\u044e\u043b\u044f", "\u0430\u0432\u0433\u0443\u0441\u0442\u0430", "\u0441\u0435\u043d\u0442\u044f\u0431\u0440\u044f",
        "\u043e\u043a\u0442\u044f\u0431\u0440\u044f", "\u043d\u043e\u044f\u0431\u0440\u044f", "\u0434\u0435\u043a\u0430\u0431\u0440\u044f"};
    static constexpr const char* kUk[12] = {
        "\u0441\u0456\u0447\u043d\u044f", "\u043b\u044e\u0442\u043e\u0433\u043e", "\u0431\u0435\u0440\u0435\u0437\u043d\u044f",
        "\u043a\u0432\u0456\u0442\u043d\u044f", "\u0442\u0440\u0430\u0432\u043d\u044f", "\u0447\u0435\u0440\u0432\u043d\u044f",
        "\u043b\u0438\u043f\u043d\u044f", "\u0441\u0435\u0440\u043f\u043d\u044f", "\u0432\u0435\u0440\u0435\u0441\u043d\u044f",
        "\u0436\u043e\u0432\u0442\u043d\u044f", "\u043b\u0438\u0441\u0442\u043e\u043f\u0430\u0434\u0430", "\u0433\u0440\u0443\u0434\u043d\u044f"};
    static constexpr const char* kId[12] = {
        "Januari", "Februari", "Maret", "April", "Mei", "Juni",
        "Juli", "Agustus", "September", "Oktober", "November", "Desember"};
    static constexpr const char* kJa[12] = {
        "1\u6708", "2\u6708", "3\u6708", "4\u6708", "5\u6708", "6\u6708",
        "7\u6708", "8\u6708", "9\u6708", "10\u6708", "11\u6708", "12\u6708"};
    static constexpr const char* kKo[12] = {
        "1\uc6d4", "2\uc6d4", "3\uc6d4", "4\uc6d4", "5\uc6d4", "6\uc6d4",
        "7\uc6d4", "8\uc6d4", "9\uc6d4", "10\uc6d4", "11\uc6d4", "12\uc6d4"};
    static constexpr const char* kZh[12] = {
        "1\u6708", "2\u6708", "3\u6708", "4\u6708", "5\u6708", "6\u6708",
        "7\u6708", "8\u6708", "9\u6708", "10\u6708", "11\u6708", "12\u6708"};

    if (language == "tr") return kTr[idx];
    if (language == "de") return kDe[idx];
    if (language == "es") return kEs[idx];
    if (language == "fr") return kFr[idx];
    if (language == "pt") return kPt[idx];
    if (language == "ru") return kRu[idx];
    if (language == "uk") return kUk[idx];
    if (language == "id") return kId[idx];
    if (language == "ja") return kJa[idx];
    if (language == "ko") return kKo[idx];
    if (language == "zh") return kZh[idx];
    return kEn[idx];
}

std::string I18n::formatNumber(std::string_view language, double value, int decimals) {
    decimals = std::clamp(decimals, 0, 6);
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    std::string out(buf);
    const std::string sep = decimalSeparator(language);
    if (sep != ".") {
        if (const auto dot = out.find('.'); dot != std::string::npos) {
            out.replace(dot, 1, sep);
        }
    }
    return out;
}

std::string I18n::longDate(std::string_view language, int year, int month1to12, int day) {
    return toUtf8(formatDate(language, year, month1to12, day, false, -1));
}

std::wstring I18n::monthNameW(std::string_view language, int month1to12) {
    if (month1to12 < 1 || month1to12 > 12) return {};
    return findDateData(language).months[month1to12 - 1];
}

std::wstring I18n::weekdayShort(std::string_view language, int weekday0SunTo6Sat) {
    if (weekday0SunTo6Sat < 0 || weekday0SunTo6Sat > 6) return {};
    return findDateData(language).weekdays[weekday0SunTo6Sat];
}

std::wstring I18n::formatDate(std::string_view language, int year, int month1to12, int day,
                              bool includeWeekday, int weekday0SunTo6Sat) {
    if (month1to12 < 1 || month1to12 > 12) return std::to_wstring(year);
    const DateData& d = findDateData(language);
    const std::wstring m = d.months[month1to12 - 1];
    std::wstring core;
    if (language == "ja" || language == "zh") {
        core = std::to_wstring(year) + L"\u5e74" + std::to_wstring(month1to12) + L"\u6708" + std::to_wstring(day) + L"\u65e5";
    } else if (language == "ko") {
        core = std::to_wstring(year) + L"\ub144 " + m + L" " + std::to_wstring(day) + L"\uc77c";
    } else if (language == "de") {
        core = std::to_wstring(day) + L". " + m + L" " + std::to_wstring(year);
    } else if (language == "es" || language == "pt") {
        core = std::to_wstring(day) + L" de " + m + L" de " + std::to_wstring(year);
    } else if (language == "ru") {
        core = std::to_wstring(day) + L" " + m + L" " + std::to_wstring(year) + L" \u0433.";
    } else if (language == "uk") {
        core = std::to_wstring(day) + L" " + m + L" " + std::to_wstring(year) + L" \u0440.";
    } else if (language == "tr" || language == "fr" || language == "id") {
        core = std::to_wstring(day) + L" " + m + L" " + std::to_wstring(year);
    } else {
        core = m + L" " + std::to_wstring(day) + L", " + std::to_wstring(year);
    }
    if (includeWeekday) {
        const int wd = (weekday0SunTo6Sat >= 0 && weekday0SunTo6Sat <= 6)
                           ? weekday0SunTo6Sat
                           : dayOfWeekSun0(year, month1to12, day);
        const std::wstring wname = d.weekdays[wd];
        if (language == "ja" || language == "zh" || language == "ko") return core + L" (" + wname + L")";
        if (language == "tr" || language == "ru" || language == "uk") return core + L" " + wname;
        return wname + L", " + core;
    }
    return core;
}

std::wstring I18n::formatRelativeTime(std::string_view language, long long eventUnixSec, long long nowUnixSec) {
    const long long delta = nowUnixSec - eventUnixSec;
    if (delta < 60) {
        if (language == "tr") return L"\u015fimdi";
        if (language == "de") return L"gerade eben";
        if (language == "es") return L"ahora mismo";
        if (language == "fr") return L"\u00e0 l'instant";
        if (language == "pt") return L"agora mesmo";
        if (language == "ru") return L"\u0442\u043e\u043b\u044c\u043a\u043e \u0447\u0442\u043e";
        if (language == "uk") return L"\u0449\u043e\u0439\u043d\u043e";
        if (language == "id") return L"baru saja";
        if (language == "ja") return L"\u305f\u3063\u305f\u4eca";
        if (language == "ko") return L"\ubc29\uae08 \uc804";
        if (language == "zh") return L"\u521a\u521a";
        return L"just now";
    }
    if (delta < 3600) {
        const long long n = delta / 60;
        const std::wstring ns = std::to_wstring(n);
        if (language == "tr") return ns + L" dk \u00f6nce";
        if (language == "de") return L"vor " + ns + L" Min.";
        if (language == "es") return L"hace " + ns + L" min";
        if (language == "fr") return L"il y a " + ns + L" min";
        if (language == "pt") return L"h\u00e1 " + ns + L" min";
        if (language == "ru") return ns + L" \u043c\u0438\u043d \u043d\u0430\u0437\u0430\u0434";
        if (language == "uk") return ns + L" \u0445\u0432 \u0442\u043e\u043c\u0443";
        if (language == "id") return ns + L" mnt lalu";
        if (language == "ja") return ns + L"\u5206\u524d";
        if (language == "ko") return ns + L"\ubd84 \uc804";
        if (language == "zh") return ns + L"\u5206\u949f\u524d";
        return ns + L"m ago";
    }
    if (delta < 86400) {
        const long long n = delta / 3600;
        const std::wstring ns = std::to_wstring(n);
        if (language == "tr") return ns + L" sa \u00f6nce";
        if (language == "de") return L"vor " + ns + L" Std.";
        if (language == "es") return L"hace " + ns + L" h";
        if (language == "fr") return L"il y a " + ns + L" h";
        if (language == "pt") return L"h\u00e1 " + ns + L" h";
        if (language == "ru") return ns + L" \u0447 \u043d\u0430\u0437\u0430\u0434";
        if (language == "uk") return ns + L" \u0433\u043e\u0434 \u0442\u043e\u043c\u0443";
        if (language == "id") return ns + L" jam lalu";
        if (language == "ja") return ns + L"\u6642\u9593\u524d";
        if (language == "ko") return ns + L"\uc2dc\uac04 \uc804";
        if (language == "zh") return ns + L"\u5c0f\u65f6\u524d";
        return ns + L"h ago";
    }
    if (delta < 86400LL * 30) {
        const long long n = delta / 86400;
        const std::wstring ns = std::to_wstring(n);
        if (language == "tr") return ns + L" g \u00f6nce";
        if (language == "de") return L"vor " + ns + L" Tg.";
        if (language == "es") return L"hace " + ns + L" d";
        if (language == "fr") return L"il y a " + ns + L" j";
        if (language == "pt") return L"h\u00e1 " + ns + L" d";
        if (language == "ru") return ns + L" \u0434\u043d. \u043d\u0430\u0437\u0430\u0434";
        if (language == "uk") return ns + L" \u0434\u043d. \u0442\u043e\u043c\u0443";
        if (language == "id") return ns + L" hari lalu";
        if (language == "ja") return ns + L"\u65e5\u524d";
        if (language == "ko") return ns + L"\uc77c \uc804";
        if (language == "zh") return ns + L"\u5929\u524d";
        return ns + L"d ago";
    }
    std::time_t tt = static_cast<std::time_t>(eventUnixSec);
    std::tm tmv{};
    gmtime_s(&tmv, &tt);
    return formatDate(language, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, false, tmv.tm_wday);
}

std::wstring I18n::countryName(std::string_view language, std::string_view isoAlpha2,
                               std::string_view fallbackEnglish) {
    std::string code(isoAlpha2);
    for (char& ch : code) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (code.size() == 2) {
        std::wstring langTag = L"en";
        if (language == "tr") langTag = L"tr";
        else if (language == "de") langTag = L"de";
        else if (language == "es") langTag = L"es";
        else if (language == "fr") langTag = L"fr";
        else if (language == "pt") langTag = L"pt";
        else if (language == "ru") langTag = L"ru";
        else if (language == "uk") langTag = L"uk";
        else if (language == "id") langTag = L"id";
        else if (language == "ja") langTag = L"ja";
        else if (language == "ko") langTag = L"ko";
        else if (language == "zh") langTag = L"zh-Hans";
        const std::wstring localeTag = langTag + L"-" + toWide(code);
        wchar_t buf[128]{};
        if (::GetLocaleInfoEx(localeTag.c_str(), LOCALE_SNATIVECOUNTRYNAME, buf, 128) > 0 && buf[0] != 0 &&
            std::wcsncmp(buf, L"Unknown Region", 14) != 0) {
            return std::wstring(buf);
        }
        // Fallback table for cross-language pairs where Windows GetLocaleInfoEx returns "Unknown Region (XX)".
        struct LocalizedRegion {
            const char* iso;
            const wchar_t* en;
            const wchar_t* tr;
            const wchar_t* de;
            const wchar_t* es;
            const wchar_t* fr;
            const wchar_t* pt;
            const wchar_t* ru;
            const wchar_t* uk;
            const wchar_t* id;
            const wchar_t* ja;
            const wchar_t* ko;
            const wchar_t* zh;
        };
        static constexpr LocalizedRegion kRegions[] = {
            {"US", L"United States", L"ABD", L"Vereinigte Staaten", L"Estados Unidos", L"\u00c9tats-Unis",
             L"Estados Unidos", L"\u0421\u0428\u0410", L"\u0421\u0428\u0410", L"Amerika Serikat",
             L"\u30a2\u30e1\u30ea\u30ab", L"\ubbf8\uad6d", L"\u7f8e\u56fd"},
            {"JP", L"Japan", L"Japonya", L"Japan", L"Jap\u00f3n", L"Japon",
             L"Jap\u00e3o", L"\u042f\u043f\u043e\u043d\u0438\u044f", L"\u042f\u043f\u043e\u043d\u0456\u044f",
             L"Jepang", L"\u65e5\u672c", L"\uc77c\ubcf8", L"\u65e5\u672c"},
            {"GB", L"United Kingdom", L"Birle\u015fik Krall\u0131k", L"Vereinigtes K\u00f6nigreich",
             L"Reino Unido", L"Royaume-Uni", L"Reino Unido",
             L"\u0412\u0435\u043b\u0438\u043a\u043e\u0431\u0440\u0438\u0442\u0430\u043d\u0438\u044f",
             L"\u0412\u0435\u043b\u0438\u043a\u0430 \u0411\u0440\u0438\u0442\u0430\u043d\u0456\u044f",
             L"Inggris", L"\u30a4\u30ae\u30ea\u30b9", L"\uc601\uad6d", L"\u82f1\u56fd"},
            {"DE", L"Germany", L"Almanya", L"Deutschland", L"Alemania", L"Allemagne",
             L"Alemanha", L"\u0413\u0435\u0440\u043c\u0430\u043d\u0438\u044f",
             L"\u041d\u0456\u043c\u0435\u0447\u0447\u0438\u043d\u0430", L"Jerman",
             L"\u30c9\u30a4\u30c4", L"\ub3c5\uc77c", L"\u5fb7\u56fd"},
            {"FR", L"France", L"Fransa", L"Frankreich", L"Francia", L"France",
             L"Fran\u00e7a", L"\u0424\u0440\u0430\u043d\u0446\u0438\u044f",
             L"\u0424\u0440\u0430\u043d\u0446\u0456\u044f", L"Prancis",
             L"\u30d5\u30e9\u30f3\u30b9", L"\ud504\ub791\uc2a4", L"\u6cd5\u56fd"},
            {"ES", L"Spain", L"\u0130spanya", L"Spanien", L"Espa\u00f1a", L"Espagne",
             L"Espanha", L"\u0418\u0441\u043f\u0430\u043d\u0438\u044f",
             L"\u0406\u0441\u043f\u0430\u043d\u0456\u044f", L"Spanyol",
             L"\u30b9\u30da\u30a4\u30f3", L"\uc2a4\ud398\uc778", L"\u897f\u73ed\u7259"},
            {"PT", L"Portugal", L"Portekiz", L"Portugal", L"Portugal", L"Portugal",
             L"Portugal", L"\u041f\u043e\u0440\u0442\u0443\u0433\u0430\u043b\u0438\u044f",
             L"\u041f\u043e\u0440\u0442\u0443\u0433\u0430\u043b\u0456\u044f", L"Portugal",
             L"\u30dd\u30eb\u30c8\u30ac\u30eb", L"\ud3ec\ub974\ud22c\uac08", L"\u8461\u8404\u7259"},
            {"BR", L"Brazil", L"Brezilya", L"Brasilien", L"Brasil", L"Br\u00e9sil",
             L"Brasil", L"\u0411\u0440\u0430\u0437\u0438\u043b\u0438\u044f",
             L"\u0411\u0440\u0430\u0437\u0438\u043b\u0456\u044f", L"Brasil",
             L"\u30d6\u30e9\u30b8\u30eb", L"\ube0c\ub77c\uc9c8", L"\u5df4\u897f"},
            {"TR", L"T\u00fcrkiye", L"T\u00fcrkiye", L"T\u00fcrkei", L"Turqu\u00eda", L"Turquie",
             L"Turquia", L"\u0422\u0443\u0440\u0446\u0438\u044f",
             L"\u0422\u0443\u0440\u0435\u0447\u0447\u0438\u043d\u0430", L"Turki",
             L"\u30c8\u30eb\u30b3", L"\ud280\ub974\ud0a4\uc608", L"\u571f\u8033\u5176"},
            {"CN", L"China", L"\u00c7in", L"China", L"China", L"Chine",
             L"China", L"\u041a\u0438\u0442\u0430\u0439", L"\u041a\u0438\u0442\u0430\u0439",
             L"Tiongkok", L"\u4e2d\u56fd", L"\uc911\uad6d", L"\u4e2d\u56fd"},
            {"RU", L"Russia", L"Rusya", L"Russland", L"Rusia", L"Russie",
             L"R\u00fassia", L"\u0420\u043e\u0441\u0441\u0438\u044f",
             L"\u0420\u043e\u0441\u0456\u044f", L"Rusia",
             L"\u30ed\u30b7\u30a2", L"\ub7ec\uc2dc\uc544", L"\u4fc4\u7f57\u65af"},
            {"UA", L"Ukraine", L"Ukrayna", L"Ukraine", L"Ucrania", L"Ukraine",
             L"Ucr\u00e2nia", L"\u0423\u043a\u0440\u0430\u0438\u043d\u0430",
             L"\u0423\u043a\u0440\u0430\u0457\u043d\u0430", L"Ukraina",
             L"\u30a6\u30af\u30e9\u30a4\u30ca", L"\uc6b0\ud06c\ub77c\uc774\ub098", L"\u4e4c\u514b\u5170"},
            {"ID", L"Indonesia", L"Endonezya", L"Indonesien", L"Indonesia", L"Indon\u00e9sie",
             L"Indon\u00e9sia", L"\u0418\u043d\u0434\u043e\u043d\u0435\u0437\u0438\u044f",
             L"\u0406\u043d\u0434\u043e\u043d\u0435\u0437\u0456\u044f", L"Indonesia",
             L"\u30a4\u30f3\u30c9\u30cd\u30b7\u30a2", L"\uc778\ub3c4\ub124\uc2dc\uc544", L"\u5370\u5ea6\u5c3c\u897f\u4e9a"},
            {"KR", L"South Korea", L"G\u00fcney Kore", L"S\u00fcdkorea", L"Corea del Sur", L"Cor\u00e9e du Sud",
             L"Coreia do Sul", L"\u042e\u0436\u043d\u0430\u044f \u041a\u043e\u0440\u0435\u044f",
             L"\u041f\u0456\u0432\u0434\u0435\u043d\u043d\u0430 \u041a\u043e\u0440\u0435\u044f",
             L"Korea Selatan", L"\u97d3\u56fd", L"\ub300\ud55c\ubbfc\uad6d", L"\u97e9\u56fd"},
            {"IT", L"Italy", L"\u0130talya", L"Italien", L"Italia", L"Italie",
             L"It\u00e1lia", L"\u0418\u0442\u0430\u043b\u0438\u044f",
             L"\u0406\u0442\u0430\u043b\u0456\u044f", L"Italia",
             L"\u30a4\u30bf\u30ea\u30a2", L"\uc774\ud0c8\ub9ac\uc544", L"\u610f\u5927\u5229"},
            {"CA", L"Canada", L"Kanada", L"Kanada", L"Canad\u00e1", L"Canada",
             L"Canad\u00e1", L"\u041a\u0430\u043d\u0430\u0434\u0430",
             L"\u041a\u0430\u043d\u0430\u0434\u0430", L"Kanada",
             L"\u30ab\u30ca\u30c0", L"\uce90\ub098\ub2e4", L"\u52a0\u62ff\u5927"},
            {"AU", L"Australia", L"Avustralya", L"Australien", L"Australia", L"Australie",
             L"Austr\u00e1lia", L"\u0410\u0432\u0441\u0442\u0440\u0430\u043b\u0438\u044f",
             L"\u0410\u0432\u0441\u0442\u0440\u0430\u043b\u0456\u044f", L"Australia",
             L"\u30aa\u30fc\u30b9\u30c8\u30e9\u30ea\u30a2", L"\ud638\uc8fc", L"\u6fb3\u5927\u5229\u4e9a"},
            {"IN", L"India", L"Hindistan", L"Indien", L"India", L"Inde",
             L"\u00cdndia", L"\u0418\u043d\u0434\u0438\u044f",
             L"\u0406\u043d\u0434\u0456\u044f", L"India",
             L"\u30a4\u30f3\u30c9", L"\uc778\ub3c4", L"\u5370\u5ea6"},
            {"MX", L"Mexico", L"Meksika", L"Mexiko", L"M\u00e9xico", L"Mexique",
             L"M\u00e9xico", L"\u041c\u0435\u043a\u0441\u0438\u043a\u0430",
             L"\u041c\u0435\u043a\u0441\u0438\u043a\u0430", L"Meksiko",
             L"\u30e1\u30ad\u30b7\u30b3", L"\uba55\uc2dc\ucf54", L"\u58a8\u897f\u54e5"},
            {"NL", L"Netherlands", L"Hollanda", L"Niederlande", L"Pa\u00edses Bajos", L"Pays-Bas",
             L"Pa\u00edses Baixos", L"\u041d\u0438\u0434\u0435\u0440\u043b\u0430\u043d\u0434\u044b",
             L"\u041d\u0456\u0434\u0435\u0440\u043b\u0430\u043d\u0434\u0438", L"Belanda",
             L"\u30aa\u30e9\u30f3\u30c0", L"\ub124\ub35c\ub780\ub4dc", L"\u8377\u5170"},
            {"SE", L"Sweden", L"\u0130sve\u00e7", L"Schweden", L"Suecia", L"Su\u00e8de",
             L"Su\u00e9cia", L"\u0428\u0432\u0435\u0446\u0438\u044f",
             L"\u0428\u0432\u0435\u0446\u0456\u044f", L"Swedia",
             L"\u30b9\u30a6\u30a7\u30fc\u30c7\u30f3", L"\uc2a4\uc6e8\ub374", L"\u745e\u5178"},
            {"PL", L"Poland", L"Polonya", L"Polen", L"Polonia", L"Pologne",
             L"Pol\u00f4nia", L"\u041f\u043e\u043b\u044c\u0448\u0430",
             L"\u041f\u043e\u043b\u044c\u0449\u0430", L"Polandia",
             L"\u30dd\u30fc\u30e9\u30f3\u30c9", L"\ud3f4\ub780\ub4dc", L"\u6ce2\u5170"},
            {"AR", L"Argentina", L"Arjantin", L"Argentinien", L"Argentina", L"Argentine",
             L"Argentina", L"\u0410\u0440\u0433\u0435\u043d\u0442\u0438\u043d\u0430",
             L"\u0410\u0440\u0433\u0435\u043d\u0442\u0438\u043d\u0430", L"Argentina",
             L"\u30a2\u30eb\u30bc\u30f3\u30c1\u30f3", L"\uc544\ub974\ud5e8\ud2f0\ub098", L"\u963f\u6839\u5ef7"},
            {"CH", L"Switzerland", L"\u0130svi\u00e7re", L"Schweiz", L"Suiza", L"Suisse",
             L"Su\u00ed\u00e7a", L"\u0428\u0432\u0435\u0439\u0446\u0430\u0440\u0438\u044f",
             L"\u0428\u0432\u0435\u0439\u0446\u0430\u0440\u0456\u044f", L"Swiss",
             L"\u30b9\u30a4\u30b9", L"\uc2a4\uc704\uc2a4", L"\u745e\u58eb"},
        };
        for (const auto& r : kRegions) {
            if (code == r.iso) {
                if (language == "tr") return r.tr;
                if (language == "de") return r.de;
                if (language == "es") return r.es;
                if (language == "fr") return r.fr;
                if (language == "pt") return r.pt;
                if (language == "ru") return r.ru;
                if (language == "uk") return r.uk;
                if (language == "id") return r.id;
                if (language == "ja") return r.ja;
                if (language == "ko") return r.ko;
                if (language == "zh") return r.zh;
                return r.en;
            }
        }
        // Final NLS fallback: resolve via the country's primary/neutral English locale if GetLocaleInfoEx fails on cross-pairs.
        const std::wstring enTag = L"en-" + toWide(code);
        if (::GetLocaleInfoEx(enTag.c_str(), LOCALE_SENGCOUNTRY, buf, 128) > 0 && buf[0] != 0 &&
            std::wcsncmp(buf, L"Unknown Region", 14) != 0) {
            return std::wstring(buf);
        }
    }
    if (!fallbackEnglish.empty()) return toWide(fallbackEnglish);
    return toWide(code);
}

void I18n::load(std::string_view languageCode, const fs::path& assetsDir) {
    loadImpl(languageCode, &assetsDir);
}

void I18n::loadEmbedded(std::string_view languageCode) { loadImpl(languageCode, nullptr); }

void I18n::loadImpl(std::string_view languageCode, const fs::path* assetsDir) {
    _configured = std::string(languageCode);
    std::string lang = _configured;
    if (lang.empty()) lang = resolveSystemLanguage();
    if (!isSupported(lang)) lang = "en";
    _current = lang;

    std::map<std::string, std::string, std::less<>> englishStrings;
    std::map<std::string, PluralEntry, std::less<>> englishPlurals;
    auto catalog = [&](std::string_view file, std::map<std::string, std::string, std::less<>>& strings,
                       std::map<std::string, PluralEntry, std::less<>>& plurals) {
        if (assetsDir) {
            loadCatalog(*assetsDir / "i18n" / file, strings, plurals);
        } else {
            std::string resourceName = "i18n/";
            resourceName += file;
            const std::string_view embedded = resources::load(toWide(resourceName));
            if (!embedded.empty()) parseCatalog(embedded, strings, plurals);
        }
    };
    catalog("en.json", englishStrings, englishPlurals);

    std::map<std::string, std::string, std::less<>> englishToKey;
    std::map<std::string, std::string, std::less<>> englishLowerToKey;
    for (const auto& [catalogKey, value] : englishStrings) {
        const std::string branded = applyBrand(value);
        englishToKey.emplace(branded, catalogKey);
        englishToKey.emplace(value, catalogKey);
        englishLowerToKey.emplace(lowercaseAscii(branded), catalogKey);
        englishLowerToKey.emplace(lowercaseAscii(value), catalogKey);
    }

    _strings.clear();
    _plurals.clear();
    _englishToCatalogKey = std::move(englishToKey);
    _englishLowerToCatalogKey = std::move(englishLowerToKey);

    if (lang == "en") {
        _strings = std::move(englishStrings);
        _plurals = std::move(englishPlurals);
    } else if (lang != "tr") {
        catalog(lang + ".json", _strings, _plurals);
        if (_strings.empty()) {   // missing catalog: behave like v0.2.1 (fall back to English)
            _strings = std::move(englishStrings);
            _plurals = std::move(englishPlurals);
        }
    } else {
        // "tr" is virtual: the catalog is keyed by Turkish phrases, so lookups are identity hits.
        _strings = std::move(englishStrings);
        _plurals = std::move(englishPlurals);
    }
}

std::string I18n::tr(std::string_view key) const {
    if (key.empty()) return std::string(key);

    if (_current == "tr") {
        if (_strings.find(key) != _strings.end()) {
            // If key is a Turkish catalog key that exists in en.json, keep Turkish key itself unless
            // it's an OmniTune English->English fallback key (value == key).
            return applyBrand(std::string(key));
        }
        const std::string lower = lowercaseAscii(key);
        const auto& extra = extraEnglishToTurkish();
        if (const auto it = extra.find(lower); it != extra.end()) return it->second;
        if (const auto it = _englishToCatalogKey.find(key); it != _englishToCatalogKey.end())
            return applyBrand(it->second);
        if (const auto it = _englishLowerToCatalogKey.find(lower); it != _englishLowerToCatalogKey.end())
            return applyBrand(it->second);
        return applyBrand(std::string(key));
    }

    if (const auto it = _strings.find(key); it != _strings.end() && !it->second.empty())
        return applyBrand(it->second);

    const std::string lower = lowercaseAscii(key);
    const auto& extra = extraEnglishToTurkish();
    std::string_view catalogKey;
    if (const auto extraIt = extra.find(lower); extraIt != extra.end()) {
        catalogKey = extraIt->second;
    } else if (const auto itExact = _englishToCatalogKey.find(key); itExact != _englishToCatalogKey.end()) {
        catalogKey = itExact->second;
    } else if (const auto itLower = _englishLowerToCatalogKey.find(lower); itLower != _englishLowerToCatalogKey.end()) {
        catalogKey = itLower->second;
    }
    if (!catalogKey.empty()) {
        if (const auto it = _strings.find(catalogKey); it != _strings.end() && !it->second.empty())
            return applyBrand(it->second);
    }
    return applyBrand(std::string(key));
}

std::string I18n::tr(std::string_view key, const std::vector<std::string>& args) const {
    return formatPlaceholders(tr(key), args);
}

std::wstring I18n::trW(std::wstring_view key) const {
    if (key.empty()) return {};
    return toWide(tr(toUtf8(key)));
}

std::wstring I18n::trW(std::wstring_view key, const std::vector<std::wstring>& args) const {
    if (key.empty()) return {};
    std::vector<std::string> uargs;
    uargs.reserve(args.size());
    for (const auto& a : args) uargs.push_back(toUtf8(a));
    return toWide(tr(toUtf8(key), uargs));
}

std::string I18n::plural(std::string_view key, long long count, const std::vector<std::string>& extra) const {
    if (key.empty()) return std::string(key);

    const std::string category = cldrCategory(_current, count);
    std::string templateText;
    if (const auto it = _plurals.find(key); it != _plurals.end())
        templateText = it->second.pick(category);
    else
        templateText = tr(key);

    std::vector<std::string> args;
    args.reserve(extra.size() + 1);
    args.push_back(std::to_string(count));
    args.insert(args.end(), extra.begin(), extra.end());
    return formatPlaceholders(applyBrand(templateText), args);
}

I18n& I18n::get() {
    static I18n instance;
    return instance;
}

} // namespace ot::core
