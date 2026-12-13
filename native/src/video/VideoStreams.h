#pragma once
// Video stream selection (up to videoQuality cap, H.264 priority with VP9/AV1 fallback, still-cover detection,
// Media Foundation decoder probing, and YoutubeExplode video manifest resolution).
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::video {

struct VideoCandidate {
    int itag = 0;
    std::string url;
    std::string container;     // "mp4" | "webm"
    std::string codec;         // "avc1...", "vp9", "av01..."
    std::string mimeType;      // "video/mp4" | "video/webm"
    int width = 0;
    int height = 0;
    int fps = 0;
    int64_t bitrate = 0;       // bits/sec
    int64_t contentLength = 0; // bytes (0 = unknown)
    bool muxed = false;
    bool upscaled = false;
};

enum class VideoCodec { H264, Vp9, Av1, Other };
VideoCodec codecOf(std::string_view codec);

struct VideoDecoders {
    bool h264 = true;
    bool vp9 = false;
    bool av1 = false;
};

// Queries Media Foundation MFTs and WebM ByteStreamHandler registration (cached per process).
VideoDecoders probeMediaFoundationDecoders();

std::optional<VideoCandidate> pickVideoStream(const std::vector<VideoCandidate>& streams, int maxRows,
                                              const VideoDecoders& decoders);
int averageKbps(const VideoCandidate& candidate, double durationSec);
bool looksStatic(const VideoCandidate& candidate, double durationSec);

struct ResolvedVideoManifest {
    bool ok = false;
    std::string error;
    std::string videoId;
    std::vector<VideoCandidate> videoStreams;
    std::string soundtrackUrl;
    std::string soundtrackMimeType;
    int64_t soundtrackLength = 0;
    int soundtrackItag = 0;
};

ResolvedVideoManifest resolveYouTubeVideoManifest(std::string_view videoId,
                                                  const std::atomic<bool>* cancellation = nullptr);

} // namespace ot::video
