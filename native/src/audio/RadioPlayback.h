#pragma once

#include "audio/LiveRadioStream.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace ot::audio {
class AudioEngine;
}

namespace ot::audio::radio {

// Owns raw HTTP Shoutcast/ICY and HLS readers and routes Ogg, MP3, ADTS AAC, or fragmented MP4 into AudioEngine.
// Ogg uses opusfile/vorbisfile; MP3/AAC/fMP4 use Media Foundation decoders; HLS fetches use guarded HttpClient.
class RadioPlayback {
public:
    RadioPlayback() = default;
    ~RadioPlayback();
    RadioPlayback(const RadioPlayback&) = delete;
    RadioPlayback& operator=(const RadioPlayback&) = delete;

    bool start(AudioEngine& engine, std::string stationUrl, IcyDemuxer::TitleCallback onTitle = {},
               std::string* error = nullptr, const std::atomic<bool>* cancel = nullptr);
    // Starts an HLS playlist using an injected fetcher (production uses guarded HttpClient; tests can stay offline).
    bool startHls(AudioEngine& engine, std::string playlistUrl, HlsSession::FetchBytes fetch,
                  IcyDemuxer::TitleCallback onTitle = {}, std::string* error = nullptr,
                  const std::atomic<bool>* cancel = nullptr);
    void stop();
    bool active() const { return _active.load(std::memory_order_relaxed); }
    std::string lastError() const;

private:
    using FeedSource = std::function<bool(const std::shared_ptr<RadioByteStream>&, std::atomic<bool>&,
                                          const IcyDemuxer::TitleCallback&, std::string&)>;
    bool startWithFeed(AudioEngine& engine, std::string stationUrl, IcyDemuxer::TitleCallback onTitle,
                       FeedSource feed, std::string* error, const std::atomic<bool>* cancel);

    std::shared_ptr<RadioByteStream> _stream;
    AudioEngine* _engine = nullptr; // non-owning; the engine must outlive this playback owner
    std::thread _networkThread;
    std::atomic<bool> _stop{false};
    std::atomic<bool> _active{false};
    mutable std::mutex _mutex;
    std::string _error;
};

} // namespace ot::audio::radio
