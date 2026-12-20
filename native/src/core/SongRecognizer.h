#pragma once
// Song Recognition / Shazam (D4-22):
// Shazam amp.shazam.com discovery v5 tag request/response pipeline, RFC 4122 v4 UUIDs,
// lightweight PCM acoustic signature packer, WASAPI loopback/mic capture entry, and
// lazy-loaded atomic recognition history store.

#include "core/Http.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::core {

struct RecognizedTrack {
    std::string key;
    std::string title;
    std::string artist;
    std::string album;
    std::string label;
    std::string year;
    std::string genre;
    std::string isrc;
    std::string coverUrl;
    std::string appleMusicUrl;
    std::string shazamUrl;
    double offsetSec = 0.0;
    int64_t recognizedAtUnix = 0;
};

struct RecognitionOutcome {
    bool ok = false;
    bool matched = false;
    RecognizedTrack track;
    std::string error;
};

using ShazamPostFn = std::function<HttpResponse(
    std::string_view url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    std::string_view body)>;

// Generates an uppercase RFC 4122 version-4 UUID (matching Shazam discovery v5 contract).
std::string generateShazamUuidV4();

// Strict HTTPS + exact host allowlist validation (amp.shazam.com only).
bool isAllowedShazamUrl(std::string_view url);

// Builds Shazam discovery v5 endpoint URL and JSON payload from a base64 audio signature URI.
std::string buildShazamDiscoveryUrl(std::string_view uuid1, std::string_view uuid2);
std::string buildShazamSignatureUri(std::span<const int16_t> mono16kPcm, int sampleRateHz = 16000);
std::string buildShazamRequestBody(std::string_view signatureUri, int sampleMs, int64_t timestampMs);

// Parses Shazam discovery v5 JSON response into a RecognizedTrack.
std::optional<RecognizedTrack> parseShazamDiscoveryResponse(std::string_view jsonBody, int64_t nowUnix = 0);

// Sends an audio signature to Shazam discovery v5 (privacy: signature only, no audio or location).
RecognitionOutcome recognizeSignature(std::string_view signatureUri,
                                      int sampleMs,
                                      const ShazamPostFn& transport = {});

// Captures a short WASAPI loopback (system audio) or microphone clip (mono 16kHz PCM) and recognizes it.
RecognitionOutcome captureAndRecognizeAudio(bool useMicrophone,
                                            int durationMs = 4500,
                                            const ShazamPostFn& transport = {});

// Lazy-loaded atomic history store for recognized tracks (max 200 entries).
class RecognitionHistoryStore {
public:
    static constexpr std::size_t kMaxEntries = 200;

    explicit RecognitionHistoryStore(std::filesystem::path filePath = {});
    void setPath(std::filesystem::path filePath);

    std::vector<RecognizedTrack> entries();
    void record(const RecognizedTrack& track);
    void clear();
    bool save();

private:
    void ensureLoadedLocked();

    std::mutex _mutex;
    std::filesystem::path _path;
    bool _loaded = false;
    std::vector<RecognizedTrack> _entries;
};

} // namespace ot::core
