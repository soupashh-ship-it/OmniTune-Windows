#include "audio/AudioEngine.h"

#include "audio/WasapiMath.h"   // cubicVolume: the slider curve is shared with the device path
#include "audio/WebmOpus.h"

#include <opus.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace ot::audio {

struct AudioEngine::Impl {
    std::filesystem::path file;
    WebmOpusReader reader;
    OpusDecoder* decoder = nullptr;
    std::vector<float> pcm;      // decode scratch
    std::vector<uint8_t> packet;
    int64_t timestampMs = 0;
    bool started = false;
};

namespace {
constexpr size_t kRingFrames = 48000;   // one second at 48 kHz
}

AudioEngine::AudioEngine() : _impl(std::make_unique<Impl>()) {
    _ring.configure(kRingFrames, 2);
}

AudioEngine::~AudioEngine() { close(); }

bool AudioEngine::open(const std::filesystem::path& webmOpus, std::string* error) {
    close();

    _impl->file = webmOpus;
    if (!_impl->reader.open(webmOpus, &_error)) {
        if (error) *error = _error;
        return false;
    }

    _channels = _impl->reader.track().channels;
    _sampleRate = 48000;
    _ring.configure(kRingFrames, _channels);
    _spectrum.setSampleRate(_sampleRate);

    int opusError = 0;
    _impl->decoder = opus_decoder_create(static_cast<opus_int32>(_sampleRate), static_cast<int>(_channels), &opusError);
    if (!_impl->decoder || opusError != OPUS_OK) {
        _error = "opus_decoder_create failed";
        if (error) *error = _error;
        return false;
    }
    _impl->pcm.assign(5760 * _channels, 0.0f);
    _impl->started = true;
    _impl->timestampMs = 0;

    _stop.store(false);
    _eof.store(false);
    _framesDecoded.store(0);
    _framesRead.store(0);
    _packets.store(0);
    _baseFrames.store(0);
    _seekRequest.store(-1);
    _thread = std::thread([this] { worker(); });
    return true;
}

void AudioEngine::close() {
    _stop.store(true);
    _playing.store(false);
    _cv.notify_all();
    if (_thread.joinable()) _thread.join();
    if (_impl) {
        if (_impl->decoder) {
            opus_decoder_destroy(_impl->decoder);
            _impl->decoder = nullptr;
        }
        _impl->started = false;
    }
    _ring.clear();
    _eof.store(true);
}

void AudioEngine::play() {
    _playing.store(true);
    _cv.notify_all();
}

void AudioEngine::pause() { _playing.store(false); }

void AudioEngine::seekMs(int64_t ms) {
    _seekRequest.store(std::max<int64_t>(0, ms));
    _cv.notify_all();
}

int64_t AudioEngine::positionMs() const {
    if (_sampleRate == 0) return 0;
    const uint64_t frames = _framesRead.load(std::memory_order_relaxed);
    return static_cast<int64_t>(frames * 1000 / _sampleRate);
}

void AudioEngine::setVolume(float slider01) { _volume.store(std::clamp(slider01, 0.0f, 1.0f)); }

void AudioEngine::setReplayGain(float trackGainDb, float trackPeak) {
    _gain.store(replayGainLinear(trackGainDb, trackPeak));
}

EngineStats AudioEngine::stats() const {
    EngineStats stats;
    stats.framesDecoded = _framesDecoded.load();
    stats.framesRead = _framesRead.load();
    stats.packetsDecoded = _packets.load();
    stats.seeks = _seeks.load();
    stats.eof = _eof.load();
    return stats;
}

bool AudioEngine::restartAt(int64_t ms) {
    if (!_impl->reader.open(_impl->file, &_error)) return false;

    std::vector<uint8_t> packet;
    int64_t timestamp = 0;
    // Skip packets that end before the target: Opus packets are 20 ms, so this lands within one packet.
    while (_impl->reader.nextPacket(packet, timestamp)) {
        if (timestamp + 20 >= ms) break;
    }
    opus_decoder_ctl(_impl->decoder, OPUS_RESET_STATE);
    _ring.clear();
    _baseFrames.store(static_cast<int64_t>(ms) * _sampleRate / 1000);
    _framesRead.store(static_cast<uint64_t>(_baseFrames.load()));
    _eof.store(false);
    _impl->timestampMs = timestamp;
    return true;
}

bool AudioEngine::decodeOnePacket() {
    if (!_impl->reader.nextPacket(_impl->packet, _impl->timestampMs)) {
        _eof.store(true);
        return false;
    }
    const int frames = opus_decode_float(_impl->decoder, _impl->packet.data(),
                                         static_cast<opus_int32>(_impl->packet.size()), _impl->pcm.data(),
                                         static_cast<int>(_impl->pcm.size() / _channels), 0);
    if (frames <= 0) return true;   // a lost packet: decoder concealment handled it

    // The first packet's pre-skip is discarded so positions match the container timestamps.
    size_t offset = 0;
    if (!_impl->started || _impl->timestampMs <= 20) {
        const int skip = _impl->reader.track().preSkip;
        offset = std::min<size_t>(static_cast<size_t>(std::max(0, skip)), static_cast<size_t>(frames));
        _impl->started = true;
    }
    const size_t produced = static_cast<size_t>(frames) - offset;

    size_t written = 0;
    while (written < produced) {
        const size_t count = _ring.write(_impl->pcm.data() + (offset + written) * _channels, produced - written);
        if (count == 0) break;   // ring full: the caller will come back for the rest
        written += count;
    }
    if (written < produced) {
        // Keep the remainder for the next call by rewinding is not possible with a reader; instead block until space.
        // The worker loop only calls this when there is room for a full packet, so this is a safety net.
        _framesDecoded.fetch_add(written);
        return false;
    }
    _framesDecoded.fetch_add(written);
    _packets.fetch_add(1);
    return true;
}

void AudioEngine::worker() {
    while (!_stop.load()) {
        const int64_t requested = _seekRequest.exchange(-1);
        if (requested >= 0) {
            if (restartAt(requested)) _seeks.fetch_add(1);
        }

        if (!_playing.load()) {
            std::unique_lock lock(_mutex);
            _cv.wait_for(lock, std::chrono::milliseconds(20), [this] {
                return _stop.load() || _playing.load() || _seekRequest.load() >= 0;
            });
            continue;
        }

        // Keep roughly half a second queued.
        if (_ring.availableFrames() > kRingFrames / 2) {
            std::unique_lock lock(_mutex);
            _cv.wait_for(lock, std::chrono::milliseconds(10), [this] { return _stop.load(); });
            continue;
        }
        if (!decodeOnePacket()) {
            if (_eof.load()) {
                std::unique_lock lock(_mutex);
                _cv.wait_for(lock, std::chrono::milliseconds(20), [this] {
                    return _stop.load() || _seekRequest.load() >= 0;
                });
            }
        }
    }
}

size_t AudioEngine::read(float* out, size_t frames) {
    if (!out || frames == 0) return 0;
    if (!_playing.load()) {
        std::fill(out, out + frames * _channels, 0.0f);
        return 0;
    }

    const size_t got = _ring.read(out, frames);
    const size_t samples = got * _channels;

    // Spectrum tap before the volume stage.
    if (got > 0) _spectrum.push(out, got, _channels);

    const float gain = _muted.load() ? 0.0f : cubicVolume(_volume.load()) * _gain.load();
    for (size_t i = 0; i < samples; ++i) out[i] *= gain;
    if (got < frames) std::fill(out + samples, out + frames * _channels, 0.0f);

    _framesRead.fetch_add(got);
    return got;
}

} // namespace ot::audio
