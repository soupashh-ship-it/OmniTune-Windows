#pragma once

#include "audio/LiveRadioStream.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace ot::audio {
class AudioEngine;
}

namespace ot::audio::radio {

// Owns a raw HTTP Shoutcast/ICY reader and routes stripped Ogg/Opus, MP3, or ADTS AAC bytes into AudioEngine.
// Ogg/Opus uses opusfile; MP3 uses Media Foundation's byte-stream reader; ADTS AAC uses the AAC decoder MFT.
// HTTPS, HLS segment playback, and Ogg Vorbis station playback are separate paths.
class RadioPlayback {
public:
    RadioPlayback() = default;
    ~RadioPlayback();
    RadioPlayback(const RadioPlayback&) = delete;
    RadioPlayback& operator=(const RadioPlayback&) = delete;

    bool start(AudioEngine& engine, std::string stationUrl, IcyDemuxer::TitleCallback onTitle = {},
               std::string* error = nullptr);
    void stop();
    bool active() const { return _active.load(std::memory_order_relaxed); }
    std::string lastError() const;

private:
    std::shared_ptr<RadioByteStream> _stream;
    AudioEngine* _engine = nullptr; // non-owning; the engine must outlive this playback owner
    std::thread _networkThread;
    std::atomic<bool> _stop{false};
    std::atomic<bool> _active{false};
    mutable std::mutex _mutex;
    std::string _error;
};

} // namespace ot::audio::radio
