// Smart Shuffle interleaving & Playlist Smart Reorder preview/undo (Wave 2B, D3-07, D3-08).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ot::core {

struct ReorderCandidate {
    std::string id;
    std::string title;
    std::string artist;
    double bpm = 0.0;
    double energy = 0.5;
    int camelotKey = 0; // 1..12 + optional offset
};

struct ReorderPreview {
    std::vector<std::size_t> originalOrder;  // [0, 1, 2, ...]
    std::vector<std::size_t> proposedOrder;  // index mapping into original tracks
    int originalSmoothTransitions = 0;
    int proposedSmoothTransitions = 0;
    std::wstring summary;
};

// Computes a deterministic flow/BPM/artist-spacing Smart Reorder preview without mutating input.
ReorderPreview computeSmartReorderPreview(const std::vector<ReorderCandidate>& tracks);

// Interleaves recommended items into a shuffled list every `interval` songs (default 3).
// Returns pairs of (originalIndexOrNegOne, isRecommended).
struct SmartMixSlot {
    std::size_t index = 0;
    bool recommended = false;
};
std::vector<SmartMixSlot> interleaveSmartShuffle(std::size_t baseCount, std::size_t recCount,
                                                 std::size_t interval = 3, std::size_t maxRecs = 12);

// Validates public playlist import URLs (strict HTTPS + exact host allowlist, rejects SSRF/userinfo/http).
bool isAllowedImportPlaylistUrl(std::string_view url);
std::string detectImportProvider(std::string_view url); // "youtube" | "spotify" | "apple" | "deezer" | "tidal" | ""

} // namespace ot::core
