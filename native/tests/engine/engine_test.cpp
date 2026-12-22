// Engine building blocks and the real thing: the PCM ring, the mix-gain maths, real Ogg/Opus fixtures decoded to PCM,
// and the multi-slot engine (dual-track crossfade, preview ducking, speech trimming).
//
// The fixtures are committed because this build vendors libopus' decoder only (no encoder sources); they were produced
// with libopus through ffmpeg (48 kHz stereo, 96 kbps) so OggDecode is still exercised on real Opus packets.
#include "audio/AudioEngine.h"
#include "audio/AutoMix.h"
#include "audio/DownloadTranscoder.h"
#include "audio/LiveAacDecoder.h"
#include "audio/LiveRadioStream.h"
#include "audio/MixGains.h"
#include "audio/OggDecode.h"
#include "audio/PcmRing.h"
#include "audio/RadioPlayback.h"
#include "audio/SpeechDsp.h"
#include "audio/Tempo.h"
#include "TestHarness.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <numbers>
#include <thread>
#include <vector>

#ifndef OT_FIXTURES_DIR
#define OT_FIXTURES_DIR "tests/fixtures"
#endif

namespace {

namespace fs = std::filesystem;

void testRing() {
    ot::audio::PcmRing ring;
    ring.configure(8, 1);
    EXPECT_EQ(ring.capacityFrames(), static_cast<size_t>(8));
    EXPECT_EQ(ring.freeFrames(), static_cast<size_t>(8));

    const float first[] = {1, 2, 3, 4, 5};
    EXPECT_EQ(ring.write(first, 5), static_cast<size_t>(5));
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(5));
    EXPECT_EQ(ring.freeFrames(), static_cast<size_t>(3));

    float out[8]{};
    EXPECT_EQ(ring.read(out, 2), static_cast<size_t>(2));
    EXPECT_EQ(out[0], 1.0f);
    EXPECT_EQ(out[1], 2.0f);
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(3));

    // Wrap: after reading 2 of 5 there are 5 free again, so the whole batch goes in and wraps past the end.
    const float more[] = {6, 7, 8, 9, 10};
    EXPECT_EQ(ring.write(more, 5), static_cast<size_t>(5));
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(8));
    EXPECT_EQ(ring.write(more, 5), static_cast<size_t>(0));   // full

    float all[8]{};
    EXPECT_EQ(ring.read(all, 8), static_cast<size_t>(8));
    const float expected[] = {3, 4, 5, 6, 7, 8, 9, 10};
    for (int i = 0; i < 8; ++i) EXPECT_EQ(all[i], expected[i]);

    // clear() drops everything from either side.
    EXPECT_EQ(ring.write(first, 4), static_cast<size_t>(4));
    ring.clear();
    EXPECT_EQ(ring.availableFrames(), static_cast<size_t>(0));
    EXPECT_EQ(ring.read(out, 4), static_cast<size_t>(0));
    EXPECT_EQ(ring.write(first, 2), static_cast<size_t>(2));

    // Stereo ordering is preserved across the wrap.
    ot::audio::PcmRing stereo;
    stereo.configure(2, 2);
    const float frames[] = {1, 2, 3, 4};
    EXPECT_EQ(stereo.write(frames, 2), static_cast<size_t>(2));
    EXPECT_EQ(stereo.read(out, 1), static_cast<size_t>(1));
    EXPECT_EQ(out[0], 1.0f);
    EXPECT_EQ(out[1], 2.0f);
    EXPECT_EQ(stereo.write(frames, 2), static_cast<size_t>(1));   // one free frame
    float rest[4]{};
    EXPECT_EQ(stereo.read(rest, 2), static_cast<size_t>(2));
    EXPECT_EQ(rest[0], 3.0f);
    EXPECT_EQ(rest[1], 4.0f);
    EXPECT_EQ(rest[2], 1.0f);
    EXPECT_EQ(rest[3], 2.0f);
}

void testMixGains() {
    // Equal power: the squares sum to 1 across the fade, so the mix never dips.
    for (int i = 0; i <= 10; ++i) {
        const auto gains = ot::audio::crossfadeGains(static_cast<float>(i) / 10.0f);
        const float power = gains.outgoing * gains.outgoing + gains.incoming * gains.incoming;
        EXPECT(std::fabs(power - 1.0f) < 1e-5f);
    }
    const auto start = ot::audio::crossfadeGains(0.0f);
    EXPECT(std::fabs(start.outgoing - 1.0f) < 1e-6f);
    EXPECT(std::fabs(start.incoming) < 1e-6f);
    const auto end = ot::audio::crossfadeGains(1.0f);
    EXPECT(std::fabs(end.outgoing) < 1e-6f);
    EXPECT(std::fabs(end.incoming - 1.0f) < 1e-6f);

    // Preview isolation: with a preview playing the main slot is ducked, without one it is untouched.
    const auto idle = ot::audio::previewGains(false, 0.8f);
    EXPECT_EQ(idle.preview, 0.0f);
    EXPECT_EQ(idle.duckedMain, 1.0f);
    const auto active = ot::audio::previewGains(true, 0.8f);
    EXPECT_EQ(active.preview, 0.8f);
    EXPECT_EQ(active.duckedMain, 0.35f);
    const auto loud = ot::audio::previewGains(true, 5.0f);
    EXPECT_EQ(loud.preview, 4.0f);   // clamped, never unbounded

    // ReplayGain: a quiet track may be lifted up to maxBoost; a hot track is pulled down so peak*gain <= full scale.
    EXPECT(std::fabs(ot::audio::dbToLinear(0.0f) - 1.0f) < 1e-6f);
    EXPECT(std::fabs(ot::audio::dbToLinear(6.0f) - 1.9953f) < 1e-3f);
    const float lifted = ot::audio::replayGainLinear(12.0f, 0.1f, 6.0f);
    EXPECT(std::fabs(lifted - ot::audio::dbToLinear(6.0f)) < 1e-5f);   // capped at maxBoost
    const float guarded = ot::audio::replayGainLinear(6.0f, 0.95f, 6.0f);
    EXPECT(guarded * 0.95f <= 0.9661f + 1e-4f);                        // peak guard holds
    const float quiet = ot::audio::replayGainLinear(0.0f, 0.2f, 6.0f);
    EXPECT(std::fabs(quiet - 1.0f) < 1e-6f);                           // nothing to do
}

double rmsOf(const std::vector<float>& samples) {
    if (samples.empty()) return 0.0;
    double sum = 0.0;
    for (const float value : samples) sum += static_cast<double>(value) * value;
    return std::sqrt(sum / static_cast<double>(samples.size()));
}

// Pulls `frames` frames out of the engine, sleeping while the decode ring refills.
std::vector<float> pull(ot::audio::AudioEngine& engine, size_t frames, size_t channels, int maxAttempts = 4000) {
    std::vector<float> block(480 * channels, 0.0f);
    std::vector<float> out;
    out.reserve(frames * channels);
    size_t total = 0;
    for (int attempt = 0; attempt < maxAttempts && total < frames; ++attempt) {
        // Read in 10 ms blocks, like a device callback: a single huge read would jump a crossfade.
        const size_t want = std::min<size_t>(480, frames - total);
        const size_t got = engine.read(block.data(), want);
        if (got == 0) {
            ::Sleep(1);
            continue;
        }
        out.insert(out.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(got * channels));
        total += got;
        ::Sleep(1);   // let the decode worker refill both rings between blocks
    }
    return out;
}

const fs::path fixtures() { return fs::path(OT_FIXTURES_DIR); }

void writeLe16(std::ofstream& out, uint16_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

void writeLe32(std::ofstream& out, uint32_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff),
                          static_cast<char>((value >> 16) & 0xff), static_cast<char>((value >> 24) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

bool writeClickWav(const fs::path& path, double bpm, uint32_t seconds, bool fadeTail) {
    constexpr uint32_t rate = 48000;
    constexpr uint16_t channels = 2;
    constexpr uint16_t bits = 16;
    const uint32_t frames = rate * seconds;
    const uint32_t dataBytes = frames * channels * (bits / 8);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write("RIFF", 4);
    writeLe32(out, 36 + dataBytes);
    out.write("WAVEfmt ", 8);
    writeLe32(out, 16);
    writeLe16(out, 1);
    writeLe16(out, channels);
    writeLe32(out, rate);
    writeLe32(out, rate * channels * (bits / 8));
    writeLe16(out, channels * (bits / 8));
    writeLe16(out, bits);
    out.write("data", 4);
    writeLe32(out, dataBytes);

    const uint64_t beatFrames = static_cast<uint64_t>(std::llround(rate * 60.0 / bpm));
    for (uint64_t frame = 0; frame < frames; ++frame) {
        const double t = static_cast<double>(frame % beatFrames) / rate;
        const double envelope = std::exp(-t * 34.0);
        const double click = 0.48 * std::sin(2.0 * std::numbers::pi * 1200.0 * t) * envelope;
        const double kick = 0.42 * std::sin(2.0 * std::numbers::pi * 72.0 * t) * std::exp(-t * 18.0) * envelope;
        double sample = click + kick + 0.08 * std::sin(2.0 * std::numbers::pi * 220.0 * frame / rate);
        if (fadeTail) {
            const uint64_t fadeStart = static_cast<uint64_t>(seconds - 7) * rate;
            const uint64_t silenceStart = static_cast<uint64_t>(seconds - 3) * rate;
            if (frame >= silenceStart) sample = 0;
            else if (frame >= fadeStart)
                sample *= 1.0 - static_cast<double>(frame - fadeStart) / (silenceStart - fadeStart);
        }
        const int16_t pcm = static_cast<int16_t>(std::lround(std::clamp(sample, -1.0, 1.0) * 32767.0));
        writeLe16(out, static_cast<uint16_t>(pcm));
        writeLe16(out, static_cast<uint16_t>(pcm));
    }
    return out.good();
}

void testOggDecode() {
    const auto file = fixtures() / "tone440.ogg";
    EXPECT(fs::exists(file));
    EXPECT(ot::audio::looksLikeOgg(file));

    const auto decoded = ot::audio::decodeOggFile(file);
    EXPECT(decoded.ok);
    EXPECT(decoded.isOpus);
    EXPECT_EQ(decoded.sampleRate, static_cast<uint32_t>(48000));
    EXPECT_EQ(decoded.channels, static_cast<uint32_t>(2));
    EXPECT(decoded.frames > 180000 && decoded.frames <= 192000);   // 4 s at 48 kHz
    EXPECT(decoded.peak > 0.4f && decoded.peak < 0.6f);
    EXPECT(decoded.rms > 0.3 && decoded.rms < 0.4);   // a 0.5 sine is 0.354 RMS

    // The same bytes through the engine: real decode into the ring, then the gain stage.
    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24000, 2);
    EXPECT(pcm.size() >= 20000);
    EXPECT(rmsOf(pcm) > 0.3 && rmsOf(pcm) < 0.4);
    engine.close();

    // Batch G1 (P1-38): Unicode Windows path decodes identically via _wfopen callbacks.
    const fs::path uniDir = fs::temp_directory_path() /
                            (L"omnitune_ogg_uni_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(uniDir, ec);
    fs::create_directories(uniDir, ec);
    const fs::path uniFile = uniDir / L"\u015fark\u0131_\u65e5\u672c\u8a9e.ogg";
    fs::copy_file(file, uniFile, fs::copy_options::overwrite_existing, ec);
    EXPECT(!ec);
    EXPECT(ot::audio::looksLikeOgg(uniFile));
    const auto uniDecoded = ot::audio::decodeOggFile(uniFile, 2048);
    EXPECT(uniDecoded.ok);
    EXPECT_EQ(uniDecoded.sampleRate, static_cast<uint32_t>(48000));
    EXPECT_EQ(uniDecoded.channels, static_cast<uint32_t>(2));
    ot::audio::AudioEngine uniEngine;
    std::string uniErr;
    EXPECT(uniEngine.open(uniFile, &uniErr));
    uniEngine.close();
    fs::remove_all(uniDir, ec);
}

void testLiveOggOpusEngineInput() {
    const auto file = fixtures() / "tone440.ogg";
    std::ifstream input(file, std::ios::binary);
    EXPECT(input.good());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT(bytes.size() > 4096);

    auto stream = std::make_shared<ot::audio::radio::RadioByteStream>();
    std::thread producer([&] {
        for (size_t offset = 0; offset < bytes.size(); offset += 512) {
            const size_t count = std::min<size_t>(512, bytes.size() - offset);
            if (!stream->push(std::span<const uint8_t>(bytes).subspan(offset, count))) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stream->finish();
    });

    ot::audio::AudioEngine engine;
    std::string error;
    const bool opened = engine.openLiveOggOpus(stream, &error);
    producer.join();
    EXPECT(opened);
    EXPECT(error.empty());
    if (!opened) return;
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24000, 2);
    EXPECT(pcm.size() >= 20000);
    EXPECT(rmsOf(pcm) > 0.3 && rmsOf(pcm) < 0.4);
    const auto stats = engine.stats();
    EXPECT(stats.framesDecoded >= 24000);
    engine.close();
}

void testLiveOggVorbisEngineInput() {
    const auto file = fixtures() / "tone440-vorbis.ogg";
    std::ifstream input(file, std::ios::binary);
    EXPECT(input.good());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    EXPECT(bytes.size() > 4096);
    EXPECT(ot::audio::radio::detectAudioFormat(bytes) == ot::audio::radio::LiveAudioFormat::OggVorbis);
    if (bytes.size() <= 4096) return;

    auto stream = std::make_shared<ot::audio::radio::RadioByteStream>();
    std::thread producer([&] {
        while (!stream->finished()) {
            for (size_t offset = 0; offset < bytes.size(); offset += 512) {
                const size_t count = std::min<size_t>(512, bytes.size() - offset);
                if (!stream->push(std::span<const uint8_t>(bytes).subspan(offset, count))) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });

    ot::audio::AudioEngine engine;
    std::string error;
    const bool opened = engine.openLiveOggVorbis(stream, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "live Ogg Vorbis engine open failed: %s\n", error.c_str());
        stream->finish();
        producer.join();
        engine.close();
        return;
    }
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.25 && rmsOf(pcm) < 0.45);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    EXPECT(!stream->finished());
    engine.close();
    producer.join();
    EXPECT(stream->finished());
}

void testLiveMp3EngineInput() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-live-radio-mp3-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);
    ec.clear();
    fs::create_directories(root, ec);
    EXPECT(!ec);
    if (ec) return;

    ot::audio::downloads::TranscodeOptions options;
    options.bitrateKbps = 192;
    options.trackDurationMs = 4'000;
    options.writeLrcSidecar = false;
    options.metadata.title = "Live radio fixture";
    const auto mp3Path = root / "tone440.mp3";
    const auto encoded = ot::audio::downloads::transcodeToMp3(fixtures() / "tone440.m4a", mp3Path, options);
    EXPECT(encoded.ok);
    if (!encoded.ok) {
        std::fprintf(stderr, "live MP3 fixture encode failed: %s\n", encoded.error.c_str());
        fs::remove_all(root, ec);
        return;
    }

    std::ifstream input(mp3Path, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    EXPECT(bytes.size() > 4096);
    if (bytes.size() <= 4096) {
        fs::remove_all(root, ec);
        return;
    }

    auto stream = std::make_shared<ot::audio::radio::RadioByteStream>();
    std::thread producer([&] {
        while (!stream->finished()) {
            for (size_t offset = 0; offset < bytes.size(); offset += 1024) {
                const size_t count = std::min<size_t>(1024, bytes.size() - offset);
                if (!stream->push(std::span<const uint8_t>(bytes).subspan(offset, count))) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });

    ot::audio::AudioEngine engine;
    std::string error;
    const bool opened = engine.openLiveMediaFoundation(stream, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "live MP3 engine open failed: %s\n", error.c_str());
        stream->finish();
        producer.join();
        engine.close();
        fs::remove_all(root, ec);
        return;
    }
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.2 && rmsOf(pcm) < 0.45);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    EXPECT(!stream->finished());
    engine.close();
    producer.join();
    EXPECT(stream->finished()); // stopping playback releases a SourceReader blocked on the live byte pipe
    fs::remove_all(root, ec);
    EXPECT(!ec);
}

void testLiveAacEngineInput() {
    const auto file = fixtures() / "tone440.aac";
    std::ifstream input(file, std::ios::binary);
    EXPECT(input.good());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    EXPECT(bytes.size() > 4096);
    EXPECT(ot::audio::radio::detectAudioFormat(bytes) == ot::audio::radio::LiveAudioFormat::AacAdts);
    if (bytes.size() <= 4096) return;

    auto stream = std::make_shared<ot::audio::radio::RadioByteStream>();
    std::thread producer([&] {
        while (!stream->finished()) {
            for (size_t offset = 0; offset < bytes.size(); offset += 512) {
                const size_t count = std::min<size_t>(512, bytes.size() - offset);
                if (!stream->push(std::span<const uint8_t>(bytes).subspan(offset, count))) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });

    ot::audio::AudioEngine engine;
    std::string error;
    const bool opened = engine.openLiveAdtsAac(stream, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "live AAC engine open failed: %s\n", error.c_str());
        stream->finish();
        producer.join();
        engine.close();
        return;
    }
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.25 && rmsOf(pcm) < 0.45);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    EXPECT(!stream->finished());
    engine.close();
    producer.join();
    EXPECT(stream->finished());
}

void testLiveHeAacEngineInput() {
    const auto file = fixtures() / "radio-he-aac-v1.aac";
    std::ifstream input(file, std::ios::binary);
    EXPECT(input.good());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    EXPECT(bytes.size() > 4096);
    EXPECT(ot::audio::radio::detectAudioFormat(bytes) == ot::audio::radio::LiveAudioFormat::AacAdts);
    const auto frames = ot::audio::radio::parseAdtsFrames(bytes);
    EXPECT(!frames.empty());
    if (frames.empty() || bytes.size() <= 4096) return;
    EXPECT_EQ(frames.front().audioObjectType, static_cast<uint8_t>(2)); // AAC-LC core; SBR is signalled in-band.
    EXPECT_EQ(frames.front().sampleRate, static_cast<uint32_t>(22'050));
    EXPECT_EQ(frames.front().channels, static_cast<uint8_t>(2));

    auto probeStream = std::make_shared<ot::audio::radio::RadioByteStream>();
    EXPECT(probeStream->push(bytes));
    probeStream->finish();
    ot::audio::radio::LiveAacStream decoder;
    std::string error;
    const bool decodedFormat = decoder.open(probeStream, &error);
    EXPECT(decodedFormat);
    if (!decodedFormat) {
        std::fprintf(stderr, "HE-AAC decoder open failed: %s\n", error.c_str());
        return;
    }
    EXPECT_EQ(decoder.sampleRate(), static_cast<uint32_t>(44'100));
    EXPECT_EQ(decoder.channels(), static_cast<uint32_t>(2));
    std::vector<float> probePcm(24'000 * decoder.channels());
    const size_t probeFrames = decoder.read(probePcm.data(), 24'000);
    EXPECT(probeFrames >= 24'000);
    probePcm.resize(probeFrames * decoder.channels());
    EXPECT(rmsOf(probePcm) > 0.01 && rmsOf(probePcm) < 0.75);

    auto stream = std::make_shared<ot::audio::radio::RadioByteStream>();
    std::thread producer([&] {
        while (!stream->finished()) {
            for (size_t offset = 0; offset < bytes.size(); offset += 512) {
                const size_t count = std::min<size_t>(512, bytes.size() - offset);
                if (!stream->push(std::span<const uint8_t>(bytes).subspan(offset, count))) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });

    ot::audio::AudioEngine engine;
    error.clear();
    const bool opened = engine.openLiveAdtsAac(stream, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "live HE-AAC engine open failed: %s\n", error.c_str());
        stream->finish();
        producer.join();
        engine.close();
        return;
    }
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.01 && rmsOf(pcm) < 0.75);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    EXPECT(!stream->finished());
    engine.close();
    producer.join();
    EXPECT(stream->finished());
}

void testHlsRadioPlaybackEngineInput() {
    const auto file = fixtures() / "tone440.aac";
    std::ifstream input(file, std::ios::binary);
    EXPECT(input.good());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    const auto frames = ot::audio::radio::parseAdtsFrames(bytes);
    EXPECT(frames.size() > 8);
    if (frames.size() <= 8) return;
    const size_t splitOffset = frames[frames.size() / 2].offset;
    EXPECT(splitOffset > 0 && splitOffset < bytes.size());
    if (splitOffset == 0 || splitOffset >= bytes.size()) return;

    const std::string playlistUrl = "https://1.1.1.1/live.m3u8";
    const std::string playlist =
        "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n"
        "#EXTINF:2,\npart-0.aac\n#EXTINF:2,\npart-1.aac\n#EXT-X-ENDLIST\n";
    std::map<std::string, std::vector<uint8_t>> resources;
    resources[playlistUrl] = std::vector<uint8_t>(playlist.begin(), playlist.end());
    resources["https://1.1.1.1/part-0.aac"] =
        std::vector<uint8_t>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(splitOffset));
    resources["https://1.1.1.1/part-1.aac"] =
        std::vector<uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(splitOffset), bytes.end());
    const auto fetch = [&](std::string_view url, std::string& fetchError) -> std::optional<std::vector<uint8_t>> {
        const auto found = resources.find(std::string(url));
        if (found == resources.end()) {
            fetchError = "HLS test resource not found";
            return std::nullopt;
        }
        return found->second;
    };

    ot::audio::AudioEngine engine;
    ot::audio::radio::RadioPlayback playback;
    std::string error;
    const bool opened = playback.startHls(engine, playlistUrl, fetch, {}, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "HLS radio engine open failed: %s\n", error.c_str());
        playback.stop();
        return;
    }
    engine.setVolume(1.0f);
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.2 && rmsOf(pcm) < 0.45);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    playback.stop();
}

void testHlsFragmentedMp4RadioPlaybackEngineInput() {
    const fs::path fixtureDir = fixtures() / "radio-fmp4";
    const auto readBytes = [](const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        EXPECT(input.good());
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    };
    std::vector<uint8_t> init = readBytes(fixtureDir / "init.mp4");
    std::vector<uint8_t> segment0 = readBytes(fixtureDir / "segment-0.m4s");
    std::vector<uint8_t> segment1 = readBytes(fixtureDir / "segment-1.m4s");
    std::vector<uint8_t> segment2 = readBytes(fixtureDir / "segment-2.m4s");
    EXPECT(init.size() > 256);
    EXPECT(segment0.size() > 4096);
    EXPECT(segment1.size() > 4096);
    EXPECT(!segment2.empty());
    EXPECT(ot::audio::radio::detectAudioFormat(init) == ot::audio::radio::LiveAudioFormat::FragmentedMp4);
    if (init.empty() || segment0.empty() || segment1.empty()) return;

    const std::string playlistUrl = "https://1.1.1.1/live-fmp4.m3u8";
    const std::string playlist =
        "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:0\n"
        "#EXT-X-MAP:URI=\"init.mp4\"\n"
        "#EXTINF:1.002667,\nsegment-0.m4s\n"
        "#EXTINF:1.002667,\nsegment-1.m4s\n"
        "#EXTINF:0.021333,\nsegment-2.m4s\n#EXT-X-ENDLIST\n";
    std::map<std::string, std::vector<uint8_t>> resources;
    resources[playlistUrl] = std::vector<uint8_t>(playlist.begin(), playlist.end());
    resources["https://1.1.1.1/init.mp4"] = std::move(init);
    resources["https://1.1.1.1/segment-0.m4s"] = std::move(segment0);
    resources["https://1.1.1.1/segment-1.m4s"] = std::move(segment1);
    resources["https://1.1.1.1/segment-2.m4s"] = std::move(segment2);
    const auto fetch = [&](std::string_view url, std::string& fetchError) -> std::optional<std::vector<uint8_t>> {
        const auto found = resources.find(std::string(url));
        if (found == resources.end()) {
            fetchError = "HLS fMP4 test resource not found";
            return std::nullopt;
        }
        return found->second;
    };

    ot::audio::AudioEngine engine;
    ot::audio::radio::RadioPlayback playback;
    std::string error;
    const bool opened = playback.startHls(engine, playlistUrl, fetch, {}, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "HLS fMP4 radio engine open failed: %s\n", error.c_str());
        playback.stop();
        return;
    }
    engine.setVolume(1.0f);
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.2 && rmsOf(pcm) < 0.45);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    playback.stop();
}

void testHlsMpegTsRadioPlaybackEngineInput() {
    const auto file = fixtures() / "radio-tone-aac.ts";
    std::ifstream input(file, std::ios::binary);
    EXPECT(input.good());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    EXPECT(ot::audio::radio::looksLikeMpegTransportStream(bytes));
    if (bytes.empty()) return;

    ot::audio::radio::MpegTsAacDemuxer demuxer;
    std::vector<uint8_t> extractedAdts;
    std::string demuxError;
    for (size_t offset = 0; offset < bytes.size();) {
        const size_t count = std::min<size_t>(73, bytes.size() - offset);
        EXPECT(demuxer.feed(std::span<const uint8_t>(bytes).subspan(offset, count), extractedAdts, &demuxError));
        offset += count;
    }
    EXPECT(demuxer.finish(extractedAdts, &demuxError));
    EXPECT(ot::audio::radio::parseAdtsFrames(extractedAdts).size() > 8);
    if (extractedAdts.empty()) {
        std::fprintf(stderr, "MPEG-TS AAC demux failed: %s\n", demuxError.c_str());
        return;
    }

    const std::string playlistUrl = "https://1.1.1.1/live-ts.m3u8";
    const std::string playlist =
        "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n"
        "#EXTINF:2,\naudio.ts\n#EXT-X-ENDLIST\n";
    std::map<std::string, std::vector<uint8_t>> resources;
    resources[playlistUrl] = std::vector<uint8_t>(playlist.begin(), playlist.end());
    resources["https://1.1.1.1/audio.ts"] = std::move(bytes);
    const auto fetch = [&](std::string_view url, std::string& fetchError) -> std::optional<std::vector<uint8_t>> {
        const auto found = resources.find(std::string(url));
        if (found == resources.end()) {
            fetchError = "HLS MPEG-TS test resource not found";
            return std::nullopt;
        }
        return found->second;
    };

    ot::audio::AudioEngine engine;
    ot::audio::radio::RadioPlayback playback;
    std::string error;
    const bool opened = playback.startHls(engine, playlistUrl, fetch, {}, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "HLS MPEG-TS radio engine open failed: %s\n", error.c_str());
        playback.stop();
        return;
    }
    engine.setVolume(1.0f);
    const auto pcm = pull(engine, 24'000, 2);
    EXPECT(pcm.size() >= 20'000);
    EXPECT(rmsOf(pcm) > 0.2 && rmsOf(pcm) < 0.45);
    EXPECT(engine.stats().framesDecoded >= 24'000);
    playback.stop();
}

void testDeviceEqHotSwap() {
    const auto file = fixtures() / "tone440.ogg";
    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.setVolume(1.0f);
    engine.play();
    const double baseline = rmsOf(pull(engine, 4800, 2));
    EXPECT(baseline > 0.3 && baseline < 0.4);

    ot::audio::PeqProfile headphones;
    headphones.enabled = true;
    headphones.filters = {{ot::audio::PeqType::Peaking, 440.0f, -24.0f, 3.0f}};
    ot::audio::PeqProfile speakers;
    speakers.enabled = true;
    speakers.filters = {{ot::audio::PeqType::HighPass, 80.0f, 0.0f, 0.7071f}};
    engine.setDeviceEqProfiles({{L"headphones", headphones}, {L"speakers", speakers}});

    engine.setOutputDeviceId(L"headphones");
    const double headphoneRms = rmsOf(pull(engine, 9600, 2));
    EXPECT(headphoneRms < baseline * 0.25);

    // Changing the selected output key while the engine runs applies the second device's curve on the next block.
    engine.setOutputDeviceId(L"speakers");
    const double speakerRms = rmsOf(pull(engine, 9600, 2));
    EXPECT(speakerRms > baseline * 0.75);
    engine.close();
}

void testEngineMp4() {
    const auto file = fixtures() / "tone440.m4a";
    EXPECT(fs::exists(file));

    ot::audio::AudioEngine engine;
    std::string error;
    if (!engine.open(file, &error)) {
        std::fprintf(stderr, "mp4 engine open failed: %s\n", error.c_str());
        EXPECT(false);
        return;
    }
    engine.setVolume(1.0f);
    engine.play();
    const auto pcm = pull(engine, 9600, 2);
    EXPECT(pcm.size() >= 8000);
    EXPECT(rmsOf(pcm) > 0.3 && rmsOf(pcm) < 0.4);

    // The MF source seeks; the engine keeps decoding the same 48 kHz stereo format.
    engine.seekMs(1000);
    const auto after = pull(engine, 4800, 2);
    EXPECT(after.size() >= 4000);
    EXPECT(engine.positionMs() >= 1000);
    engine.close();
}

void testEngineCrossfade() {
    const auto first = fixtures() / "tone440.ogg";
    const auto second = fixtures() / "tone660.ogg";

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(first, &error));
    engine.setVolume(1.0f);
    engine.play();

    const auto before = pull(engine, 9600, 2);   // 200 ms of the outgoing track only
    const double baseline = rmsOf(before);
    EXPECT(baseline > 0.3 && baseline < 0.4);

    EXPECT(engine.beginCrossfade(second, 500, &error));
    EXPECT(engine.crossfading());
    const auto during = pull(engine, 28800, 2);   // 600 ms: all of the ramp plus its end
    const double duringRms = rmsOf(during);
    // Two different tones through an equal-power ramp keep the power constant: no dip in the middle.
    EXPECT(duringRms > baseline * 0.8 && duringRms < baseline * 1.2);
    EXPECT(!engine.crossfading());               // the incoming track is the main one now

    // After the hand-over the 660 Hz track keeps playing.
    const auto after = pull(engine, 9600, 2);
    EXPECT(rmsOf(after) > 0.3);
    engine.close();
}

void testEngineAutoMixFallback() {
    const auto first = fixtures() / "tone440.ogg";
    const auto second = fixtures() / "tone660.ogg";
    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(first, &error));
    engine.setVolume(1.0f);
    engine.play();
    EXPECT(rmsOf(pull(engine, 4800, 2)) > 0.3);  // start at 100 ms

    // These four-second test tones have no reliable beat grid, so AutoMix must schedule its bounded equal-power
    // fallback and still use the engine's bass-swap crossover on the incoming transition.
    EXPECT(engine.beginAutoMixCrossfade(second, 4, &error));
    EXPECT(engine.crossfading());
    const auto mixed = pull(engine, 216000, 2, 8000);  // 4.5 s: planned 2.2 s trigger + 1.8 s overlap + tail
    EXPECT(mixed.size() >= 200000);
    EXPECT(rmsOf(mixed) > 0.2 && rmsOf(mixed) < 0.5);
    EXPECT(!engine.crossfading());
    EXPECT(engine.positionMs() > 1000);
    engine.close();
}

void testEngineAutoMixBeatGrid() {
    const auto dir = fs::temp_directory_path() / ("OmniTune-engine-automix-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto outgoing = dir / "outgoing.wav";
    const auto incoming = dir / "incoming.wav";
    EXPECT(writeClickWav(outgoing, 120.0, 80, true));
    EXPECT(writeClickWav(incoming, 112.0, 55, false));

    const auto outgoingExcerpt = ot::audio::tempo::decodeExcerpt(
        outgoing.wstring(), ".wav", ot::audio::AutoMixAnalyzer::kOutgoingTailSec,
        ot::audio::tempo::ExcerptRegion::Ending);
    const auto incomingExcerpt = ot::audio::tempo::decodeExcerpt(
        incoming.wstring(), ".wav", ot::audio::AutoMixAnalyzer::kIncomingHeadSec,
        ot::audio::tempo::ExcerptRegion::Beginning);
    EXPECT(outgoingExcerpt.ok && incomingExcerpt.ok);
    const auto outgoingGrid = ot::audio::AutoMixAnalyzer::analyzeTail(
        outgoingExcerpt.mono, outgoingExcerpt.sampleRate, outgoingExcerpt.durationSeconds);
    const auto incomingGrid = ot::audio::AutoMixAnalyzer::analyzeHead(
        incomingExcerpt.mono, incomingExcerpt.sampleRate);
    EXPECT(outgoingGrid.isValid() && incomingGrid.isValid());
    const auto plan = ot::audio::AutoMixPlanner::plan(&outgoingGrid, outgoingExcerpt.durationSeconds,
                                                       &incomingGrid, incomingExcerpt.durationSeconds);
    EXPECT(std::fabs(plan.initialTempoRatio - (120.0 / 112.0)) < 0.05);

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(outgoing, &error));
    engine.setVolume(1.0f);
    engine.play();
    EXPECT(engine.beginAutoMixCrossfade(incoming, 8, &error));
    EXPECT(engine.crossfading());

    std::vector<float> block(4800 * 2, 0.0f);
    double maxAbs = 0;
    for (int attempt = 0; attempt < 1800 && engine.crossfading(); ++attempt) {
        const bool transitionRegion = engine.positionMs() > static_cast<int64_t>(plan.triggerAtSec * 1000.0) + 500;
        const size_t got = engine.read(block.data(), 4800);
        if (got == 0) {
            ::Sleep(1);
            continue;
        }
        if (transitionRegion)
            for (size_t i = 0; i < got * 2; ++i)
                maxAbs = std::max(maxAbs, std::fabs(static_cast<double>(block[i])));
    }
    EXPECT(!engine.crossfading());
    EXPECT(maxAbs > 0.05);  // transition reached the incoming WSOLA/crossover path and produced PCM
    EXPECT(engine.durationMs() >= 54000 && engine.durationMs() <= 56000);
    EXPECT(engine.positionMs() > 5000 && engine.positionMs() < 30000);  // incoming entry and overlap position
    engine.close();

    fs::remove_all(dir, ec);
    EXPECT(!ec);
}

void testPreviewDucking() {
    const auto main = fixtures() / "tone440.ogg";
    const auto silent = fixtures() / "silence.ogg";

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(main, &error));
    engine.setVolume(1.0f);
    engine.play();

    const double baseline = rmsOf(pull(engine, 9600, 2));
    EXPECT(baseline > 0.3 && baseline < 0.4);

    // A silent preview isolates the ducking: the main slot runs at 35% while it is audible.
    EXPECT(engine.startPreview(silent, 0, 1.0f, &error));
    EXPECT(engine.previewActive());
    const double ducked = rmsOf(pull(engine, 14400, 2));
    EXPECT(ducked > baseline * 0.25 && ducked < baseline * 0.45);

    engine.stopPreview();
    EXPECT(!engine.previewActive());
    const double restored = rmsOf(pull(engine, 9600, 2));
    EXPECT(restored > baseline * 0.9 && restored < baseline * 1.1);
    engine.close();
}

void testEngineSpeechTrimming() {
    const auto file = fixtures() / "voice.ogg";   // 0.4 s speech, 1.2 s pause, 0.4 s speech

    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.setVolume(1.0f);
    ot::audio::SpeechDsp speech;
    speech.trimSilence = true;
    engine.setSpeech(speech);
    engine.play();

    // Reading real time would not walk past the trimmed pause, so keep reading until the source ends.
    std::vector<float> block(960 * 2, 0.0f);
    int idle = 0;
    for (int attempt = 0; attempt < 6000 && idle < 40; ++attempt) {
        const size_t got = engine.read(block.data(), 960);
        if (got == 0) {
            ++idle;
            ::Sleep(1);
        } else {
            idle = 0;
        }
    }
    const auto stats = engine.stats();
    // The middle 1.2 s pause keeps 150 ms at each end: about 0.9 s = 43,200 frames go.
    EXPECT(stats.speechFramesDropped > 20000);
    EXPECT(stats.speechFramesDropped < 52000);
    engine.close();
}

void testOggSniff() {
    const auto dir = fs::temp_directory_path() / ("omnitune-ogg-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(dir, ec);

    const auto ogg = dir / "fake.ogg";
    {
        std::ofstream out(ogg, std::ios::binary | std::ios::trunc);
        out.write("OggS\0\0\0\0junk", 12);
    }
    EXPECT(ot::audio::looksLikeOgg(ogg));
    // A file with the capture pattern but no readable stream reports an error instead of throwing.
    const auto decoded = ot::audio::decodeOggFile(ogg, 1024);
    EXPECT(!decoded.ok);
    EXPECT(!decoded.error.empty());

    const auto other = dir / "plain.bin";
    {
        std::ofstream out(other, std::ios::binary | std::ios::trunc);
        out.write("ID3\x03notogg", 10);
    }
    EXPECT(!ot::audio::looksLikeOgg(other));
    EXPECT(!ot::audio::looksLikeOgg(dir / "missing.ogg"));

    std::filesystem::remove_all(dir, ec);
}

void testEngineSeekThenEofRingEmpty() {
    const auto file = fixtures() / "tone440.ogg";
    ot::audio::AudioEngine engine;
    std::string error;
    EXPECT(engine.open(file, &error));
    engine.play();

    // Pull a few blocks, seek forward, then drain completely to EOF.
    std::vector<float> block(960 * 2, 0.0f);
    for (int i = 0; i < 10; ++i) engine.read(block.data(), 960);
    engine.seekMs(300);

    int idle = 0;
    size_t postSeekFrames = 0;
    for (int attempt = 0; attempt < 4000 && idle < 40; ++attempt) {
        const size_t got = engine.read(block.data(), 960);
        if (got == 0) {
            ++idle;
            ::Sleep(1);
        } else {
            idle = 0;
            postSeekFrames += got;
        }
    }
    const auto stats = engine.stats();
    EXPECT(postSeekFrames > 0);
    EXPECT(stats.seeks >= 1);
    EXPECT(stats.eof);
    EXPECT(stats.ringEmpty);
    EXPECT(!stats.failed);
    engine.close();
}

} // namespace

int main() {
    testRing();
    testMixGains();
    testOggDecode();
    testLiveOggOpusEngineInput();
    testLiveOggVorbisEngineInput();
    testLiveMp3EngineInput();
    testLiveAacEngineInput();
    testLiveHeAacEngineInput();
    testHlsRadioPlaybackEngineInput();
    testHlsFragmentedMp4RadioPlaybackEngineInput();
    testHlsMpegTsRadioPlaybackEngineInput();
    testDeviceEqHotSwap();
    testEngineMp4();
    testEngineCrossfade();
    testEngineAutoMixFallback();
    testEngineAutoMixBeatGrid();
    testPreviewDucking();
    testEngineSpeechTrimming();
    testOggSniff();
    testEngineSeekThenEofRingEmpty();
    return ottest::report("engine_test");
}
