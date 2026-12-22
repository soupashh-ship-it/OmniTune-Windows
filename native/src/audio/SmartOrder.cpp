#include "audio/SmartOrder.h"
#include "audio/KeyNotation.h"

#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <numbers>

namespace ot::audio {

using nlohmann::json;

namespace {

double energyOf(const SmartTrack& track) { return track.energy > 0.0 ? track.energy : 0.55; }

const std::string& keyOf(const SmartTrack& track) {
    return !track.camelot.empty() ? track.camelot : track.musicalKey;
}

double evalAt(const std::vector<SmartTrack>& tracks, const std::vector<int>& perm) {
    const auto n = static_cast<int>(perm.size());
    double total = 0.0;
    for (int i = 0; i < n; ++i) {
        if (i + 1 < n) total += transitionCost(tracks[static_cast<std::size_t>(perm[i])],
                                               tracks[static_cast<std::size_t>(perm[i + 1])]);
        const double target = energyArcTarget(static_cast<double>(i) / std::max(1, n - 1));
        total += std::fabs(energyOf(tracks[static_cast<std::size_t>(perm[i])]) - target) * 10.0;
    }
    return total;
}

} // namespace

bool parseCamelot(std::string_view raw, int& number, char& letter) {
    number = 0;
    letter = '\0';
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    if (raw.size() < 2 || raw.size() > 3) return false;

    const char last = static_cast<char>(std::toupper(static_cast<unsigned char>(raw.back())));
    if (last != 'A' && last != 'B') return false;

    int value = 0;
    for (std::size_t i = 0; i + 1 < raw.size(); ++i) {
        const char c = raw[i];
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value < 1 || value > 12) return false;
    number = value;
    letter = last;
    return true;
}

int camelotDistance(const SmartTrack& a, const SmartTrack& b) {
    int na = 0, nb = 0;
    char la = 0, lb = 0;
    const bool okA = parseCamelot(keyOf(a), na, la);
    const bool okB = parseCamelot(keyOf(b), nb, lb);
    if (!okA || !okB) return 4;

    const int ring = std::min((na - nb + 12) % 12, (nb - na + 12) % 12);
    return ring + (la != lb ? 1 : 0);
}

double octaveFoldedBpmCost(double bpmA, double bpmB) {
    if (bpmA <= 0.0 || bpmB <= 0.0) return 0.35;
    const double d1 = std::fabs(std::log2(bpmB / bpmA));
    const double d2 = std::fabs(std::log2((bpmB * 2.0) / bpmA));
    const double d3 = std::fabs(std::log2(bpmB / (bpmA * 2.0)));
    return std::min(d1, std::min(d2, d3));
}

double energyArcTarget(double position01) {
    const double t = std::clamp(position01, 0.0, 1.0);
    constexpr double kHalfPi = std::numbers::pi / 2.0;
    return t <= 0.62 ? 0.15 + (0.85 * std::sin((t / 0.62) * kHalfPi))
                     : 1.00 - (0.50 * std::sin(((t - 0.62) / 0.38) * kHalfPi));
}

double transitionCost(const SmartTrack& a, const SmartTrack& b) {
    return camelotDistance(a, b) * 3.0 + octaveFoldedBpmCost(a.bpm, b.bpm) * 35.0;
}

double evaluateTotalCost(const std::vector<SmartTrack>& tracks) {
    const auto n = static_cast<int>(tracks.size());
    if (n <= 1) return 0.0;
    double total = 0.0;
    for (int i = 0; i < n; ++i) {
        if (i + 1 < n) total += transitionCost(tracks[static_cast<std::size_t>(i)],
                                               tracks[static_cast<std::size_t>(i + 1)]);
        const double target = energyArcTarget(static_cast<double>(i) / std::max(1, n - 1));
        total += std::fabs(energyOf(tracks[static_cast<std::size_t>(i)]) - target) * 10.0;
    }
    return total;
}

int countMinimumMoves(const std::vector<int>& permutation) {
    if (permutation.size() <= 1) return 0;
    std::vector<int> tails;
    tails.reserve(permutation.size());
    for (const int value : permutation) {
        const auto pos = std::lower_bound(tails.begin(), tails.end(), value);
        if (pos == tails.end()) tails.push_back(value);
        else *pos = value;
    }
    return static_cast<int>(permutation.size() - tails.size());
}

SmartOrderResult optimize(const std::vector<SmartTrack>& tracks) {
    const auto n = static_cast<int>(tracks.size());
    SmartOrderResult result;
    result.order.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) result.order[static_cast<std::size_t>(i)] = i;
    if (n <= 2) return result;

    result.beforeCost = evaluateTotalCost(tracks);

    // 1. Greedy construction: start near the arc's 0.15 energy head, then always take the cheapest next track.
    std::vector<bool> used(static_cast<std::size_t>(n), false);
    std::vector<int> perm(static_cast<std::size_t>(n), 0);

    int first = 0;
    double bestFirst = std::numeric_limits<double>::max();
    for (int i = 0; i < n; ++i) {
        const double score = std::fabs(energyOf(tracks[static_cast<std::size_t>(i)]) - 0.15) * 10.0 +
                             (tracks[static_cast<std::size_t>(i)].bpm > 0.0 ? 0.0 : 2.0);
        if (score < bestFirst) {
            bestFirst = score;
            first = i;
        }
    }
    perm[0] = first;
    used[static_cast<std::size_t>(first)] = true;

    for (int step = 1; step < n; ++step) {
        const SmartTrack& previous = tracks[static_cast<std::size_t>(perm[static_cast<std::size_t>(step - 1)])];
        const double targetEnergy = energyArcTarget(static_cast<double>(step) / (n - 1));
        int best = -1;
        double bestCost = std::numeric_limits<double>::max();
        for (int c = 0; c < n; ++c) {
            if (used[static_cast<std::size_t>(c)]) continue;
            const double cost = transitionCost(previous, tracks[static_cast<std::size_t>(c)]) +
                                std::fabs(energyOf(tracks[static_cast<std::size_t>(c)]) - targetEnergy) * 10.0;
            if (cost < bestCost) {
                bestCost = cost;
                best = c;
            }
        }
        perm[static_cast<std::size_t>(step)] = best;
        used[static_cast<std::size_t>(best)] = true;
    }

    // 2. Local search: swaps and 2-opt reversals within the window, up to kSmartOrderMaxPasses.
    double currentCost = evalAt(tracks, perm);
    for (int pass = 0; pass < kSmartOrderMaxPasses; ++pass) {
        bool improved = false;
        for (int i = 0; i < n - 1; ++i) {
            const int maxJ = std::min(n - 1, i + kSmartOrderSwapWindow);
            for (int j = i + 1; j <= maxJ; ++j) {
                std::swap(perm[static_cast<std::size_t>(i)], perm[static_cast<std::size_t>(j)]);
                const double swapped = evalAt(tracks, perm);
                if (swapped < currentCost - 1e-6) {
                    currentCost = swapped;
                    improved = true;
                    continue;
                }
                std::swap(perm[static_cast<std::size_t>(i)], perm[static_cast<std::size_t>(j)]);

                if (j - i >= 2) {
                    std::reverse(perm.begin() + i, perm.begin() + j + 1);
                    const double reversed = evalAt(tracks, perm);
                    if (reversed < currentCost - 1e-6) {
                        currentCost = reversed;
                        improved = true;
                        continue;
                    }
                    std::reverse(perm.begin() + i, perm.begin() + j + 1);
                }
            }
        }
        if (!improved) break;
    }

    result.order = perm;
    result.beforeCost = std::round(result.beforeCost * 100.0) / 100.0;
    result.afterCost = std::round(currentCost * 100.0) / 100.0;
    result.movedCount = countMinimumMoves(perm);
    return result;
}

// ---- bpm.json -------------------------------------------------------------------------------------

namespace {

json loadDoc(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return json::object();
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const json doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || (!doc.is_object() && !doc.is_array())) return json::object();
    return doc;
}

json toCompatEntries(const json& doc) {
    if (doc.is_array()) return doc;
    json entries = json::array();
    const auto tracks = doc.find("tracks");
    if (tracks == doc.end() || !tracks->is_object()) return entries;
    for (auto it = tracks->begin(); it != tracks->end(); ++it) {
        if (!it.value().is_object()) continue;
        entries.push_back({{"trackId", it.key()},
                           {"bpm", it.value().value("bpm", 0.0)},
                           {"musicalKey", ""},
                           {"camelotKey", it.value().value("camelot", std::string())},
                           {"energy", 0.5},
                           {"source", "analysis"},
                           {"updatedAtUnix", 0}});
    }
    return entries;
}

const json* findCompatEntry(const json& entries, std::string_view trackId) {
    if (!entries.is_array()) return nullptr;
    for (const auto& entry : entries)
        if (entry.is_object() && entry.value("trackId", std::string()) == trackId) return &entry;
    return nullptr;
}

} // namespace

std::optional<BpmEntry> readBpmEntry(const std::filesystem::path& file, std::string_view trackId) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return std::nullopt;
    const json doc = loadDoc(file);
    if (doc.is_array()) {
        const json* entry = findCompatEntry(doc, trackId);
        if (!entry) return std::nullopt;
        BpmEntry result;
        result.bpm = entry->value("bpm", 0.0);
        result.camelot = entry->value("camelotKey", std::string());
        result.musicalKey = entry->value("musicalKey", std::string());
        result.energy = entry->contains("energy") && entry->at("energy").is_number()
            ? entry->at("energy").get<double>() : -1.0;
        if (result.musicalKey.empty() && !result.camelot.empty()) {
            const int parsed = key::parse(result.camelot);
            if (key::valid(parsed)) result.musicalKey = key::name(parsed);
        }
        if (result.camelot.empty() && !result.musicalKey.empty()) {
            const int parsed = key::parse(result.musicalKey);
            if (key::valid(parsed)) result.camelot = key::camelot(parsed);
        }
        if (result.bpm <= 0.0) return std::nullopt;
        return result;
    }
    const auto tracks = doc.find("tracks");
    if (tracks == doc.end() || !tracks->is_object()) return std::nullopt;
    const auto entry = tracks->find(std::string(trackId));
    if (entry == tracks->end() || !entry->is_object()) return std::nullopt;
    BpmEntry result;
    result.bpm = entry->value("bpm", 0.0);
    result.camelot = entry->value("camelot", std::string());
    result.musicalKey = entry->value("musicalKey", std::string());
    if (result.musicalKey.empty() && !result.camelot.empty()) {
        const int parsed = key::parse(result.camelot);
        if (key::valid(parsed)) result.musicalKey = key::name(parsed);
    }
    if (result.camelot.empty() && !result.musicalKey.empty()) {
        const int parsed = key::parse(result.musicalKey);
        if (key::valid(parsed)) result.camelot = key::camelot(parsed);
    }
    if (result.bpm <= 0.0) return std::nullopt;
    return result;
}

bool recordBpm(const std::filesystem::path& file, std::string_view trackId, double bpm, std::string_view camelot,
               std::string_view musicalKey, double energy) {
    if (trackId.empty() || !std::isfinite(bpm) || bpm <= 0.0) return false;

    std::string resolvedCamelot(camelot);
    std::string resolvedMusical(musicalKey);
    if (resolvedMusical.empty() && !resolvedCamelot.empty()) {
        const int parsed = key::parse(resolvedCamelot);
        if (key::valid(parsed)) resolvedMusical = key::name(parsed);
    } else if (resolvedCamelot.empty() && !resolvedMusical.empty()) {
        const int parsed = key::parse(resolvedMusical);
        if (key::valid(parsed)) resolvedCamelot = key::camelot(parsed);
    }
    const double resolvedEnergy = (std::isfinite(energy) && energy >= 0.0 && energy <= 1.0) ? energy : 0.5;

    json entries = toCompatEntries(loadDoc(file));
    json* existing = nullptr;
    for (auto& entry : entries)
        if (entry.is_object() && entry.value("trackId", std::string()) == trackId) {
            existing = &entry;
            break;
        }
    if (existing && existing->value("source", std::string()) == "tag") return false;   // v0.2.1 Tag > Analysis

    const int64_t updatedAt = ot::core::nowUnixSeconds();
    if (!existing) {
        entries.push_back({{"trackId", std::string(trackId)},
                           {"bpm", bpm},
                           {"musicalKey", resolvedMusical},
                           {"camelotKey", resolvedCamelot},
                           {"energy", resolvedEnergy},
                           {"source", "analysis"},
                           {"updatedAtUnix", updatedAt}});
    } else {
        (*existing)["bpm"] = bpm;
        if (!resolvedCamelot.empty() || existing->value("camelotKey", std::string()).empty())
            (*existing)["camelotKey"] = resolvedCamelot;
        if (!resolvedMusical.empty() || existing->value("musicalKey", std::string()).empty())
            (*existing)["musicalKey"] = resolvedMusical;
        if (std::isfinite(energy) && energy >= 0.0 && energy <= 1.0)
            (*existing)["energy"] = energy;
        (*existing)["source"] = "analysis";
        (*existing)["updatedAtUnix"] = updatedAt;
    }
    return ot::core::writeFileUtf8(file, entries.dump(2), /*withBom=*/true);
}

std::size_t bpmEntryCount(const std::filesystem::path& file) {
    const json doc = loadDoc(file);
    if (doc.is_array()) {
        return static_cast<std::size_t>(std::count_if(doc.begin(), doc.end(), [](const json& entry) {
            return entry.is_object() && !entry.value("trackId", std::string()).empty();
        }));
    }
    const auto tracks = doc.find("tracks");
    if (tracks == doc.end() || !tracks->is_object()) return 0;
    return tracks->size();
}

} // namespace ot::audio
