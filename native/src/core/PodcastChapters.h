// Podcasting 2.0 chapter JSON, ID3v2 CHAP, MP4 chpl, VTT/SRT/JSON transcripts,
// RSS duration/time helpers, and per-show SpeechDsp overrides (D7-06, D7-07, D7-09).
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ot::core {

std::vector<nlohmann::json> parsePodcastChaptersJson(std::string_view document);
// Parses ID3v2.3/2.4 CHAP frames (with embedded TIT2 titles) from an MP3 byte span.
std::vector<nlohmann::json> parseId3Chapters(std::span<const uint8_t> bytes);
// Parses MP4 Nero/QuickTime chpl atom chapters from an M4A/MP4 byte span.
std::vector<nlohmann::json> parseMp4Chapters(std::span<const uint8_t> bytes);
void finishPodcastChapters(std::vector<nlohmann::json>& chapters, int64_t durationMs);
int64_t parsePodcastDurationMs(std::string_view text);
int64_t parsePodcastChapterTimeMs(std::string_view text);

// Podcasting 2.0 Transcript cues (WebVTT, SRT, JSON).
struct TranscriptCue {
    int64_t startMs = 0;
    int64_t endMs = 0;
    std::string speaker;
    std::string text;
};

std::vector<TranscriptCue> parsePodcastTranscriptVtt(std::string_view vtt);
std::vector<TranscriptCue> parsePodcastTranscriptSrt(std::string_view srt);
std::vector<TranscriptCue> parsePodcastTranscriptJson(std::string_view jsonText);
std::vector<TranscriptCue> parsePodcastTranscriptAuto(std::string_view content, std::string_view mimeOrUrl = {});
int activeTranscriptCueIndex(std::span<const TranscriptCue> cues, int64_t positionMs);

// Per-show podcast SpeechDsp & playback override store (D7-09).
struct PodcastShowSpeechOverride {
    bool hasOverride = false;
    bool silenceTrim = false;
    bool voiceBoost = false;
    float speed = 1.0f;
    int skipBackSec = 15;
    int skipForwardSec = 30;
};

class PodcastShowPrefsStore {
public:
    explicit PodcastShowPrefsStore(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    std::optional<PodcastShowSpeechOverride> get(std::string_view showKey);
    void set(std::string_view showKey, const PodcastShowSpeechOverride& pref);
    void remove(std::string_view showKey);
    bool save();

private:
    void ensureLoadedLocked();

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    std::unordered_map<std::string, PodcastShowSpeechOverride> _prefs;
};

} // namespace ot::core
