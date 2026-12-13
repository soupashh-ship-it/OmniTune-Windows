// Normalized performer/writer/producer/engineer song credits and label sources.
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::catalog {

enum class CreditGroup { Performers, Writers, Producers, Engineers, Other };
inline constexpr size_t kCreditGroups = 5;

struct Credit {
    std::string name;
    std::string artistId;
    std::vector<std::string> roles;
};

struct Credits {
    std::string provider;
    std::array<std::vector<Credit>, kCreditGroups> groups;
    std::vector<std::string> sources;

    bool empty() const;
    size_t people() const;
    const std::vector<Credit>& group(CreditGroup g) const { return groups[static_cast<size_t>(g)]; }

    void add(std::string_view name, std::string_view artistId, std::string_view role,
             std::optional<CreditGroup> group = std::nullopt);
    void addSource(std::string_view name);
};

std::string canonicalRole(std::string_view role);
CreditGroup roleGroup(std::string_view role, std::string_view hint = {});

} // namespace ot::catalog
