#include "audio/DownloadTranscoder.h"

#include "audio/Mp4Audio.h"
#include "audio/OggDecode.h"
#include "audio/WebmOpus.h"

#include <opus.h>
#include <opusfile.h>
#include <vorbis/vorbisfile.h>

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <numbers>
#include <sstream>

namespace ot::audio::downloads {
namespace {

using Microsoft::WRL::ComPtr;
constexpr int64_t kMinKeptMs = 10'000;
constexpr size_t kBlockFrames = 4096;
constexpr LONGLONG kMfTicksPerSecond = 10'000'000;

bool cancelled(const TranscodeOptions& options) {
    return options.cancel && options.cancel->load(std::memory_order_relaxed);
}

std::string lowerExtension(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

class SourceDecoder {
public:
    ~SourceDecoder() {
        if (opusDecoder_) opus_decoder_destroy(opusDecoder_);
        if (oggOpus_) op_free(oggOpus_);
        if (vorbis_) {
            ov_clear(vorbis_);
            delete vorbis_;
        }
    }

    bool open(const std::filesystem::path& path, std::string& error) {
        if (looksLikeOgg(path) || lowerExtension(path) == ".oga") return openOgg(path, error);
        const std::string ext = lowerExtension(path);
        if (ext == ".webm" || ext == ".mkv") return openWebm(path, error);

        mf_ = std::make_unique<Mp4AudioSource>();
        if (!mf_->open(path, &error, 48'000, 2)) {
            mf_.reset();
            if (error.empty()) error = "Media Foundation could not decode this audio source";
            return false;
        }
        rate_ = mf_->sampleRate();
        channels_ = mf_->channels();
        durationMs_ = mf_->durationMs();
        return true;
    }

    uint32_t sampleRate() const { return rate_; }
    uint32_t channels() const { return channels_; }
    int64_t durationMs() const { return durationMs_; }

    size_t read(float* out, size_t frames) {
        if (!out || frames == 0 || channels_ == 0) return 0;
        if (mf_) return mf_->read(out, frames);
        size_t written = 0;
        while (written < frames) {
            if (pendingOffsetFrames_ < pendingFrames_) {
                const size_t count = std::min(frames - written, pendingFrames_ - pendingOffsetFrames_);
                std::memcpy(out + written * channels_, pending_.data() + pendingOffsetFrames_ * channels_,
                            count * channels_ * sizeof(float));
                pendingOffsetFrames_ += count;
                written += count;
                continue;
            }
            pending_.clear();
            pendingFrames_ = 0;
            pendingOffsetFrames_ = 0;
            if (!decodePacket()) break;
        }
        return written;
    }

private:
    bool openOgg(const std::filesystem::path& path, std::string& error) {
        const std::string narrow = path.string();
        if ((oggOpus_ = op_open_file(narrow.c_str(), nullptr)) != nullptr) {
            const OpusHead* head = op_head(oggOpus_, 0);
            channels_ = head ? static_cast<uint32_t>(head->channel_count) : 0;
            rate_ = 48'000;
            const opus_int64 total = op_pcm_total(oggOpus_, -1);
            durationMs_ = total > 0 ? static_cast<int64_t>(total) * 1000 / rate_ : -1;
            if (channels_ == 0 || channels_ > 2) {
                error = "Ogg Opus source must be mono or stereo";
                return false;
            }
            packetPcm_.resize(5760 * channels_);
            pending_.reserve(5760 * channels_);
            return true;
        }

        vorbis_ = new OggVorbis_File{};
        if (ov_fopen(narrow.c_str(), vorbis_) != 0) {
            delete vorbis_;
            vorbis_ = nullptr;
            error = "not a readable Ogg Opus or Vorbis file";
            return false;
        }
        const vorbis_info* info = ov_info(vorbis_, -1);
        if (!info || info->channels < 1 || info->channels > 2 || info->rate < 8'000) {
            error = "Ogg Vorbis source must be mono or stereo with a valid sample rate";
            return false;
        }
        channels_ = static_cast<uint32_t>(info->channels);
        rate_ = static_cast<uint32_t>(info->rate);
        const ogg_int64_t total = ov_pcm_total(vorbis_, -1);
        durationMs_ = total > 0 ? static_cast<int64_t>(total) * 1000 / rate_ : -1;
        pending_.reserve(5760 * channels_);
        return true;
    }

    bool openWebm(const std::filesystem::path& path, std::string& error) {
        WebmOpusReader scan;
        if (!scan.open(path, &error)) return false;
        int64_t lastTimestamp = 0;
        std::vector<uint8_t> packet;
        int64_t timestampMs = 0;
        while (scan.nextPacket(packet, timestampMs)) lastTimestamp = std::max(lastTimestamp, timestampMs);
        durationMs_ = lastTimestamp > 0 ? lastTimestamp + 20 : -1;

        if (!webm_.open(path, &error)) return false;
        const auto& track = webm_.track();
        if (!track.valid || track.channels == 0 || track.channels > 2) {
            error = "WebM Opus source must be mono or stereo";
            return false;
        }
        channels_ = track.channels;
        rate_ = 48'000;
        int opusError = OPUS_OK;
        opusDecoder_ = opus_decoder_create(static_cast<opus_int32>(rate_), static_cast<int>(channels_), &opusError);
        if (!opusDecoder_ || opusError != OPUS_OK) {
            error = "could not create the WebM Opus decoder";
            return false;
        }
        packetPcm_.resize(5760 * channels_);
        pending_.reserve(5760 * channels_);
        return true;
    }

    bool decodePacket() {
        if (oggOpus_) {
            int link = 0;
            const int frames = op_read_float(oggOpus_, packetPcm_.data(), static_cast<int>(packetPcm_.size()), &link);
            if (frames <= 0) return false;
            pending_.assign(packetPcm_.begin(), packetPcm_.begin() + static_cast<std::ptrdiff_t>(frames * channels_));
            pendingFrames_ = static_cast<size_t>(frames);
            return true;
        }
        if (vorbis_) {
            float** planar = nullptr;
            int link = 0;
            const long frames = ov_read_float(vorbis_, &planar, 5760, &link);
            if (frames <= 0) return false;
            const vorbis_info* current = ov_info(vorbis_, link);
            if (!current || current->rate != static_cast<long>(rate_) || current->channels != static_cast<int>(channels_))
                return false;
            pending_.resize(static_cast<size_t>(frames) * channels_);
            for (long frame = 0; frame < frames; ++frame)
                for (uint32_t channel = 0; channel < channels_; ++channel)
                    pending_[static_cast<size_t>(frame) * channels_ + channel] = planar[channel][frame];
            pendingFrames_ = static_cast<size_t>(frames);
            return true;
        }
        if (!opusDecoder_ || !webm_.nextPacket(packet_, timestampMs_)) return false;
        const int frames = opus_decode_float(opusDecoder_, packet_.data(), static_cast<opus_int32>(packet_.size()),
                                             packetPcm_.data(), 5760, 0);
        if (frames <= 0) return true;
        size_t offset = 0;
        if (!webmStarted_) {
            offset = std::min<size_t>(webm_.track().preSkip, static_cast<size_t>(frames));
            webmStarted_ = true;
        }
        if (offset >= static_cast<size_t>(frames)) return true;
        pending_.assign(packetPcm_.begin() + static_cast<std::ptrdiff_t>(offset * channels_),
                        packetPcm_.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(frames) * channels_));
        pendingFrames_ = static_cast<size_t>(frames) - offset;
        return true;
    }

    std::unique_ptr<Mp4AudioSource> mf_;
    OggOpusFile* oggOpus_ = nullptr;
    OggVorbis_File* vorbis_ = nullptr;
    WebmOpusReader webm_;
    OpusDecoder* opusDecoder_ = nullptr;
    std::vector<float> packetPcm_;
    std::vector<float> pending_;
    std::vector<uint8_t> packet_;
    int64_t timestampMs_ = 0;
    size_t pendingFrames_ = 0;
    size_t pendingOffsetFrames_ = 0;
    uint32_t rate_ = 0;
    uint32_t channels_ = 0;
    int64_t durationMs_ = -1;
    bool webmStarted_ = false;
};

struct FrameCut {
    int64_t start = 0;
    int64_t end = 0;
    CutRange original;
};

class PcmSplicer {
public:
    PcmSplicer(SourceDecoder& source, std::vector<CutRange> cuts,
               std::function<void(double)> progress, int64_t sourceFramesExpected,
               const std::atomic<bool>* cancel)
        : source_(source), rate_(source.sampleRate()), channels_(source.channels()),
          fadeFrames_(std::max<int64_t>(1, static_cast<int64_t>(std::llround(rate_ * 0.008)))),
          progress_(std::move(progress)), sourceFramesExpected_(sourceFramesExpected),
          cancel_(cancel), skipBuffer_(4096 * channels_) {
        for (const auto& cut : cuts) {
            const int64_t start = std::max<int64_t>(0, static_cast<int64_t>(std::llround(cut.startMs * rate_ / 1000.0)));
            const int64_t end = static_cast<int64_t>(std::llround(cut.endMs * rate_ / 1000.0));
            if (end > start) cuts_.push_back({start, end, cut});
        }
    }

    size_t read(float* out, size_t wantFrames) {
        size_t produced = 0;
        while (produced < wantFrames) {
            if (cancel_ && cancel_->load(std::memory_order_relaxed)) break;
            advanceCuts();
            if (cutIndex_ < cuts_.size() && inputFrames_ >= cuts_[cutIndex_].start) {
                if (!skipCut()) break;
                continue;
            }

            size_t count = wantFrames - produced;
            if (cutIndex_ < cuts_.size()) {
                const int64_t untilCut = cuts_[cutIndex_].start - inputFrames_;
                if (untilCut <= 0) continue;
                count = std::min(count, static_cast<size_t>(untilCut));
            }
            const size_t got = source_.read(out + produced * channels_, count);
            if (got == 0) break;
            applyFades(out + produced * channels_, got);
            inputFrames_ += static_cast<int64_t>(got);
            keptFrames_ += static_cast<int64_t>(got);
            produced += got;
            reportProgress(false);
        }
        return produced;
    }

    uint32_t sampleRate() const { return rate_; }
    uint32_t channels() const { return channels_; }
    int64_t inputFrames() const { return inputFrames_; }
    int64_t keptFrames() const { return keptFrames_; }
    int64_t droppedFrames() const { return droppedFrames_; }
    double peakLinear() const { return peakLinear_; }
    const std::vector<CutRange>& appliedCuts() const { return appliedCuts_; }

private:
    void advanceCuts() {
        while (cutIndex_ < cuts_.size() && inputFrames_ >= cuts_[cutIndex_].end) ++cutIndex_;
    }

    bool skipCut() {
        const FrameCut& cut = cuts_[cutIndex_];
        int64_t remaining = cut.end - inputFrames_;
        int64_t skipped = 0;
        while (remaining > 0) {
            if (cancel_ && cancel_->load(std::memory_order_relaxed)) break;
            const size_t want = static_cast<size_t>(std::min<int64_t>(remaining, skipBuffer_.size() / channels_));
            const size_t got = source_.read(skipBuffer_.data(), want);
            if (got == 0) break;
            inputFrames_ += static_cast<int64_t>(got);
            droppedFrames_ += static_cast<int64_t>(got);
            skipped += static_cast<int64_t>(got);
            remaining -= static_cast<int64_t>(got);
            reportProgress(false);
        }
        if (skipped > 0) {
            appliedCuts_.push_back(cut.original);
            lastCutEnd_ = inputFrames_;
            ++cutIndex_;
        }
        return skipped > 0;
    }

    void applyFades(float* pcm, size_t frames) {
        for (size_t frame = 0; frame < frames; ++frame) {
            const int64_t sourceFrame = inputFrames_ + static_cast<int64_t>(frame);
            double gain = 1.0;
            if (cutIndex_ < cuts_.size()) {
                const int64_t remaining = cuts_[cutIndex_].start - sourceFrame;
                if (remaining > 0 && remaining <= fadeFrames_) {
                    const double t = static_cast<double>(fadeFrames_ - remaining + 1) / fadeFrames_;
                    gain *= 0.5 * (1.0 + std::cos(std::numbers::pi * t));
                }
            }
            const int64_t afterCut = sourceFrame - lastCutEnd_;
            if (lastCutEnd_ >= 0 && afterCut >= 0 && afterCut < fadeFrames_) {
                const double t = static_cast<double>(afterCut) / fadeFrames_;
                gain *= 0.5 * (1.0 - std::cos(std::numbers::pi * t));
            }
            const size_t offset = frame * channels_;
            for (uint32_t channel = 0; channel < channels_; ++channel) {
                const float sample = static_cast<float>(pcm[offset + channel] * gain);
                pcm[offset + channel] = sample;
                peakLinear_ = std::max(peakLinear_, std::fabs(static_cast<double>(sample)));
            }
        }
    }

    void reportProgress(bool force) {
        if (!progress_) return;
        const int64_t interval = std::max<int64_t>(1, rate_ / 4);
        if (!force && inputFrames_ < nextProgressFrame_) return;
        nextProgressFrame_ = inputFrames_ + interval;
        if (sourceFramesExpected_ > 0)
            progress_(std::clamp(static_cast<double>(inputFrames_) / sourceFramesExpected_, 0.0, 0.99));
    }

    SourceDecoder& source_;
    uint32_t rate_;
    uint32_t channels_;
    int64_t fadeFrames_;
    std::vector<FrameCut> cuts_;
    std::vector<CutRange> appliedCuts_;
    std::function<void(double)> progress_;
    int64_t sourceFramesExpected_;
    const std::atomic<bool>* cancel_;
    int64_t inputFrames_ = 0;
    int64_t keptFrames_ = 0;
    int64_t droppedFrames_ = 0;
    int64_t lastCutEnd_ = -1;
    int64_t nextProgressFrame_ = 0;
    double peakLinear_ = 0;
    size_t cutIndex_ = 0;
    std::vector<float> skipBuffer_;
};

class MfRuntime {
public:
    bool start(std::string& error) {
        const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        coInitialized_ = SUCCEEDED(co);
        if (FAILED(co) && co != RPC_E_CHANGED_MODE) {
            error = "CoInitializeEx failed for the MP3 transcoder";
            return false;
        }
        const HRESULT mf = ::MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(mf)) {
            error = "MFStartup failed for the MP3 transcoder";
            return false;
        }
        mfStarted_ = true;
        return true;
    }
    ~MfRuntime() {
        if (mfStarted_) ::MFShutdown();
        if (coInitialized_) ::CoUninitialize();
    }

private:
    bool mfStarted_ = false;
    bool coInitialized_ = false;
};

void appendU32Be(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value >> 24));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

void appendSyncSafe(std::vector<uint8_t>& out, size_t value) {
    out.push_back(static_cast<uint8_t>((value >> 21) & 0x7F));
    out.push_back(static_cast<uint8_t>((value >> 14) & 0x7F));
    out.push_back(static_cast<uint8_t>((value >> 7) & 0x7F));
    out.push_back(static_cast<uint8_t>(value & 0x7F));
}

std::vector<uint8_t> unsynchronize(const std::vector<uint8_t>& bytes) {
    std::vector<uint8_t> result;
    result.reserve(bytes.size() + bytes.size() / 64);
    for (size_t i = 0; i < bytes.size(); ++i) {
        result.push_back(bytes[i]);
        if (bytes[i] == 0xFF && i + 1 < bytes.size() && (bytes[i + 1] == 0 || bytes[i + 1] >= 0xE0))
            result.push_back(0);
    }
    return result;
}

bool appendFrame(std::vector<uint8_t>& tag, const char* id, const std::vector<uint8_t>& body, bool binary = false) {
    const std::vector<uint8_t> stored = binary ? unsynchronize(body) : body;
    if (stored.size() > 0x0FFFFFFF) return false;
    tag.insert(tag.end(), id, id + 4);
    appendSyncSafe(tag, stored.size());
    tag.push_back(0);                         // status flags
    tag.push_back(binary ? 0x02 : 0x00);      // v2.4 per-frame unsynchronisation for binary APIC data
    tag.insert(tag.end(), stored.begin(), stored.end());
    return true;
}

bool appendTextFrame(std::vector<uint8_t>& tag, const char* id, std::string_view value) {
    if (value.empty()) return true;
    std::vector<uint8_t> body{3};             // ID3v2.4 UTF-8
    body.insert(body.end(), value.begin(), value.end());
    return appendFrame(tag, id, body);
}

bool appendUserTextFrame(std::vector<uint8_t>& tag, std::string_view description, std::string_view value) {
    std::vector<uint8_t> body{3};
    body.insert(body.end(), description.begin(), description.end());
    body.push_back(0);
    body.insert(body.end(), value.begin(), value.end());
    return appendFrame(tag, "TXXX", body);
}

std::string join(const std::vector<std::string>& values, std::string_view separator) {
    std::string result;
    for (const auto& value : values) {
        if (value.empty()) continue;
        if (!result.empty()) result.append(separator);
        result.append(value);
    }
    return result;
}

std::string formatFloat(float value, int precision) {
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "%.*f", precision, static_cast<double>(value));
    return buffer;
}

std::vector<LyricLine> shiftedLyrics(const std::vector<LyricLine>& input, const std::vector<CutRange>& cuts) {
    std::vector<LyricLine> output;
    output.reserve(input.size());
    for (const auto& line : input) {
        const auto time = shiftTimestampMs(line.timeMs, cuts);
        if (!time) continue;
        LyricLine shifted;
        shifted.timeMs = *time;
        shifted.endMs = line.endMs >= 0 ? shiftTimestampMs(line.endMs, cuts).value_or(-1) : -1;
        shifted.text = line.text;
        for (const auto& word : line.words) {
            const auto wordTime = shiftTimestampMs(word.startMs, cuts);
            if (!wordTime) continue;
            LyricWord copy = word;
            copy.startMs = *wordTime;
            copy.endMs = word.endMs >= 0 ? shiftTimestampMs(word.endMs, cuts).value_or(-1) : -1;
            shifted.words.push_back(std::move(copy));
        }
        if (!shifted.words.empty()) {
            shifted.text.clear();
            for (const auto& word : shifted.words) shifted.text += word.text;
        }
        output.push_back(std::move(shifted));
    }
    std::stable_sort(output.begin(), output.end(), [](const LyricLine& a, const LyricLine& b) {
        return a.timeMs < b.timeMs;
    });
    return output;
}

std::string plainLyrics(const Mp3Metadata& metadata, const std::vector<LyricLine>& lyrics) {
    std::string result;
    for (const auto& line : lyrics) {
        if (line.text.empty()) continue;
        if (!result.empty()) result.push_back('\n');
        result += line.text;
    }
    return !result.empty() ? result : metadata.plainLyrics;
}

std::vector<uint8_t> makeId3Tag(const Mp3Metadata& metadata, const std::vector<LyricLine>& lyrics,
                                std::string& error) {
    std::vector<uint8_t> frames;
    auto text = [&](const char* id, std::string_view value) {
        if (!appendTextFrame(frames, id, value)) return false;
        return true;
    };
    if (!text("TIT2", metadata.title) || !text("TPE1", join(metadata.artists, " / ")) ||
        !text("TALB", metadata.album) || !text("TPE2", metadata.albumArtist) ||
        !text("TKEY", metadata.initialKey) || !text("TSSE", metadata.encoder.empty() ? "OmniTune C++" : metadata.encoder)) {
        error = "could not build an ID3 text frame";
        return {};
    }
    if (metadata.trackNumber && !text("TRCK", std::to_string(metadata.trackNumber))) {
        error = "could not build the ID3 track number";
        return {};
    }
    if (metadata.discNumber && !text("TPOS", std::to_string(metadata.discNumber))) {
        error = "could not build the ID3 disc number";
        return {};
    }
    if (metadata.year && !text("TDRC", std::to_string(metadata.year))) {
        error = "could not build the ID3 recording date";
        return {};
    }
    if (metadata.bpm && !text("TBPM", std::to_string(metadata.bpm))) {
        error = "could not build the ID3 BPM";
        return {};
    }
    if (!metadata.genres.empty() && !text("TCON", join(metadata.genres, ", "))) {
        error = "could not build the ID3 genre";
        return {};
    }
    if (metadata.replayGainTrackGainDb && std::isfinite(*metadata.replayGainTrackGainDb)) {
        if (!appendUserTextFrame(frames, "REPLAYGAIN_TRACK_GAIN",
                                 formatFloat(*metadata.replayGainTrackGainDb, 2) + " dB")) {
            error = "could not build the ReplayGain track gain";
            return {};
        }
    }
    if (metadata.replayGainTrackPeak && std::isfinite(*metadata.replayGainTrackPeak) &&
        *metadata.replayGainTrackPeak > 0) {
        if (!appendUserTextFrame(frames, "REPLAYGAIN_TRACK_PEAK", formatFloat(*metadata.replayGainTrackPeak, 6))) {
            error = "could not build the ReplayGain track peak";
            return {};
        }
    }

    if (!metadata.coverArt.empty()) {
        std::vector<uint8_t> body{3};
        const std::string_view mime = metadata.coverMimeType.empty() ? "application/octet-stream" : metadata.coverMimeType;
        body.insert(body.end(), mime.begin(), mime.end());
        body.push_back(0);
        body.push_back(3);    // front cover
        body.push_back(0);    // empty UTF-8 description
        body.insert(body.end(), metadata.coverArt.begin(), metadata.coverArt.end());
        if (!appendFrame(frames, "APIC", body, true)) {
            error = "cover art is too large for an ID3 frame";
            return {};
        }
    }

    const std::string language = metadata.lyricsLanguage.size() == 3 ? metadata.lyricsLanguage : "eng";
    const std::string unsynced = plainLyrics(metadata, lyrics);
    if (!unsynced.empty()) {
        std::vector<uint8_t> body{3};
        body.insert(body.end(), language.begin(), language.end());
        body.push_back(0);  // description
        body.insert(body.end(), unsynced.begin(), unsynced.end());
        if (!appendFrame(frames, "USLT", body)) {
            error = "could not build the unsynchronized lyrics frame";
            return {};
        }
    }
    if (!lyrics.empty()) {
        std::vector<std::pair<uint32_t, std::string>> entries;
        for (const auto& line : lyrics) {
            if (!line.words.empty()) {
                for (size_t i = 0; i < line.words.size(); ++i) {
                    std::string value = (i == 0 ? "\n" : "") + line.words[i].text;
                    entries.emplace_back(static_cast<uint32_t>(std::clamp<int64_t>(line.words[i].startMs, 0, UINT32_MAX)),
                                         std::move(value));
                }
            } else if (!line.text.empty()) {
                entries.emplace_back(static_cast<uint32_t>(std::clamp<int64_t>(line.timeMs, 0, UINT32_MAX)), line.text);
            }
        }
        std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (!entries.empty()) {
            std::vector<uint8_t> body{3};
            body.insert(body.end(), language.begin(), language.end());
            body.push_back(2);   // absolute timestamps in milliseconds
            body.push_back(1);   // lyrics
            body.push_back(0);   // description
            for (const auto& [time, value] : entries) {
                body.insert(body.end(), value.begin(), value.end());
                body.push_back(0);
                appendU32Be(body, time);
            }
            if (!appendFrame(frames, "SYLT", body)) {
                error = "could not build the synchronized lyrics frame";
                return {};
            }
        }
    }

    if (frames.size() > 0x0FFFFFFF) {
        error = "the ID3 tag exceeds the 256 MiB format limit";
        return {};
    }
    std::vector<uint8_t> tag{'I', 'D', '3', 4, 0, 0};
    appendSyncSafe(tag, frames.size());
    tag.insert(tag.end(), frames.begin(), frames.end());
    return tag;
}

bool writeTaggedMp3(const std::filesystem::path& audioPart, const std::filesystem::path& taggedPart,
                    const std::vector<uint8_t>& tag, std::string& error) {
    std::ifstream input(audioPart, std::ios::binary);
    std::ofstream output(taggedPart, std::ios::binary | std::ios::trunc);
    if (!input || !output) {
        error = "could not open the MP3 tag staging files";
        return false;
    }
    output.write(reinterpret_cast<const char*>(tag.data()), static_cast<std::streamsize>(tag.size()));
    std::array<char, 64 * 1024> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) output.write(buffer.data(), count);
    }
    output.flush();
    if (!input.eof() || !output.good()) {
        error = "failed while writing the tagged MP3";
        return false;
    }
    return true;
}

bool writeLrc(const std::filesystem::path& path, const Mp3Metadata& metadata,
              const std::vector<LyricLine>& lines, std::string& error) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "could not create the LRC sidecar";
        return false;
    }
    if (!metadata.title.empty()) out << "[ti:" << metadata.title << "]\r\n";
    if (!metadata.artists.empty()) out << "[ar:" << join(metadata.artists, " / ") << "]\r\n";
    if (!metadata.album.empty()) out << "[al:" << metadata.album << "]\r\n";
    for (const auto& line : lines) {
        if (line.text.empty()) continue;
        const int64_t time = std::max<int64_t>(0, line.timeMs);
        const int64_t minutes = time / 60'000;
        const int64_t seconds = (time / 1000) % 60;
        const int64_t hundredths = (time % 1000) / 10;
        out << '[' << minutes << ':';
        if (seconds < 10) out << '0';
        out << seconds << '.';
        if (hundredths < 10) out << '0';
        out << hundredths << ']' << line.text << "\r\n";
    }
    out.flush();
    if (!out.good()) {
        error = "failed while writing the LRC sidecar";
        return false;
    }
    return true;
}

bool encodeMp3(PcmSplicer& splicer, const std::filesystem::path& outputPath, int bitrateKbps,
               const TranscodeOptions& options, std::string& error) {
    const uint32_t inputRate = splicer.sampleRate();
    const uint32_t channels = splicer.channels();
    const uint32_t outputRate = inputRate == 32'000 || inputRate == 44'100 || inputRate == 48'000 ? inputRate : 44'100;
    const uint32_t bitrate = static_cast<uint32_t>(std::clamp(bitrateKbps, 96, 320) * 1000);

    ComPtr<IMFSinkWriter> writer;
    HRESULT hr = ::MFCreateSinkWriterFromURL(outputPath.c_str(), nullptr, nullptr, &writer);
    if (FAILED(hr) || !writer) {
        error = "Media Foundation could not create the MP3 SinkWriter";
        return false;
    }
    ComPtr<IMFMediaType> outputType;
    if (FAILED(::MFCreateMediaType(&outputType))) {
        error = "Media Foundation could not create the MP3 output type";
        return false;
    }
    hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, outputRate);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bitrate / 8);
    if (FAILED(hr)) {
        error = "Media Foundation could not configure the MP3 output media type";
        return false;
    }

    DWORD stream = 0;
    hr = writer->AddStream(outputType.Get(), &stream);
    if (FAILED(hr)) {
        error = "Media Foundation rejected the MP3 output media type";
        return false;
    }
    ComPtr<IMFMediaType> inputType;
    if (FAILED(::MFCreateMediaType(&inputType))) {
        error = "Media Foundation could not create the PCM input type";
        return false;
    }
    const uint32_t blockAlign = channels * sizeof(int16_t);
    hr = inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, inputRate);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlign);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, inputRate * blockAlign);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (FAILED(hr)) {
        error = "Media Foundation could not configure the PCM input media type";
        return false;
    }
    hr = writer->SetInputMediaType(stream, inputType.Get(), nullptr);
    if (FAILED(hr)) {
        error = "Media Foundation rejected the PCM input type for MP3 encoding (HRESULT " +
                std::to_string(static_cast<uint32_t>(hr)) + ")";
        return false;
    }
    hr = writer->BeginWriting();
    if (FAILED(hr)) {
        error = "Media Foundation could not begin MP3 encoding";
        return false;
    }

    std::vector<float> pcm(kBlockFrames * channels);
    std::vector<int16_t> pcm16(kBlockFrames * channels);
    int64_t inputFramePosition = 0;
    while (!cancelled(options)) {
        const size_t frames = splicer.read(pcm.data(), kBlockFrames);
        if (frames == 0) break;
        for (size_t i = 0; i < frames * channels; ++i) {
            const float sample = std::clamp(pcm[i], -1.0f, 1.0f);
            pcm16[i] = static_cast<int16_t>(std::lrint(sample * (sample < 0 ? 32768.0f : 32767.0f)));
        }
        const DWORD bytes = static_cast<DWORD>(frames * channels * sizeof(int16_t));
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        if (FAILED(::MFCreateMemoryBuffer(bytes, &buffer)) || FAILED(::MFCreateSample(&sample))) {
            error = "Media Foundation could not allocate an MP3 input sample";
            return false;
        }
        BYTE* destination = nullptr;
        DWORD maxLength = 0;
        if (FAILED(buffer->Lock(&destination, &maxLength, nullptr)) || !destination || maxLength < bytes) {
            error = "Media Foundation could not lock an MP3 input buffer";
            return false;
        }
        std::memcpy(destination, pcm16.data(), bytes);
        buffer->Unlock();
        if (FAILED(buffer->SetCurrentLength(bytes)) || FAILED(sample->AddBuffer(buffer.Get()))) {
            error = "Media Foundation could not attach an MP3 input buffer";
            return false;
        }
        const LONGLONG sampleTime = static_cast<LONGLONG>(inputFramePosition * kMfTicksPerSecond / inputRate);
        const LONGLONG sampleDuration = static_cast<LONGLONG>(static_cast<int64_t>(frames) * kMfTicksPerSecond / inputRate);
        sample->SetSampleTime(sampleTime);
        sample->SetSampleDuration(sampleDuration);
        hr = writer->WriteSample(stream, sample.Get());
        if (FAILED(hr)) {
            error = "Media Foundation failed to encode an MP3 sample";
            return false;
        }
        inputFramePosition += static_cast<int64_t>(frames);
    }
    if (cancelled(options)) {
        error = "cancelled";
        return false;
    }
    hr = writer->Finalize();
    if (FAILED(hr)) {
        error = "Media Foundation failed to finalize the MP3";
        return false;
    }
    return true;
}

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
    return ::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

void removeFile(const std::filesystem::path& path) {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

} // namespace

std::vector<CutRange> normalizeCuts(const std::vector<CutRange>& raw, int64_t durationMs) {
    std::vector<CutRange> normalized;
    normalized.reserve(raw.size());
    for (const auto& range : raw) {
        const int64_t start = std::max<int64_t>(0, range.startMs);
        const int64_t end = durationMs > 0 ? std::min(durationMs, range.endMs) : range.endMs;
        if (end > start) normalized.push_back({start, end});
    }
    std::sort(normalized.begin(), normalized.end(), [](const CutRange& a, const CutRange& b) {
        return a.startMs < b.startMs;
    });
    std::vector<CutRange> merged;
    for (const auto& range : normalized) {
        if (!merged.empty() && range.startMs <= merged.back().endMs)
            merged.back().endMs = std::max(merged.back().endMs, range.endMs);
        else
            merged.push_back(range);
    }
    if (durationMs <= 0) return merged;
    if (durationMs <= kMinKeptMs) return {};

    std::vector<CutRange> accepted;
    int64_t cutTotal = 0;
    for (const auto& range : merged) {
        const int64_t length = range.endMs - range.startMs;
        if (length > 0 && durationMs - (cutTotal + length) >= kMinKeptMs) {
            accepted.push_back(range);
            cutTotal += length;
        }
    }
    return accepted;
}

std::optional<int64_t> shiftTimestampMs(int64_t originalMs, const std::vector<CutRange>& cuts) {
    if (originalMs < 0) return 0;
    int64_t shift = 0;
    for (const auto& range : cuts) {
        if (originalMs >= range.startMs && originalMs < range.endMs) return std::nullopt;
        if (range.endMs <= originalMs) shift += range.endMs - range.startMs;
    }
    return std::max<int64_t>(0, originalMs - shift);
}

TranscodeResult transcodeToMp3(const std::filesystem::path& sourcePath,
                               const std::filesystem::path& destination,
                               const TranscodeOptions& options) {
    TranscodeResult result;
    const auto lrcDestination = destination.parent_path() / (destination.stem().wstring() + L".lrc");
    std::filesystem::path staging, partPath, taggedPath, lrcPartPath;
    auto cleanStaging = [&] {
        if (staging.empty()) return;
        removeFile(partPath);
        removeFile(taggedPath);
        removeFile(lrcPartPath);
        std::error_code ignored;
        std::filesystem::remove(staging, ignored);
    };
    struct Cleanup {
        decltype(cleanStaging)& run;
        ~Cleanup() { run(); }
    } cleanup{cleanStaging};

    try {
        if (cancelled(options)) {
            result.error = "cancelled";
            return result;
        }
        if (sourcePath.empty() || destination.empty()) {
            result.error = "source and destination paths are required";
            return result;
        }
        std::error_code ec;
        if (!destination.parent_path().empty()) std::filesystem::create_directories(destination.parent_path(), ec);
        if (ec) {
            result.error = "could not create the MP3 destination directory";
            return result;
        }
        GUID id{};
        wchar_t guid[40]{};
        if (FAILED(::CoCreateGuid(&id)) || !::StringFromGUID2(id, guid, 40)) {
            result.error = "could not reserve a staging directory";
            return result;
        }
        const auto candidate = destination.parent_path() / (std::wstring(L".omnitune-") + guid);
        if (!::CreateDirectoryW(candidate.c_str(), nullptr)) {
            result.error = "could not reserve a staging directory";
            return result;
        }
        staging = candidate;
        partPath = staging / L"audio.mp3";
        taggedPath = staging / L"tagged.mp3";
        lrcPartPath = staging / L"lyrics.lrc";

        MfRuntime runtime;
        if (!runtime.start(result.error)) return result;
        SourceDecoder source;
        if (!source.open(sourcePath, result.error)) return result;
        const uint32_t rate = source.sampleRate();
        const uint32_t channels = source.channels();
        if (rate < 8'000 || channels == 0 || channels > 2) {
            result.error = "source decoder returned an unsupported PCM format";
            return result;
        }
        const int64_t durationMs = source.durationMs() > 0 ? source.durationMs() : options.trackDurationMs;
        const std::vector<CutRange> cuts = normalizeCuts(options.cuts, durationMs);
        const int64_t expectedFrames = durationMs > 0 ? static_cast<int64_t>(std::llround(durationMs * rate / 1000.0)) : 0;
        PcmSplicer splicer(source, cuts, options.onProgress, expectedFrames, options.cancel);
        if (!encodeMp3(splicer, partPath, options.bitrateKbps, options, result.error)) {
            cleanStaging();
            return result;
        }

        // Metadata can contradict the actual source length. Match the managed path's last-resort uncut retry.
        if (!cuts.empty() && splicer.keptFrames() < static_cast<int64_t>(rate) * 5 && durationMs > kMinKeptMs) {
            cleanStaging();
            TranscodeOptions retry = options;
            retry.cuts.clear();
            return transcodeToMp3(sourcePath, destination, retry);
        }

        const std::vector<LyricLine> lyrics = shiftedLyrics(options.metadata.syncedLyrics, splicer.appliedCuts());
        const std::vector<uint8_t> tag = makeId3Tag(options.metadata, lyrics, result.error);
        if (tag.empty()) {
            cleanStaging();
            return result;
        }
        if (!writeTaggedMp3(partPath, taggedPath, tag, result.error)) {
            cleanStaging();
            return result;
        }
        if (options.writeLrcSidecar && !lyrics.empty() && !writeLrc(lrcPartPath, options.metadata, lyrics, result.error)) {
            cleanStaging();
            return result;
        }
        if (options.writeLrcSidecar && !lyrics.empty() && !replaceFile(lrcPartPath, lrcDestination)) {
            result.error = "could not replace the LRC sidecar";
            cleanStaging();
            return result;
        }
        if (!replaceFile(taggedPath, destination)) {
            result.error = "could not replace the MP3 destination file";
            cleanStaging();
            return result;
        }
        removeFile(partPath);
        if (options.onProgress) options.onProgress(1.0);
        result.cutCount = splicer.appliedCuts().size();
        result.appliedCuts = splicer.appliedCuts();
        result.cutMs = static_cast<int64_t>(std::llround(splicer.droppedFrames() * 1000.0 / rate));
        result.outputDurationMs = static_cast<int64_t>(std::llround(splicer.keptFrames() * 1000.0 / rate));
        result.peakLinear = splicer.peakLinear();
        result.ok = true;
        return result;
    } catch (const std::exception& ex) {
        cleanStaging();
        result.error = ex.what();
        return result;
    } catch (...) {
        cleanStaging();
        result.error = "unexpected MP3 transcoder failure";
        return result;
    }
}

} // namespace ot::audio::downloads

