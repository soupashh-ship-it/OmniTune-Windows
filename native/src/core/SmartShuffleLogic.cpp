#include "core/SmartShuffleLogic.h"

#include "core/TasteModel.h"

#include <algorithm>
#include <cmath>

namespace ot::core {

namespace {

int countSmooth(const std::vector<ReorderCandidate>& tracks, const std::vector<std::size_t>& order) {
    int smooth = 0;
    for (std::size_t i = 1; i < order.size(); ++i) {
        const auto& a = tracks[order[i - 1]];
        const auto& b = tracks[order[i]];
        const bool artistSpaced = a.artist.empty() || TasteModel::foldKey(a.artist) != TasteModel::foldKey(b.artist);
        const bool closeBpm = (a.bpm > 0.0 && b.bpm > 0.0 && std::fabs(a.bpm - b.bpm) <= 16.0);
        const bool closeKey = (a.camelotKey > 0 && b.camelotKey > 0 &&
                               (std::abs(a.camelotKey - b.camelotKey) <= 1 || std::abs(a.camelotKey - b.camelotKey) == 11));
        if (closeBpm || closeKey || (a.bpm <= 0.0 && artistSpaced)) ++smooth;
    }
    return smooth;
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return out;
}

} // namespace

ReorderPreview computeSmartReorderPreview(const std::vector<ReorderCandidate>& tracks) {
    ReorderPreview out;
    const std::size_t n = tracks.size();
    out.originalOrder.resize(n);
    for (std::size_t i = 0; i < n; ++i) out.originalOrder[i] = i;
    if (n <= 2) {
        out.proposedOrder = out.originalOrder;
        out.summary = L"Add at least 3 tracks to optimize flow.";
        return out;
    }
    out.originalSmoothTransitions = countSmooth(tracks, out.originalOrder);

    std::vector<bool> used(n, false);
    // Start with the lowest-energy / gentlest track to build an energy arc.
    std::size_t start = 0;
    for (std::size_t i = 1; i < n; ++i) {
        if (tracks[i].energy < tracks[start].energy) start = i;
    }
    used[start] = true;
    out.proposedOrder.push_back(start);

    while (out.proposedOrder.size() < n) {
        const auto& prev = tracks[out.proposedOrder.back()];
        const double progress = static_cast<double>(out.proposedOrder.size()) / static_cast<double>(n - 1);
        const double targetEnergy = progress <= 0.65 ? (0.3 + 0.65 * (progress / 0.65))
                                                     : (0.95 - 0.45 * ((progress - 0.65) / 0.35));
        std::size_t bestIdx = n;
        double bestCost = 1e9;
        for (std::size_t i = 0; i < n; ++i) {
            if (used[i]) continue;
            const auto& cand = tracks[i];
            double cost = std::fabs(cand.energy - targetEnergy) * 2.0;
            if (prev.bpm > 0.0 && cand.bpm > 0.0) cost += std::fabs(prev.bpm - cand.bpm) / 40.0;
            if (!prev.artist.empty() && TasteModel::foldKey(prev.artist) == TasteModel::foldKey(cand.artist)) {
                cost += 3.5; // strongly space out same artist
            }
            if (prev.camelotKey > 0 && cand.camelotKey > 0) {
                const int d = std::abs(prev.camelotKey - cand.camelotKey);
                if (d > 1 && d != 11) cost += 0.8;
            }
            if (cost < bestCost) {
                bestCost = cost;
                bestIdx = i;
            }
        }
        if (bestIdx >= n) break;
        used[bestIdx] = true;
        out.proposedOrder.push_back(bestIdx);
    }

    out.proposedSmoothTransitions = countSmooth(tracks, out.proposedOrder);
    out.summary = L"Smooth transitions: " + std::to_wstring(out.originalSmoothTransitions) +
                  L" \u2192 " + std::to_wstring(out.proposedSmoothTransitions) +
                  L"  \u00B7  " + std::to_wstring(n) + L" tracks";
    return out;
}

std::vector<SmartMixSlot> interleaveSmartShuffle(std::size_t baseCount, std::size_t recCount,
                                                 std::size_t interval, std::size_t maxRecs) {
    std::vector<SmartMixSlot> out;
    if (interval == 0) interval = 3;
    const std::size_t recCap = (std::min)(recCount, maxRecs);
    std::size_t nextRec = 0;
    for (std::size_t i = 0; i < baseCount; ++i) {
        out.push_back({i, false});
        if (nextRec < recCap && ((i + 1) % interval == 0)) {
            out.push_back({nextRec++, true});
        }
    }
    return out;
}

std::string detectImportProvider(std::string_view url) {
    const std::string low = lowerAscii(url);
    if (low.rfind("https://", 0) != 0) return {};
    const std::string_view rest = std::string_view(low).substr(8);
    const std::size_t slash = rest.find_first_of("/?#");
    const std::string_view host = slash == std::string_view::npos ? rest : rest.substr(0, slash);
    if (host.find('@') != std::string_view::npos) return {};
    if (host == "music.youtube.com" || host == "www.youtube.com" || host == "youtube.com" || host == "youtu.be")
        return "youtube";
    if (host == "open.spotify.com" || host == "spotify.link") return "spotify";
    if (host == "music.apple.com" || host == "itunes.apple.com") return "apple";
    if (host == "www.deezer.com" || host == "deezer.com") return "deezer";
    if (host == "tidal.com" || host == "listen.tidal.com") return "tidal";
    return {};
}

bool isAllowedImportPlaylistUrl(std::string_view url) {
    if (url.empty() || url.size() > 2048) return false;
    for (char ch : url) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F || ch == ' ' || ch == '\\' || ch == '"') return false;
    }
    return !detectImportProvider(url).empty();
}

} // namespace ot::core
