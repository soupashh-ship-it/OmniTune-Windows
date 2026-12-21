#pragma once
// Wave 3C-1 helpers:
// - D10-10: MonotonicSaveGate (prevents stale async saves from overwriting newer state)
// - D5-02:  Per-source lyrics priority list (parse, serialize, toggle, reorder, reset, WORD/LINE badges)
// - D5-04:  LRCLIB Publish SHA-256 Proof-of-Work solver & payload builder
// - D6-13:  Live WASAPI Exclusive / Shared audio status formatter
// - D6-15:  Podcast SpeechDsp cumulative saved-time formatter
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

// ---------------------------------------------------------------------------
// D10-10: Monotonic save tickets
// ---------------------------------------------------------------------------
class MonotonicSaveGate {
public:
    uint64_t nextTicket() { return ++latest_; }
    bool isCurrent(uint64_t ticket) const { return ticket == latest_.load(std::memory_order_acquire); }
    bool tryCommit(uint64_t ticket) {
        uint64_t cur = committed_.load(std::memory_order_acquire);
        while (ticket > cur) {
            if (committed_.compare_exchange_weak(cur, ticket, std::memory_order_acq_rel)) return true;
        }
        return false;
    }
    uint64_t latest() const { return latest_.load(std::memory_order_acquire); }
    uint64_t committed() const { return committed_.load(std::memory_order_acquire); }

private:
    std::atomic<uint64_t> latest_{0};
    std::atomic<uint64_t> committed_{0};
};

// ---------------------------------------------------------------------------
// D5-02: Per-source lyrics priority list with WORD/LINE capability badges
// ---------------------------------------------------------------------------
struct LyricsSourceEntry {
    std::string id;       // e.g. "betterlyrics", "apple", "lrclib", "spotify", "kugou", "netease"
    std::wstring label;   // Human-readable name
    bool enabled = true;
    bool wordSynced = false; // true => "WORD", false => "LINE"
};

std::string defaultLyricsSourcesCsv();
std::vector<LyricsSourceEntry> parseLyricsSourcesCsv(std::string_view csv);
std::string serializeLyricsSourcesCsv(const std::vector<LyricsSourceEntry>& entries);
bool toggleLyricsSource(std::vector<LyricsSourceEntry>& entries, std::string_view id);
bool moveLyricsSourceUp(std::vector<LyricsSourceEntry>& entries, std::size_t index);
bool moveLyricsSourceDown(std::vector<LyricsSourceEntry>& entries, std::size_t index);

// ---------------------------------------------------------------------------
// D5-04: LRCLIB Publish SHA-256 Proof-of-Work solver & payload builder
// ---------------------------------------------------------------------------
struct LrclibPublishRequest {
    std::string trackName;
    std::string artistName;
    std::string albumName;
    int durationSec = 0;
    std::string plainLyrics;
    std::string syncedLyrics;
};

struct LrclibPowSolution {
    bool solved = false;
    uint64_t nonce = 0;
    std::string token; // "<prefix>:<nonce>"
};

bool verifyLrclibPow(std::string_view prefix, uint64_t nonce, std::string_view targetHex);
LrclibPowSolution solveLrclibPow(std::string_view prefix, std::string_view targetHex,
                                 uint64_t maxIterations = 5'000'000);
std::string buildLrclibPublishJson(const LrclibPublishRequest& req);

// ---------------------------------------------------------------------------
// D6-13: Live WASAPI Exclusive / Shared audio status formatter
// ---------------------------------------------------------------------------
struct AudioOutputStatusInfo {
    std::wstring deviceName;
    bool exclusiveRequested = false;
    bool exclusiveActive = false;
    uint32_t sampleRateHz = 0;
    uint16_t bitDepth = 0;
    std::wstring fallbackReason;
};

std::wstring formatExclusiveAudioStatus(const AudioOutputStatusInfo& info);

// ---------------------------------------------------------------------------
// D6-15: Podcast SpeechDsp cumulative saved time formatter
// ---------------------------------------------------------------------------
std::wstring formatSpeechSavedTime(uint64_t savedMs);

} // namespace ot::core
