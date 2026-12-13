#include "catalog/Credits.h"

#include <algorithm>
#include <cctype>

namespace ot::catalog {

namespace {

std::string asciiLowerTrimmedCollapse(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool space = false;
    for (unsigned char ch : text) {
        if (std::isspace(ch)) {
            if (!out.empty()) space = true;
            continue;
        }
        if (space) {
            out.push_back(' ');
            space = false;
        }
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

bool equalsIgnoreAsciiCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool containsAny(std::string_view hay, std::initializer_list<std::string_view> needles) {
    for (std::string_view n : needles) {
        if (hay.find(n) != std::string_view::npos) return true;
    }
    return false;
}

} // namespace

bool Credits::empty() const {
    return std::all_of(groups.begin(), groups.end(), [](const auto& g) { return g.empty(); });
}

size_t Credits::people() const {
    size_t count = 0;
    for (const auto& g : groups) count += g.size();
    return count;
}

std::string canonicalRole(std::string_view role) {
    std::string norm = asciiLowerTrimmedCollapse(role);
    if (norm == "songwriter") return "writer";
    if (norm == "mix") return "mixing engineer";
    if (norm == "vocal") return "vocals";
    if (norm == "main artist" || norm == "primary artist") return "main artist";
    return norm;
}

CreditGroup roleGroup(std::string_view role, std::string_view hint) {
    const std::string r = canonicalRole(role);
    if (containsAny(r, {"producer", "production", "arranger", "programming"})) return CreditGroup::Producers;
    if (containsAny(r, {"engineer", "mixing", "mastering", "recording", "mixer"})) return CreditGroup::Engineers;
    if (containsAny(r, {"writer", "composer", "lyricist", "author", "songwriter", "librettist"}))
        return CreditGroup::Writers;
    if (containsAny(r, {"artist", "vocal", "featured", "performer", "guitar", "bass", "drum", "piano", "synth",
                        "violin", "cello", "horn", "saxophone", "instrument"}))
        return CreditGroup::Performers;

    const std::string h = asciiLowerTrimmedCollapse(hint);
    if (containsAny(h, {"writer", "composition", "lyric"})) return CreditGroup::Writers;
    if (containsAny(h, {"producer", "production"})) return CreditGroup::Producers;
    if (containsAny(h, {"engineer"})) return CreditGroup::Engineers;
    if (containsAny(h, {"perform", "artist"})) return CreditGroup::Performers;
    if (containsAny(h, {"production & engineering"})) return CreditGroup::Producers;
    return CreditGroup::Other;
}

void Credits::add(std::string_view name, std::string_view artistId, std::string_view role,
                  std::optional<CreditGroup> groupOverride) {
    std::string cleanName(name);
    while (!cleanName.empty() && std::isspace(static_cast<unsigned char>(cleanName.front()))) cleanName.erase(0, 1);
    while (!cleanName.empty() && std::isspace(static_cast<unsigned char>(cleanName.back()))) cleanName.pop_back();
    if (cleanName.empty()) return;

    const std::string canonical = canonicalRole(role);
    const CreditGroup target = groupOverride.value_or(roleGroup(canonical));
    auto& bucket = groups[static_cast<size_t>(target)];

    for (Credit& existing : bucket) {
        if (!equalsIgnoreAsciiCase(existing.name, cleanName)) continue;
        if (existing.artistId.empty() && !artistId.empty()) existing.artistId = std::string(artistId);
        if (!canonical.empty() &&
            std::none_of(existing.roles.begin(), existing.roles.end(),
                         [&](const std::string& r) { return r == canonical; })) {
            existing.roles.push_back(canonical);
        }
        return;
    }

    Credit entry;
    entry.name = std::move(cleanName);
    entry.artistId = std::string(artistId);
    if (!canonical.empty()) entry.roles.push_back(canonical);
    bucket.push_back(std::move(entry));
}

void Credits::addSource(std::string_view name) {
    std::string clean(name);
    while (!clean.empty() && std::isspace(static_cast<unsigned char>(clean.front()))) clean.erase(0, 1);
    while (!clean.empty() && std::isspace(static_cast<unsigned char>(clean.back()))) clean.pop_back();
    if (clean.empty()) return;
    if (std::none_of(sources.begin(), sources.end(), [&](const std::string& s) { return equalsIgnoreAsciiCase(s, clean); }))
        sources.push_back(std::move(clean));
}

} // namespace ot::catalog
