#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ot::audio::downloads {

struct CutRange {
    int64_t startMs = 0;
    int64_t endMs = 0;
};

struct LyricWord {
    int64_t startMs = 0;
    int64_t endMs = -1;
    std::string text;
};

struct LyricLine {
    int64_t timeMs = 0;
    int64_t endMs = -1;
    std::string text;
    std::vector<LyricWord> words;
};

struct Mp3Metadata {
    std::string title;
    std::vector<std::string> artists;
    std::string album;
    std::string albumArtist;
    uint32_t trackNumber = 0;
    uint32_t discNumber = 0;
    uint32_t year = 0;
    uint32_t bpm = 0;
    std::string initialKey;
    std::vector<std::string> genres;
    std::string encoder = "OmniTune C++";
    std::optional<float> replayGainTrackGainDb;
    std::optional<float> replayGainTrackPeak;
    std::vector<uint8_t> coverArt;
    std::string coverMimeType = "image/jpeg";
    std::string lyricsLanguage = "eng";
    std::string plainLyrics;
    std::vector<LyricLine> syncedLyrics;
};

struct TranscodeOptions {
    int bitrateKbps = 320;            // clamped to 96..320, like the v0.2.1 download setting
    int64_t trackDurationMs = 0;       // service metadata fallback when the source container has no duration
    std::vector<CutRange> cuts;        // SponsorBlock source-time ranges
    Mp3Metadata metadata;
    bool writeLrcSidecar = true;
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(double)> onProgress;
};

struct TranscodeResult {
    bool ok = false;
    size_t cutCount = 0;
    int64_t cutMs = 0;
    double peakLinear = 0;
    int64_t outputDurationMs = 0;
    std::vector<CutRange> appliedCuts;
    std::string error;
};

// Merge/clamp cuts and leave at least ten seconds when the full duration is known.
std::vector<CutRange> normalizeCuts(const std::vector<CutRange>& raw, int64_t durationMs);
// Original track timestamp to the spliced timeline. nullopt means the timestamp was cut away.
std::optional<int64_t> shiftTimestampMs(int64_t originalMs, const std::vector<CutRange>& cuts);

// Blocking operation: call from a download/worker thread, not from an audio callback. Input is decoded incrementally,
// cut audio is removed from the MP3 samples, and metadata is written as ID3v2.4 after SinkWriter finalizes the file.
TranscodeResult transcodeToMp3(const std::filesystem::path& source,
                               const std::filesystem::path& destination,
                               const TranscodeOptions& options);

} // namespace ot::audio::downloads
