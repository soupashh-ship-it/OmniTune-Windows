// i18n parity with v0.2.1 src/OmniTune.Core/I18n.cs: the same 11 UI languages (10 JSON catalogs + a virtual
// "tr" served from the Turkish-keyed en.json), CLDR plural categories, "ShadeTube" -> "OmniTune" brand rewriting,
// English->Turkish reverse lookup and {} / {n} placeholder formatting.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct Language {
    std::string code;
    std::string name;
};

struct PluralEntry {
    std::string one, few, many, other;
    std::string pick(std::string_view category) const;
};

class I18n {
public:
    static I18n& get();

    static const std::vector<Language>& supported();
    static std::string resolveSystemLanguage();
    static std::string cldrCategory(std::string_view language, long long count);
    static std::string applyBrand(std::string value);

    // D9-28 + Wave 10E: Locale-aware date, relative time, weekday, month, country & number formatting.
    static std::string decimalSeparator(std::string_view language);
    static std::string monthName(std::string_view language, int month1to12);
    static std::wstring monthNameW(std::string_view language, int month1to12);
    static std::wstring weekdayShort(std::string_view language, int weekday0SunTo6Sat);
    static std::string formatNumber(std::string_view language, double value, int decimals = 1);
    static std::string longDate(std::string_view language, int year, int month1to12, int day);
    static std::wstring formatDate(std::string_view language, int year, int month1to12, int day,
                                   bool includeWeekday = false, int weekday0SunTo6Sat = -1);
    static std::wstring formatRelativeTime(std::string_view language, long long eventUnixSec, long long nowUnixSec);
    static std::wstring countryName(std::string_view language, std::string_view isoAlpha2,
                                    std::string_view fallbackEnglish = {});

    // languageCode empty = follow the OS (v0.2.1 ResolveSystemLanguage); unknown codes fall back to "en".
    void load(std::string_view languageCode, const fs::path& assetsDir);
    // Uses the named i18n RCDATA resources compiled into the executable.
    void loadEmbedded(std::string_view languageCode);

    std::string current() const { return _current; }
    std::string configured() const { return _configured; }
    bool catalogLoaded() const { return !_strings.empty(); }
    std::size_t keyCount() const { return _strings.size(); }
    std::size_t pluralCount() const { return _plurals.size(); }

    std::string tr(std::string_view key) const;
    std::string tr(std::string_view key, const std::vector<std::string>& args) const;
    std::wstring trW(std::wstring_view key) const;
    std::wstring trW(std::wstring_view key, const std::vector<std::wstring>& args) const;
    std::string plural(std::string_view key, long long count, const std::vector<std::string>& extra = {}) const;

    // Exposed for tests: the curated English phrase -> Turkish catalog key map (v0.2.1 ExtraEnToTr).
    static const std::map<std::string, std::string, std::less<>>& extraEnglishToTurkish();

private:
    I18n() = default;
    void loadImpl(std::string_view languageCode, const fs::path* assetsDir);

    std::map<std::string, std::string, std::less<>> _strings;
    std::map<std::string, PluralEntry, std::less<>> _plurals;
    std::map<std::string, std::string, std::less<>> _englishToCatalogKey;
    std::map<std::string, std::string, std::less<>> _englishLowerToCatalogKey;
    std::string _current = "en";
    std::string _configured;
};

inline std::string tr(std::string_view key) { return I18n::get().tr(key); }
inline std::string tr(std::string_view key, const std::vector<std::string>& args) { return I18n::get().tr(key, args); }
inline std::wstring trW(std::wstring_view key) { return I18n::get().trW(key); }
inline std::wstring trW(std::wstring_view key, const std::vector<std::wstring>& args) {
    return I18n::get().trW(key, args);
}

} // namespace ot::core
