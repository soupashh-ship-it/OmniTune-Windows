#include "core/RuleLists.h"
#include "TestHarness.h"

#include <windows.h>

#include <filesystem>

int main() {
    namespace fs = std::filesystem;
    ot::core::SmartRuleList list = ot::core::makeDefault("recent-electronic", "Electronic Repeats");
    list.matchAll = true;
    list.groups = {
        {false, {{"plays", "gt", "2", ""}}},
        {true, {{"artist", "contains", "daft", ""}, {"artist", "contains", "air", ""}}}
    };

    const int64_t now = 1'700'000'000;
    ot::core::RuleTrack daft{.id="one", .title="One More Time", .artist="Daft Punk", .album="Discovery",
                             .year=2001, .plays=8, .durationMs=320'000, .addedAtUnix=now-100};
    ot::core::RuleTrack air{.id="two", .title="La Femme D'Argent", .artist="Air", .album="Moon Safari",
                            .year=1998, .plays=4, .durationMs=420'000, .addedAtUnix=now-200};
    ot::core::RuleTrack low{.id="three", .title="Unplayed", .artist="Air", .plays=1};
    EXPECT(ot::core::matches(list, daft, now));
    EXPECT(ot::core::matches(list, air, now));
    EXPECT(!ot::core::matches(list, low, now));

    list.groups = {{false, {{"artist", "contains", "daft", ""}}}};
    list.sortBy = "plays";
    list.descending = true;
    list.limit = 1;
    const auto result = ot::core::evaluate(list, {air, daft, low}, now);
    EXPECT_EQ(result.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(result.front().id, std::string("one"));

    const std::string exported = ot::core::exportJson(list);
    std::vector<ot::core::SmartRuleList> imported;
    std::string error;
    EXPECT(ot::core::importJson(exported, imported, &error));
    EXPECT_EQ(imported.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(imported.front().name, list.name);
    EXPECT_EQ(imported.front().groups.front().rules.front().value1, std::string("daft"));

    const fs::path path = fs::temp_directory_path() /
        (L"omnitune-rule-lists-" + std::to_wstring(::GetCurrentProcessId()) + L".json");
    EXPECT(ot::core::save(path, imported, &error));
    std::vector<ot::core::SmartRuleList> loaded;
    EXPECT(ot::core::load(path, loaded, &error));
    EXPECT_EQ(loaded.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(loaded.front().id, imported.front().id);
    std::error_code ec;
    fs::remove(path, ec);

    const std::string invalid = R"({"shadetube.rulelist":9,"groups":[]})";
    EXPECT(!ot::core::importJson(invalid, loaded, &error));
    return ottest::report("rule_lists_test");
}
