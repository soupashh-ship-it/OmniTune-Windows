// Built-in automatic SmartLists & helpers (Wave 2B, D2-19).
#pragma once

#include "core/RuleLists.h"

#include <vector>

namespace ot::core {

// Returns the built-in automatic SmartRuleLists (Recently Played, Heavy Rotation, Never Played,
// Unheard Likes, 90s Favorites, Long Tracks, Offline & Local).
std::vector<SmartRuleList> defaultAutoSmartLists();

// Ensures built-in auto lists are available alongside user-created rule lists without overwriting user edits.
void ensureAutoSmartLists(std::vector<SmartRuleList>& lists);

} // namespace ot::core
