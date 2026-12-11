#include "audio/RadioPlayback.h"

#include "audio/AudioEngine.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace ot::audio::radio {

RadioPlayback::~RadioPlayback() { stop(); }

bool RadioPlayback::start(AudioEngine& engine, std::string stationUrl, IcyDemuxer::TitleCallback onTitle,
                          std::string* error) {
    std::string reason;
    if (!validateStationUrl(stationUrl, &reason)) {
        if (error) *error = "station URL blocked: " + reason;
        return false;
    }
    std::string scheme = stationUrl.substr(0, stationUrl.find(':'));
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (scheme != "http") {
        if (error) *error = "raw Shoutcast playback currently requires HTTP";
        return false;
    }

    stop();
    auto stream = std::make_shared<RadioByteStream>();
    {
        std::lock_guard lock(_mutex);
        _stream = stream;
        _engine = &engine;
        _error.clear();
    }
    _stop.store(false, std::memory_order_relaxed);
    _networkThread = std::thread([this, stream, stationUrl = std::move(stationUrl), onTitle = std::move(onTitle)] {
        std::string networkError;
        const bool connected = readRawShoutcastTcp(
            stationUrl, _stop,
            [this, stream](std::span<const uint8_t> bytes) {
                if (!stream->push(bytes)) _stop.store(true, std::memory_order_relaxed);
            },
            [onTitle](std::string_view title) {
                if (!onTitle) return;
                try {
                    onTitle(title);
                } catch (...) {
                    // A UI observer cannot unwind through the socket reader thread.
                }
            },
            &networkError);
        stream->finish();
        if (!connected && !_stop.load(std::memory_order_relaxed)) {
            std::lock_guard lock(_mutex);
            _error = networkError.empty() ? "radio connection ended" : std::move(networkError);
        }
        _active.store(false, std::memory_order_relaxed);
    });

    std::string decodeError;
    if (!engine.openLiveOggOpus(stream, &decodeError)) {
        _stop.store(true, std::memory_order_relaxed);
        stream->finish();
        if (_networkThread.joinable()) _networkThread.join();
        {
            std::lock_guard lock(_mutex);
            if (error) *error = _error.empty() ? decodeError : _error;
            _stream.reset();
            _engine = nullptr;
        }
        return false;
    }
    engine.play();
    _active.store(!_stop.load(std::memory_order_relaxed) && !stream->finished(), std::memory_order_relaxed);
    return true;
}

void RadioPlayback::stop() {
    _stop.store(true, std::memory_order_relaxed);
    std::shared_ptr<RadioByteStream> stream;
    AudioEngine* engine = nullptr;
    {
        std::lock_guard lock(_mutex);
        stream = _stream;
        engine = _engine;
    }
    if (stream) stream->finish();
    if (engine) engine->close();
    if (_networkThread.joinable()) _networkThread.join();
    _active.store(false, std::memory_order_relaxed);
    {
        std::lock_guard lock(_mutex);
        _stream.reset();
        _engine = nullptr;
    }
}

std::string RadioPlayback::lastError() const {
    std::lock_guard lock(_mutex);
    return _error;
}

} // namespace ot::audio::radio
