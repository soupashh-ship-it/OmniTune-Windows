#pragma once

#include <nlohmann/json.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ot::social::detail {
using nlohmann::json;
inline constexpr std::size_t kMaxMembers = 10;

inline bool validTrackDto(const json& t) {
    if (!t.is_object()) return false;
    for (const char* key : {"id", "videoId", "name"})
        if (t.contains(key) && !t[key].is_string()) return false;
    if (t.contains("durationMs") && (!t["durationMs"].is_number_integer() ||
        t["durationMs"].get<double>() < 0 || t["durationMs"].get<double>() > 2147483647.0)) return false;
    if (t.contains("artists")) {
        if (!t["artists"].is_array() || t["artists"].size() > 100) return false;
        for (const auto& a : t["artists"])
            if (!a.is_object() || (a.contains("id") && !a["id"].is_string()) ||
                (a.contains("name") && !a["name"].is_string())) return false;
    }
    if (t.contains("album")) {
        const auto& a = t["album"];
        if (!a.is_object() || (a.contains("id") && !a["id"].is_string()) ||
            (a.contains("name") && !a["name"].is_string())) return false;
        if (a.contains("images")) {
            if (!a["images"].is_array() || a["images"].size() > 100) return false;
            for (const auto& i : a["images"])
                if (!i.is_object() || (i.contains("url") && !i["url"].is_string()) ||
                    (i.contains("width") && (!i["width"].is_number_integer() || i["width"].get<double>() < 0 || i["width"].get<double>() > 2147483647.0)) ||
                    (i.contains("height") && (!i["height"].is_number_integer() || i["height"].get<double>() < 0 || i["height"].get<double>() > 2147483647.0))) return false;
        }
    }
    return true;
}

inline bool validMessageBody(std::string_view type, const json& b) {
    if (!b.is_object()) return false;
    for (const char* key : {"hostName", "name", "d", "invite", "a", "reason"})
        if (b.contains(key) && (!b[key].is_string() || b[key].get_ref<const std::string&>().size() > 256)) return false;
    if (b.contains("tr") && (!b["tr"].is_string() || b["tr"].get_ref<const std::string&>().size() > 8192)) return false;
    for (const char* key : {"gc", "playing", "away", "ended"})
        if (b.contains(key) && !b[key].is_boolean()) return false;
    for (const char* key : {"posMs", "t"})
        if (b.contains(key) && (!b[key].is_number_integer() || b[key].get<double>() < 0 ||
                               b[key].get<double>() > 1e15)) return false;
    if (b.contains("bans")) {
        if (!b["bans"].is_array() || b["bans"].size() > kMaxMembers) return false;
        for (const auto& v : b["bans"])
            if (!v.is_string() || v.get_ref<const std::string&>().size() > 128) return false;
    }
    if (b.contains("members")) {
        if (!b["members"].is_array() || b["members"].size() > kMaxMembers) return false;
        for (const auto& m : b["members"]) {
            if (!m.is_object()) return false;
            for (const char* key : {"d", "n"})
                if (m.contains(key) && (!m[key].is_string() || m[key].get_ref<const std::string&>().size() > 128))
                    return false;
            for (const char* key : {"o", "h"}) if (m.contains(key) && !m[key].is_boolean()) return false;
        }
    }
    auto validTrackString = [](const json& v) {
        if (!v.is_string() || v.get_ref<const std::string&>().size() > 8192) return false;
        return validTrackDto(json::parse(v.get_ref<const std::string&>(), nullptr, false));
    };
    if (b.contains("cur") && !b["cur"].is_null() && !validTrackString(b["cur"])) return false;
    if (b.contains("q")) {
        if (!b["q"].is_array() || b["q"].size() > 50) return false;
        for (const auto& v : b["q"]) if (!validTrackString(v)) return false;
    }
    if (type == "req" && b.contains("tr") && !validTrackString(b["tr"])) return false;
    return true;
}

template<class Map>
bool acceptReplay(Map& replay, const std::string& sender, uint64_t seq) {
    if (!replay.contains(sender) && replay.size() >= kMaxMembers) return false;
    return replay[sender].accept(seq);
}

} // namespace ot::social::detail
