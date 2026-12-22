// Playback engine: a background decode thread fills ~1 s PCM rings that the device side drains. Decoding, seeking and
// the gain stage are separated so each can be tested: the rings are PcmRing, the gains are MixGains, and this class
// only owns the thread, the decoders and the position bookkeeping.
//
// Slots: the main track, the incoming track of a crossfade (both through MixGains::crossfadeGains), and a 20 s preview
// with its own gain (MixGains::previewGains ducks the main slot while it is audible). Every slot has its own ring, so a
// crossfade never steals the main track's buffer.
//
// The spectrum tap sits before the volume stage (visualisers do not shrink with the knob), ReplayGain is applied with
// its peak guard, speech processing (silence trimming + voice boost) and the 10-band / parametric equalisers run on the
// mixed main stream, and a seek re-opens the container and skips packets by timestamp before the ring is refilled.
#pragma once

#include "audio/Crossfeed.h"
#include "audio/Dsp.h"
#include "audio/Equalizer.h"
#include "audio/MixGains.h"
#include "audio/ParametricEq.h"
#include "audio/PcmRing.h"
#include "audio/SpeechDsp.h"
#include "audio/Spectrum.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ot::audio {

namespace radio {
class RadioByteStream;
}
class HttpMediaBuffer;

enum class EngineErrorKind { None, Network, UnsupportedFormat, Device, Other };

struct EngineStats {
    uint64_t framesDecoded = 0;
    uint64_t framesRead = 0;
    int packetsDecoded = 0;
    int seeks = 0;
    uint64_t speechFramesDropped = 0;
    bool eof = false;
    bool ringEmpty = true;
    bool failed = false;
    EngineErrorKind errorKind = EngineErrorKind::None;
    bool crossfading = false;
    bool previewActive = false;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool open(const std::filesystem::path& webmOpus, std::string* error = nullptr);
    // Opens a progressive HTTP stream (1 MB ranged buffer + Xiph / Media Foundation decoder). Blocking until
    // content length and initial audio headers arrive (call from a playback worker thread).
    bool openStream(std::shared_ptr<HttpMediaBuffer> buffer, const std::string& mimeType,
                    EngineErrorKind* errorKind = nullptr, std::string* error = nullptr,
                    uint32_t outputRate = 48000);
    // Opens a non-seekable Ogg/Opus byte source (after ICY metadata has been stripped) into the regular decode ring.
    bool openLiveOggOpus(std::shared_ptr<radio::RadioByteStream> stream, std::string* error = nullptr);
    // Opens a non-seekable Ogg/Vorbis byte source into the regular decode ring.
    bool openLiveOggVorbis(std::shared_ptr<radio::RadioByteStream> stream, std::string* error = nullptr);
    // Opens a non-seekable MP3 byte source through Media Foundation into the regular decode ring.
    bool openLiveMediaFoundation(std::shared_ptr<radio::RadioByteStream> stream, std::string* error = nullptr);
    // Opens ADTS AAC frames through the Windows AAC decoder MFT into the regular decode ring.
    bool openLiveAdtsAac(std::shared_ptr<radio::RadioByteStream> stream, std::string* error = nullptr);
    void close();

    // A second decoder that fades in over `durationMs` while the current track fades out (equal power). The incoming
    // track becomes the main one when the ramp completes; a second call replaces an unfinished fade.
    bool beginCrossfade(const std::filesystem::path& webmOpus, int64_t durationMs, std::string* error = nullptr);
    // Analyze bounded outgoing/incoming excerpts, schedule a phrase-aware transition, and use beat-anchored tempo
    // stretch plus bass-swap crossover when both beat grids are usable. If analysis fails, a safe equal-power fade is
    // scheduled instead. Call from a worker thread, never from the device render callback.
    bool beginAutoMixCrossfade(const std::filesystem::path& incomingFile, int fallbackCrossfadeSec = 8,
                               std::string* error = nullptr);
    bool crossfading() const { return _crossfading.load(); }
    bool autoMixing() const { return _autoMixing.load(); }

    // Opens a preview in the preview slot from `startMs`. It has its own gain; the main slot is ducked while it is
    // audible. Returns false without touching the main slot on failure.
    bool startPreview(const std::filesystem::path& webmOpus, int64_t startMs, float gain = 1.0f,
                      std::string* error = nullptr);
    void stopPreview();
    bool previewActive() const { return _previewActive.load(); }

    void play();
    void pause();
    bool playing() const { return _playing.load(); }

    uint32_t sampleRate() const { return _sampleRate.load(std::memory_order_acquire); }
    uint32_t channels() const { return _channels.load(std::memory_order_acquire); }

    void seekMs(int64_t ms);
    int64_t positionMs() const;
    int64_t durationMs() const { return _durationMs.load(); }

    void setVolume(float slider01);           // cubic curve, as the slider uses
    void setReplayGain(float trackGainDb, float trackPeak);
    void setMuted(bool muted) { _muted.store(muted); }
    // User playback speed (0.5x .. 2.0x). Clean zero-overhead bypass at 1.0x.
    void setPlaybackSpeed(float speed);
    float playbackSpeed() const { return _userSpeed.load(std::memory_order_relaxed); }
    // External smooth fade multiplier (used by Sleep Timer fade-out before pause).
    void setFadeOutGain(float gain01) { _fadeOutGain.store(std::clamp(gain01, 0.0f, 1.0f), std::memory_order_relaxed); }
    float fadeOutGain() const { return _fadeOutGain.load(std::memory_order_relaxed); }

    // Podcast processing: silence trimming and voice boost run on the main slot's stream.
    void setSpeech(SpeechDsp settings);
    SpeechDsp speech() const { return _speech; }
    // 10-band and parametric EQ run on the mixed main output (after speech processing).
    void setEqualizer(const EqSettings& settings);
    void setParametricEq(const PeqProfile& profile);
    void setCrossfeed(CrossfeedPreset preset);
    CrossfeedPreset crossfeed() const;
    // Called by the output owner after its selected WASAPI device changes. Empty selects the Windows-default profile.
    void setOutputDeviceId(std::wstring_view deviceId);
    // Replaces the per-endpoint AutoEq profiles; the currently selected device is applied on the next read.
    void setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles);

    size_t read(float* out, size_t frames);   // drains the slots and applies the gain stage
    // Channel-bounded variant for RT callers whose output buffer holds `maxChannels` interleaved samples/frame.
    size_t read(float* out, size_t frames, uint32_t maxChannels, uint32_t* outChannels = nullptr);
    const Spectrum& spectrum() const { return _spectrum; }
    Spectrum& spectrum() { return _spectrum; }
    EngineStats stats() const;
    const std::string& lastError() const { return _error; }
    std::string streamError() const;
    EngineErrorKind lastErrorKind() const;

private:
    struct Slot;
    struct SlotSet {
        std::shared_ptr<Slot> main;
        std::shared_ptr<Slot> fade;
        std::shared_ptr<Slot> preview;
    };

    SlotSet slots() const;
    bool canRetireFromRt(size_t count = 1) const;
    void retireFromRt(std::shared_ptr<Slot>& slot);
    void drainRetiredSlots();
    std::shared_ptr<Slot> openSlot(const std::filesystem::path& file, std::string* error);
    void worker();
    static bool decodeOnePacket(Slot& slot);
    static bool restartAt(Slot& slot, int64_t ms);
    size_t readSlot(Slot& slot, float* out, size_t frames, bool allowSpeech, SpeechDsp speech);
    void configureDsp(uint32_t sampleRate, uint32_t channels);

    mutable std::mutex _slotMutex;
    std::shared_ptr<Slot> _main;
    std::shared_ptr<Slot> _fade;
    std::shared_ptr<Slot> _preview;
    static constexpr size_t kRetiredRingSize = 64;
    std::array<std::shared_ptr<Slot>, kRetiredRingSize> _retiredRing{};
    std::atomic<size_t> _retiredHead{0};
    std::atomic<size_t> _retiredTail{0};

    std::thread _thread;
    mutable std::mutex _mutex;
    std::condition_variable _cv;
    std::atomic<bool> _stop{false};

    Spectrum _spectrum;
    mutable std::mutex _dspMutex;
    Equalizer _equalizer;
    ParametricEq _parametric;
    Crossfeed _crossfeed;
    CrossfeedPreset _crossfeedPreset = CrossfeedPreset::Off;
    EqSettings _eqSettings;
    PeqProfile _peqProfile;
    PeqProfile _manualPeqProfile;
    std::map<std::wstring, PeqProfile> _deviceEqProfiles;
    std::wstring _outputDeviceId;
    bool _eqDirty = true;
    bool _peqDirty = true;
    bool _crossfeedDirty = true;
    uint32_t _dspRate = 0;
    uint32_t _dspChannels = 0;
    SpeechDsp _speech;
    SpeechDsp _cachedSpeech;
    SlotSet _cachedRenderSlots;

    std::vector<float> _mainBuf;
    std::vector<float> _fadeBuf;
    std::vector<float> _previewBuf;
    std::vector<float> _speedPullBuf;
    std::unique_ptr<WsolaTimeStretch> _userStretch;
    std::unique_ptr<LookAheadLimiter> _loudnessLimiter;
    std::atomic<bool> _userStretchReset{false};
    std::atomic<float> _userSpeed{1.0f};
    std::atomic<float> _fadeOutGain{1.0f};
    std::atomic<bool> _autoMixing{false};
    uint32_t _userStretchRate = 0;
    uint32_t _userStretchChannels = 0;
    int _limiterRate = 0;
    int _limiterChannels = 0;

    std::atomic<bool> _playing{false};
    std::atomic<bool> _muted{false};
    std::atomic<float> _volume{0.5f};
    std::atomic<float> _gain{1.0f};
    std::atomic<bool> _crossfading{false};
    std::atomic<bool> _previewActive{false};
    std::atomic<float> _previewGain{1.0f};
    float _previewDuckEnv = 0.0f;   // render-thread only smooth ducking envelope (0..1)
    float _previewFadeEnv = 0.0f;   // render-thread only preview fade-in/out envelope (0..1)

    std::atomic<uint32_t> _sampleRate{48000};
    std::atomic<uint32_t> _channels{2};
    std::atomic<int64_t> _durationMs{-1};
    std::string _error;
};

} // namespace ot::audio
