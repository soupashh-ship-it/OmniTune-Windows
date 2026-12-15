#include "audio/RadioPlayback.h"

#include "audio/AudioEngine.h"
#include "audio/Fmp4Aac.h"
#include "core/Http.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::audio::radio {

namespace {

bool endsWithI(std::string_view value, std::string_view suffix) {
    if (value.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i) {
        const auto ch = static_cast<unsigned char>(value[value.size() - suffix.size() + i]);
        if (static_cast<char>(std::tolower(ch)) != suffix[i]) return false;
    }
    return true;
}

bool isStationPlaylistUrl(std::string_view url) {
    const size_t suffixEnd = url.find_first_of("?#");
    const std::string_view path = url.substr(0, suffixEnd);
    return endsWithI(path, ".pls") || endsWithI(path, ".m3u") || endsWithI(path, ".m3u8") ||
           endsWithI(path, ".asx");
}

bool looksLikeFmp4Initialization(std::span<const uint8_t> bytes) {
    return bytes.size() >= 8 && bytes[4] == 'f' && bytes[5] == 't' && bytes[6] == 'y' && bytes[7] == 'p';
}

std::optional<std::vector<uint8_t>> fetchHttpBytes(std::string_view url, std::string& error) {
    const core::HttpResponse response = core::HttpClient::get().get(url);
    if (!response.ok()) {
        error = response.error.empty() ? "HLS HTTP request returned status " + std::to_string(response.status)
                                       : response.error;
        return std::nullopt;
    }
    return std::vector<uint8_t>(response.body.begin(), response.body.end());
}

std::optional<PlaylistDocument> fetchHttpPlaylist(std::string_view url, std::string& error) {
    const core::HttpResponse response = core::HttpClient::get().get(url);
    if (!response.ok()) {
        error = response.error.empty() ? "radio playlist request returned status " + std::to_string(response.status)
                                       : response.error;
        return std::nullopt;
    }
    return PlaylistDocument{response.finalUrl, response.contentType, response.body};
}

} // namespace

RadioPlayback::~RadioPlayback() { stop(); }

bool RadioPlayback::start(AudioEngine& engine, std::string stationUrl, IcyDemuxer::TitleCallback onTitle,
                          std::string* error, const std::atomic<bool>* cancel) {
    if (isStationPlaylistUrl(stationUrl)) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            if (error) *error = "radio playback cancelled";
            return false;
        }
        std::string resolveError;
        const auto target = resolveStationPlaylist(stationUrl, &fetchHttpPlaylist, &resolveError);
        if (!target) {
            if (error) *error = std::move(resolveError);
            return false;
        }
        stationUrl = target->url;
        if (target->hls)
            return startHls(engine, std::move(stationUrl), &fetchHttpBytes, std::move(onTitle), error, cancel);
    }
    std::string scheme = stationUrl.substr(0, stationUrl.find(':'));
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    const std::string sourceUrl = stationUrl;
    if (scheme == "https") {
        FeedSource feed = [url = std::move(stationUrl)](const std::shared_ptr<RadioByteStream>& stream,
                                                        std::atomic<bool>& stop,
                                                        const IcyDemuxer::TitleCallback& title,
                                                        std::string& networkError) {
            const bool completed = readShoutcastHttp(
                url, stop,
                [&](std::span<const uint8_t> bytes) {
                    if (stop.load(std::memory_order_relaxed)) return;
                    if (!stream->push(bytes)) stop.store(true, std::memory_order_relaxed);
                },
                [&](std::string_view value) {
                    if (!title) return;
                    try {
                        title(value);
                    } catch (...) {
                        // A UI observer cannot unwind through the network reader thread.
                    }
                },
                &networkError);
            return completed || stop.load(std::memory_order_relaxed);
        };
        return startWithFeed(engine, sourceUrl, std::move(onTitle), std::move(feed), error, cancel);
    }
    if (scheme != "http") {
        if (error) *error = "raw Shoutcast playback currently requires HTTP";
        return false;
    }

    FeedSource feed = [url = std::move(stationUrl)](const std::shared_ptr<RadioByteStream>& stream,
                                                    std::atomic<bool>& stop,
                                                    const IcyDemuxer::TitleCallback& title,
                                                    std::string& networkError) {
        return readRawShoutcastTcp(
            url, stop,
            [&](std::span<const uint8_t> bytes) {
                if (!stream->push(bytes)) stop.store(true, std::memory_order_relaxed);
            },
            [&](std::string_view value) {
                if (!title) return;
                try {
                    title(value);
                } catch (...) {
                    // A UI observer cannot unwind through the socket reader thread.
                }
            },
            &networkError);
    };
    return startWithFeed(engine, sourceUrl, std::move(onTitle), std::move(feed), error, cancel);
}

bool RadioPlayback::startHls(AudioEngine& engine, std::string playlistUrl, HlsSession::FetchBytes fetch,
                             IcyDemuxer::TitleCallback onTitle, std::string* error,
                             const std::atomic<bool>* cancel) {
    if (!fetch) {
        if (error) *error = "HLS playback requires a fetch callback";
        return false;
    }
    const std::string sourceUrl = playlistUrl;
    FeedSource feed = [playlistUrl = std::move(playlistUrl), fetch = std::move(fetch)](
                          const std::shared_ptr<RadioByteStream>& stream, std::atomic<bool>& stop,
                          const IcyDemuxer::TitleCallback&, std::string& networkError) {
        HlsSession session;
        MpegTsAacDemuxer transportDemuxer;
        Fmp4AacDemuxer fmp4Demuxer;
        bool mediaModeSelected = false;
        bool transportStream = false;
        bool fragmentedMp4 = false;
        while (!stop.load(std::memory_order_relaxed)) {
            const bool polled = session.poll(playlistUrl, fetch,
                [&](std::string_view, bool initialization, std::span<const uint8_t> bytes) {
                    if (initialization) {
                        if (fragmentedMp4 || looksLikeFmp4Initialization(bytes)) {
                            fragmentedMp4 = true;
                            mediaModeSelected = true;
                            return fmp4Demuxer.setInitializationSegment(bytes, &networkError);
                        }
                        return !stop.load(std::memory_order_relaxed) && stream->push(bytes);
                    }
                    if (!mediaModeSelected) {
                        mediaModeSelected = true;
                        transportStream = looksLikeMpegTransportStream(bytes);
                    }
                    if (fragmentedMp4) {
                        std::vector<uint8_t> adts;
                        if (!fmp4Demuxer.feed(bytes, adts, &networkError)) return false;
                        return adts.empty() || (!stop.load(std::memory_order_relaxed) && stream->push(adts));
                    }
                    if (!transportStream) return !stop.load(std::memory_order_relaxed) && stream->push(bytes);
                    std::vector<uint8_t> adts;
                    if (!transportDemuxer.feed(bytes, adts, &networkError)) return false;
                    return adts.empty() || (!stop.load(std::memory_order_relaxed) && stream->push(adts));
                }, &networkError);
            if (!polled) return stop.load(std::memory_order_relaxed);
            if (session.endList()) {
                if (transportStream) {
                    std::vector<uint8_t> adts;
                    if (!transportDemuxer.finish(adts, &networkError)) return false;
                    if (!adts.empty() && !stream->push(adts)) return stop.load(std::memory_order_relaxed);
                }
                return true;
            }
            for (int elapsed = 0; elapsed < session.refreshIntervalMs() && !stop.load(std::memory_order_relaxed);
                 elapsed += 100) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
        return true;
    };
    return startWithFeed(engine, sourceUrl, std::move(onTitle), std::move(feed), error, cancel);
}

bool RadioPlayback::startWithFeed(AudioEngine& engine, std::string stationUrl, IcyDemuxer::TitleCallback onTitle,
                                  FeedSource feed, std::string* error, const std::atomic<bool>* cancel) {
    std::string reason;
    if (!validateStationUrl(stationUrl, &reason)) {
        if (error) *error = "station URL blocked: " + reason;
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
    _networkThread = std::thread([this, stream, onTitle = std::move(onTitle), feed = std::move(feed)] {
        std::string networkError;
        const bool connected = feed(stream, _stop, onTitle, networkError);
        stream->finish();
        if (!connected && !_stop.load(std::memory_order_relaxed)) {
            std::lock_guard lock(_mutex);
            _error = networkError.empty() ? "radio connection ended" : std::move(networkError);
        }
        _active.store(false, std::memory_order_relaxed);
    });

    const auto wasCancelled = [cancel] { return cancel && cancel->load(std::memory_order_relaxed); };
    const auto prefixDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    std::vector<uint8_t> prefix;
    while (prefix.size() < 512 && !stream->finished() && std::chrono::steady_clock::now() < prefixDeadline) {
        if (wasCancelled()) break;
        prefix = stream->peek(512, std::chrono::milliseconds(50));
    }
    if (wasCancelled()) {
        _stop.store(true, std::memory_order_relaxed);
        stream->finish();
        if (_networkThread.joinable()) _networkThread.join();
        {
            std::lock_guard lock(_mutex);
            _stream.reset();
            _engine = nullptr;
        }
        if (error) *error = "radio playback cancelled";
        return false;
    }
    const LiveAudioFormat format = detectAudioFormat(prefix);
    std::string decodeError;
    bool opened = false;
    switch (format) {
    case LiveAudioFormat::OggOpus: opened = engine.openLiveOggOpus(stream, &decodeError); break;
    case LiveAudioFormat::OggVorbis: opened = engine.openLiveOggVorbis(stream, &decodeError); break;
    case LiveAudioFormat::FragmentedMp4:
    case LiveAudioFormat::Mp3: opened = engine.openLiveMediaFoundation(stream, &decodeError); break;
    case LiveAudioFormat::AacAdts: opened = engine.openLiveAdtsAac(stream, &decodeError); break;
    case LiveAudioFormat::Unknown: break;
    }
    if (wasCancelled()) {
        _stop.store(true, std::memory_order_relaxed);
        stream->finish();
        if (opened) engine.close();
        if (_networkThread.joinable()) _networkThread.join();
        {
            std::lock_guard lock(_mutex);
            _stream.reset();
            _engine = nullptr;
        }
        if (error) *error = "radio playback cancelled";
        return false;
    }
    if (!opened) {
        if (decodeError.empty()) {
            decodeError = prefix.empty() ? "radio stream did not provide audio data"
                                         : "radio stream format is not Ogg Opus/Vorbis, fragmented MP4, MP3, or ADTS AAC";
        }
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
