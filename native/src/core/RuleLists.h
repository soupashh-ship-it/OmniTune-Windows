#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct SmartRule {
    std::string field = "plays";
    std::string op = "lt";
    std::string value1 = "10";
    std::string value2;
};

struct SmartRuleGroup {
    bool matchAny = false;
    std::vector<SmartRule> rules;
};

struct SmartRuleList {
    std::string id;
    std::string name = "New Rule Playlist";
    bool matchAll = true;
    int limit = 100;
    std::string limitKind = "songs";
    std::string sortBy = "addedAt";
    bool descending = true;
    std::vector<std::string> sources = {"liked", "playlists", "albums", "local", "downloads", "history"};
    std::vector<SmartRule> rules;
    std::vector<SmartRuleGroup> groups;
    int lastCount = 0;
    int64_t lastMs = 0;
};

struct RuleTrack {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    std::string key;
    int year = 0;
    int plays = 0;
    int skips = 0;
    int64_t durationMs = 0;
    double bpm = 0.0;
    int64_t addedAtUnix = 0;
    int64_t likedAtUnix = 0;
    int64_t lastPlayedUnix = 0;
    int64_t firstPlayedUnix = 0;
    bool liked = false;
    bool downloaded = false;
    bool localFile = false;
    std::string catalog;
    std::vector<std::string> sources;
    std::vector<std::string> playlists;
    std::vector<std::string> genres;
};

// Two-level All/Any rule groups with JSON compatible to the .NET SmartRuleList shape.
bool matches(const SmartRuleList& list, const RuleTrack& track, int64_t nowUnix = 0);
std::vector<RuleTrack> evaluate(const SmartRuleList& list, std::vector<RuleTrack> pool,
                                int64_t nowUnix = 0);
std::string exportJson(const SmartRuleList& list);
std::string exportJson(const std::vector<SmartRuleList>& lists);
bool importJson(std::string_view json, std::vector<SmartRuleList>& lists, std::string* error = nullptr);
bool load(const std::filesystem::path& path, std::vector<SmartRuleList>& lists, std::string* error = nullptr);
bool save(const std::filesystem::path& path, const std::vector<SmartRuleList>& lists,
          std::string* error = nullptr);
SmartRuleList makeDefault(std::string id, std::string name);

} // namespace ot::core
