#pragma once
// Cast session & renderer controller matching v0.2.1 CastRenderer.cs:
// Chromecast CASTV2 over Schannel TLS (Default Media Receiver CC1AD845, 5s PING/PONG heartbeat, LAUNCH/LOAD/MEDIA_STATUS),
// DLNA & Sonos UPnP AVTransport/RenderingControl SOAP control + 16-bit WAV transcode fallback,
// and local CastMediaServer HTTP byte-range publishing.

#include "cast/CastDiscovery.h"
#include "cast/CastMediaServer.h"
#include "cast/CastProtocol.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ot::cast {

enum class CastPlayState : uint8_t { Idle, Loading, Playing, Paused, Ended };

struct CastStatus {
    bool connected = false;
    CastPlayState state = CastPlayState::Idle;
    int64_t positionMs = 0;
    int64_t durationMs = 0;
    int volumePercent = 70;
    bool muted = false;

    friend bool operator==(const CastStatus&, const CastStatus&) = default;
};

struct CastTrack {
    std::string id;
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    std::string coverUrl;
    std::filesystem::path localPath;
    std::string streamUrl;
    int64_t durationMs = 0;
    bool isRadio = false;
};

bool isValidCastStatusMessage(std::string_view payload);
bool matchesCastCertificatePin(std::string_view fingerprint, std::string_view approved);

class CastingService {
public:
    struct ResolvedAudio {
        bool ok = false;
        std::string url;
        std::string mimeType = "audio/mp4";
    };

    using ResolveStreamFn = std::function<ResolvedAudio(std::string_view videoId)>;
    using SoapFn = std::function<SoapAnswer(std::string_view controlUrl, std::string_view serviceType,
                                            std::string_view action,
                                            const std::vector<std::pair<std::string, std::string>>& args)>;

    explicit CastingService(std::filesystem::path cacheDir = {});
    ~CastingService();
    CastingService(const CastingService&) = delete;
    CastingService& operator=(const CastingService&) = delete;

    std::vector<CastDevice> discover(int timeoutMs = 2400) const;

    bool connect(const CastDevice& device, const CastTrack* initialTrack = nullptr, int64_t startMs = 0,
                 bool autoplay = false, std::string* errorOut = nullptr);
    void disconnect(bool stopDevicePlayback = true);
private:
    void disconnectLocked(bool stopDevicePlayback);
public:

    bool playTrack(const CastTrack& track, int64_t startMs = 0, bool autoplay = true);
    bool queueNextTrack(const CastTrack& nextTrack); // D8-10: Gapless DLNA/Sonos via SetNextAVTransportURI
    std::string queuedNextTrackId() const;
    bool togglePause();
    bool seek(int64_t ms);
    bool setVolume(int percent);

    // D8-11: "This computer" handoff capturing active track + exact timestamp before disconnecting.
    struct LocalHandoffState {
        bool active = false;
        CastTrack track;
        int64_t positionMs = 0;
        bool wasPlaying = false;
    };
    LocalHandoffState handoffToThisComputer();

    bool isConnected() const;
    std::optional<CastDevice> activeDevice() const;
    CastStatus status() const;

    // Called on first use or certificate change. The caller must obtain explicit
    // approval after displaying the SHA-256 fingerprint. No callback means reject.
    std::function<bool(const CastDevice&, std::string_view fingerprint, bool changed)> onTrustCertificate;
    std::function<void()> onChanged;
    std::function<void()> onTrackEnded;
    std::function<void(std::string, bool)> onToast;

    void setResolveStreamForTests(ResolveStreamFn fn);
    void setSoapTransportForTests(SoapFn fn);
    const CastMediaServer& mediaServer() const { return _server; }

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
    CastDiscoveryService _discovery;
    CastMediaServer _server;
};

} // namespace ot::cast
