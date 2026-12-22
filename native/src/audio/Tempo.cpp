#include "audio/Tempo.h"
#include "audio/Key.h"
#include "audio/KeyNotation.h"

#include "audio/Mp4Audio.h"
#include "audio/OggDecode.h"
#include "audio/SmartOrder.h"
#include "audio/StreamResolver.h"
#include "audio/WebmOpus.h"

#include <opus.h>
#include <opusfile.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <numbers>

namespace ot::audio::tempo {
namespace {

constexpr int kBands = 20;
constexpr double kLoHz = 40, kHiHz = 5000;
constexpr double kCombW[4] = {1.0, 0.8, 0.6, 0.4};
constexpr double kCombSum = 2.8;
constexpr double kPriorCenter = 120, kPriorOctaves = 1.4;
constexpr double kUpRatio = 0.78;     // ACF(P/2) / ACF(P) from which the half period is the beat...
constexpr double kUpRatioFast = 0.92; // ...when that makes it faster than kFastBpm (strong eighths of a mid-tempo song
constexpr double kFastBpm = 180;      // are not its beat: a song above 180 BPM needs events nearly as strong between)
constexpr double kDownRatio = 0.55;   // ACF(P) / ACF(2P) under which P is a subdivision
constexpr int kMaxHarmonics = 8;      // peaks used to refine the period
constexpr double kMinOnsets = 0.15;   // mean envelope below this: no onsets to speak of (a held tone, a drone)

size_t pow2AtLeast(size_t n) {
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

// In-place iterative radix-2 complex FFT with cached twiddles and bit reversal.
class Fft {
public:
    explicit Fft(size_t n) : n_(n), cos_(n / 2), sin_(n / 2), rev_(n) {
        for (size_t i = 0; i < n / 2; ++i) {
            const double a = -2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
            cos_[i] = static_cast<float>(std::cos(a));
            sin_[i] = static_cast<float>(std::sin(a));
        }
        size_t bits = 0;
        while ((size_t{1} << bits) < n) ++bits;
        for (size_t i = 0; i < n; ++i) {
            size_t r = 0;
            for (size_t b = 0; b < bits; ++b)
                if (i & (size_t{1} << b)) r |= size_t{1} << (bits - 1 - b);
            rev_[i] = r;
        }
    }
    void run(float* re, float* im) const {
        for (size_t i = 0; i < n_; ++i)
            if (rev_[i] > i) {
                std::swap(re[i], re[rev_[i]]);
                std::swap(im[i], im[rev_[i]]);
            }
        for (size_t len = 2; len <= n_; len <<= 1) {
            const size_t half = len / 2, step = n_ / len;
            for (size_t i = 0; i < n_; i += len)
                for (size_t j = 0; j < half; ++j) {
                    const float wr = cos_[j * step], wi = sin_[j * step];
                    float* ar = re + i + j;
                    float* ai = im + i + j;
                    float* br = re + i + j + half;
                    float* bi = im + i + j + half;
                    const float tr = *br * wr - *bi * wi, ti = *br * wi + *bi * wr;
                    *br = *ar - tr;
                    *bi = *ai - ti;
                    *ar += tr;
                    *ai += ti;
                }
        }
    }

private:
    size_t n_;
    std::vector<float> cos_, sin_;
    std::vector<size_t> rev_;
};

double prior(double bpm) {
    const double o = std::log2(bpm / kPriorCenter) / kPriorOctaves;
    return std::exp(-0.5 * o * o);
}

struct DecodedMono {
    bool ok = false;
    uint32_t rate = 0;
    std::vector<float> samples;
    double durationSeconds = 0;
    std::string error;
};

double excerptStart(double durationSec, double maxSeconds, ExcerptRegion region) {
    if (durationSec <= maxSeconds) return 0.0;
    if (region == ExcerptRegion::Beginning) return 0.0;
    if (region == ExcerptRegion::Ending) return std::max(0.0, durationSec - maxSeconds);
    return durationSec > maxSeconds + 10.0 ? std::min(durationSec * 0.2, durationSec - maxSeconds) : 0.0;
}

DecodedMono decodeWebm(const std::filesystem::path& path, double maxSeconds, ExcerptRegion region,
                       const std::atomic<bool>* cancel) {
    DecodedMono result;
    WebmOpusReader scan;
    if (!scan.open(path, &result.error)) return result;
    int64_t lastTimestamp = 0;
    std::vector<uint8_t> packet;
    int64_t timestamp = 0;
    while (scan.nextPacket(packet, timestamp)) {
        if (cancel && cancel->load(std::memory_order_relaxed)) { result.error = "cancelled"; return result; }
        lastTimestamp = std::max(lastTimestamp, timestamp);
    }
    const double durationSec = std::max(0.0, static_cast<double>(lastTimestamp) / 1000.0 + 0.02);
    result.durationSeconds = durationSec;
    const double startSec = excerptStart(durationSec, maxSeconds, region);
    const double endSec = durationSec > 0 ? std::min(durationSec, startSec + maxSeconds) : startSec + maxSeconds;

    WebmOpusReader reader;
    if (!reader.open(path, &result.error)) return result;
    const auto& track = reader.track();
    const uint32_t channels = track.channels;
    if (!track.valid || channels == 0 || channels > 2) {
        result.error = "invalid WebM Opus track";
        return result;
    }
    int opusError = OPUS_OK;
    OpusDecoder* decoder = opus_decoder_create(48000, static_cast<int>(channels), &opusError);
    if (!decoder || opusError != OPUS_OK) {
        if (decoder) opus_decoder_destroy(decoder);
        result.error = "could not create the Opus decoder";
        return result;
    }
    result.rate = 48000;
    result.samples.reserve(static_cast<size_t>(maxSeconds * result.rate));
    std::vector<float> decoded(static_cast<size_t>(5760) * channels);
    bool first = true;
    const size_t targetFrames = static_cast<size_t>(std::ceil(maxSeconds * result.rate));
    while (reader.nextPacket(packet, timestamp) && result.samples.size() < targetFrames) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            result.error = "cancelled";
            opus_decoder_destroy(decoder);
            return result;
        }
        if (static_cast<double>(timestamp) / 1000.0 > endSec + 0.1) break;
        const int frames = opus_decode_float(decoder, packet.data(), static_cast<opus_int32>(packet.size()),
                                             decoded.data(), 5760, 0);
        if (frames <= 0) continue;
        size_t offset = 0;
        if (first) {
            offset = std::min<size_t>(static_cast<size_t>(track.preSkip), static_cast<size_t>(frames));
            first = false;
        }
        const double packetStartSec = static_cast<double>(timestamp) / 1000.0 +
                                      static_cast<double>(offset) / result.rate;
        if (packetStartSec + static_cast<double>(frames - offset) / result.rate <= startSec) continue;
        if (packetStartSec < startSec)
            offset += std::min<size_t>(static_cast<size_t>(frames) - offset,
                                       static_cast<size_t>((startSec - packetStartSec) * result.rate));
        for (size_t i = offset; i < static_cast<size_t>(frames) && result.samples.size() < targetFrames; ++i) {
            const double sampleSec = static_cast<double>(timestamp) / 1000.0 + static_cast<double>(i) / result.rate;
            if (sampleSec >= endSec) break;
            float mono = 0;
            for (uint32_t c = 0; c < channels; ++c) mono += decoded[i * channels + c];
            result.samples.push_back(mono / static_cast<float>(channels));
        }
    }
    opus_decoder_destroy(decoder);
    result.ok = !result.samples.empty();
    if (!result.ok && result.error.empty()) result.error = "no Opus audio decoded";
    return result;
}

DecodedMono decodeOgg(const std::filesystem::path& path, double maxSeconds, ExcerptRegion region,
                      const std::atomic<bool>* cancel) {
    DecodedMono result;
    const std::string narrow = path.string();
    OggOpusFile* opus = op_open_file(narrow.c_str(), nullptr);
    if (opus) {
        const OpusHead* head = op_head(opus, 0);
        const uint32_t channels = head ? static_cast<uint32_t>(head->channel_count) : 0;
        const opus_int64 total = op_pcm_total(opus, -1);
        result.rate = 48000;
        if (channels == 0 || channels > 2) result.error = "invalid Ogg Opus channel count";
        else {
            const double durationSec = total > 0 ? static_cast<double>(total) / result.rate : 0.0;
            result.durationSeconds = durationSec;
            const double startSec = excerptStart(durationSec, maxSeconds, region);
            if (startSec > 0) op_pcm_seek(opus, static_cast<opus_int64>(startSec * result.rate));
            const size_t targetFrames = static_cast<size_t>(std::ceil(maxSeconds * result.rate));
            result.samples.reserve(targetFrames);
            std::vector<float> buffer(static_cast<size_t>(5760) * channels);
            int link = 0;
            while (result.samples.size() < targetFrames) {
                if (cancel && cancel->load(std::memory_order_relaxed)) { result.error = "cancelled"; break; }
                const int frames = op_read_float(opus, buffer.data(), static_cast<int>(buffer.size()), &link);
                if (frames <= 0) break;
                const size_t take = std::min<size_t>(static_cast<size_t>(frames), targetFrames - result.samples.size());
                for (size_t i = 0; i < take; ++i) {
                    float mono = 0;
                    for (uint32_t c = 0; c < channels; ++c) mono += buffer[i * channels + c];
                    result.samples.push_back(mono / static_cast<float>(channels));
                }
            }
            result.ok = !result.samples.empty();
        }
        op_free(opus);
        if (!result.ok && result.error.empty()) result.error = "no Ogg Opus audio decoded";
        return result;
    }

    OggVorbis_File vorbis{};
    if (ov_fopen(narrow.c_str(), &vorbis) != 0) {
        result.error = "not a readable Ogg Opus or Vorbis file";
        return result;
    }
    const vorbis_info* info = ov_info(&vorbis, -1);
    if (!info || info->channels < 1 || info->channels > 2 || info->rate < 8000) {
        result.error = "invalid Ogg Vorbis format";
        ov_clear(&vorbis);
        return result;
    }
    result.rate = static_cast<uint32_t>(info->rate);
    const ogg_int64_t total = ov_pcm_total(&vorbis, -1);
    const double durationSec = total > 0 ? static_cast<double>(total) / result.rate : 0.0;
    result.durationSeconds = durationSec;
    const double startSec = excerptStart(durationSec, maxSeconds, region);
    if (startSec > 0) ov_time_seek(&vorbis, startSec);
    const uint32_t channels = static_cast<uint32_t>(info->channels);
    const size_t targetFrames = static_cast<size_t>(std::ceil(maxSeconds * result.rate));
    result.samples.reserve(targetFrames);
    float** planar = nullptr;
    int link = 0;
    while (result.samples.size() < targetFrames) {
        if (cancel && cancel->load(std::memory_order_relaxed)) { result.error = "cancelled"; break; }
        const long frames = ov_read_float(&vorbis, &planar, 5760, &link);
        if (frames <= 0) break;
        const vorbis_info* current = ov_info(&vorbis, link);
        if (!current || current->rate != static_cast<long>(result.rate) || current->channels != static_cast<int>(channels)) {
            if (!result.samples.empty()) break;
            result.rate = current ? static_cast<uint32_t>(current->rate) : result.rate;
        }
        const size_t take = std::min<size_t>(static_cast<size_t>(frames), targetFrames - result.samples.size());
        for (size_t i = 0; i < take; ++i) {
            float mono = 0;
            for (uint32_t c = 0; c < channels; ++c) mono += planar[c][i];
            result.samples.push_back(mono / static_cast<float>(channels));
        }
    }
    ov_clear(&vorbis);
    result.ok = !result.samples.empty();
    if (!result.ok && result.error.empty()) result.error = "no Ogg Vorbis audio decoded";
    return result;
}

} // namespace

AudioExcerpt decodeExcerpt(const std::wstring& path, const std::string& mimeType, double maxSeconds,
                           ExcerptRegion region, const std::atomic<bool>* cancel) {
    using clock = std::chrono::steady_clock;
    AudioExcerpt result;
    const auto t0 = clock::now();
    if (!std::isfinite(maxSeconds) || maxSeconds <= 0) {
        result.error = "excerpt window must be positive";
        return result;
    }
    maxSeconds = std::min(maxSeconds, 300.0);
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        result.error = "cancelled";
        return result;
    }

    const std::filesystem::path audioPath(path);
    std::string extension = audioPath.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::string mime = mimeType;
    std::transform(mime.begin(), mime.end(), mime.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool webm = extension == ".webm" || mime.find("webm") != std::string::npos;
    const bool ogg = extension == ".ogg" || extension == ".oga" || mime.find("ogg") != std::string::npos;

    if (webm || ogg) {
        DecodedMono decoded = webm ? decodeWebm(audioPath, maxSeconds, region, cancel)
                                   : decodeOgg(audioPath, maxSeconds, region, cancel);
        if (!decoded.ok) {
            result.error = std::move(decoded.error);
            return result;
        }
        result.sampleRate = decoded.rate;
        result.durationSeconds = decoded.durationSeconds;
        result.mono = std::move(decoded.samples);
    } else {
        Mp4AudioSource source;
        std::string decodeError;
        if (!source.open(audioPath, &decodeError, kRate, 1)) {
            result.error = decodeError.empty() ? "cannot decode the file with Media Foundation" : decodeError;
            return result;
        }
        result.sampleRate = source.sampleRate();
        const int64_t durationMs = source.durationMs();
        result.durationSeconds = durationMs > 0 ? static_cast<double>(durationMs) / 1000.0 : 0.0;
        const double startSec = excerptStart(result.durationSeconds, maxSeconds, region);
        if (startSec > 0 && !source.seekMs(static_cast<int64_t>(std::llround(startSec * 1000.0)))) {
            result.error = "Media Foundation could not seek to the requested excerpt";
            return result;
        }
        const size_t wantFrames = static_cast<size_t>(std::ceil(maxSeconds * result.sampleRate));
        result.mono.reserve(wantFrames);
        std::vector<float> block(4096);
        while (result.mono.size() < wantFrames) {
            if (cancel && cancel->load(std::memory_order_relaxed)) {
                result.error = "cancelled";
                return result;
            }
            const size_t count = source.read(block.data(), std::min(block.size(), wantFrames - result.mono.size()));
            if (count == 0) break;
            result.mono.insert(result.mono.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(count));
        }
        decodeError = source.lastError();
        if (result.mono.empty() && !decodeError.empty()) result.error = std::move(decodeError);
    }
    if (result.sampleRate == 0) {
        result.error = "decoder returned an invalid sample rate";
        return result;
    }
    result.decodeMs = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    result.ok = !result.mono.empty();
    if (!result.ok && result.error.empty()) result.error = "no audio decoded";
    return result;
}

std::vector<float> onsetEnvelope(const float* x, size_t frames, uint32_t rate, double& frameRate) {
    frameRate = 0;
    if (!x || rate < 4000) return {};
    const size_t n = pow2AtLeast(static_cast<size_t>(std::lround(rate * 0.0464)));
    const size_t hop = n / 4;
    frameRate = static_cast<double>(rate) / static_cast<double>(hop);
    if (frames < n) return {};
    const size_t count = (frames - n) / hop + 1;
    // The level is normalized first (RMS 0.1), so the log compression below doesn't depend on the master's loudness.
    double sum2 = 0;
    for (size_t i = 0; i < frames; ++i) sum2 += static_cast<double>(x[i]) * x[i];
    const double rms = std::sqrt(sum2 / static_cast<double>(frames));
    if (rms < 1e-6) return std::vector<float>(count, 0.f);
    const float gain = static_cast<float>(0.1 / rms);

    std::vector<float> window(n);
    for (size_t i = 0; i < n; ++i)
        window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n)));
    // Band edges in bins, log-spaced; every band at least one bin wide.
    const double hi = std::min(kHiHz, rate * 0.45);
    std::vector<size_t> edge(kBands + 1);
    for (int b = 0; b <= kBands; ++b) {
        const double f = kLoHz * std::pow(hi / kLoHz, static_cast<double>(b) / kBands);
        edge[b] = std::clamp<size_t>(static_cast<size_t>(std::lround(f * static_cast<double>(n) / rate)), 1, n / 2);
        if (b > 0 && edge[b] <= edge[b - 1]) edge[b] = std::min(n / 2, edge[b - 1] + 1);
    }

    const Fft fft(n);
    std::vector<float> re(n), im(n), flux(count, 0.f), prev(kBands, 0.f), cur(kBands, 0.f);
    for (size_t f = 0; f < count; ++f) {
        const float* s = x + f * hop;
        for (size_t i = 0; i < n; ++i) {
            re[i] = s[i] * window[i] * gain;
            im[i] = 0;
        }
        fft.run(re.data(), im.data());
        float d = 0;
        for (int b = 0; b < kBands; ++b) {
            float e = 0;
            for (size_t k = edge[b]; k < edge[b + 1]; ++k) e += re[k] * re[k] + im[k] * im[k];
            const float mag = std::sqrt(e / static_cast<float>(edge[b + 1] - edge[b]));
            cur[b] = std::log1p(100.f * mag);
            if (f > 0) d += std::max(0.f, cur[b] - prev[b]);
        }
        flux[f] = d;
        std::swap(prev, cur);
    }
    // High-pass: minus the moving average over ~1 s, rectified (what is left are the onsets standing out).
    std::vector<double> prefix(count + 1, 0.0);
    for (size_t i = 0; i < count; ++i) prefix[i + 1] = prefix[i] + flux[i];
    const size_t half = static_cast<size_t>(std::lround(frameRate * 0.5));
    std::vector<float> hp(count);
    for (size_t i = 0; i < count; ++i) {
        const size_t a = i > half ? i - half : 0, b = std::min(count, i + half + 1);
        const double mean = (prefix[b] - prefix[a]) / static_cast<double>(b - a);
        hp[i] = static_cast<float>(std::max(0.0, flux[i] - mean));
    }
    // A short triangular smoothing (5 frames, ~58 ms): an onset lands on one frame or the next as the beat period is
    // rarely a whole number of frames; smoothed, the autocorrelation at a fractional period no longer loses half of
    // its peak to that rounding.
    std::vector<float> env(count, 0.f);
    static constexpr float kTri[5] = {1.f / 9, 2.f / 9, 3.f / 9, 2.f / 9, 1.f / 9};
    for (size_t i = 0; i < count; ++i) {
        float s = 0;
        for (int k = -2; k <= 2; ++k) {
            const long j = static_cast<long>(i) + k;
            if (j >= 0 && j < static_cast<long>(count)) s += kTri[k + 2] * hp[static_cast<size_t>(j)];
        }
        env[i] = s;
    }
    return env;
}

Estimate fromEnvelope(const std::vector<float>& env, double fr) {
    Estimate out;
    const size_t n = env.size();
    if (fr <= 0 || static_cast<double>(n) < fr * 6) return out;
    double mean = 0;
    for (float v : env) mean += v;
    mean /= static_cast<double>(n);
    std::vector<double> x(n);
    for (size_t i = 0; i < n; ++i) x[i] = env[i] - mean;

    const double lagMin = fr * 60 / kMaxBpm, lagMax = fr * 60 / kMinBpm;
    // Lags far enough for the comb (4 P) and the refinement's harmonics, within a third of the envelope.
    const size_t maxLag = std::min(n / 3 * 2, static_cast<size_t>(std::ceil(lagMax * 4)) + 4);
    std::vector<double> acf(maxLag + 1, 0.0);
    for (size_t lag = 0; lag <= maxLag; ++lag) {
        double s = 0;
        const double* a = x.data();
        const double* b = x.data() + lag;
        const size_t m = n - lag;
        for (size_t i = 0; i < m; ++i) s += a[i] * b[i];
        acf[lag] = s / static_cast<double>(m);
    }
    if (acf[0] <= 1e-12) return out;
    for (size_t lag = maxLag + 1; lag-- > 0;) acf[lag] /= acf[0];

    auto A = [&](double lag) {
        if (lag < 0 || lag >= static_cast<double>(maxLag)) return 0.0;
        const size_t i = static_cast<size_t>(lag);
        const double t = lag - static_cast<double>(i);
        return acf[i] * (1 - t) + acf[i + 1] * t;
    };
    auto comb = [&](double p) {
        double s = 0;
        for (int k = 0; k < 4; ++k) s += kCombW[k] * A(p * (k + 1));
        return s / kCombSum;
    };
    // The local maximum of the autocorrelation within +-radius frames of `lag` (parabolic interpolation).
    auto peakNear = [&](double lag, double radius) {
        const long lo = std::max<long>(1, static_cast<long>(std::floor(lag - radius)));
        const long hi = std::min<long>(static_cast<long>(maxLag) - 1, static_cast<long>(std::ceil(lag + radius)));
        if (lo > hi) return lag;
        long best = lo;
        for (long i = lo; i <= hi; ++i)
            if (acf[static_cast<size_t>(i)] > acf[static_cast<size_t>(best)]) best = i;
        const double y0 = acf[static_cast<size_t>(best - 1)], y1 = acf[static_cast<size_t>(best)],
                     y2 = acf[static_cast<size_t>(best + 1)];
        const double den = y0 - 2 * y1 + y2;
        const double d = std::abs(den) > 1e-12 ? std::clamp(0.5 * (y0 - y2) / den, -0.5, 0.5) : 0.0;
        return static_cast<double>(best) + d;
    };

    // 3. The best period by comb score x prior.
    double bestP = 0, bestScore = -1e9;
    for (double p = lagMin; p <= lagMax; p += 0.125) {
        const double s = comb(p) * prior(60 * fr / p);
        if (s > bestScore) {
            bestScore = s;
            bestP = p;
        }
    }
    if (bestP <= 0) return out;
    double p = peakNear(bestP, 1.0);
    if (std::getenv("OT_TEMPO_DEBUG")) {   // dev: the candidates (tempo_test file)
        std::fprintf(stderr, "  best %.1f BPM  A(P) %.3f  A(P/2) %.3f  A(2P) %.3f  A(3P/2) %.3f  A(2P/3) %.3f\n", 60 * fr / p, A(p),
                     A(peakNear(p / 2, 1)), A(peakNear(2 * p, 2)), A(peakNear(1.5 * p, 1.5)), A(peakNear(p / 1.5, 1)));
        for (double q = lagMin; q <= lagMax; q += 0.125) {
            const double s = comb(q) * prior(60 * fr / q);
            const double l = comb(q - 0.125) * prior(60 * fr / (q - 0.125)), r = comb(q + 0.125) * prior(60 * fr / (q + 0.125));
            if (s >= l && s > r && s > 0.25 * bestScore) std::fprintf(stderr, "    peak %.1f BPM score %.3f comb %.3f A %.3f\n", 60 * fr / q, s, comb(q), A(q));
        }
    }
    // 4. Octave check.
    bool doubled = false;
    if (60 * fr / (p / 2) <= kMaxBpm + 0.5) {
        const double ph = peakNear(p / 2, 1.0);
        // Past kFastBpm the comb (the harmonics' support) must agree too: a mid-tempo song's strong eighths can repeat
        // more than its beat at one lag, rarely over four.
        const bool fast = 60 * fr / ph > kFastBpm;
        if (A(ph) >= (fast ? kUpRatioFast : kUpRatio) * A(p) && (!fast || comb(ph) >= kUpRatioFast * comb(p))) {
            p = ph;
            doubled = true;
        }
    }
    if (!doubled && 60 * fr / (p * 2) >= kMinBpm - 0.5 && 2 * p + 3 < static_cast<double>(maxLag)) {
        const double p2 = peakNear(p * 2, 2.0);
        if (A(p) < kDownRatio * A(p2)) p = p2;
    }
    // 5. Refinement: the harmonics' peaks fitted through the origin (least squares), as far as the lags reach.
    double num = 0, den = 0;
    for (int k = 1; k <= kMaxHarmonics; ++k) {
        const double target = p * k;
        if (target + 2 >= static_cast<double>(maxLag)) break;
        const double pk = peakNear(target, std::max(1.0, 0.5 * k));
        if (A(pk) < 0.5 * A(p) && k > 1) continue;   // no clear peak there (a tempo drift, a fill)
        num += k * pk;
        den += static_cast<double>(k) * k;
    }
    if (den > 0) p = num / den;
    out.confidence = std::clamp(A(p), 0.0, 1.0);
    if (mean < kMinOnsets) return {0, 0};
    if (out.confidence < kMinConfidence) return {0, out.confidence};
    out.bpm = std::round(600 * fr / p) / 10;
    return out;
}

Estimate estimate(const float* mono, size_t frames, uint32_t rate) {
    double fr = 0;
    const auto env = onsetEnvelope(mono, frames, rate, fr);
    return fromEnvelope(env, fr);
}

FileResult analyzeFile(const std::wstring& path, const std::string& mimeType, double maxSeconds,
                       const std::atomic<bool>* cancel,
                       const std::function<void(const float* mono, size_t frames, uint32_t rate)>& onAudio) {
    using clock = std::chrono::steady_clock;
    FileResult r;
    if (!std::isfinite(maxSeconds) || maxSeconds < 8.0) {
        r.error = "analysis window must be at least 8 seconds";
        return r;
    }
    maxSeconds = std::min(maxSeconds, 300.0);
    AudioExcerpt excerpt = decodeExcerpt(path, mimeType, maxSeconds, ExcerptRegion::Middle, cancel);
    if (!excerpt.ok) { r.error = std::move(excerpt.error); return r; }
    r.seconds = static_cast<double>(excerpt.mono.size()) / excerpt.sampleRate;
    r.decodeMs = excerpt.decodeMs;
    const auto t1 = clock::now();
    if (excerpt.mono.size() < static_cast<size_t>(excerpt.sampleRate) * 8) {
        r.error = "too short";
        return r;
    }
    if (onAudio) onAudio(excerpt.mono.data(), excerpt.mono.size(), excerpt.sampleRate);
    r.tempo = estimate(excerpt.mono.data(), excerpt.mono.size(), excerpt.sampleRate);
    r.analyzeMs = std::chrono::duration<double, std::milli>(clock::now() - t1).count();
    r.ok = true;
    return r;
}

NowResult analyzeNow(std::string_view trackId, const std::filesystem::path& audioFile,
                     const std::filesystem::path& bpmStoreFile, double maxSeconds,
                     const std::atomic<bool>* cancel) {
    NowResult result;
    key::Analysis keyAnalysis;
    result.analysis = analyzeFile(audioFile.wstring(), audioFile.extension().string(), maxSeconds, cancel,
                                  [&keyAnalysis](const float* mono, size_t frames, uint32_t rate) {
                                      keyAnalysis = key::analyze(mono, frames, rate);
                                  });
    if (result.analysis.ok && result.analysis.tempo.bpm > 0.0) {
        const std::string cam = key::camelot(keyAnalysis.key.key);
        const std::string mus = key::name(keyAnalysis.key.key);
        result.stored = recordBpm(bpmStoreFile, trackId, result.analysis.tempo.bpm, cam, mus, keyAnalysis.energy);
    }
    return result;
}

NowResult analyzeStreamNow(std::string_view trackId, std::string_view videoId, ::ot::audio::StreamResolver& resolver,
                           const std::filesystem::path& bpmStoreFile, bool highQuality, double maxSeconds,
                           const std::atomic<bool>* cancel) {
    NowResult result;
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        result.analysis.error = "cancelled";
        return result;
    }
    std::string fetchError;
    const auto cached = resolver.fetchToCache(videoId, highQuality, &fetchError);
    if (!cached) {
        result.analysis.error = fetchError.empty() ? "stream fetch failed" : std::move(fetchError);
        return result;
    }
    key::Analysis keyAnalysis;
    result.analysis = analyzeFile(cached->wstring(), cached->extension().string(), maxSeconds, cancel,
                                  [&keyAnalysis](const float* mono, size_t frames, uint32_t rate) {
                                      keyAnalysis = key::analyze(mono, frames, rate);
                                  });
    if (result.analysis.ok && result.analysis.tempo.bpm > 0.0) {
        const std::string cam = key::camelot(keyAnalysis.key.key);
        const std::string mus = key::name(keyAnalysis.key.key);
        result.stored = recordBpm(bpmStoreFile, trackId, result.analysis.tempo.bpm, cam, mus, keyAnalysis.energy);
    }
    return result;
}

} // namespace ot::audio::tempo

