#include "audio/AudioEngine.h"

#include "audio/AutoMix.h"
#include "audio/HttpMediaBuffer.h"
#include "audio/LiveAacDecoder.h"
#include "audio/LiveRadioStream.h"
#include "audio/Mp4Audio.h"      // MP4 / M4A / AAC through Media Foundation
#include "audio/OggDecode.h"      // looksLikeOgg: local .ogg files take the opusfile / vorbisfile path
#include "audio/StreamDecoder.h"
#include "audio/Tempo.h"
#include "audio/WasapiMath.h"   // cubicVolume: the slider curve is shared with the device path
#include "audio/WebmOpus.h"

#include <mferror.h>
#include <objbase.h>
#include <opus.h>
#include <opusfile.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace ot::audio {

namespace {
constexpr size_t kRingFrames = 48000;   // one second at 48 kHz

int readRadioBytes(void* stream, unsigned char* destination, int bytes) {
    return static_cast<radio::RadioByteStream*>(stream)->read(destination, bytes);
}

size_t readRadioVorbis(void* destination, size_t size, size_t count, void* stream) {
    if (!destination || !stream || size == 0 || count == 0 || count > std::numeric_limits<size_t>::max() / size)
        return 0;
    const size_t requested = std::min(size * count, static_cast<size_t>(std::numeric_limits<int>::max()));
    const int got = static_cast<radio::RadioByteStream*>(stream)->read(
        static_cast<unsigned char*>(destination), static_cast<int>(requested));
    return got > 0 ? static_cast<size_t>(got) / size : 0;
}
}

struct AudioEngine::Slot {
    enum class Container { Webm, OggOpus, OggVorbis, Mp4, LiveAac, BufferedStream } container = Container::Webm;
    std::filesystem::path file;
    WebmOpusReader reader;
    std::unique_ptr<Mp4AudioSource> mp4;
    std::unique_ptr<radio::LiveAacStream> liveAac;
    std::shared_ptr<HttpMediaBuffer> buffered;
    std::unique_ptr<StreamDecoder> streamDecoder;
    std::atomic<bool> failed{false};
    EngineErrorKind errorKind = EngineErrorKind::None;
    std::string errorMessage;
    OggOpusFile* oggOpus = nullptr;
    std::shared_ptr<radio::RadioByteStream> radioBytes;
    OggVorbis_File* vorbis = nullptr;
    int vorbisLink = 0;
    OpusDecoder* decoder = nullptr;
    PcmRing ring;
    std::vector<float> pcm;          // decode scratch
    std::vector<uint8_t> packet;
    std::vector<float> carry;        // undelivered frames of a packet that met a full ring
    size_t carryOffset = 0;
    std::atomic<bool> hasCarry{false};
    int64_t timestampMs = 0;
    std::atomic<int64_t> baseFrames{0};
    std::atomic<int64_t> positionFrames{0};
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

    // Transition configuration is immutable after this slot is published. The render thread owns TimeStretch,
    // AutoMixCrossover and their progress; the decoder worker only signals a reset after a seek.
    int64_t fadeStartFrames = 0;
    int64_t fadeDurationFrames = 1;
    double fadeProgressFrames = 0;
    bool autoMix = false;
    AutoMixCrossover crossover;
    double crossoverProgressFrames = 0;
    bool stretching = false;
    double stretchTempo = 1.0;
    double initialStretchTempo = 1.0;
    double recoveryRatePerSec = 0.005;
    bool recoveryActive = false;
    double recoveryElapsedSec = 0;
    std::vector<int64_t> stretchAnchors;
    TimeStretch stretch;
    std::atomic<bool> stretchReset{false};
    int64_t stretchInputFrames = 0;

    SilenceTrimmer trimmer;
    bool trimmerConfigured = false;
    std::atomic<bool> speechReset{false};
    VoiceBoost voice;
    SpeechDsp speechApplied{};
    std::atomic<uint64_t> dropped{0};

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
    _mainBuf.assign(kRingFrames * 2, 0.0f);
    _fadeBuf.assign(kRingFrames * 2, 0.0f);
    _previewBuf.assign(kRingFrames * 2, 0.0f);
    _speedPullBuf.assign(kRingFrames * 2, 0.0f);
    // Pre-allocate DSP helpers off the WASAPI render thread.
    _userStretch = std::make_unique<WsolaTimeStretch>(48000, 2);
    _loudnessLimiter = std::make_unique<LookAheadLimiter>(48000, 2);
    _limiterRate = 48000;
    _limiterChannels = 2;
    _userStretchRate = 48000;
    _userStretchChannels = 2;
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
    if (extension == ".m4a" || extension == ".mp4" || extension == ".m4b" || extension == ".aac" ||
        extension == ".wav" || extension == ".mp3" || extension == ".wma" || extension == ".flac") {
        slot->mp4 = std::make_unique<Mp4AudioSource>();
        std::string mfError;
        if (!slot->mp4->open(file, &mfError)) {
            if (error) *error = mfError.empty() ? "MP4/AAC decode unavailable" : mfError;
            return nullptr;
        }
        slot->container = Slot::Container::Mp4;
        slot->channels = slot->mp4->channels();
        slot->rate = slot->mp4->sampleRate();
        if (slot->channels == 0 || slot->channels > 8 || slot->rate == 0) {
            if (error) *error = "invalid MP4/AAC sample rate or channel count";
            return nullptr;
        }
        slot->durationMs = slot->mp4->durationMs();
        slot->ring.configure(kRingFrames, slot->channels);
        slot->pcm.assign(5760 * slot->channels, 0.0f);
        return slot;
    }

    if (looksLikeOgg(file)) {
        // Ogg Opus via opusfile, Ogg Vorbis via vorbisfile: Unicode-safe _wfopen callbacks.
        if ((slot->oggOpus = openOggOpusWide(file)) != nullptr) {
            slot->container = Slot::Container::OggOpus;
            const OpusHead* head = op_head(slot->oggOpus, 0);
            if (!head || head->channel_count <= 0 || head->channel_count > 8) {
                if (error) *error = "unsupported Ogg Opus channel count";
                return nullptr;
            }
            slot->channels = static_cast<uint32_t>(head->channel_count);
            slot->rate = 48000;
            const opus_int64 total = op_pcm_total(slot->oggOpus, -1);
            slot->durationMs = total > 0 ? static_cast<int64_t>(total) * 1000 / 48000 : -1;
        } else {
            slot->vorbis = new OggVorbis_File{};
            if (openOggVorbisWide(file, slot->vorbis) == 0) {
                slot->container = Slot::Container::OggVorbis;
                const vorbis_info* info = ov_info(slot->vorbis, -1);
                if (!info || info->channels <= 0 || info->channels > 8 || info->rate <= 0) {
                    if (error) *error = "unsupported Ogg Vorbis format";
                    return nullptr;
                }
                slot->channels = static_cast<uint32_t>(info->channels);
                slot->rate = static_cast<uint32_t>(info->rate);
                const ogg_int64_t total = ov_pcm_total(slot->vorbis, -1);
                slot->durationMs = total > 0 ? static_cast<int64_t>(total) * 1000 / slot->rate : -1;
            } else {
                delete slot->vorbis;
                slot->vorbis = nullptr;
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
    if (slot->channels == 0 || slot->channels > 8) {
        if (error) *error = "unsupported WebM channel count";
        return nullptr;
    }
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
    const SlotSet current = slots();
    for (const auto& slot : {current.main, current.fade, current.preview}) {
        if (slot && slot->radioBytes) slot->radioBytes->finish();
        if (slot && slot->buffered) slot->buffered->cancel();
    }
    _stop.store(true);
    _playing.store(false);
    _cv.notify_all();
    if (_thread.joinable()) _thread.join();
    SlotSet old;
    SlotSet oldCached;
    {
        std::lock_guard lock(_slotMutex);
        old.main = std::move(_main);
        old.fade = std::move(_fade);
        old.preview = std::move(_preview);
        oldCached.main = std::move(_cachedRenderSlots.main);
        oldCached.fade = std::move(_cachedRenderSlots.fade);
        oldCached.preview = std::move(_cachedRenderSlots.preview);
        _crossfading.store(false);
        _previewActive.store(false);
        _durationMs.store(-1);
        _stop.store(false);
    }
    drainRetiredSlots();
    old = {};
    oldCached = {};
}

bool AudioEngine::openStream(std::shared_ptr<HttpMediaBuffer> buffer, const std::string& mimeType,
                             EngineErrorKind* errorKind, std::string* error, uint32_t outputRate) {
    if (errorKind) *errorKind = EngineErrorKind::None;
    if (!buffer) {
        if (errorKind) *errorKind = EngineErrorKind::Other;
        if (error) *error = "stream buffer is missing";
        return false;
    }
    if (buffer->waitForLength() < 0) {
        if (buffer->cancelled()) {
            if (error) *error = "cancelled";
            return false;
        }
        if (errorKind) *errorKind = EngineErrorKind::Network;
        if (error) *error = buffer->errorMessage().empty() ? "stream download failed" : buffer->errorMessage();
        return false;
    }

    auto decoder = std::make_unique<StreamDecoder>();
    StreamRatePolicy rates;
    rates.fixed = outputRate;
    bool unsupported = false;
    HRESULT hr = decoder->open(buffer, mimeType, unsupported, rates);
    if (FAILED(hr)) {
        if (buffer->cancelled()) {
            if (error) *error = "cancelled";
            return false;
        }
        EngineErrorKind kind = EngineErrorKind::Other;
        if (buffer->failed() || hr == MF_E_NET_READ) kind = EngineErrorKind::Network;
        else if (unsupported) kind = EngineErrorKind::UnsupportedFormat;
        if (errorKind) *errorKind = kind;
        if (error) {
            *error = !buffer->errorMessage().empty()
                         ? buffer->errorMessage()
                         : (unsupported ? "unsupported audio stream codec" : "failed to open audio stream");
        }
        return false;
    }

    auto slot = std::make_shared<Slot>();
    slot->container = Slot::Container::BufferedStream;
    slot->buffered = std::move(buffer);
    slot->streamDecoder = std::move(decoder);
    const uint32_t decodedChannels = slot->streamDecoder->channels();
    const uint32_t decodedRate = slot->streamDecoder->sampleRate();
    if (decodedChannels == 0 || decodedChannels > 8 || decodedRate == 0) {
        if (errorKind) *errorKind = EngineErrorKind::UnsupportedFormat;
        if (error) *error = "audio stream reported invalid sample rate or channel count";
        return false;
    }
    slot->channels = decodedChannels;
    slot->rate = decodedRate;
    const int64_t hns = slot->streamDecoder->durationHns();
    slot->durationMs = hns > 0 ? (hns / 10'000) : -1;
    slot->ring.configure(kRingFrames, slot->channels);
    slot->pcm.reserve(8192 * slot->channels);

    _spectrum.setSampleRate(slot->rate);
    std::shared_ptr<Slot> oldMain;
    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        oldMain = std::move(_main);
        oldFade = std::move(_fade);
        _main = slot;
        _sampleRate.store(slot->rate, std::memory_order_release);
        _channels.store(slot->channels, std::memory_order_release);
    }
    _durationMs.store(slot->durationMs);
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
    if (error) error->clear();
    return true;
}

bool AudioEngine::open(const std::filesystem::path& webmOpus, std::string* error) {
    auto slot = openSlot(webmOpus, error);
    if (!slot) return false;

    _spectrum.setSampleRate(slot->rate);

    std::shared_ptr<Slot> oldMain;
    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        oldMain = std::move(_main);
        oldFade = std::move(_fade);
        _main = slot;
        _sampleRate.store(slot->rate, std::memory_order_release);
        _channels.store(slot->channels, std::memory_order_release);
    }
    _durationMs.store(slot->durationMs);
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

bool AudioEngine::openLiveOggOpus(std::shared_ptr<radio::RadioByteStream> stream, std::string* error) {
    if (!stream) {
        if (error) *error = "live radio byte stream is missing";
        return false;
    }

    auto slot = std::make_shared<Slot>();
    slot->container = Slot::Container::OggOpus;
    slot->radioBytes = std::move(stream);
    OpusFileCallbacks callbacks{};
    callbacks.read = &readRadioBytes;
    int openError = 0;
    slot->oggOpus = op_open_callbacks(slot->radioBytes.get(), &callbacks, nullptr, 0, &openError);
    if (!slot->oggOpus) {
        if (error) *error = "radio stream is not a readable Ogg Opus stream (libopusfile " +
                             std::to_string(openError) + ")";
        return false;
    }

    const OpusHead* head = op_head(slot->oggOpus, 0);
    if (!head || head->channel_count < 1 || head->channel_count > 2) {
        if (error) *error = "live Ogg Opus stream must contain one or two audio channels";
        return false;
    }
    slot->channels = static_cast<uint32_t>(head->channel_count);
    slot->rate = 48000;
    slot->durationMs = -1;
    slot->ring.configure(kRingFrames, slot->channels);
    slot->pcm.assign(5760 * slot->channels, 0.0f);

    _spectrum.setSampleRate(slot->rate);
    std::shared_ptr<Slot> oldMain;
    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        oldMain = std::move(_main);
        oldFade = std::move(_fade);
        _main = slot;
        _sampleRate.store(slot->rate, std::memory_order_release);
        _channels.store(slot->channels, std::memory_order_release);
    }
    _durationMs.store(-1);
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

bool AudioEngine::openLiveOggVorbis(std::shared_ptr<radio::RadioByteStream> stream, std::string* error) {
    if (!stream) {
        if (error) *error = "live radio byte stream is missing";
        return false;
    }

    auto slot = std::make_shared<Slot>();
    slot->container = Slot::Container::OggVorbis;
    slot->radioBytes = std::move(stream);
    slot->vorbis = new OggVorbis_File{};
    ov_callbacks callbacks{};
    callbacks.read_func = &readRadioVorbis;
    const int opened = ov_open_callbacks(slot->radioBytes.get(), slot->vorbis, nullptr, 0, callbacks);
    if (opened != 0) {
        if (error) *error = "radio stream is not a readable Ogg Vorbis stream (libvorbis " +
                             std::to_string(opened) + ")";
        return false;
    }
    const vorbis_info* info = ov_info(slot->vorbis, -1);
    if (!info || info->channels < 1 || info->channels > 2 || info->rate <= 0) {
        if (error) *error = "live Ogg Vorbis stream must contain one or two audio channels";
        return false;
    }
    slot->channels = static_cast<uint32_t>(info->channels);
    slot->rate = static_cast<uint32_t>(info->rate);
    slot->durationMs = -1;
    slot->ring.configure(kRingFrames, slot->channels);
    slot->pcm.assign(5760 * slot->channels, 0.0f);

    _spectrum.setSampleRate(slot->rate);
    std::shared_ptr<Slot> oldMain;
    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        oldMain = std::move(_main);
        oldFade = std::move(_fade);
        _main = slot;
        _sampleRate.store(slot->rate, std::memory_order_release);
        _channels.store(slot->channels, std::memory_order_release);
    }
    _durationMs.store(-1);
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

bool AudioEngine::openLiveMediaFoundation(std::shared_ptr<radio::RadioByteStream> stream, std::string* error) {
    if (!stream) {
        if (error) *error = "live radio byte stream is missing";
        return false;
    }

    auto slot = std::make_shared<Slot>();
    slot->container = Slot::Container::Mp4;
    slot->radioBytes = stream;
    slot->mp4 = std::make_unique<Mp4AudioSource>();
    if (!slot->mp4->openRadioStream(stream, error)) return false;
    slot->channels = slot->mp4->channels();
    slot->rate = slot->mp4->sampleRate();
    if (slot->channels == 0 || slot->channels > 8 || slot->rate == 0) {
        if (error) *error = "live stream reported invalid sample rate or channel count";
        return false;
    }
    slot->durationMs = -1;
    slot->ring.configure(kRingFrames, slot->channels);
    slot->pcm.assign(5760 * slot->channels, 0.0f);

    _spectrum.setSampleRate(slot->rate);
    std::shared_ptr<Slot> oldMain;
    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        oldMain = std::move(_main);
        oldFade = std::move(_fade);
        _main = slot;
        _sampleRate.store(slot->rate, std::memory_order_release);
        _channels.store(slot->channels, std::memory_order_release);
    }
    _durationMs.store(-1);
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

bool AudioEngine::openLiveAdtsAac(std::shared_ptr<radio::RadioByteStream> stream, std::string* error) {
    if (!stream) {
        if (error) *error = "live radio byte stream is missing";
        return false;
    }

    auto slot = std::make_shared<Slot>();
    slot->container = Slot::Container::LiveAac;
    slot->radioBytes = stream;
    slot->liveAac = std::make_unique<radio::LiveAacStream>();
    if (!slot->liveAac->open(stream, error)) return false;
    slot->channels = slot->liveAac->channels();
    slot->rate = slot->liveAac->sampleRate();
    if (slot->channels == 0 || slot->channels > 8 || slot->rate == 0) {
        if (error) *error = "live AAC stream reported invalid sample rate or channel count";
        return false;
    }
    slot->durationMs = -1;
    slot->ring.configure(kRingFrames, slot->channels);
    slot->pcm.assign(5760 * slot->channels, 0.0f);

    _spectrum.setSampleRate(slot->rate);
    std::shared_ptr<Slot> oldMain;
    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        oldMain = std::move(_main);
        oldFade = std::move(_fade);
        _main = slot;
        _sampleRate.store(slot->rate, std::memory_order_release);
        _channels.store(slot->channels, std::memory_order_release);
    }
    _durationMs.store(-1);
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
    SlotSet current = slots();
    if (!current.main) return open(webmOpus, error);

    auto slot = openSlot(webmOpus, error);
    if (!slot) return false;
    const uint32_t curRate = _sampleRate.load(std::memory_order_acquire);
    const uint32_t curChannels = _channels.load(std::memory_order_acquire);
    if (slot->channels != curChannels || slot->rate != curRate) {
        if (error) *error = "crossfade source must match the current mix sample rate and channel count";
        return false;
    }
    slot->playing.store(_playing.load());
    slot->ring.configure(kRingFrames, curChannels);
    slot->fadeStartFrames = current.main->positionFrames.load(std::memory_order_relaxed);
    slot->fadeDurationFrames = std::max<int64_t>(
        1, durationMs * static_cast<int64_t>(curRate) / 1000);

    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        if (_main != current.main) {
            if (error) *error = "the current track changed while the crossfade was being prepared";
            return false;
        }
        oldFade = std::move(_fade);
        _fade = slot;
        _crossfading.store(true);
        _autoMixing.store(false);
    }
    _cv.notify_all();
    return true;
}

bool AudioEngine::beginAutoMixCrossfade(const std::filesystem::path& incomingFile, int fallbackCrossfadeSec,
                                        std::string* error) {
    SlotSet current = slots();
    if (!current.main) return open(incomingFile, error);
    const uint32_t curRate = _sampleRate.load(std::memory_order_acquire);
    const uint32_t curChannels = _channels.load(std::memory_order_acquire);
    if (current.main->rate != curRate || current.main->channels != curChannels) {
        if (error) *error = "the current track format does not match the engine mix format";
        return false;
    }

    SpeechDsp speech;
    {
        std::lock_guard lock(_dspMutex);
        speech = _speech;
    }
    if (speech.any()) {
        if (error) *error = "AutoMix cannot schedule track-time transitions while podcast speech processing is enabled";
        return false;
    }

    auto incoming = openSlot(incomingFile, error);
    if (!incoming) return false;
    if (incoming->channels != current.main->channels || incoming->rate != current.main->rate) {
        if (error) *error = "AutoMix requires the incoming track to match the current mix sample rate and channel count";
        return false;
    }
    incoming->ring.configure(kRingFrames, curChannels);
    incoming->playing.store(_playing.load());

    const auto mime = [](const std::filesystem::path& file) {
        std::string value = file.extension().string();
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    };
    auto outgoingExcerpt = tempo::decodeExcerpt(current.main->file.wstring(), mime(current.main->file),
                                                 AutoMixAnalyzer::kOutgoingTailSec, tempo::ExcerptRegion::Ending);
    auto incomingExcerpt = tempo::decodeExcerpt(incomingFile.wstring(), mime(incomingFile),
                                                 AutoMixAnalyzer::kIncomingHeadSec, tempo::ExcerptRegion::Beginning);

    const double outgoingDuration = outgoingExcerpt.durationSeconds > 0
                                        ? outgoingExcerpt.durationSeconds
                                        : (current.main->durationMs > 0 ? current.main->durationMs / 1000.0 : 0.0);
    const double incomingDuration = incomingExcerpt.durationSeconds > 0
                                        ? incomingExcerpt.durationSeconds
                                        : (incoming->durationMs > 0 ? incoming->durationMs / 1000.0 : 0.0);
    TrackMixGrid outgoingGrid;
    TrackMixGrid incomingGrid;
    if (outgoingExcerpt.ok)
        outgoingGrid = AutoMixAnalyzer::analyzeTail(outgoingExcerpt.mono, outgoingExcerpt.sampleRate, outgoingDuration);
    if (incomingExcerpt.ok)
        incomingGrid = AutoMixAnalyzer::analyzeHead(incomingExcerpt.mono, incomingExcerpt.sampleRate);

    AutoMixPlan plan = AutoMixPlanner::plan(outgoingGrid.isValid() ? &outgoingGrid : nullptr, outgoingDuration,
                                             incomingGrid.isValid() ? &incomingGrid : nullptr, incomingDuration,
                                             fallbackCrossfadeSec);
    const int64_t currentFrame = current.main->positionFrames.load(std::memory_order_relaxed);
    const double currentSec = static_cast<double>(currentFrame) / current.main->rate;
    if (outgoingDuration <= 0) {
        plan.triggerAtSec = currentSec;
        plan.overlapSec = std::clamp(fallbackCrossfadeSec > 0 ? static_cast<double>(fallbackCrossfadeSec) : 8.0,
                                     2.0, 24.5);
        plan.inEntrySec = 0;
        plan.initialTempoRatio = 1;
    }
    const double triggerSec = outgoingDuration > 0 ? std::max(currentSec, plan.triggerAtSec) : currentSec;
    incoming->fadeStartFrames = static_cast<int64_t>(std::llround(triggerSec * current.main->rate));
    incoming->fadeDurationFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        std::max(0.25, plan.overlapSec) * current.main->rate)));
    incoming->autoMix = true;
    incoming->crossover.reset(curRate, 160.0);
    incoming->stretching = outgoingGrid.isValid() && incomingGrid.isValid();
    incoming->stretchTempo = incoming->stretching
                                 ? std::clamp(plan.initialTempoRatio, TimeStretch::kMinTempo, TimeStretch::kMaxTempo)
                                 : 1.0;
    incoming->initialStretchTempo = incoming->stretchTempo;
    incoming->recoveryRatePerSec = plan.recoveryRatePerSec;
    if (incoming->stretching) {
        incoming->stretchAnchors = AutoMixPlanner::beatAnchorsFrames(incomingGrid, plan.inEntrySec, curRate);
        incoming->stretch.configure(curRate, curChannels);
        incoming->stretch.setTempo(incoming->stretchTempo);
        incoming->stretch.setAnchors(incoming->stretchAnchors);
        incoming->stretch.reserveForRealtime(incoming->stretchAnchors.size());
        incoming->stretchReset.store(true, std::memory_order_relaxed);
        const double earlyStart = std::max(0.0, plan.inEntrySec - incoming->stretch.meanLead() / curRate);
        incoming->seekRequest.store(static_cast<int64_t>(std::llround(earlyStart * 1000.0)));
    } else if (plan.inEntrySec > 0) {
        incoming->seekRequest.store(static_cast<int64_t>(std::llround(plan.inEntrySec * 1000.0)));
    }
    if (incomingDuration > 0) incoming->durationMs = static_cast<int64_t>(std::llround(incomingDuration * 1000.0));

    std::shared_ptr<Slot> oldFade;
    {
        std::lock_guard lock(_slotMutex);
        if (_main != current.main) {
            if (error) *error = "the current track changed while AutoMix was analyzing the transition";
            return false;
        }
        oldFade = std::move(_fade);
        _fade = incoming;
        _crossfading.store(true);
        _autoMixing.store(incoming->autoMix && incoming->stretching);
    }
    _cv.notify_all();
    return true;
}

bool AudioEngine::startPreview(const std::filesystem::path& webmOpus, int64_t startMs, float gain, std::string* error) {
    auto slot = openSlot(webmOpus, error);
    if (!slot) return false;
    slot->playing.store(_playing.load());
    slot->seekRequest.store(std::max<int64_t>(0, startMs));
    _previewGain.store(std::clamp(gain, 0.0f, 4.0f));

    std::shared_ptr<Slot> oldPreview;
    {
        std::lock_guard lock(_slotMutex);
        oldPreview = std::move(_preview);
        _preview = slot;
        _previewActive.store(true);
    }
    _cv.notify_all();
    return true;
}

void AudioEngine::stopPreview() {
    std::shared_ptr<Slot> oldPreview;
    {
        std::lock_guard lock(_slotMutex);
        oldPreview = std::move(_preview);
        _previewActive.store(false);
    }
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
    std::shared_ptr<Slot> oldFade;
    std::shared_ptr<Slot> oldPreview;
    {
        std::lock_guard lock(_slotMutex);
        main = _main;
        oldFade = std::move(_fade);   // a seek abandons an unfinished crossfade
        oldPreview = std::move(_preview);
        _crossfading.store(false);
        _autoMixing.store(false);
        _previewActive.store(false);
        _userStretchReset.store(true, std::memory_order_release);
    }
    if (!main) return;
    main->speechReset.store(true, std::memory_order_release);
    main->seekRequest.store(std::max<int64_t>(0, ms));
    if (main->buffered && main->buffered->hasWaiters()) main->buffered->interruptWaiters();
    _cv.notify_all();
}

int64_t AudioEngine::positionMs() const {
    std::shared_ptr<Slot> main;
    {
        std::lock_guard lock(_slotMutex);
        main = _main;
    }
    const uint32_t rate = _sampleRate.load(std::memory_order_acquire);
    if (!main || rate == 0) return 0;
    const int64_t frames = main->positionFrames.load(std::memory_order_relaxed);
    return frames * 1000 / static_cast<int64_t>(rate);
}

void AudioEngine::setVolume(float slider01) { _volume.store(std::clamp(slider01, 0.0f, 1.0f)); }

void AudioEngine::setReplayGain(float trackGainDb, float trackPeak) {
    _gain.store(replayGainLinear(trackGainDb, trackPeak, 8.0f));
}

void AudioEngine::setPlaybackSpeed(float speed) {
    const float clamped = std::clamp(speed, 0.5f, 2.0f);
    const float prev = _userSpeed.exchange(clamped, std::memory_order_relaxed);
    if (std::abs(clamped - prev) >= 0.005f) _userStretchReset.store(true, std::memory_order_release);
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

void AudioEngine::setCrossfeed(CrossfeedPreset preset) {
    std::lock_guard lock(_dspMutex);
    _crossfeedPreset = preset;
    _crossfeedDirty = true;
}

CrossfeedPreset AudioEngine::crossfeed() const {
    std::lock_guard lock(_dspMutex);
    return _crossfeedPreset;
}

void AudioEngine::configureDsp(uint32_t sampleRate, uint32_t channels) {
    std::unique_lock lock(_dspMutex, std::try_to_lock);
    if (!lock.owns_lock()) return;
    if (_dspRate != sampleRate || _dspChannels != channels) {
        _dspRate = sampleRate;
        _dspChannels = channels;
        _eqDirty = true;
        _peqDirty = true;
        _crossfeedDirty = true;
    }
    if (_eqDirty) {
        _equalizer.configure(_eqSettings, sampleRate, channels);
        _eqDirty = false;
    }
    if (_peqDirty) {
        _parametric.configure(_peqProfile, sampleRate, channels);
        _peqDirty = false;
    }
    if (_crossfeedDirty) {
        _crossfeed.configure(sampleRate, channels);
        _crossfeed.setPreset(_crossfeedPreset);
        _crossfeedDirty = false;
    }
}

bool AudioEngine::restartAt(Slot& slot, int64_t ms) {
    if (slot.rate == 0 || slot.channels == 0) return false;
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
    } else if (slot.container == Slot::Container::LiveAac) {
        return false;
    } else if (slot.container == Slot::Container::BufferedStream) {
        if (!slot.streamDecoder) return false;
        const HRESULT hr = slot.streamDecoder->seek(std::max<int64_t>(0, ms) * 10'000);
        if (FAILED(hr)) {
            if (slot.buffered && slot.buffered->failed()) {
                slot.errorKind = EngineErrorKind::Network;
                slot.errorMessage = slot.buffered->errorMessage();
                slot.failed.store(true);
            }
            return false;
        }
        landed = targetFrames;
    } else {
        if (!slot.reader.open(slot.file, nullptr)) return false;
        int64_t timestamp = 0;
        // Skip packets that end before the target: Opus packets are 20 ms, so this lands within one packet.
        while (slot.reader.nextPacket(slot.packet, timestamp)) {
            if (timestamp + 20 >= ms) break;
        }
        opus_decoder_ctl(slot.decoder, OPUS_RESET_STATE);
        slot.timestampMs = timestamp;
        landed = std::min(targetFrames, static_cast<int64_t>(std::max<int64_t>(0, ms)) * slot.rate / 1000);
    }

    slot.ring.clear();
    slot.baseFrames.store(landed);
    slot.positionFrames.store(landed, std::memory_order_relaxed);
    slot.framesRead.store(0);
    slot.pulledFrames = 0;
    slot.eof.store(false);
    slot.started.store(false);
    slot.carry.clear();
    slot.carryOffset = 0;
    slot.hasCarry.store(false, std::memory_order_release);
    slot.trimmer.clear();
    slot.trimmerConfigured = false;
    if (slot.stretching) slot.stretchReset.store(true, std::memory_order_release);
    return true;
}

bool AudioEngine::decodeOnePacket(Slot& slot) {
    if (slot.channels == 0 || slot.rate == 0) {
        slot.eof.store(true);
        return false;
    }
    // Deliver what a previous packet could not (ring was full) first.
    if (slot.carryOffset < slot.carry.size()) {
        const size_t remaining = (slot.carry.size() - slot.carryOffset) / slot.channels;
        const size_t written = slot.ring.write(slot.carry.data() + slot.carryOffset, remaining);
        slot.carryOffset += written * slot.channels;
        if (slot.carryOffset < slot.carry.size()) return false;   // still full
        slot.carry.clear();
        slot.carryOffset = 0;
        slot.hasCarry.store(false, std::memory_order_release);
    }

    const float* decoded = slot.pcm.data();
    size_t produced = 0;

    if (slot.container == Slot::Container::OggOpus) {
        int link = 0;
        const int frames = op_read_float(slot.oggOpus, slot.pcm.data(), static_cast<int>(slot.pcm.size()), &link);
        if (frames <= 0) {
            slot.eof.store(true);
            return false;
        }
        if (const OpusHead* linkHead = op_head(slot.oggOpus, link);
            !linkHead || static_cast<uint32_t>(linkHead->channel_count) != slot.channels) {
            slot.eof.store(true);
            return false;
        }
        produced = static_cast<size_t>(frames);
    } else if (slot.container == Slot::Container::OggVorbis) {
        float** channels = nullptr;
        const long frames = ov_read_float(slot.vorbis, &channels, 5760, &slot.vorbisLink);
        if (frames == OV_HOLE) return true;
        if (frames <= 0) {
            slot.eof.store(true);
            return false;
        }
        const vorbis_info* info = ov_info(slot.vorbis, slot.vorbisLink);
        if (!info || info->channels <= 0 || info->rate <= 0 ||
            static_cast<uint32_t>(info->channels) != slot.channels ||
            static_cast<uint32_t>(info->rate) != slot.rate) {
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
    } else if (slot.container == Slot::Container::LiveAac) {
        const size_t frames = slot.liveAac->read(slot.pcm.data(), 5760);
        if (frames == 0) {
            slot.eof.store(true);
            return false;
        }
        produced = frames;
    } else if (slot.container == Slot::Container::BufferedStream) {
        if (!slot.streamDecoder || slot.failed.load()) return false;
        slot.pcm.clear();
        int64_t timestampHns = -1;
        bool formatChanged = false;
        HRESULT hr = S_OK;
        const auto status = slot.streamDecoder->read(slot.pcm, timestampHns, formatChanged, hr);
        if (status == StreamDecoder::Status::Error) {
            if (hr == E_ABORT) {
                if (slot.buffered && slot.buffered->cancelled()) return false;
                return true;
            }
            if (slot.buffered && (slot.buffered->failed() || hr == MF_E_NET_READ)) {
                slot.errorKind = EngineErrorKind::Network;
                slot.errorMessage =
                    slot.buffered->errorMessage().empty() ? "stream read failed" : slot.buffered->errorMessage();
            } else {
                slot.errorKind = EngineErrorKind::Other;
                slot.errorMessage = "stream decode failed";
            }
            slot.failed.store(true);
            return false;
        }
        produced = slot.channels > 0 ? (slot.pcm.size() / slot.channels) : 0;
        decoded = slot.pcm.data();
        if (status == StreamDecoder::Status::EndOfStream) {
            if (produced == 0) {
                slot.eof.store(true);
                return false;
            }
            // Deliver trailing samples now; next read/loop marks eof cleanly.
        }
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
            const int skip = static_cast<int>(std::clamp<int64_t>(slot.reader.track().preSkip, 0, 65535));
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
        slot.hasCarry.store(true, std::memory_order_release);
    }
    slot.packets.fetch_add(1);
    return true;
}

bool AudioEngine::canRetireFromRt(size_t count) const {
    const size_t head = _retiredHead.load(std::memory_order_relaxed);
    const size_t tail = _retiredTail.load(std::memory_order_acquire);
    const size_t used = (head >= tail) ? (head - tail) : (kRetiredRingSize - tail + head);
    return (kRetiredRingSize - 1 - used) >= count;
}

void AudioEngine::retireFromRt(std::shared_ptr<Slot>& slot) {
    if (!slot) return;
    const size_t head = _retiredHead.load(std::memory_order_relaxed);
    const size_t next = (head + 1) % kRetiredRingSize;
    if (next == _retiredTail.load(std::memory_order_acquire)) return;
    _retiredRing[head] = std::move(slot);
    _retiredHead.store(next, std::memory_order_release);
}

void AudioEngine::drainRetiredSlots() {
    size_t tail = _retiredTail.load(std::memory_order_relaxed);
    const size_t head = _retiredHead.load(std::memory_order_acquire);
    while (tail != head) {
        std::shared_ptr<Slot> drop = std::move(_retiredRing[tail]);
        tail = (tail + 1) % kRetiredRingSize;
        _retiredTail.store(tail, std::memory_order_release);
    }
}

void AudioEngine::worker() {
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!_stop.load()) {
        drainRetiredSlots();
        SlotSet set = slots();
        bool didWork = false;

        auto pump = [&didWork](const std::shared_ptr<Slot>& slot) {
            if (!slot || !slot->playing.load()) return;
            const int64_t requested = slot->seekRequest.exchange(-1);
            if (requested >= 0) {
                if (restartAt(*slot, requested)) slot->seeks.fetch_add(1);
            }
            int guard = 0;
            while (guard++ < 64 && slot->ring.availableFrames() < kRingFrames / 2 && !slot->eof.load() &&
                   !slot->failed.load()) {
                didWork = true;
                if (!decodeOnePacket(*slot)) break;
            }
        };

        if (set.main) pump(set.main);
        if (set.fade) pump(set.fade);
        if (set.preview) pump(set.preview);
        set = {};

        auto hasRetired = [this] {
            return _retiredHead.load(std::memory_order_acquire) != _retiredTail.load(std::memory_order_relaxed);
        };
        if (!_playing.load()) {
            std::unique_lock lock(_mutex);
            _cv.wait_for(lock, std::chrono::milliseconds(20),
                         [&] { return _stop.load() || _playing.load() || hasRetired(); });
        } else if (!didWork) {
            std::unique_lock lock(_mutex);
            _cv.wait_for(lock, std::chrono::milliseconds(4),
                         [&] { return _stop.load() || hasRetired(); });
        }
    }
    drainRetiredSlots();
    if (SUCCEEDED(com)) ::CoUninitialize();
}

AudioEngine::SlotSet AudioEngine::slots() const {
    std::lock_guard lock(_slotMutex);
    return {_main, _fade, _preview};
}

size_t AudioEngine::readSlot(Slot& slot, float* out, size_t frames, bool allowSpeech, SpeechDsp speech) {
    if (frames == 0) return 0;

    if (slot.stretching) {
        if (slot.stretchReset.exchange(false, std::memory_order_acq_rel)) {
            slot.stretch.configure(slot.rate, slot.channels);
            slot.stretch.clear();
            slot.stretch.setTempo(slot.stretchTempo);
            slot.stretch.setAnchors(slot.stretchAnchors);
            slot.stretchInputFrames = slot.baseFrames.load(std::memory_order_relaxed);
        }
        if (slot.recoveryActive) {
            slot.recoveryElapsedSec += static_cast<double>(frames) / slot.rate;
            slot.stretchTempo = AutoMixPlanner::computeRecoveryTempo(slot.initialStretchTempo,
                                                                      slot.recoveryElapsedSec,
                                                                      slot.recoveryRatePerSec);
            slot.stretch.setTempo(slot.stretchTempo);
            if (std::fabs(slot.stretchTempo - 1.0) < 1e-5) {
                slot.stretchTempo = 1.0;
                slot.stretch.setTempo(1.0);
                slot.recoveryActive = false;
            }
        }
        auto pullInput = [&slot](float* dst, size_t want, int64_t& firstFrame) -> size_t {
            const size_t got = slot.ring.read(dst, want);
            if (got == 0) return 0;
            firstFrame = slot.stretchInputFrames;
            slot.stretchInputFrames += static_cast<int64_t>(got);
            return got;
        };
        auto inputEnded = [&slot] { return slot.eof.load() && slot.ring.availableFrames() == 0; };
        int64_t firstPosition = -1;
        const size_t got = slot.stretch.process(out, frames, firstPosition, pullInput, inputEnded);
        if (got > 0) {
            slot.framesRead.fetch_add(got, std::memory_order_relaxed);
            if (firstPosition >= 0) {
                const double consumed = static_cast<double>(got) * slot.stretch.tempo();
                slot.positionFrames.store(firstPosition + static_cast<int64_t>(std::llround(consumed)),
                                          std::memory_order_relaxed);
            }
        }
        return got;
    }

    if (slot.speechReset.exchange(false, std::memory_order_acq_rel)) {
        slot.trimmer.clear();
        slot.trimmerConfigured = false;
        slot.speechApplied = SpeechDsp{};
        slot.pulledFrames = 0;
    }

    if (!allowSpeech || !speech.any()) {
        const size_t got = slot.ring.read(out, frames);
        if (got > 0 && speech.voiceBoost) {
            slot.voice.configure(slot.rate, slot.channels);
            slot.voice.process(out, got);
        }
        slot.framesRead.fetch_add(got, std::memory_order_relaxed);
        slot.positionFrames.store(slot.baseFrames.load(std::memory_order_relaxed) +
                                      static_cast<int64_t>(slot.framesRead.load(std::memory_order_relaxed)),
                                  std::memory_order_relaxed);
        if (speech.trimSilence && slot.trimmerConfigured) {
            slot.trimmer.clear();
            slot.trimmerConfigured = false;
        }
        slot.speechApplied = speech;
        return got;
    }

    if (speech != slot.speechApplied || !slot.trimmerConfigured) {
        slot.trimmer.configure(slot.rate, slot.channels);
        slot.trimmerConfigured = true;
        slot.speechApplied = speech;
        slot.pulledFrames = 0;
        slot.voice.configure(slot.rate, slot.channels);
        slot.voice.reset();
    }
    if (speech.trimSilence) {
        SilenceTrimmer& trimmer = slot.trimmer;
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
        slot.positionFrames.store(slot.baseFrames.load(std::memory_order_relaxed) + slot.pulledFrames,
                                  std::memory_order_relaxed);
        return produced;
    }

    // Voice boost only (no trimming): plain ring read, processed in place.
    const size_t got = slot.ring.read(out, frames);
    if (got > 0) slot.voice.process(out, got);
    slot.framesRead.fetch_add(got, std::memory_order_relaxed);
    slot.positionFrames.store(slot.baseFrames.load(std::memory_order_relaxed) +
                                  static_cast<int64_t>(slot.framesRead.load(std::memory_order_relaxed)),
                              std::memory_order_relaxed);
    return got;
}

size_t AudioEngine::read(float* out, size_t frames) {
    return read(out, frames, 0, nullptr);
}

size_t AudioEngine::read(float* out, size_t frames, uint32_t maxChannels, uint32_t* outChannels) {
    if (!out || frames == 0) return 0;

    // Keep slot refs owned by _cachedRenderSlots; retire replaced slots to _retiredRing so ~Slot never runs on RT.
    {
        std::unique_lock lock(_slotMutex, std::try_to_lock);
        if (lock.owns_lock()) {
            if (_cachedRenderSlots.main != _main && (!_cachedRenderSlots.main || canRetireFromRt(1))) {
                retireFromRt(_cachedRenderSlots.main);
                _cachedRenderSlots.main = _main;
            }
            if (_cachedRenderSlots.fade != _fade && (!_cachedRenderSlots.fade || canRetireFromRt(1))) {
                retireFromRt(_cachedRenderSlots.fade);
                _cachedRenderSlots.fade = _fade;
            }
            if (_cachedRenderSlots.preview != _preview && (!_cachedRenderSlots.preview || canRetireFromRt(1))) {
                retireFromRt(_cachedRenderSlots.preview);
                _cachedRenderSlots.preview = _preview;
            }
        }
    }
    SlotSet& set = _cachedRenderSlots;
    const uint32_t sampleRate = (set.main && set.main->rate > 0)
                                    ? set.main->rate
                                    : _sampleRate.load(std::memory_order_acquire);
    const uint32_t rawChannels = (set.main && set.main->channels > 0)
                                     ? set.main->channels
                                     : _channels.load(std::memory_order_acquire);
    if (outChannels) *outChannels = rawChannels;
    if (rawChannels == 0 || rawChannels > 8 || sampleRate == 0) return 0;
    if (maxChannels > 0 && rawChannels > maxChannels) return 0;
    const size_t channels = rawChannels;
    const size_t rawSamples = frames * channels;
    std::fill(out, out + rawSamples, 0.0f);
    if (!_playing.load()) return 0;

    // Never block or heap-allocate on the WASAPI render thread.
    const size_t maxBufFrames = _mainBuf.size() / channels;
    if (maxBufFrames == 0) return 0;
    frames = std::min(frames, maxBufFrames);
    const size_t samples = frames * channels;
    SpeechDsp speech;
    {
        std::unique_lock lock(_dspMutex, std::try_to_lock);
        if (lock.owns_lock()) _cachedSpeech = _speech;
        speech = _cachedSpeech;
    }
    configureDsp(sampleRate, rawChannels);

    const int64_t mainPositionBefore = set.main ? set.main->positionFrames.load(std::memory_order_relaxed) : 0;
    size_t gotMain = 0;
    if (set.main) {
        const float userSpeed = _userSpeed.load(std::memory_order_relaxed);
        const bool bypassSpeed = std::abs(userSpeed - 1.0f) < 0.005f || _crossfading.load();
        if (bypassSpeed) {
            if (_userStretchReset.exchange(false, std::memory_order_acq_rel) && _userStretch) {
                _userStretch->reset();
            }
            gotMain = readSlot(*set.main, _mainBuf.data(), frames, true, speech);
        } else {
            if (!_userStretch || _userStretchRate != sampleRate || _userStretchChannels != rawChannels) {
                _userStretch = std::make_unique<WsolaTimeStretch>(static_cast<int>(sampleRate),
                                                                  static_cast<int>(rawChannels));
                _userStretchRate = sampleRate;
                _userStretchChannels = rawChannels;
            }
            if (_userStretchReset.exchange(false, std::memory_order_acq_rel)) {
                _userStretch->reset();
            }
            _userStretch->setTempo(static_cast<double>(userSpeed));
            const size_t maxSpeedFrames = _speedPullBuf.size() / channels;
            const size_t chunkFrames =
                std::min(maxSpeedFrames,
                         std::max<size_t>(frames, static_cast<size_t>(std::ceil(frames * userSpeed)) + 1024));
            int guard = 0;
            while (_userStretch->availableOutputFrames() < frames && guard++ < 8) {
                const size_t pulled = readSlot(*set.main, _speedPullBuf.data(), chunkFrames, true, speech);
                if (pulled == 0) break;
                _userStretch->push(std::span<const float>(_speedPullBuf.data(), pulled * channels));
            }
            gotMain = _userStretch->read(std::span<float>(_mainBuf.data(), samples));
        }
        if (gotMain < frames) {
            std::fill_n(_mainBuf.data() + gotMain * channels, samples - gotMain * channels, 0.0f);
        }
    } else {
        std::fill_n(_mainBuf.data(), samples, 0.0f);
    }
    const int64_t mainPositionAfter = set.main ? set.main->positionFrames.load(std::memory_order_relaxed) : 0;

    size_t gotFade = 0;
    size_t fadeOffset = frames;
    size_t activeFadeFrames = 0;
    bool complete = false;
    if (set.fade && _crossfading.load()) {
        const int64_t trigger = set.fade->fadeStartFrames;
        if (!set.main || mainPositionBefore >= trigger) {
            fadeOffset = 0;
        } else if (mainPositionAfter > trigger && mainPositionAfter > mainPositionBefore && gotMain > 0) {
            const double fraction = static_cast<double>(trigger - mainPositionBefore) /
                                    static_cast<double>(mainPositionAfter - mainPositionBefore);
            fadeOffset = std::min(frames, static_cast<size_t>(std::ceil(fraction * gotMain)));
        }

        if (fadeOffset < frames) {
            gotFade = readSlot(*set.fade, _fadeBuf.data() + fadeOffset * channels,
                               frames - fadeOffset, false, {});
            if (fadeOffset + gotFade < frames) {
                std::fill_n(_fadeBuf.data() + (fadeOffset + gotFade) * channels,
                            (frames - fadeOffset - gotFade) * channels, 0.0f);
            }
            const size_t outgoingAvailable = gotMain > fadeOffset ? gotMain - fadeOffset : 0;
            activeFadeFrames = std::min(frames - fadeOffset, std::max(gotFade, outgoingAvailable));
        }
    }

    const size_t fadeEnd = fadeOffset < frames ? fadeOffset + gotFade : 0;
    const size_t mixed = std::max(gotMain, fadeEnd);
    for (size_t frame = 0; frame < std::min(mixed, fadeOffset); ++frame)
        for (size_t channel = 0; channel < channels; ++channel)
            out[frame * channels + channel] = _mainBuf[frame * channels + channel];

    if (set.fade && fadeOffset < frames && activeFadeFrames > 0) {
        const int64_t duration = std::max<int64_t>(1, set.fade->fadeDurationFrames);
        float* dst = out + fadeOffset * channels;
        const float* outgoing = _mainBuf.data() + fadeOffset * channels;
        const float* incoming = _fadeBuf.data() + fadeOffset * channels;
        if (set.fade->autoMix && channels == 2) {
            set.fade->crossover.mixStereo(std::span<float>(dst, activeFadeFrames * 2),
                                          std::span<const float>(incoming, activeFadeFrames * 2),
                                          std::span<const float>(outgoing, activeFadeFrames * 2),
                                          set.fade->crossoverProgressFrames,
                                          static_cast<double>(duration), 1.0f, true);
            set.fade->fadeProgressFrames = set.fade->crossoverProgressFrames;
        } else {
            for (size_t frame = 0; frame < activeFadeFrames; ++frame) {
                const float t = static_cast<float>(set.fade->fadeProgressFrames / static_cast<double>(duration));
                const CrossfadeGains gains = crossfadeGains(t);
                for (size_t channel = 0; channel < channels; ++channel) {
                    const size_t index = frame * channels + channel;
                    dst[index] = outgoing[index] * gains.outgoing + incoming[index] * gains.incoming;
                }
                set.fade->fadeProgressFrames += 1.0;
            }
        }
        complete = set.fade->fadeProgressFrames >= static_cast<double>(duration);
    }

    // Equalizers on the program material, before the volume and the preview.
    if (mixed > 0) {
        std::unique_lock lock(_dspMutex, std::try_to_lock);
        if (lock.owns_lock()) {
            _equalizer.process(out, mixed);
            _parametric.process(out, mixed);
            if (_crossfeed.active()) _crossfeed.process(out, mixed);
        }
    }

    // Spectrum tap before the volume stage.
    if (mixed > 0) _spectrum.push(out, mixed, static_cast<uint32_t>(channels));

    const bool previewOn = set.preview && _previewActive.load();
    const float duckTarget = previewOn ? 1.0f : 0.0f;
    const float fullDuckGain = previewGains(true, 1.0f).duckedMain;
    const float rampStep = 1.0f / std::max(1.0f, static_cast<float>(sampleRate) * 0.025f);
    const float replayGain = _gain.load();
    const float fadeOut = _fadeOutGain.load(std::memory_order_relaxed);
    const float volume = _muted.load() ? 0.0f : cubicVolume(_volume.load()) * replayGain * fadeOut;
    for (size_t frame = 0; frame < frames; ++frame) {
        if (_previewDuckEnv < duckTarget) _previewDuckEnv = std::min(duckTarget, _previewDuckEnv + rampStep);
        else if (_previewDuckEnv > duckTarget) _previewDuckEnv = std::max(duckTarget, _previewDuckEnv - rampStep);
        const float mainGain = volume * (1.0f - (1.0f - fullDuckGain) * _previewDuckEnv);
        const size_t base = frame * channels;
        for (size_t ch = 0; ch < channels; ++ch) out[base + ch] *= mainGain;
    }
    // Engage soft look-ahead limiter when loudness normalization boosts above unity (e.g. Loud -11 / Very loud -7 LUFS).
    if (replayGain > 1.001f && !_muted.load() && mixed > 0) {
        if (!_loudnessLimiter || _limiterRate != static_cast<int>(sampleRate) ||
            _limiterChannels != static_cast<int>(rawChannels)) {
            if (!_loudnessLimiter) {
                _loudnessLimiter =
                    std::make_unique<LookAheadLimiter>(static_cast<int>(sampleRate), static_cast<int>(rawChannels));
            } else {
                _loudnessLimiter->configure(static_cast<int>(sampleRate), static_cast<int>(rawChannels));
            }
            _limiterRate = static_cast<int>(sampleRate);
            _limiterChannels = static_cast<int>(rawChannels);
        }
        _loudnessLimiter->process(std::span<float>(out, mixed * channels));
    }

    // Preview: its own gain, unaffected by the main volume / mute; smooth 20 ms fade-in/out avoids pops.
    size_t gotPreview = 0;
    const float previewRampStep = 1.0f / std::max(1.0f, static_cast<float>(sampleRate) * 0.020f);
    if (previewOn) {
        gotPreview = readSlot(*set.preview, _previewBuf.data(), frames, false, {});
        const PreviewGains preview = previewGains(true, _previewGain.load());
        for (size_t frame = 0; frame < gotPreview; ++frame) {
            _previewFadeEnv = std::min(1.0f, _previewFadeEnv + previewRampStep);
            const float g = preview.preview * _previewFadeEnv;
            const size_t base = frame * channels;
            for (size_t ch = 0; ch < channels; ++ch) out[base + ch] += _previewBuf[base + ch] * g;
        }
    } else if (_previewFadeEnv > 0.0f && set.preview) {
        const size_t tail = readSlot(*set.preview, _previewBuf.data(), frames, false, {});
        const PreviewGains preview = previewGains(true, _previewGain.load());
        for (size_t frame = 0; frame < tail && _previewFadeEnv > 0.0f; ++frame) {
            _previewFadeEnv = std::max(0.0f, _previewFadeEnv - previewRampStep);
            const float g = preview.preview * _previewFadeEnv;
            const size_t base = frame * channels;
            for (size_t ch = 0; ch < channels; ++ch) out[base + ch] += _previewBuf[base + ch] * g;
        }
        if (tail == 0) _previewFadeEnv = 0.0f;
    } else {
        _previewFadeEnv = 0.0f;
    }

    // A finished crossfade hands the ring over to the incoming track.
    if (complete) {
        std::unique_lock lock(_slotMutex, std::try_to_lock);
        if (lock.owns_lock() && _main == set.main && _fade == set.fade && canRetireFromRt(2)) {
            _main = _fade;
            _fade.reset();
            retireFromRt(set.main);
            set.main = _main;
            retireFromRt(set.fade);
            _crossfading.store(false);
            _autoMixing.store(false);
            if (_main) {
                _main->speechReset.store(true, std::memory_order_release);
                _durationMs.store(_main->durationMs);
                if (_main->autoMix && _main->stretching &&
                    std::fabs(_main->stretchTempo - 1.0) >= 1e-5) {
                    _main->recoveryActive = true;
                    _main->recoveryElapsedSec = 0;
                }
            }
        }
    }
    // A preview that ran out stops ducking the main slot.
    if (set.preview && _previewActive.load() && set.preview->eof.load() && gotPreview == 0) {
        std::unique_lock lock(_slotMutex, std::try_to_lock);
        if (lock.owns_lock() && _preview == set.preview && canRetireFromRt(1)) {
            retireFromRt(set.preview);
            _preview.reset();
            _previewActive.store(false);
        }
    }

    return std::max({gotMain, fadeEnd, gotPreview});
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
        stats.speechFramesDropped += slot->dropped.load(std::memory_order_relaxed);
    }
    stats.eof = set.main ? set.main->eof.load() : true;
    stats.ringEmpty = set.main
                          ? (set.main->ring.availableFrames() == 0 && !set.main->hasCarry.load(std::memory_order_acquire))
                          : true;
    stats.failed = set.main ? set.main->failed.load() : false;
    stats.errorKind = set.main ? set.main->errorKind : EngineErrorKind::None;
    stats.crossfading = _crossfading.load();
    stats.previewActive = _previewActive.load();
    return stats;
}

std::string AudioEngine::streamError() const {
    const SlotSet set = slots();
    if (set.main && set.main->failed.load() && !set.main->errorMessage.empty()) return set.main->errorMessage;
    return _error;
}

EngineErrorKind AudioEngine::lastErrorKind() const {
    const SlotSet set = slots();
    if (set.main && set.main->failed.load()) return set.main->errorKind;
    return EngineErrorKind::None;
}

} // namespace ot::audio
