// Backup audio source fallback (Wave 2A, D2-16): Piped / Invidious + SoundCloud fallback chain.
// Strict HTTPS + exact host allowlist validation, bounded bodies, per-provider timeouts, and clean cancellation.
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::audio::alt {

enum class Kind { Off, Piped, Invidious };

Kind parseKind(std::string_view value);
const char* kindName(Kind kind);

// Normalizes user-configured instance base URL ("example.org/" -> "https://example.org").
// Rejects non-http(s) schemes, credentials, whitespace, query, fragment, or invalid hosts.
std::optional<std::string> normalizeInstance(std::string_view input);

struct AudioStream {
    std::string url;
    std::string mimeType;
    std::string codec;
    int bitrate = 0;            // bps
    int64_t contentLength = 0;
    int itag = 0;
    bool muxed = false;
    bool dubbed = false;
};

struct VideoInfo {
    std::string title;
    std::string uploader;
    int durationSec = 0;
    std::string proxyUrl;
    std::vector<AudioStream> streams;
};

struct Target {
    Kind kind = Kind::Off;
    std::string instance;
    bool operator==(const Target&) const = default;
};

struct Served {
    bool ok = false;
    Kind kind = Kind::Off;
    std::string sourceLabel;    // "piped <host>" | "invidious <host>" | "soundcloud"
    std::string instance;
    AudioStream stream;
    std::string title;
    std::string artist;
    std::string error;
};

// Pure parsing, validation, and selection (unit-tested offline).
std::string hostOf(std::string_view url);
bool isAllowedHost(std::string_view host);
bool acceptableStreamUrl(std::string_view url, std::string_view instance, std::string_view declaredProxy = {});
VideoInfo parsePipedStreams(std::string_view json, std::string_view base);
VideoInfo parseInvidiousVideo(std::string_view json, std::string_view base);
const AudioStream* pickStream(const std::vector<AudioStream>& streams, bool allowWebm, bool lowQuality);
std::vector<Target> buildFallbackOrder(Kind preferred, std::string_view customInstance);

// Live fallback client (strict HTTPS, bounded WinHTTP reads, per-provider timeouts).
class AltSourceClient {
public:
    static const std::vector<std::string>& builtinInstances(Kind kind);

    // Tries configured Piped/Invidious fallback chain for `videoId`. Returns first valid stream.
    static Served resolveVideo(Kind preferred, std::string_view customInstance, std::string_view videoId,
                               bool allowWebm, bool lowQuality,
                               const std::atomic<bool>* cancel = nullptr);

    // Attempts SoundCloud public track search + progressive stream fallback when YouTube & AltSource fail.
    static Served resolveSoundCloud(std::string_view title, std::string_view artist, int64_t durationMs,
                                    const std::atomic<bool>* cancel = nullptr);
};

} // namespace ot::audio::alt
