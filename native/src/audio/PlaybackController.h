#pragma once

#include "audio/AudioEngine.h"
#include "audio/PreviewSession.h"
#include "audio/RadioPlayback.h"
#include "audio/StreamResolver.h"
#include "audio/Wasapi.h"

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::audio {

class HttpMediaBuffer;

struct CloudTrackRequest {
    std::string trackId;
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    std::wstring coverSource;
    int64_t durationHintMs = -1;
    int64_t startMs = 0;
    bool highQuality = true;
    int qualityTier = 0; // 0 = High, 1 = Low (<=128 kbps), 2 = Max (best available)
    bool allowWebm = true;
    bool bypassCache = false;
    bool autoplay = true;
    bool normalizeVolume = false;
    int loudnessTarget = -14;
    std::string altSource;
    std::string altSourceInstance;
    bool altSoundCloud = true;
};

struct PlaybackSnapshot {
    std::filesystem::path file;
    std::string title;
    std::string artist;
    std::string error;
    int64_t positionMs = 0;
    int64_t durationMs = -1;
    bool playing = false;
    bool active = false;
    bool starting = false;
    bool radio = false;
    std::string trackId;
    std::wstring coverSource;
    std::string videoId;
    uint64_t generation = 0;
    bool ended = false;
    bool failed = false;
    EngineErrorKind errorKind = EngineErrorKind::None;
    bool streamIsWebm = false;
    bool fromCache = false;
    std::string radioStationName;
    std::string radioStreamTitle;
    bool crossfading = false;
    bool autoMixing = false;
    float playbackSpeed = 1.0f;
    // Wave 2A: Live audio codec/bitrate telemetry (D1-11) & preview state (D2-17)
    std::string audioCodec;
    int audioBitrateKbps = 0;
    std::string audioSource;
    int audioItag = 0;
    bool previewActive = false;
    std::string previewTrackId;
    std::string previewError;
    bool preloading = false;
    std::string preloadedTrackId;
    // Wave 4A: Live WASAPI exclusive & SpeechDsp telemetry (D6-13, D6-15)
    bool exclusiveActive = false;
    int outputSampleRateHz = 0;
    int outputBitDepth = 0;
    std::string exclusiveFallbackReason;
    uint64_t speechFramesDropped = 0;
};

// Owns the decoder engine, stream resolver bridge, and WASAPI render client for local, online cloud, and live radio.
class PlaybackController {
public:
    PlaybackController();
    ~PlaybackController();
    PlaybackController(const PlaybackController&) = delete;
    PlaybackController& operator=(const PlaybackController&) = delete;

    void setStreamDependencies(std::shared_ptr<StreamResolver> resolver, std::shared_ptr<AudioCacheStore> cache);

    bool playFile(const std::filesystem::path& file, std::string title, std::string artist,
                  int64_t durationHintMs, std::wstring_view outputDeviceId, bool exclusive, float volume,
                  std::string* error = nullptr);
    bool playCloudTrack(CloudTrackRequest request, std::wstring_view outputDeviceId, bool exclusive, float volume,
                        std::string* error = nullptr);
    bool playRadio(std::string stationId, std::string stationUrl, std::string title, std::string artist,
                   std::wstring coverSource, std::wstring_view outputDeviceId, bool exclusive, float volume,
                   std::string* error = nullptr);
    void toggle();
    void pause();
    void seekMs(int64_t positionMs);
    void stop();
    void setVolume(float volume);
    void setSpeech(SpeechDsp speech);
    void setEqualizer(const EqSettings& settings);
    void setCrossfeed(CrossfeedPreset preset);
    void setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles);
    void setAltSource(std::string kind, std::string instance, bool soundCloud);
    void setPlaybackSpeed(float speed);
    float playbackSpeed() const;
    void setLoudnessSettings(bool normalizeVolume, int targetLufs);
    void setFadeOutGain(float gain01);
    bool beginTransition(const std::filesystem::path& incomingFile, std::string_view mode, int crossfadeSec,
                         std::string* error = nullptr);
    // Wave 2A (D6-04): Off-thread next-track preloading with cancellation.
    void preloadTrack(CloudTrackRequest request);
    void cancelPreload();
    bool isTrackPreloaded(std::string_view trackId) const;
    // Wave 2A (D2-17) + Wave 10C: 20-second song preview (local file or async online track via StreamResolver).
    bool startPreviewFile(const std::filesystem::path& file, std::string trackId, int64_t startMs, float gain = 1.0f,
                          std::string* error = nullptr);
    bool startPreviewOnline(CloudTrackRequest request, int64_t startMs, float gain = 1.0f,
                            std::string* error = nullptr);
    void cancelPreviewResolve();
    void stopPreview();
    bool previewActive() const {
        return _engine.previewActive() || _previewJobActive.load(std::memory_order_acquire);
    }
    const Spectrum& spectrum() const { return _engine.spectrum(); }
    PlaybackSnapshot snapshot();
    uint64_t generation() const { return _generation.load(std::memory_order_acquire); }

    // Exposed for unit tests: safe UTF-8/Latin-1 ICY metadata sanitizer, "Artist - Title" splitter, and badge formatter.
    static std::string sanitizeIcyText(std::string_view raw);
    static std::pair<std::string, std::string> parseIcyTitle(std::string_view raw);
    static std::wstring formatAudioBadge(std::string_view codec, int bitrateKbps);
    static std::string detectLocalCodec(const std::filesystem::path& file);
    static int estimateLocalBitrateKbps(const std::filesystem::path& file, int64_t durationMs);

private:
    std::size_t render(float* stereo, std::size_t frames);

    AudioEngine _engine;
    radio::RadioPlayback _radio;
    WasapiOutput _output;
    std::shared_ptr<StreamResolver> _resolver;
    std::shared_ptr<AudioCacheStore> _cache;
    std::shared_ptr<HttpMediaBuffer> _activeStreamBuffer;

    std::thread _radioStartThread;
    std::atomic<bool> _radioStarting{false};
    std::atomic<bool> _radioCancel{false};
    std::atomic<bool> _radioActive{false};

    std::thread _cloudStartThread;
    std::atomic<bool> _cloudStarting{false};
    std::atomic<bool> _cloudCancel{false};
    std::atomic<bool> _cloudActive{false};
    std::atomic<bool> _cloudFailed{false};
    std::atomic<EngineErrorKind> _cloudErrorKind{EngineErrorKind::None};
    std::atomic<int64_t> _pendingSeekMs{-1};
    std::atomic<bool> _pendingAutoplay{true};
    std::atomic<uint64_t> _generation{0};

    mutable std::mutex _settingsMutex;
    EqSettings _equalizer{};
    CrossfeedPreset _crossfeedPreset = CrossfeedPreset::Off;
    std::map<std::wstring, PeqProfile> _deviceEqProfiles;
    std::string _altSourceKind = "off";
    std::string _altSourceInstance;
    bool _altSoundCloud = true;
    float _volume = 1.0f;
    std::filesystem::path _file;
    std::string _title;
    std::string _artist;
    std::string _trackId;
    std::string _videoId;
    std::wstring _coverSource;
    std::string _audioCodec;
    int _audioBitrateKbps = 0;
    std::string _audioSource;
    int _audioItag = 0;
    std::string _previewTrackId;
    std::string _previewError;
    int64_t _previewStartedMs = 0;
    struct PreviewResolveJob {
        uint64_t gen = 0;
        uint64_t sessionId = 0;
        std::string trackId;
        int64_t startMs = 0;
        float gain = 1.0f;
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
        bool ok = false;
        std::filesystem::path file;
        std::string error;
    };
    struct PreviewPortImpl;
    void syncPreviewActiveLocked();
    std::atomic<uint64_t> _previewGen{0};
    std::atomic<bool> _previewJobActive{false};
    std::shared_ptr<PreviewResolveJob> _previewJob;
    std::unique_ptr<PreviewPortImpl> _previewPort;
    std::unique_ptr<preview::Session> _previewSession;
    std::string _radioTrackId;
    std::wstring _radioCoverSource;
    std::string _radioStationName;
    std::string _radioStreamTitle;
    std::string _error;
    int64_t _durationHintMs = -1;
    bool _streamIsWebm = false;
    bool _fromCache = false;
    bool _normalizeVolume = true;
    int _loudnessTarget = -14;
    bool _hasTrackLoudness = false;
    double _trackLoudnessDb = -14.0;
    float _playbackSpeed = 1.0f;
    SpeechDsp _speech{};
    std::vector<float> _sourceBuffer;

    // Off-thread next-track preloader (Wave 2A, D6-04).
    std::thread _preloadThread;
    std::atomic<bool> _preloadCancel{false};
    std::atomic<bool> _preloadBusy{false};
    std::string _preloadedTrackId;
    std::string _preloadingTrackId;
    ResolvedAudioStream _preloadedStream;
};

} // namespace ot::audio
