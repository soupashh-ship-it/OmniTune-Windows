// MP4 / AAC through Media Foundation: decode a committed 48 kHz stereo AAC fixture to float PCM, then seek.
#include "audio/Mp4Audio.h"
#include "TestHarness.h"

#include <windows.h>
#include <objbase.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

#ifndef OT_FIXTURES_DIR
#define OT_FIXTURES_DIR "tests/fixtures"
#endif

namespace {

namespace fs = std::filesystem;

void testDecode() {
    const auto file = fs::path(OT_FIXTURES_DIR) / "tone440.m4a";
    EXPECT(fs::exists(file));

    std::vector<float> pcm;
    const auto decoded = ot::audio::decodeMp4File(file, 0, &pcm);
    EXPECT(decoded.ok);
    EXPECT_EQ(decoded.sampleRate, static_cast<uint32_t>(48000));
    EXPECT_EQ(decoded.channels, static_cast<uint32_t>(2));
    // 2 s plus the AAC encoder's priming/padding (Media Foundation reports 97,280 frames = 2.027 s).
    EXPECT(decoded.frames > 90000 && decoded.frames <= 98000);
    EXPECT_EQ(pcm.size(), decoded.frames * 2);
    EXPECT(decoded.peak > 0.4f && decoded.peak < 0.6f);
    EXPECT(decoded.rms > 0.3 && decoded.rms < 0.4);   // a 0.5 sine

    // Seeking replaces the reader's position: the second half is still a real tone.
    ot::audio::Mp4AudioSource source;
    std::string error;
    EXPECT(source.open(file, &error));
    EXPECT(source.durationMs() > 1500 && source.durationMs() <= 2100);
    EXPECT(source.seekMs(1000));
    std::vector<float> block(4800 * 2);
    const size_t got = source.read(block.data(), 4800);
    EXPECT(got == 4800);
    double sum = 0.0;
    for (size_t i = 0; i < got * 2; ++i) sum += static_cast<double>(block[i]) * block[i];
    const double rms = std::sqrt(sum / static_cast<double>(got * 2));
    EXPECT(rms > 0.25 && rms < 0.45);
}

void testMissingFile() {
    const auto missing = fs::temp_directory_path() / "omnitune-missing.m4a";
    std::error_code ec;
    fs::remove(missing, ec);
    const auto decoded = ot::audio::decodeMp4File(missing);
    EXPECT(!decoded.ok);
    EXPECT(!decoded.error.empty());
}

} // namespace

int main() {
    ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    testDecode();
    testMissingFile();
    ::CoUninitialize();
    return ottest::report("mp4_test");
}
