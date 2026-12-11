// Media Foundation MP3 output, physical SponsorBlock cuts, ID3 tags, shifted lyrics and cache reuse.
#include "audio/AudioCache.h"
#include "audio/DownloadTranscoder.h"
#include "audio/Mp4Audio.h"
#include "audio/ReplayGain.h"
#include "audio/StreamResolver.h"
#include "TestHarness.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void writeLe16(std::ofstream& out, uint16_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

void writeLe32(std::ofstream& out, uint32_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff),
                          static_cast<char>((value >> 16) & 0xff), static_cast<char>((value >> 24) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

bool writeWave(const fs::path& path, uint32_t seconds) {
    constexpr uint32_t rate = 48'000;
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
    for (uint32_t frame = 0; frame < frames; ++frame) {
        const double t = static_cast<double>(frame) / rate;
        const double sample = 0.38 * std::sin(2.0 * std::numbers::pi * 440.0 * t) +
                              0.12 * std::sin(2.0 * std::numbers::pi * 997.0 * t);
        const int16_t pcm = static_cast<int16_t>(std::lround(sample * 32767.0));
        writeLe16(out, static_cast<uint16_t>(pcm));
        writeLe16(out, static_cast<uint16_t>(pcm));
    }
    return out.good();
}

uint32_t readSyncSafe(const uint8_t* p) {
    return (uint32_t(p[0] & 0x7f) << 21) | (uint32_t(p[1] & 0x7f) << 14) |
           (uint32_t(p[2] & 0x7f) << 7) | (p[3] & 0x7f);
}

std::map<std::string, std::vector<std::vector<uint8_t>>> readId3Frames(const fs::path& file) {
    std::map<std::string, std::vector<std::vector<uint8_t>>> result;
    std::ifstream in(file, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT(bytes.size() > 10);
    if (bytes.size() < 10 || std::string(bytes.begin(), bytes.begin() + 3) != "ID3") return result;
    const size_t end = 10 + readSyncSafe(bytes.data() + 6);
    EXPECT(end < bytes.size());  // MPEG audio follows the ID3 tag
    for (size_t pos = 10; pos + 10 <= end;) {
        if (bytes[pos] == 0) break;
        const std::string id(bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                             bytes.begin() + static_cast<std::ptrdiff_t>(pos + 4));
        const size_t size = readSyncSafe(bytes.data() + pos + 4);
        if (pos + 10 + size > end) break;
        result[id].emplace_back(bytes.begin() + static_cast<std::ptrdiff_t>(pos + 10),
                                bytes.begin() + static_cast<std::ptrdiff_t>(pos + 10 + size));
        pos += 10 + size;
    }
    return result;
}

std::string asString(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

bool containsFrameText(const std::map<std::string, std::vector<std::vector<uint8_t>>>& frames,
                       const std::string& id, const std::string& text) {
    const auto found = frames.find(id);
    if (found == frames.end()) return false;
    return std::any_of(found->second.begin(), found->second.end(), [&](const auto& frame) {
        return asString(frame).find(text) != std::string::npos;
    });
}

void testCutNormalizationAndTimestampShift() {
    const auto cuts = ot::audio::downloads::normalizeCuts({{1'000, 3'000}, {2'500, 4'000}, {19'000, 25'000}}, 20'000);
    EXPECT_EQ(cuts.size(), static_cast<size_t>(2));
    EXPECT_EQ(cuts[0].startMs, static_cast<int64_t>(1'000));
    EXPECT_EQ(cuts[0].endMs, static_cast<int64_t>(4'000));
    EXPECT_EQ(cuts[1].endMs, static_cast<int64_t>(20'000));
    EXPECT(!ot::audio::downloads::shiftTimestampMs(2'000, cuts));
    const auto after = ot::audio::downloads::shiftTimestampMs(10'000, cuts);
    EXPECT(after.has_value());
    EXPECT_EQ(*after, static_cast<int64_t>(7'000));
    EXPECT(ot::audio::downloads::normalizeCuts({{1'000, 2'000}}, 10'000).empty());
}

void testMp3TranscodeTagsAndCacheReuse() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-transcoder-" + std::to_string(::GetCurrentProcessId()));
    const auto cacheDir = root / "audio-cache";
    const auto source = cacheDir / "transcoder-251.wav";
    const auto destination = root / "download.mp3";
    std::error_code ec;
    fs::create_directories(cacheDir, ec);
    EXPECT(!ec);
    EXPECT(writeWave(source, 20));

    ot::audio::AudioCacheStore cache(cacheDir);
    std::string cacheError;
    EXPECT(cache.put("transcoder-test", 251, source, &cacheError));
    const auto cached = cache.tryGet("transcoder-test", 251);
    EXPECT(cached.has_value());
    const uint64_t cacheHashBefore = ot::audio::AudioCache::sampledFnv1a64(source);

    ot::audio::downloads::TranscodeOptions options;
    options.bitrateKbps = 192;
    options.trackDurationMs = 20'000;
    options.cuts = {{5'000, 7'000}};
    options.metadata.title = "Transcoder integration";
    options.metadata.artists = {"OmniTune Test"};
    options.metadata.album = "Native C++";
    options.metadata.albumArtist = "OmniTune";
    options.metadata.trackNumber = 3;
    options.metadata.discNumber = 1;
    options.metadata.year = 2026;
    options.metadata.bpm = 120;
    options.metadata.initialKey = "8A";
    options.metadata.genres = {"Test", "Electronic"};
    options.metadata.encoder = "OmniTune CTest";
    options.metadata.replayGainTrackGainDb = -3.25f;
    options.metadata.replayGainTrackPeak = 0.72f;
    options.metadata.coverMimeType = "image/jpeg";
    options.metadata.coverArt = {0xff, 0xe1, 0x00, 0xff, 0xfe, 0x12, 0x34};
    options.metadata.plainLyrics = "Original lyric text";
    options.metadata.syncedLyrics = {{4'000, -1, "Before cut", {}},
                                     {6'000, -1, "Removed middle", {}},
                                     {10'000, -1, "After cut", {}}};
    std::vector<double> progress;
    options.onProgress = [&](double value) { progress.push_back(value); };

    const auto result = ot::audio::downloads::transcodeToMp3(*cached, destination, options);
    EXPECT(result.ok);
    if (!result.ok) std::fprintf(stderr, "transcoder error: %s\n", result.error.c_str());
    EXPECT_EQ(result.cutCount, static_cast<size_t>(1));
    EXPECT_EQ(result.cutMs, static_cast<int64_t>(2'000));
    EXPECT(result.outputDurationMs >= 17'900 && result.outputDurationMs <= 18'100);
    EXPECT(result.peakLinear > 0.3 && result.peakLinear < 0.6);
    EXPECT_EQ(result.appliedCuts.size(), static_cast<size_t>(1));
    EXPECT(!progress.empty() && progress.back() == 1.0);
    EXPECT(fs::exists(destination));
    EXPECT(!fs::exists(destination.wstring() + L".part.mp3"));

    const auto frames = readId3Frames(destination);
    EXPECT(frames.contains("TIT2"));
    EXPECT(containsFrameText(frames, "TIT2", "Transcoder integration"));
    EXPECT(containsFrameText(frames, "TKEY", "8A"));
    EXPECT(containsFrameText(frames, "TSSE", "OmniTune CTest"));
    EXPECT(frames.contains("TXXX") && frames.at("TXXX").size() >= 2);
    EXPECT(frames.contains("APIC") && frames.at("APIC").size() == 1);
    EXPECT(containsFrameText(frames, "USLT", "Before cut"));
    EXPECT(containsFrameText(frames, "USLT", "After cut"));
    EXPECT(!containsFrameText(frames, "USLT", "Removed middle"));
    EXPECT(frames.contains("SYLT") && frames.at("SYLT").size() == 1);

    const auto gain = ot::audio::replaygain::readTrackGainDb(destination);
    EXPECT(gain.has_value());
    if (gain) EXPECT(std::fabs(*gain + 3.25f) < 0.01f);

    const auto lrc = fs::path(destination).replace_extension(".lrc");
    EXPECT(fs::exists(lrc));
    std::ifstream lrcIn(lrc, std::ios::binary);
    const std::string lrcText((std::istreambuf_iterator<char>(lrcIn)), std::istreambuf_iterator<char>());
    lrcIn.close();
    EXPECT(lrcText.find("[0:04.00]Before cut") != std::string::npos);
    EXPECT(lrcText.find("[0:08.00]After cut") != std::string::npos);
    EXPECT(lrcText.find("Removed middle") == std::string::npos);

    auto decoded = std::make_unique<ot::audio::Mp4AudioSource>();
    std::string decodeError;
    EXPECT(decoded->open(destination, &decodeError));
    std::vector<float> pcm(4'800 * decoded->channels());
    size_t decodedFrames = 0;
    for (;;) {
        const size_t got = decoded->read(pcm.data(), 4'800);
        if (got == 0) break;
        decodedFrames += got;
    }
    EXPECT(decodedFrames > 17 * 48'000 && decodedFrames < 19 * 48'000);

    const auto cachedAgain = cache.tryGet("transcoder-test", 251);
    EXPECT(cachedAgain.has_value());
    EXPECT(cachedAgain && *cachedAgain == *cached);
    EXPECT_EQ(ot::audio::AudioCache::sampledFnv1a64(source), cacheHashBefore);

    decoded.reset(); // release MF before removing the temporary test files
    fs::remove_all(root, ec);
    EXPECT(!ec);
}

} // namespace

int main() {
    testCutNormalizationAndTimestampShift();
    testMp3TranscodeTagsAndCacheReuse();
    return ottest::report("transcoder_test");
}
