#include "core/PodcastChapters.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {
namespace {

using Json = nlohmann::json;

std::string_view trim(std::string_view text) {
    const auto whitespace = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!text.empty() && whitespace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && whitespace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

const Json* property(const Json& object, std::string_view name) {
    if (!object.is_object()) return nullptr;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().size() != name.size()) continue;
        bool equal = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(it.key()[i])) !=
                std::tolower(static_cast<unsigned char>(name[i]))) {
                equal = false;
                break;
            }
        }
        if (equal) return &it.value();
    }
    return nullptr;
}

bool parseDecimal(std::string_view text, double& value) {
    text = trim(text);
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(value);
}

bool parseInteger(std::string_view text, int64_t& value) {
    text = trim(text);
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

int64_t milliseconds(double seconds, bool round) {
    const long double value = static_cast<long double>(seconds) * 1000.0L;
    if (value >= static_cast<long double>((std::numeric_limits<int64_t>::max)()))
        return (std::numeric_limits<int64_t>::max)();
    if (value <= static_cast<long double>((std::numeric_limits<int64_t>::min)()))
        return (std::numeric_limits<int64_t>::min)();
    return static_cast<int64_t>(round ? std::nearbyint(value) : value);
}

bool isHttpUrl(std::string_view url) {
    url = trim(url);
    const auto startsWithInsensitive = [url](std::string_view prefix) {
        if (url.size() < prefix.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(url[i])) !=
                std::tolower(static_cast<unsigned char>(prefix[i]))) return false;
        return true;
    };
    std::size_t prefixLength = 0;
    if (startsWithInsensitive("https://")) prefixLength = 8;
    else if (startsWithInsensitive("http://")) prefixLength = 7;
    if (prefixLength == 0) return false;
    const std::string_view authority = url.substr(prefixLength, url.find_first_of("/?#", prefixLength) - prefixLength);
    return !authority.empty() && authority.find('@') == std::string_view::npos;
}

std::string textProperty(const Json& object, std::string_view name) {
    const Json* value = property(object, name);
    return value && value->is_string() ? value->get<std::string>() : std::string{};
}

int64_t numericMilliseconds(const Json* value) {
    if (!value || !value->is_number()) return -1;
    try {
        const double seconds = value->get<double>();
        return std::isfinite(seconds) ? milliseconds(seconds, true) : -1;
    } catch (...) {
        return -1;
    }
}

int64_t chapterStart(const Json& chapter) {
    const Json* value = property(chapter, "startMs");
    if (!value || !value->is_number()) return -1;
    try {
        if (value->is_number_integer()) return value->get<int64_t>();
        const double number = value->get<double>();
        if (!std::isfinite(number) || number < static_cast<double>((std::numeric_limits<int64_t>::min)()) ||
            number > static_cast<double>((std::numeric_limits<int64_t>::max)())) return -1;
        return static_cast<int64_t>(std::nearbyint(number));
    } catch (...) {
        return -1;
    }
}

} // namespace

std::vector<Json> parsePodcastChaptersJson(std::string_view document) {
    std::vector<Json> chapters;
    if (document.empty() || document.size() > 1'048'576) return chapters;
    const Json root = Json::parse(document, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return chapters;
    const Json* entries = property(root, "chapters");
    if (!entries || !entries->is_array()) return chapters;
    chapters.reserve((std::min<std::size_t>)(entries->size(), 1'000));
    for (const Json& entry : *entries) {
        if (chapters.size() >= 1'000) break;
        if (!entry.is_object()) continue;
        const Json* toc = property(entry, "toc");
        if (toc && toc->is_boolean() && !toc->get<bool>()) continue;
        const Json* start = property(entry, "startTime");
        if (!start || !start->is_number()) continue;
        const int64_t startMs = numericMilliseconds(start);
        if (startMs < 0) continue;
        const Json* end = property(entry, "endTime");
        const int64_t endMs = end && end->is_number() ? numericMilliseconds(end) : -1;
        const std::string image = textProperty(entry, "img");
        const std::string url = textProperty(entry, "url");
        chapters.push_back({{"title", textProperty(entry, "title")}, {"startMs", startMs}, {"endMs", endMs},
                            {"imageUrl", isHttpUrl(image) ? Json(image) : Json(nullptr)},
                            {"url", isHttpUrl(url) ? Json(url) : Json(nullptr)}});
    }
    return chapters;
}

void finishPodcastChapters(std::vector<Json>& chapters, int64_t durationMs) {
    std::erase_if(chapters, [](const Json& chapter) { return !chapter.is_object() || chapterStart(chapter) < 0; });
    std::stable_sort(chapters.begin(), chapters.end(), [](const Json& left, const Json& right) {
        return chapterStart(left) < chapterStart(right);
    });
    for (std::size_t index = 1; index < chapters.size();) {
        if (chapterStart(chapters[index]) == chapterStart(chapters[index - 1]))
            chapters.erase(chapters.begin() + static_cast<std::ptrdiff_t>(index));
        else
            ++index;
    }
    for (std::size_t index = 0; index + 1 < chapters.size(); ++index)
        chapters[index]["endMs"] = chapterStart(chapters[index + 1]);
    if (!chapters.empty()) {
        const Json* end = property(chapters.back(), "endMs");
        int64_t endMs = -1;
        if (end && end->is_number()) {
            try { endMs = end->get<int64_t>(); } catch (...) { endMs = -1; }
        }
        if (endMs < 0) chapters.back()["endMs"] = durationMs > 0 ? durationMs : chapterStart(chapters.back()) + 60'000;
    }
    if (chapters.size() == 1 && chapterStart(chapters.front()) == 0) {
        const Json* end = property(chapters.front(), "endMs");
        int64_t endMs = -1;
        if (end && end->is_number()) {
            try { endMs = end->get<int64_t>(); } catch (...) { endMs = -1; }
        }
        if (durationMs <= 0 || endMs >= durationMs - 2'000) chapters.clear();
    }
}

int64_t parsePodcastDurationMs(std::string_view text) {
    text = trim(text);
    if (text.empty()) return 0;
    const std::size_t firstColon = text.find(':');
    if (firstColon == std::string_view::npos) {
        double seconds = 0;
        return parseDecimal(text, seconds) ? milliseconds(seconds, false) : 0;
    }
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t colon = text.find(':', start);
        parts.push_back(text.substr(start, colon == std::string_view::npos ? text.size() - start : colon - start));
        if (colon == std::string_view::npos) break;
        start = colon + 1;
    }
    if (parts.size() != 2 && parts.size() != 3) return 0;
    int64_t first = 0;
    if (!parseInteger(parts[0], first)) return 0;
    int64_t hours = 0;
    int64_t minutes = first;
    if (parts.size() == 3) {
        hours = first;
        if (!parseInteger(parts[1], minutes)) return 0;
    }
    double seconds = 0;
    if (!parseDecimal(parts.back(), seconds)) return 0;
    const long double totalSeconds = static_cast<long double>(hours) * 3'600.0L +
                                     static_cast<long double>(minutes) * 60.0L + seconds;
    if (totalSeconds >= static_cast<long double>((std::numeric_limits<int64_t>::max)()) / 1'000.0L)
        return (std::numeric_limits<int64_t>::max)();
    if (totalSeconds <= static_cast<long double>((std::numeric_limits<int64_t>::min)()) / 1'000.0L)
        return (std::numeric_limits<int64_t>::min)();
    return static_cast<int64_t>(totalSeconds * 1'000.0L);
}

int64_t parsePodcastChapterTimeMs(std::string_view text) {
    text = trim(text);
    if (text.empty()) return 0;
    const std::size_t firstColon = text.find(':');
    if (firstColon == std::string_view::npos) {
        double seconds = 0;
        return parseDecimal(text, seconds) ? milliseconds(seconds, true) : 0;
    }
    const int64_t value = parsePodcastDurationMs(text);
    return value;
}

} // namespace ot::core
