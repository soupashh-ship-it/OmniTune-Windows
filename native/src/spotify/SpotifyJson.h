// Internal non-throwing JSON navigation & catalog extraction helpers shared by SpotifyApi and SpotifySocial.
#pragma once

#include "catalog/Models.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace ot::spotify::detail {

using json = nlohmann::json;

inline const json& at(const json& j, const char* key) {
    static const json null;
    if (j.is_object()) {
        const auto it = j.find(key);
        if (it != j.end()) return *it;
    }
    return null;
}

inline std::string str(const json& j, const char* key) {
    const json& v = at(j, key);
    return v.is_string() ? v.get<std::string>() : std::string{};
}

inline int integer(const json& j, const char* key, int def = 0) {
    const json& v = at(j, key);
    return v.is_number_integer() ? v.get<int>() : def;
}

inline int64_t integer64(const json& j, const char* key, int64_t def = 0) {
    const json& v = at(j, key);
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number()) return static_cast<int64_t>(v.get<double>());
    return def;
}

inline std::vector<catalog::Image> imagesFrom(const json& sources) {
    std::vector<catalog::Image> out;
    if (!sources.is_array()) return out;
    for (const auto& s : sources) {
        catalog::Image im;
        im.url = str(s, "url");
        if (at(s, "width").is_number()) im.width = at(s, "width").get<int>();
        if (at(s, "height").is_number()) im.height = at(s, "height").get<int>();
        if (!im.url.empty()) out.push_back(std::move(im));
    }
    return out;
}

inline std::vector<catalog::ArtistRef> artistRefsFrom(const json& artists) {
    std::vector<catalog::ArtistRef> out;
    const json* items = nullptr;
    if (artists.is_object() && at(artists, "items").is_array()) items = &at(artists, "items");
    else if (artists.is_array()) items = &artists;
    if (!items) return out;
    for (const auto& a : *items) {
        const json& d = at(a, "data").is_object() ? at(a, "data") : a;
        catalog::ArtistRef r;
        r.id = str(d, "uri");
        r.name = str(at(d, "profile"), "name");
        if (r.name.empty()) r.name = str(d, "name");
        if (!r.name.empty()) out.push_back(std::move(r));
    }
    return out;
}

inline std::string dateFrom(const json& date) {
    if (!date.is_object()) return {};
    const std::string iso = str(date, "isoString");
    const std::string precision = str(date, "precision");
    if (iso.size() >= 10) {
        if (precision == "YEAR") return iso.substr(0, 4);
        if (precision == "MONTH") return iso.substr(0, 7);
        return iso.substr(0, 10);
    }
    const int y = integer(date, "year");
    const int m = integer(date, "month");
    const int d = integer(date, "day");
    if (y <= 0) return {};
    char buf[32]{};
    if (m >= 1 && m <= 12 && d >= 1 && d <= 31 && precision != "YEAR" && precision != "MONTH")
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    else if (m >= 1 && m <= 12 && precision != "YEAR")
        std::snprintf(buf, sizeof(buf), "%04d-%02d", y, m);
    else
        std::snprintf(buf, sizeof(buf), "%04d", y);
    return buf;
}

inline int64_t isoToUnix(const std::string& iso) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (iso.size() < 19 || std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    if (y <= 1970 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    const auto days = std::chrono::sys_days(std::chrono::year(y) / std::chrono::month(static_cast<unsigned>(mo)) /
                                            std::chrono::day(static_cast<unsigned>(d)));
    return days.time_since_epoch().count() * 86400LL + h * 3600LL + mi * 60LL + se;
}

inline std::string plainText(std::string_view html) {
    std::string noTags;
    noTags.reserve(html.size());
    bool inTag = false;
    for (char ch : html) {
        if (ch == '<') inTag = true;
        else if (ch == '>') inTag = false;
        else if (!inTag) noTags.push_back(ch);
    }
    const auto replaceAll = [&](std::string& s, std::string_view from, std::string_view to) {
        for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size())
            s.replace(pos, from.size(), to);
    };
    replaceAll(noTags, "&amp;", "&");
    replaceAll(noTags, "&lt;", "<");
    replaceAll(noTags, "&gt;", ">");
    replaceAll(noTags, "&quot;", "\"");
    replaceAll(noTags, "&#x27;", "'");
    replaceAll(noTags, "&#39;", "'");
    replaceAll(noTags, "&nbsp;", " ");

    std::string clean;
    clean.reserve(noTags.size());
    bool space = false;
    for (char ch : noTags) {
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
            if (!clean.empty()) space = true;
            continue;
        }
        if (space) {
            clean.push_back(' ');
            space = false;
        }
        clean.push_back(ch);
    }
    return clean;
}

inline std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                          c == '_' || c == '.' || c == '~';
        if (safe) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

} // namespace ot::spotify::detail
