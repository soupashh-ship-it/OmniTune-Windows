#pragma once

#include "audio/AudioEngine.h"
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
    bool allowWebm = true;
    bool bypassCache = false;
    bool autoplay = true;
    bool normalizeVolume = false;
    int loudnessTarget = -14;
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
};

// Owns the decoder engine, stream resolver bridge, and WASAPI render client for local, online cloud, and live radio.
class PlaybackController {
public:
    PlaybackController() = default;
    ~PlaybackController();
    PlaybackController(const PlaybackController&) = delete;
    PlaybackController& operator=(const PlaybackController&) = delete;

    void setStreamDependencies(std::shared_ptr<StreamResolver> resolver, AudioCacheStore* cache);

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
    void setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles);
    void setPlaybackSpeed(float speed);
    float playbackSpeed() const;
    void setLoudnessSettings(bool normalizeVolume, int targetLufs);
    void setFadeOutGain(float gain01);
    bool beginTransition(const std::filesystem::path& incomingFile, std::string_view mode, int crossfadeSec,
                         std::string* error = nullptr);
    const Spectrum& spectrum() const { return _engine.spectrum(); }
    PlaybackSnapshot snapshot();
    uint64_t generation() const { return _generation.load(std::memory_order_acquire); }

    // Exposed for unit tests: safe UTF-8/Latin-1 ICY metadata sanitizer and "Artist - Title" splitter.
    static std::string sanitizeIcyText(std::string_view raw);
    static std::pair<std::string, std::string> parseIcyTitle(std::string_view raw);

private:
    std::size_t render(float* stereo, std::size_t frames);

    AudioEngine _engine;
    radio::RadioPlayback _radio;
    WasapiOutput _output;
    std::shared_ptr<StreamResolver> _resolver;
    AudioCacheStore* _cache = nullptr;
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
    std::map<std::wstring, PeqProfile> _deviceEqProfiles;
    float _volume = 1.0f;
    std::filesystem::path _file;
    std::string _title;
    std::string _artist;
    std::string _trackId;
    std::string _videoId;
    std::wstring _coverSource;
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
};

} // namespace ot::audio
