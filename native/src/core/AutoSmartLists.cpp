#include "core/AutoSmartLists.h"

#include <algorithm>

namespace ot::core {

std::vector<SmartRuleList> defaultAutoSmartLists() {
    std::vector<SmartRuleList> out;

    {
        SmartRuleList l = makeDefault("auto:heavy-rotation", "Heavy Rotation");
        l.rules = {{"plays", "gte", "5", ""}};
        l.sortBy = "plays";
        l.descending = true;
        l.limit = 50;
        out.push_back(std::move(l));
    }
    {
        SmartRuleList l = makeDefault("auto:liked-recent", "Recently Liked");
        l.rules = {{"liked", "is", "true", ""}};
        l.sortBy = "addedAt";
        l.descending = true;
        l.limit = 100;
        out.push_back(std::move(l));
    }
    {
        SmartRuleList l = makeDefault("auto:unheard-gems", "Unheard Gems");
        l.rules = {{"plays", "eq", "0", ""}};
        l.sortBy = "addedAt";
        l.descending = true;
        l.limit = 40;
        out.push_back(std::move(l));
    }
    {
        SmartRuleList l = makeDefault("auto:offline-ready", "Offline & Local");
        l.matchAll = false;
        l.rules = {{"downloaded", "is", "true", ""}, {"local", "is", "true", ""}};
        l.sortBy = "title";
        l.descending = false;
        l.limit = 200;
        out.push_back(std::move(l));
    }
    {
        SmartRuleList l = makeDefault("auto:deep-cuts", "Long Tracks (5m+)");
        l.rules = {{"duration", "gte", "300", ""}};
        l.sortBy = "duration";
        l.descending = true;
        l.limit = 50;
        out.push_back(std::move(l));
    }
    return out;
}

void ensureAutoSmartLists(std::vector<SmartRuleList>& lists) {
    for (auto& def : defaultAutoSmartLists()) {
        const bool exists = std::any_of(lists.begin(), lists.end(), [&](const SmartRuleList& l) {
            return l.id == def.id;
        });
        if (!exists) lists.push_back(std::move(def));
    }
}

} // namespace ot::core
