// Playback engine: a background decode thread fills a ~1 s PCM ring that the device side drains. Decoding, seeking and
// the gain stage are separated so each can be tested: the ring is PcmRing, the gains are MixGains, and this class only
// owns the thread, the decoder and the position bookkeeping.
//
// The spectrum tap sits before the volume stage (visualisers do not shrink with the knob), ReplayGain is applied with
// its peak guard, and a seek re-opens the container and skips packets by timestamp before the ring is refilled.
#pragma once

#include "audio/MixGains.h"
#include "audio/PcmRing.h"
#include "audio/Spectrum.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace ot::audio {

struct EngineStats {
    uint64_t framesDecoded = 0;
    uint64_t framesRead = 0;
    int packetsDecoded = 0;
    int seeks = 0;
    bool eof = false;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool open(const std::filesystem::path& webmOpus, std::string* error = nullptr);
    void close();

    void play();
    void pause();
    bool playing() const { return _playing.load(); }

    void seekMs(int64_t ms);
    int64_t positionMs() const;
    int64_t durationMs() const { return _durationMs; }

    void setVolume(float slider01);           // cubic curve, as the slider uses
    void setReplayGain(float trackGainDb, float trackPeak);
    void setMuted(bool muted) { _muted.store(muted); }

    size_t read(float* out, size_t frames);   // drains the ring and applies the gain stage
    const Spectrum& spectrum() const { return _spectrum; }
    Spectrum& spectrum() { return _spectrum; }
    EngineStats stats() const;
    const std::string& lastError() const { return _error; }

private:
    void worker();
    bool decodeOnePacket();
    bool restartAt(int64_t ms);

    struct Impl;
    std::unique_ptr<Impl> _impl;

    PcmRing _ring;
    Spectrum _spectrum;
    std::thread _thread;
    mutable std::mutex _mutex;
    std::condition_variable _cv;

    std::atomic<bool> _playing{false};
    std::atomic<bool> _stop{false};
    std::atomic<bool> _muted{false};
    std::atomic<float> _volume{0.5f};
    std::atomic<float> _gain{1.0f};
    std::atomic<int64_t> _seekRequest{-1};
    std::atomic<int64_t> _baseFrames{0};
    std::atomic<uint64_t> _framesDecoded{0};
    std::atomic<uint64_t> _framesRead{0};
    std::atomic<int> _packets{0};
    std::atomic<int> _seeks{0};
    std::atomic<bool> _eof{false};

    uint32_t _sampleRate = 48000;
    uint32_t _channels = 2;
    int64_t _durationMs = -1;
    std::string _error;
};

} // namespace ot::audio
