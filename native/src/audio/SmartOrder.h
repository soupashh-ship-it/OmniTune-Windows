// SmartOrder: harmonic + octave-folded BPM + 0.15 -> 1.00 -> 0.50 energy-arc playlist ordering, ported 1:1 from
// OmniTune v0.2.1 SmartOrderService (which itself mirrors ShadeTube SmartOrder.cpp): greedy construction, then up to
// 8 passes of 2-opt subsegment reversals and pairwise swaps inside a 12-slot window, with a longest-increasing-
// subsequence count of the tracks that actually moved. bpm.json keeps analysis results between runs.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::audio {

struct SmartTrack {
    double bpm = 0.0;         // <= 0 = unknown
    double energy = 0.0;      // 0..1, <= 0 = unknown (treated as 0.55)
    std::string camelot;      // "8A", "12B"; empty falls back to nothing
    std::string musicalKey;   // alternative spelling
};

struct SmartOrderResult {
    std::vector<int> order;   // indices into the input
    double beforeCost = 0.0;
    double afterCost = 0.0;
    int movedCount = 0;
};

inline constexpr int kSmartOrderMaxPasses = 8;
inline constexpr int kSmartOrderSwapWindow = 12;

bool parseCamelot(std::string_view raw, int& number, char& letter);
int camelotDistance(const SmartTrack& a, const SmartTrack& b);
double octaveFoldedBpmCost(double bpmA, double bpmB);
double energyArcTarget(double position01);
double transitionCost(const SmartTrack& a, const SmartTrack& b);
double evaluateTotalCost(const std::vector<SmartTrack>& tracks);
SmartOrderResult optimize(const std::vector<SmartTrack>& tracks);
int countMinimumMoves(const std::vector<int>& permutation);

// ---- bpm.json -------------------------------------------------------------------------------------
// v0.2.1-compatible JSON array: trackId, bpm, musicalKey, camelotKey, energy, source, updatedAtUnix. Legacy files from
// the early native prototype ({ "version": 1, "tracks": ... }) remain readable and migrate on the next write.
struct BpmEntry {
    double bpm = 0.0;
    std::string camelot;
    std::string musicalKey;
    double energy = -1.0;
};

std::optional<BpmEntry> readBpmEntry(const std::filesystem::path& file, std::string_view trackId);
// Merges one analysis into the v0.2.1 list, keeps every other field/track, and respects Tag > Analysis. Atomic replace.
bool recordBpm(const std::filesystem::path& file, std::string_view trackId, double bpm, std::string_view camelot,
               std::string_view musicalKey = {}, double energy = -1.0);
std::size_t bpmEntryCount(const std::filesystem::path& file);

} // namespace ot::audio
