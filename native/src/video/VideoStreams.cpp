#include "video/VideoStreams.h"

#include "core/Log.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <YoutubeExplode/Videos/VideoId.hpp>
#include <YoutubeExplode/YoutubeClient.hpp>

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>
#include <tuple>

namespace ot::video {

namespace {

int rowsOf(const VideoCandidate& s) {
    if (s.width > 0 && s.height > 0) return (std::min)(s.width, s.height);
    return s.height;
}

bool decodable(const VideoCandidate& s, const VideoDecoders& d) {
    switch (codecOf(s.codec)) {
        case VideoCodec::H264: return d.h264 && s.container != "webm";
        case VideoCodec::Vp9: return d.vp9 && s.container == "webm";
        case VideoCodec::Av1: return d.av1 && s.container == "mp4";
        default: return false;
    }
}

bool betterCandidate(const VideoCandidate& a, const VideoCandidate& b) {
    auto key = [](const VideoCandidate& s) {
        return std::make_tuple(rowsOf(s), s.fps > 0 && s.fps <= 30, !s.upscaled, s.bitrate);
    };
    return key(a) > key(b);
}

std::optional<VideoCandidate> bestMatching(const std::vector<VideoCandidate>& streams, int maxRows,
                                           const VideoDecoders& decoders, bool h264Only) {
    std::optional<VideoCandidate> pick;
    for (const auto& s : streams) {
        if (s.muxed || !decodable(s, decoders) || rowsOf(s) <= 0 || rowsOf(s) > maxRows) continue;
        if (h264Only != (codecOf(s.codec) == VideoCodec::H264)) continue;
        if (!pick || betterCandidate(s, *pick)) pick = s;
    }
    return pick;
}

bool hasMfDecoder(const GUID& subtype) {
    MFT_REGISTER_TYPE_INFO in{MFMediaType_Video, subtype};
    IMFActivate** acts = nullptr;
    UINT32 count = 0;
    const HRESULT hr = ::MFTEnumEx(
        MFT_CATEGORY_VIDEO_DECODER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
        &in, nullptr, &acts, &count);
    for (UINT32 i = 0; i < count; ++i) acts[i]->Release();
    ::CoTaskMemFree(acts);
    return SUCCEEDED(hr) && count > 0;
}

bool hasWebmByteStreamHandler() {
    for (const wchar_t* key : {L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\video/webm",
                               L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\.webm"}) {
        HKEY handle = nullptr;
        if (::RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &handle) == ERROR_SUCCESS) {
            ::RegCloseKey(handle);
            return true;
        }
    }
    return false;
}

class CancellationBridge {
public:
    explicit CancellationBridge(const std::atomic<bool>* cancellation) : cancellation_(cancellation) {
        if (cancellation_) {
            watcher_ = std::thread([this] {
                while (!stop_.load(std::memory_order_relaxed)) {
                    if (cancellation_->load(std::memory_order_relaxed)) {
                        source_.cancel();
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            });
        }
    }
    ~CancellationBridge() {
        stop_.store(true, std::memory_order_relaxed);
        if (watcher_.joinable()) watcher_.join();
    }
    YoutubeExplode::CancellationToken token() const { return source_.token(); }

private:
    const std::atomic<bool>* cancellation_ = nullptr;
    std::atomic<bool> stop_{false};
    YoutubeExplode::CancellationTokenSource source_;
    std::thread watcher_;
};

std::string shortMimeForContainer(const std::string& container) {
    return container == "webm" ? "video/webm" : "video/mp4";
}

} // namespace

VideoCodec codecOf(std::string_view codec) {
    if (codec.starts_with("avc1") || codec.starts_with("avc3") || codec == "h264") return VideoCodec::H264;
    if (codec.starts_with("vp9") || codec.starts_with("vp09")) return VideoCodec::Vp9;
    if (codec.starts_with("av01") || codec == "av1") return VideoCodec::Av1;
    return VideoCodec::Other;
}

VideoDecoders probeMediaFoundationDecoders() {
    static VideoDecoders cached;
    static std::once_flag once;
    std::call_once(once, [] {
        const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(::MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
            cached.vp9 = hasWebmByteStreamHandler() && hasMfDecoder(MFVideoFormat_VP90);
            cached.av1 = hasMfDecoder(MFVideoFormat_AV1);
            ::MFShutdown();
        }
        if (SUCCEEDED(co)) ::CoUninitialize();
        ot::core::Log::info("Video", std::string("MF decoders: H264 yes, VP9 ") + (cached.vp9 ? "yes" : "no") +
                                         ", AV1 " + (cached.av1 ? "yes" : "no"));
    });
    return cached;
}

std::optional<VideoCandidate> pickVideoStream(const std::vector<VideoCandidate>& streams, int maxRows,
                                              const VideoDecoders& decoders) {
    maxRows = (std::max)(144, maxRows);
    const auto h264 = bestMatching(streams, maxRows, decoders, true);
    if (!h264 || rowsOf(*h264) < (std::min)(480, maxRows)) {
        const auto other = bestMatching(streams, maxRows, decoders, false);
        if (other && (!h264 || rowsOf(*other) > rowsOf(*h264))) return other;
    }
    if (h264) return h264;

    std::optional<VideoCandidate> muxed;
    for (const auto& s : streams) {
        if (s.muxed && codecOf(s.codec) == VideoCodec::H264 && s.container == "mp4" && rowsOf(s) > 0 &&
            (!muxed || betterCandidate(s, *muxed))) {
            muxed = s;
        }
    }
    return muxed;
}

int averageKbps(const VideoCandidate& s, double durationSec) {
    if (s.contentLength <= 0 || durationSec < 1.0) return 0;
    return static_cast<int>(std::lround(static_cast<double>(s.contentLength) * 8.0 / durationSec / 1000.0));
}

bool looksStatic(const VideoCandidate& s, double durationSec) {
    const int kbps = averageKbps(s, durationSec);
    if (kbps <= 0 || s.muxed) return false;
    const double pixels = static_cast<double>((std::max)(1, s.width)) * (std::max)(1, s.height);
    const double threshold = (std::max)(45.0, 200.0 * pixels / (1280.0 * 720.0));
    return static_cast<double>(kbps) < threshold;
}

ResolvedVideoManifest resolveYouTubeVideoManifest(std::string_view videoId,
                                                  const std::atomic<bool>* cancellation) {
    ResolvedVideoManifest out;
    const auto id = YoutubeExplode::Videos::VideoId::tryParse(std::string(videoId));
    if (!id) {
        out.error = "invalid YouTube video ID";
        return out;
    }
    if (cancellation && cancellation->load(std::memory_order_relaxed)) {
        out.error = "cancelled";
        return out;
    }
    out.videoId = id->value();
    CancellationBridge bridge(cancellation);
    try {
        YoutubeExplode::YoutubeClient client;
        const auto manifest = client.getStreamManifest(*id, bridge.token());
        for (const auto& s : manifest.getVideoOnlyStreams()) {
            if (!s) continue;
            VideoCandidate c;
            c.itag = s->itag();
            c.url = s->url();
            c.container = s->container().name();
            c.codec = s->videoCodec();
            c.mimeType = shortMimeForContainer(c.container);
            c.width = s->videoResolution().width();
            c.height = s->videoResolution().height();
            c.fps = s->videoQuality().framerate();
            c.bitrate = static_cast<int64_t>(s->bitrate().bitsPerSecond());
            c.contentLength = static_cast<int64_t>(s->size().bytes());
            c.muxed = false;
            c.upscaled = s->isVideoUpscaled();
            out.videoStreams.push_back(std::move(c));
        }
        for (const auto& s : manifest.getMuxedStreams()) {
            if (!s) continue;
            VideoCandidate c;
            c.itag = s->itag();
            c.url = s->url();
            c.container = s->container().name();
            c.codec = s->videoCodec();
            c.mimeType = shortMimeForContainer(c.container);
            c.width = s->videoResolution().width();
            c.height = s->videoResolution().height();
            c.fps = s->videoQuality().framerate();
            c.bitrate = static_cast<int64_t>(s->bitrate().bitsPerSecond());
            c.contentLength = static_cast<int64_t>(s->size().bytes());
            c.muxed = true;
            c.upscaled = s->isVideoUpscaled();
            out.videoStreams.push_back(std::move(c));
        }

        // Smallest Opus audio-only stream for Official Video soundtrack alignment (lowest bandwidth overhead).
        static constexpr int kSoundtrackOrder[] = {249, 250, 251, 139, 140};
        const auto audioStreams = manifest.getAudioOnlyStreams();
        std::shared_ptr<const YoutubeExplode::Videos::Streams::AudioOnlyStreamInfo> bestAudio;
        for (int itag : kSoundtrackOrder) {
            for (const auto& s : audioStreams) {
                if (s && s->itag() == itag) {
                    bestAudio = s;
                    break;
                }
            }
            if (bestAudio) break;
        }
        if (!bestAudio && !audioStreams.empty()) bestAudio = audioStreams.front();
        if (bestAudio) {
            out.soundtrackUrl = bestAudio->url();
            out.soundtrackMimeType = bestAudio->mimeType();
            out.soundtrackLength = static_cast<int64_t>(bestAudio->size().bytes());
            out.soundtrackItag = bestAudio->itag();
        }
        out.ok = !out.videoStreams.empty();
        if (!out.ok) out.error = "no video streams in manifest";
        return out;
    } catch (const std::exception& ex) {
        out.error = (cancellation && cancellation->load(std::memory_order_relaxed)) ? "cancelled" : ex.what();
        return out;
    }
}

} // namespace ot::video
