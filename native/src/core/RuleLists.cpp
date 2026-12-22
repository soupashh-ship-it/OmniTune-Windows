#include "core/RuleLists.h"

#include "core/JsonSafe.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace ot::core {
namespace {
using json = nlohmann::json;

std::string text(const RuleTrack& t, std::string_view field) {
    if (field == "title") return t.title;
    if (field == "artist") return t.artist;
    if (field == "album") return t.album;
    if (field == "key") return t.key;
    if (field == "catalog") return t.catalog;
    if (field == "playlist") {
        std::string out;
        for (const auto& s : t.playlists) { if (!out.empty()) out += ", "; out += s; }
        return out;
    }
    if (field == "genre") {
        std::string out;
        for (const auto& s : t.genres) { if (!out.empty()) out += ", "; out += s; }
        return out;
    }
    return {};
}

double numeric(const RuleTrack& t, std::string_view field) {
    if (field == "year") return t.year;
    if (field == "plays") return t.plays;
    if (field == "skips") return t.skips;
    if (field == "duration") return static_cast<double>(t.durationMs) / 60'000.0;
    if (field == "bpm") return t.bpm;
    if (field == "added" || field == "addedAt") return static_cast<double>(t.addedAtUnix);
    if (field == "likedAt") return static_cast<double>(t.likedAtUnix);
    if (field == "lastPlayed") return static_cast<double>(t.lastPlayedUnix);
    if (field == "firstPlayed") return static_cast<double>(t.firstPlayedUnix);
    return 0.0;
}

bool present(const RuleTrack& t, std::string_view field) {
    if (field == "bpm") return t.bpm > 0.0;
    if (field == "year") return t.year > 0;
    if (field == "duration") return t.durationMs > 0;
    if (field == "added" || field == "addedAt") return t.addedAtUnix > 0;
    if (field == "likedAt") return t.likedAtUnix > 0;
    if (field == "lastPlayed") return t.lastPlayedUnix > 0;
    if (field == "firstPlayed") return t.firstPlayedUnix > 0;
    if (field == "key") return !t.key.empty();
    if (field == "catalog") return !t.catalog.empty();
    const auto value = text(t, field);
    return !value.empty();
}

double parseNumber(std::string_view s, double fallback = 0.0) {
    double value = fallback;
    if (s.empty()) return fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc{} && ptr == s.data() + s.size() && std::isfinite(value) ? value : fallback;
}

int64_t parseDate(std::string_view s, int64_t now) {
    const double n = parseNumber(s, -1.0);
    if (n >= 0) return static_cast<int64_t>(n);
    const int64_t days = static_cast<int64_t>(parseNumber(s, 0.0));
    return days > 0 ? now - days * 86'400 : 0;
}

bool oneRule(const SmartRule& r, const RuleTrack& t, int64_t now) {
    const std::string& f = r.field;
    const std::string& op = r.op;
    const std::string lhs = foldForSearch(text(t, f));
    const std::string rhs = foldForSearch(r.value1);
    if (op == "known") return present(t, f);
    if (op == "unknown") return !present(t, f);
    if (f == "liked" || f == "downloaded" || f == "localFile" || f == "explicit") {
        const bool value = f == "liked" ? t.liked : f == "downloaded" ? t.downloaded : t.localFile;
        return op == "yes" ? value : op == "no" ? !value : false;
    }
    if (op == "contains") return !rhs.empty() && lhs.find(rhs) != std::string::npos;
    if (op == "notContains") return rhs.empty() || lhs.find(rhs) == std::string::npos;
    if (op == "is" || op == "in") return lhs == rhs;
    if (op == "isNot" || op == "notIn") return lhs != rhs;
    if (op == "startsWith") return !rhs.empty() && lhs.rfind(rhs, 0) == 0;
    if (op == "compatible") {
        const std::string key = foldForSearch(t.key);
        return key == rhs || key == foldForSearch(r.value1 + "B") || key == foldForSearch(r.value1 + "A");
    }
    if (op == "never") return numeric(t, f) <= 0;
    if (op == "inLast" || op == "notInLast" || op == "before" || op == "after") {
        const int64_t value = static_cast<int64_t>(numeric(t, f));
        const int64_t boundary = parseDate(r.value1, now);
        bool result = op == "inLast" ? value > 0 && value >= boundary
                    : op == "notInLast" ? value == 0 || value < boundary
                    : op == "before" ? value > 0 && value < boundary
                                      : value > 0 && value > boundary;
        return result;
    }
    const double a = numeric(t, f);
    const double b = parseNumber(r.value1, std::numeric_limits<double>::quiet_NaN());
    const double c = parseNumber(r.value2, std::numeric_limits<double>::quiet_NaN());
    if (std::isnan(b)) return false;
    if (op == "eq") return a == b;
    if (op == "ne") return a != b;
    if (op == "lt") return a < b;
    if (op == "gt") return a > b;
    if (op == "between") return !std::isnan(c) && a >= (std::min)(b, c) && a <= (std::max)(b, c);
    return false;
}

bool groupMatches(const SmartRuleGroup& g, const RuleTrack& t, int64_t now) {
    if (g.rules.empty()) return true;
    return g.matchAny ? std::any_of(g.rules.begin(), g.rules.end(), [&](const auto& r) { return oneRule(r,t,now); })
                      : std::all_of(g.rules.begin(), g.rules.end(), [&](const auto& r) { return oneRule(r,t,now); });
}

json toJson(const SmartRule& r) { return {{"field",r.field},{"operator",r.op},{"value1",r.value1},{"value2",r.value2}}; }
json toJson(const SmartRuleGroup& g) {
    json rules = json::array(); for (const auto& r : g.rules) rules.push_back(toJson(r));
    return {{"matchAny",g.matchAny},{"rules",std::move(rules)}};
}
json toJson(const SmartRuleList& l) {
    json rules = json::array(), groups = json::array(), sources = l.sources;
    for (const auto& r : l.rules) rules.push_back(toJson(r));
    for (const auto& g : l.groups) groups.push_back(toJson(g));
    return {{"id",l.id},{"name",l.name},{"matchAll",l.matchAll},{"matchAny",!l.matchAll},
            {"limit",l.limit},{"limitKind",l.limitKind},
            {"sortBy",l.sortBy},{"descending",l.descending},{"sources",std::move(sources)},
            {"rules",std::move(rules)},{"groups",std::move(groups)},{"lastCount",l.lastCount},{"lastMs",l.lastMs}};
}

SmartRule readRule(const json& j) {
    SmartRule r;
    if (!j.is_object()) return r;
    r.field = jsonStr(j, "field", r.field);
    r.op = jsonStr(j, "operator", jsonStr(j, "op", r.op));
    r.value1 = jsonStr(j, "value1", jsonStr(j, "value", r.value1));
    r.value2 = jsonStr(j, "value2");
    return r;
}

SmartRuleList readList(const json& j) {
    SmartRuleList l;
    l.id = jsonStr(j, "id");
    l.name = jsonStr(j, "name", l.name);
    l.matchAll = j.contains("matchAny") ? !jsonBool(j, "matchAny", false) : jsonBool(j, "matchAll", true);
    l.limit = std::clamp(jsonInt(j, "limit", l.limit), 0, 10000);
    l.limitKind = jsonStr(j, "limitKind", l.limitKind);
    l.sortBy = jsonStr(j, "sortBy", l.sortBy);
    l.descending = jsonBool(j, "descending", true);
    if (const auto src = j.find("sources"); src != j.end() && src->is_array()) {
        l.sources.clear();
        for (const auto& s : *src) {
            if (s.is_string()) l.sources.push_back(s.get<std::string>());
        }
    }
    l.lastCount = jsonInt(j, "lastCount", 0);
    l.lastMs = jsonInt64(j, "lastMs", 0);
    if (j.contains("rules") && j["rules"].is_array()) for (const auto& r : j["rules"]) l.rules.push_back(readRule(r));
    if (j.contains("groups") && j["groups"].is_array()) for (const auto& source : j["groups"]) {
        if (!source.is_object()) continue;
        SmartRuleGroup g; g.matchAny = jsonBool(source, "matchAny", false);
        if (source.contains("rules") && source["rules"].is_array())
            for (const auto& r : source["rules"]) g.rules.push_back(readRule(r));
        l.groups.push_back(std::move(g));
    }
    return l;
}
}

bool matches(const SmartRuleList& list, const RuleTrack& track, int64_t nowUnix) {
    if (!list.sources.empty() && !track.sources.empty()) {
        const bool sourceMatch = std::any_of(list.sources.begin(), list.sources.end(), [&](const auto& allowed) {
            const std::string folded = foldForSearch(allowed);
            return std::any_of(track.sources.begin(), track.sources.end(), [&](const auto& source) {
                return foldForSearch(source) == folded;
            });
        });
        if (!sourceMatch) return false;
    }
    if (nowUnix <= 0) nowUnix = nowUnixSeconds();
    std::vector<SmartRuleGroup> groups = list.groups;
    if (groups.empty() && !list.rules.empty()) groups.push_back({!list.matchAll, list.rules});
    std::erase_if(groups, [](const auto& g) { return g.rules.empty(); });
    if (groups.empty()) return true;
    return list.matchAll
        ? std::all_of(groups.begin(), groups.end(), [&](const auto& g) { return groupMatches(g, track, nowUnix); })
        : std::any_of(groups.begin(), groups.end(), [&](const auto& g) { return groupMatches(g, track, nowUnix); });
}

std::vector<RuleTrack> evaluate(const SmartRuleList& list, std::vector<RuleTrack> pool, int64_t nowUnix) {
    std::erase_if(pool, [&](const auto& track) { return !matches(list, track, nowUnix); });
    const std::string sort = list.sortBy;
    std::stable_sort(pool.begin(), pool.end(), [&](const auto& a, const auto& b) {
        int cmp = 0;
        if (sort == "title") cmp = foldForSearch(a.title).compare(foldForSearch(b.title));
        else if (sort == "artist") cmp = foldForSearch(a.artist).compare(foldForSearch(b.artist));
        else if (sort == "album") cmp = foldForSearch(a.album).compare(foldForSearch(b.album));
        else if (sort == "year") cmp = (a.year > b.year) - (a.year < b.year);
        else if (sort == "plays") cmp = (a.plays > b.plays) - (a.plays < b.plays);
        else if (sort == "duration") cmp = (a.durationMs > b.durationMs) - (a.durationMs < b.durationMs);
        else if (sort == "bpm") cmp = (a.bpm > b.bpm) - (a.bpm < b.bpm);
        else cmp = (a.addedAtUnix > b.addedAtUnix) - (a.addedAtUnix < b.addedAtUnix);
        return list.descending ? cmp > 0 : cmp < 0;
    });
    if (list.limitKind == "songs" && list.limit > 0 && pool.size() > static_cast<std::size_t>(list.limit))
        pool.resize(static_cast<std::size_t>(list.limit));
    if (list.limitKind == "minutes" && list.limit > 0) {
        int64_t sum = 0;
        std::erase_if(pool, [&](const auto& item) {
            if (sum >= static_cast<int64_t>(list.limit) * 60'000) return true;
            sum += item.durationMs > 0 ? item.durationMs : 210'000;
            return false;
        });
    }
    return pool;
}

std::string exportJson(const std::vector<SmartRuleList>& lists) {
    json out = json::array(); for (const auto& list : lists) out.push_back(toJson(list));
    return out.dump(2);
}

std::string exportJson(const SmartRuleList& list) {
    json out = {{"omnitune.rulelist", 1}, {"name", list.name}, {"matchAny", !list.matchAll},
                {"limitKind", list.limitKind}, {"limit", list.limit}, {"sortBy", list.sortBy},
                {"descending", list.descending}, {"sources", list.sources}};
    json groups = json::array();
    auto writeGroup = [&](const SmartRuleGroup& g) {
        json rules = json::array();
        for (const auto& r : g.rules)
            rules.push_back({{"field",r.field},{"op",r.op},{"value",r.value1},{"value2",r.value2}});
        groups.push_back({{"matchAny",g.matchAny},{"rules",std::move(rules)}});
    };
    if (!list.groups.empty()) for (const auto& group : list.groups) writeGroup(group);
    else if (!list.rules.empty()) writeGroup({!list.matchAll, list.rules});
    out["groups"] = std::move(groups);
    return out.dump(2);
}

bool importJson(std::string_view source, std::vector<SmartRuleList>& lists, std::string* error) {
    try {
        json parsed = json::parse(source);
        std::vector<SmartRuleList> result;
        const auto append = [&](const json& row) {
            if (!row.is_object()) return;
            const bool omnituneRule = row.contains("omnitune.rulelist");
            const bool legacyRule = row.contains("shadetube.rulelist");
            if (!omnituneRule && !legacyRule && !row.contains("groups") && !row.contains("rules")) return;
            if (omnituneRule && (!row["omnitune.rulelist"].is_number_integer() ||
                                 row["omnitune.rulelist"].get<int>() != 1))
                throw std::runtime_error("Unsupported rule list schema version.");
            if (legacyRule && (!row["shadetube.rulelist"].is_number_integer() ||
                               row["shadetube.rulelist"].get<int>() != 1))
                throw std::runtime_error("Unsupported rule list schema version.");
            auto item = readList(row);
            if (item.id.empty()) item.id = "imported-" + std::to_string(result.size() + 1);
            if (item.name.empty()) item.name = "Imported Rule Playlist";
            result.push_back(std::move(item));
        };
        if (parsed.is_array()) {
            for (const auto& row : parsed) append(row);
        } else if (parsed.is_object()) {
            append(parsed);
        } else {
            if (error) *error = "Expected a rule list object or an array of lists.";
            return false;
        }
        if (result.empty()) {
            if (error) *error = "No compatible rule lists were found.";
            return false;
        }
        lists = std::move(result);
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    }
}

bool load(const std::filesystem::path& path, std::vector<SmartRuleList>& lists, std::string* error) {
    const auto content = readFileUtf8(path);
    if (!content) { lists.clear(); return true; }
    return importJson(*content, lists, error);
}

bool save(const std::filesystem::path& path, const std::vector<SmartRuleList>& lists, std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec || !writeFileUtf8(path, exportJson(lists))) {
        if (error) *error = ec ? ec.message() : "Could not atomically write rule lists.";
        return false;
    }
    return true;
}

SmartRuleList makeDefault(std::string id, std::string name) {
    SmartRuleList list;
    list.id = std::move(id); list.name = std::move(name);
    list.groups.push_back({false, {{"plays", "gt", "2", ""}}});
    return list;
}

} // namespace ot::core
