#include "audio/AudioEngine.h"

#include "audio/Mp4Audio.h"      // MP4 / M4A / AAC through Media Foundation
#include "audio/OggDecode.h"      // looksLikeOgg: local .ogg files take the opusfile / vorbisfile path
#include "audio/WasapiMath.h"   // cubicVolume: the slider curve is shared with the device path
#include "audio/WebmOpus.h"

#include <opus.h>
#include <opusfile.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace ot::audio {

namespace {
constexpr size_t kRingFrames = 48000;   // one second at 48 kHz
}

struct AudioEngine::Slot {
    enum class Container { Webm, OggOpus, OggVorbis, Mp4 } container = Container::Webm;
    std::filesystem::path file;
    WebmOpusReader reader;
    std::unique_ptr<Mp4AudioSource> mp4;
    OggOpusFile* oggOpus = nullptr;
    OggVorbis_File* vorbis = nullptr;
    int vorbisLink = 0;
    OpusDecoder* decoder = nullptr;
    PcmRing ring;
    std::vector<float> pcm;          // decode scratch
    std::vector<uint8_t> packet;
    std::vector<float> carry;        // undelivered frames of a packet that met a full ring
    size_t carryOffset = 0;
    int64_t timestampMs = 0;
    std::atomic<int64_t> baseFrames{0};
    std::atomic<uint64_t> framesRead{0};
    std::atomic<uint64_t> framesDecoded{0};
    std::atomic<int> packets{0};
    std::atomic<int> seeks{0};
    std::atomic<bool> started{false};
    std::atomic<bool> eof{false};
    std::atomic<bool> playing{false};
    std::atomic<int64_t> seekRequest{-1};
    int64_t pulledFrames = 0;        // frames handed to the silence trimmer (read thread only)
    uint32_t channels = 2;
    uint32_t rate = 48000;
    int64_t durationMs = -1;

    std::unique_ptr<SilenceTrimmer> trimmer;
    VoiceBoost voice;
    SpeechDsp speechApplied{};
    uint64_t dropped = 0;

    ~Slot() {
        if (decoder) opus_decoder_destroy(decoder);
        if (oggOpus) op_free(oggOpus);
        if (vorbis) {
            ov_clear(vorbis);
            delete vorbis;
        }
    }
};

AudioEngine::AudioEngine() {
    _mainBuf.reserve(kRingFrames * 2);
    _fadeBuf.reserve(kRingFrames * 2);
    _previewBuf.reserve(kRingFrames * 2);
    _stop.store(false);
    _thread = std::thread([this] { worker(); });
}

AudioEngine::~AudioEngine() { close(); }

std::shared_ptr<AudioEngine::Slot> AudioEngine::openSlot(const std::filesystem::path& file, std::string* error) {
    auto slot = std::make_shared<Slot>();
    slot->file = file;

    std::string extension = file.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension == ".m4a" || extension == ".mp4" || extension == ".m4b" || extension == ".aac") {
        slot->mp4 = std::make_unique<Mp4AudioSource>();
        std::string mfError;
        if (!slot->mp4->open(file, &mfError)) {
            if (error) *error = mfError.empty() ? "MP4/AAC decode unavailable" : mfError;
            return nullptr;
        }
        slot->container = Slot::Container::Mp4;
        slot->channels = slot->mp4->channels();
        slot->rate = slot->mp4->sampleRate();
        slot->durationMs = slot->mp4->durationMs();
        slot->ring.configure(kRingFrames, slot->channels);
        slot->pcm.assign(5760 * slot->channels, 0.0f);
        return slot;
    }

    if (looksLikeOgg(file)) {
        // Ogg Opus via opusfile, Ogg Vorbis via vorbisfile: both hand back interleaved float PCM directly.
        const std::string narrow = file.string();
        if ((slot->oggOpus = op_open_file(narrow.c_str(), nullptr)) != nullptr) {
            slot->container = Slot::Container::OggOpus;
            const OpusHead* head = op_head(slot->oggOpus, 0);
            slot->channels = head ? static_cast<uint32_t>(head->channel_count) : 2;
            slot->rate = 48000;
            const opus_int64 total = op_pcm_total(slot->oggOpus, -1);
            slot->durationMs = total > 0 ? static_cast<int64_t>(total) * 1000 / 48000 : -1;
        } else {
            slot->vorbis = new OggVorbis_File{};
            if (ov_fopen(narrow.c_str(), slot->vorbis) == 0) {
                slot->container = Slot::Container::OggVorbis;
                const vorbis_info* info = ov_info(slot->vorbis, -1);
                slot->channels = info ? static_cast<uint32_t>(info->channels) : 2;
                slot->rate = info ? static_cast<uint32_t>(info->rate) : 44100;
                const ogg_int64_t total = ov_pcm_total(slot->vorbis, -1);
                slot->durationMs = total > 0 ? static_cast<int64_t>(total) * 1000 / slot->rate : -1;
            } else {
                if (error) *error = "not a readable Ogg Opus or Vorbis file";
                return nullptr;
            }
        }
        slot->ring.configure(kRingFrames, slot->channels);
        slot->pcm.assign(5760 * slot->channels, 0.0f);
        return slot;
    }

    std::string readerError;
    if (!slot->reader.open(file, &readerError)) {
        if (error) *error = readerError;
        return nullptr;
    }
    slot->container = Slot::Container::Webm;
    slot->channels = slot->reader.track().channels;
    slot->rate = 48000;
    slot->ring.configure(kRingFrames, slot->channels);

    int opusError = 0;
    slot->decoder = opus_decoder_create(static_cast<opus_int32>(slot->rate), static_cast<int>(slot->channels),
                                        &opusError);
    if (!slot->decoder || opusError != OPUS_OK) {
        if (error) *error = "opus_decoder_create failed";
        return nullptr;
    }
    slot->pcm.assign(5760 * slot->channels, 0.0f);
    slot->durationMs = -1;
    return slot;
}

void AudioEngine::close() {
    _stop.store(true);
    _playing.store(false);
    _cv.notify_all();
    if (_thread.joinable()) _thread.join();
    std::lock_guard lock(_slotMutex);
    _main.reset();
    _fade.reset();
    _preview.reset();
    _crossfading.store(false);
    _previewActive.store(false);
    _stop.store(false);
}

bool AudioEngine::open(const std::filesystem::path& webmOpus, std::string* error) {
    auto slot = openSlot(webmOpus, error);
    if (!slot) return false;

    _sampleRate = slot->rate;
    _channels = slot->channels;
    _spectrum.setSampleRate(_sampleRate);

    {
        std::lock_guard lock(_slotMutex);
        _main = slot;
        _fade.reset();
    }
    _durationMs = slot->durationMs;
    _crossfading.store(false);
    _previewActive.store(false);
    if (!_thread.joinable()) {
        _stop.store(false);
        _thread = std::thread([this] { worker(); });
    }
    {
        std::lock_guard lock(_dspMutex);
        _eqDirty = true;
        _peqDirty = true;
    }
    slot->playing.store(_playing.load());
    _cv.notify_all();
    return true;
}

bool AudioEngine::beginCrossfade(const std::filesystem::path& webmOpus, int64_t durationMs, std::string* error) {
    if (!_main) return open(webmOpus, error);

    auto slot = openSlot(webmOpus, error);
    if (!slot) return false;
    slot->playing.store(_playing.load());
    slot->rate = _sampleRate;   // the mix runs at the main track's rate
    slot->ring.configure(kRingFrames, _channels);

    std::lock_guard lock(_slotMutex);
    const uint64_t mainPos = _main->baseFrames.load() + _main->framesRead.load(std::memory_order_relaxed);
    _fadeStartFrames = static_cast<int64_t>(mainPos);
    _fadeDurationFrames = std::max<int64_t>(
        1, static_cast<int64_t>(durationMs) * static_cast<int64_t>(_sampleRate) / 1000);
    _fade = slot;
    _crossfading.store(true);
    _cv.notify_all();
    return true;
}

bool AudioEngine::startPreview(const std::filesystem::path& webmOpus, int64_t startMs, float gain, std::string* error) {
    auto slot = openSlot(webmOpus, error);
    if (!slot) return false;
    slot->playing.store(_playing.load());
    slot->seekRequest.store(std::max<int64_t>(0, startMs));
    _previewGain.store(std::clamp(gain, 0.0f, 4.0f));

    std::lock_guard lock(_slotMutex);
    _preview = slot;
    _previewActive.store(true);
    _cv.notify_all();
    return true;
}

void AudioEngine::stopPreview() {
    std::lock_guard lock(_slotMutex);
    _preview.reset();
    _previewActive.store(false);
}

void AudioEngine::play() {
    _playing.store(true);
    const SlotSet set = slots();
    for (const auto& slot : {set.main, set.fade, set.preview}) {
        if (slot) slot->playing.store(true);
    }
    _cv.notify_all();
}

void AudioEngine::pause() {
    _playing.store(false);
    const SlotSet set = slots();
    for (const auto& slot : {set.main, set.fade, set.preview}) {
        if (slot) slot->playing.store(false);
    }
}

void AudioEngine::seekMs(int64_t ms) {
    std::shared_ptr<Slot> main;
    {
        std::lock_guard lock(_slotMutex);
        main = _main;
        _fade.reset();   // a seek abandons an unfinished crossfade
        _preview.reset();
        _crossfading.store(false);
        _previewActive.store(false);
    }
    if (!main) return;
    main->trimmer.reset();
    main->speechApplied = SpeechDsp{};
    main->pulledFrames = 0;
    main->seekRequest.store(std::max<int64_t>(0, ms));
    _cv.notify_all();
}

int64_t AudioEngine::positionMs() const {
    std::shared_ptr<Slot> main;
    {
        std::lock_guard lock(_slotMutex);
        main = _main;
    }
    if (!main || _sampleRate == 0) return 0;
    const int64_t frames = main->baseFrames.load() + static_cast<int64_t>(main->framesRead.load(std::memory_order_relaxed));
    return frames * 1000 / static_cast<int64_t>(_sampleRate);
}

void AudioEngine::setVolume(float slider01) { _volume.store(std::clamp(slider01, 0.0f, 1.0f)); }

void AudioEngine::setReplayGain(float trackGainDb, float trackPeak) {
    _gain.store(replayGainLinear(trackGainDb, trackPeak));
}

void AudioEngine::setSpeech(SpeechDsp settings) {
    std::lock_guard lock(_dspMutex);
    _speech = settings;
}

void AudioEngine::setEqualizer(const EqSettings& settings) {
    std::lock_guard lock(_dspMutex);
    _eqSettings = settings;
    _eqDirty = true;
}

void AudioEngine::setParametricEq(const PeqProfile& profile) {
    std::lock_guard lock(_dspMutex);
    _manualPeqProfile = profile;
    const auto device = _deviceEqProfiles.find(_outputDeviceId);
    _peqProfile = device == _deviceEqProfiles.end() ? _manualPeqProfile : device->second;
    _peqDirty = true;
}

void AudioEngine::setOutputDeviceId(std::wstring_view deviceId) {
    std::lock_guard lock(_dspMutex);
    _outputDeviceId.assign(deviceId);
    const auto device = _deviceEqProfiles.find(_outputDeviceId);
    _peqProfile = device == _deviceEqProfiles.end() ? _manualPeqProfile : device->second;
    _peqDirty = true;
}

void AudioEngine::setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles) {
    std::lock_guard lock(_dspMutex);
    _deviceEqProfiles = std::move(profiles);
    const auto device = _deviceEqProfiles.find(_outputDeviceId);
    _peqProfile = device == _deviceEqProfiles.end() ? _manualPeqProfile : device->second;
    _peqDirty = true;
}

void AudioEngine::configureDsp(uint32_t sampleRate, uint32_t channels) {
    std::lock_guard lock(_dspMutex);
    if (_eqDirty) {
        _equalizer.configure(_eqSettings, sampleRate, channels);
        _eqDirty = false;
    }
    if (_peqDirty) {
        _parametric.configure(_peqProfile, sampleRate, channels);
        _peqDirty = false;
    }
}

bool AudioEngine::restartAt(Slot& slot, int64_t ms) {
    const int64_t targetFrames = std::max<int64_t>(0, ms) * static_cast<int64_t>(slot.rate) / 1000;
    int64_t landed = targetFrames;

    if (slot.container == Slot::Container::OggOpus) {
        if (op_pcm_seek(slot.oggOpus, static_cast<opus_int64>(targetFrames)) != 0) return false;
        landed = static_cast<int64_t>(op_pcm_tell(slot.oggOpus));
    } else if (slot.container == Slot::Container::OggVorbis) {
        if (ov_pcm_seek(slot.vorbis, static_cast<ogg_int64_t>(targetFrames)) != 0) return false;
        landed = static_cast<int64_t>(ov_pcm_tell(slot.vorbis));
    } else if (slot.container == Slot::Container::Mp4) {
        if (!slot.mp4->seekMs(ms)) return false;
        landed = targetFrames;
    } else {
        if (!slot.reader.open(slot.file, nullptr)) return false;
        std::vector<uint8_t> packet;
        int64_t timestamp = 0;
        // Skip packets that end before the target: Opus packets are 20 ms, so this lands within one packet.
        while (slot.reader.nextPacket(packet, timestamp)) {
            if (timestamp + 20 >= ms) break;
        }
        opus_decoder_ctl(slot.decoder, OPUS_RESET_STATE);
        slot.timestampMs = timestamp;
        landed = std::min(targetFrames, static_cast<int64_t>(std::max<int64_t>(0, ms)) * slot.rate / 1000);
    }

    slot.ring.clear();
    slot.baseFrames.store(landed);
    slot.framesRead.store(0);
    slot.pulledFrames = 0;
    slot.eof.store(false);
    slot.started.store(false);
    slot.carry.clear();
    slot.carryOffset = 0;
    if (slot.trimmer) slot.trimmer->clear();
    return true;
}

bool AudioEngine::decodeOnePacket(Slot& slot) {
    // Deliver what a previous packet could not (ring was full) first.
    if (slot.carryOffset < slot.carry.size()) {
        const size_t remaining = (slot.carry.size() - slot.carryOffset) / slot.channels;
        const size_t written = slot.ring.write(slot.carry.data() + slot.carryOffset, remaining);
        slot.carryOffset += written * slot.channels;
        if (slot.carryOffset < slot.carry.size()) return false;   // still full
        slot.carry.clear();
        slot.carryOffset = 0;
    }

    const float* decoded = slot.pcm.data();
    size_t produced = 0;

    if (slot.container == Slot::Container::OggOpus) {
        const int frames = op_read_float(slot.oggOpus, slot.pcm.data(), static_cast<int>(slot.pcm.size()), nullptr);
        if (frames <= 0) {
            slot.eof.store(true);
            return false;
        }
        produced = static_cast<size_t>(frames);
    } else if (slot.container == Slot::Container::OggVorbis) {
        float** channels = nullptr;
        const long frames = ov_read_float(slot.vorbis, &channels, 5760, &slot.vorbisLink);
        if (frames <= 0) {
            slot.eof.store(true);
            return false;
        }
        for (long frame = 0; frame < frames; ++frame) {
            for (uint32_t channel = 0; channel < slot.channels; ++channel) {
                slot.pcm[static_cast<size_t>(frame) * slot.channels + channel] = channels[channel][frame];
            }
        }
        produced = static_cast<size_t>(frames);
    } else if (slot.container == Slot::Container::Mp4) {
        const size_t frames = slot.mp4->read(slot.pcm.data(), 5760);
        if (frames == 0) {
            slot.eof.store(true);
            return false;
        }
        produced = frames;
    } else {
        if (!slot.reader.nextPacket(slot.packet, slot.timestampMs)) {
            slot.eof.store(true);
            return false;
        }
        const int frames = opus_decode_float(slot.decoder, slot.packet.data(),
                                             static_cast<opus_int32>(slot.packet.size()), slot.pcm.data(),
                                             static_cast<int>(slot.pcm.size() / slot.channels), 0);
        if (frames <= 0) return true;   // a lost packet: decoder concealment handled it

        // The first packet's pre-skip is discarded so positions match the container timestamps.
        size_t offset = 0;
        if (!slot.started.load()) {
            const int skip = slot.reader.track().preSkip;
            offset = std::min<size_t>(static_cast<size_t>(std::max(0, skip)), static_cast<size_t>(frames));
            slot.started.store(true);
        }
        decoded = slot.pcm.data() + offset * slot.channels;
        produced = static_cast<size_t>(frames) - offset;
    }
    if (produced == 0) return true;

    const size_t written = slot.ring.write(decoded, produced);
    slot.framesDecoded.fetch_add(written);
    if (written < produced) {
        // Keep the remainder for the next call rather than dropping it.
        slot.carry.assign(decoded + written * slot.channels, decoded + produced * slot.channels);
        slot.carryOffset = 0;
    }
    slot.packets.fetch_add(1);
    return true;
}

void AudioEngine::worker() {
    while (!_stop.load()) {
        SlotSet set = slots();
        bool didWork = false;

        auto pump = [&didWork](const std::shared_ptr<Slot>& slot) {
            if (!slot || !slot->playing.load()) return;
            const int64_t requested = slot->seekRequest.exchange(-1);
            if (requested >= 0) {
                if (restartAt(*slot, requested)) slot->seeks.fetch_add(1);
            }
            int guard = 0;
            while (guard++ < 64 && slot->ring.availableFrames() < kRingFrames / 2 && !slot->eof.load()) {
                didWork = true;
                if (!decodeOnePacket(*slot)) break;
            }
        };

        if (set.main) pump(set.main);
        if (set.fade) pump(set.fade);
        if (set.preview) pump(set.preview);

        if (!_playing.load()) {
            std::unique_lock lock(_mutex);
            _cv.wait_for(lock, std::chrono::milliseconds(20),
                         [this] { return _stop.load() || _playing.load(); });
        } else if (!didWork) {
            std::unique_lock lock(_mutex);
            _cv.wait_for(lock, std::chrono::milliseconds(4), [this] { return _stop.load(); });
        }
    }
}

AudioEngine::SlotSet AudioEngine::slots() const {
    std::lock_guard lock(_slotMutex);
    return {_main, _fade, _preview};
}

size_t AudioEngine::readSlot(Slot& slot, float* out, size_t frames, bool allowSpeech, SpeechDsp speech) {
    if (frames == 0) return 0;

    if (!allowSpeech || !speech.any()) {
        const size_t got = slot.ring.read(out, frames);
        if (got > 0 && speech.voiceBoost) {
            slot.voice.configure(slot.rate, slot.channels);
            slot.voice.process(out, got);
        }
        slot.framesRead.fetch_add(got, std::memory_order_relaxed);
        if (speech.trimSilence) slot.trimmer.reset();
        slot.speechApplied = speech;
        return got;
    }

    if (speech != slot.speechApplied || !slot.trimmer) {
        slot.trimmer = std::make_unique<SilenceTrimmer>();
        slot.trimmer->configure(slot.rate, slot.channels);
        slot.speechApplied = speech;
        slot.pulledFrames = 0;
        slot.voice.configure(slot.rate, slot.channels);
        slot.voice.reset();
    }
    if (speech.trimSilence) {
        SilenceTrimmer& trimmer = *slot.trimmer;
        const size_t channels = slot.channels;
        auto pull = [&slot, channels](float* dst, size_t want, int64_t& first) -> size_t {
            const size_t n = slot.ring.read(dst, want);
            if (n == 0) return 0;
            first = slot.baseFrames.load() + slot.pulledFrames;
            slot.pulledFrames += static_cast<int64_t>(n);
            (void)channels;
            return n;
        };
        auto ended = [&slot] { return slot.eof.load() && slot.ring.availableFrames() == 0; };

        size_t produced = 0;
        while (produced < frames) {
            int64_t first = -1;
            const size_t n = trimmer.process(out + produced * channels, frames - produced, first, 1.0, pull, ended);
            if (n == 0) break;
            produced += n;
        }
        slot.dropped += trimmer.takeDropped();
        if (speech.voiceBoost && produced > 0) slot.voice.process(out, produced);
        slot.framesRead.fetch_add(produced, std::memory_order_relaxed);
        return produced;
    }

    // Voice boost only (no trimming): plain ring read, processed in place.
    const size_t got = slot.ring.read(out, frames);
    if (got > 0) slot.voice.process(out, got);
    slot.framesRead.fetch_add(got, std::memory_order_relaxed);
    return got;
}

size_t AudioEngine::read(float* out, size_t frames) {
    if (!out || frames == 0 || _channels == 0) return 0;
    const size_t channels = _channels;
    const size_t samples = frames * channels;
    std::fill(out, out + samples, 0.0f);
    if (!_playing.load()) return 0;

    SlotSet set = slots();
    SpeechDsp speech;
    {
        std::lock_guard lock(_dspMutex);
        speech = _speech;
    }
    configureDsp(_sampleRate, _channels);

    _mainBuf.resize(samples);
    _fadeBuf.resize(samples);
    std::fill(_mainBuf.begin(), _mainBuf.end(), 0.0f);

    size_t gotMain = 0;
    if (set.main) gotMain = readSlot(*set.main, _mainBuf.data(), frames, true, speech);

    // Crossfade gains: outgoing from the main slot, incoming from the fade slot.
    CrossfadeGains gains{1.0f, 0.0f};
    bool complete = false;
    if (set.fade && _crossfading.load()) {
        const int64_t position =
            static_cast<int64_t>(set.main ? set.main->baseFrames.load() + static_cast<int64_t>(set.main->framesRead.load())
                                          : _fadeStartFrames);
        const float t = static_cast<float>(position - _fadeStartFrames) / static_cast<float>(_fadeDurationFrames);
        gains = crossfadeGains(t);
        complete = t >= 1.0f;
    }

    size_t gotFade = 0;
    if (set.fade) {
        _fadeBuf.resize(samples);
        std::fill(_fadeBuf.begin(), _fadeBuf.end(), 0.0f);
        gotFade = readSlot(*set.fade, _fadeBuf.data(), frames, false, {});
    }

    const size_t mixed = std::max(gotMain, gotFade);
    for (size_t i = 0; i < mixed * channels; ++i) {
        out[i] = _mainBuf[i] * gains.outgoing + (set.fade ? _fadeBuf[i] * gains.incoming : 0.0f);
    }

    // Equalizers on the program material, before the volume and the preview.
    {
        std::lock_guard lock(_dspMutex);
        if (mixed > 0) {
            _equalizer.process(out, mixed);
            _parametric.process(out, mixed);
        }
    }

    // Spectrum tap before the volume stage.
    if (mixed > 0) _spectrum.push(out, mixed, channels);

    const float duckedMain = previewGains(_previewActive.load(), 1.0f).duckedMain;
    const float volume = _muted.load() ? 0.0f : cubicVolume(_volume.load()) * _gain.load();
    const float mainGain = volume * duckedMain;
    for (size_t i = 0; i < samples; ++i) out[i] *= mainGain;

    // Preview: its own gain, unaffected by the main volume / mute; the main slot is already ducked.
    size_t gotPreview = 0;
    if (set.preview && _previewActive.load()) {
        _previewBuf.resize(samples);
        std::fill(_previewBuf.begin(), _previewBuf.end(), 0.0f);
        gotPreview = readSlot(*set.preview, _previewBuf.data(), frames, false, {});
        const PreviewGains preview = previewGains(true, _previewGain.load());
        for (size_t i = 0; i < gotPreview * channels; ++i) out[i] += _previewBuf[i] * preview.preview;
    }

    // A finished crossfade hands the ring over to the incoming track.
    if (complete) {
        std::lock_guard lock(_slotMutex);
        if (_fade == set.fade) {
            _main = _fade;
            _fade.reset();
            _crossfading.store(false);
            if (_main) _main->trimmer.reset();
        }
    }
    // A preview that ran out stops ducking the main slot.
    if (set.preview && _previewActive.load() && set.preview->eof.load() && gotPreview == 0) {
        std::lock_guard lock(_slotMutex);
        if (_preview == set.preview) {
            _preview.reset();
            _previewActive.store(false);
        }
    }

    return std::max({gotMain, gotFade, gotPreview});
}

EngineStats AudioEngine::stats() const {
    EngineStats stats;
    SlotSet set = slots();
    for (const auto& slot : {set.main, set.fade, set.preview}) {
        if (!slot) continue;
        stats.framesDecoded += slot->framesDecoded.load();
        stats.framesRead += slot->framesRead.load();
        stats.packetsDecoded += slot->packets.load();
        stats.seeks += slot->seeks.load();
        stats.speechFramesDropped += slot->dropped;
    }
    stats.eof = set.main ? set.main->eof.load() : true;
    stats.crossfading = _crossfading.load();
    stats.previewActive = _previewActive.load();
    return stats;
}

} // namespace ot::audio
