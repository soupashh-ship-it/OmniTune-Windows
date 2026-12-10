// ProgressiveBuffer (file-mapping growth, publish/restart thresholds) and AudioCache naming/integrity.
#include "audio/AudioCache.h"
#include "audio/ProgressiveBuffer.h"
#include "TestHarness.h"

#include <windows.h>

#include <fstream>
#include <vector>

using namespace ot::audio;

int main() {
    // ---- ProgressiveBuffer: grows its mapping and keeps earlier bytes readable ----
    {
        ProgressiveBuffer buffer(ProgressiveBuffer::kMapThreshold);
        EXPECT(buffer.valid());
        EXPECT_EQ(buffer.size(), static_cast<int64_t>(0));

        const std::vector<std::byte> piece(ProgressiveBuffer::kPieceSize, std::byte{0x11});
        for (int i = 0; i < 48; ++i) EXPECT(buffer.append(piece));   // 3 MB, well past the 1 MB map threshold

        EXPECT_EQ(buffer.size(), static_cast<int64_t>(48) * ProgressiveBuffer::kPieceSize);
        EXPECT(buffer.capacity() >= buffer.size());

        std::vector<std::byte> read(1024);
        EXPECT_EQ(buffer.readAt(0, read), read.size());
        EXPECT(read[0] == std::byte{0x11});

        // Reads past the end are clamped, never fatal.
        EXPECT_EQ(buffer.readAt(buffer.size() - 16, read), static_cast<std::size_t>(16));
        EXPECT_EQ(buffer.readAt(buffer.size(), read), static_cast<std::size_t>(0));
        EXPECT_EQ(buffer.readAt(-1, read), static_cast<std::size_t>(0));

        // Seek-restart threshold: only a jump beyond 128 KB restarts the active range request.
        buffer.publish(0);
        EXPECT(!buffer.shouldRestartActiveRequest(ProgressiveBuffer::kRestartDistance));
        EXPECT(buffer.shouldRestartActiveRequest(ProgressiveBuffer::kRestartDistance + 1));
        buffer.publish(ProgressiveBuffer::kRestartDistance);
        EXPECT(!buffer.shouldRestartActiveRequest(ProgressiveBuffer::kRestartDistance * 2));
    }

    // ---- AudioCache naming, quality profile and sampled FNV-1a ----
    EXPECT_EQ(AudioCache::fileNameFor("dQw4w9WgXcQ", 251, "webm"), std::string("dQw4w9WgXcQ-251.webm"));
    EXPECT_EQ(AudioCache::fileNameFor("dQw4w9WgXcQ", 251, ".webm"), std::string("dQw4w9WgXcQ-251.webm"));
    EXPECT_EQ(AudioCache::fileNameFor("dQw4w9WgXcQ", 0, "m4a"), std::string("dQw4w9WgXcQ.m4a"));
    EXPECT_EQ(AudioCache::safeVideoId("a/b:c"), std::string("a_b_c"));
    EXPECT_EQ(AudioCache::qualityProfile("audio/webm; codecs=opus", true), std::string("wh"));
    EXPECT_EQ(AudioCache::qualityProfile("audio/mp4", false), std::string("ml"));
    EXPECT_EQ(AudioCache::makeKey("abc", 140), std::string("abc:140"));

    wchar_t tempPath[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, tempPath);
    const fs::path file = fs::path(tempPath) / ("omnitune-fnv-" + std::to_string(::GetCurrentProcessId()) + ".bin");
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::vector<char> payload(200 * 1024, 'x');
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    const uint64_t first = AudioCache::sampledFnv1a64(file);
    const uint64_t second = AudioCache::sampledFnv1a64(file);
    EXPECT(first != 0);
    EXPECT_EQ(first, second);

    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::vector<char> payload(200 * 1024, 'y');
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    EXPECT(AudioCache::sampledFnv1a64(file) != first);

    EXPECT(AudioCache::hasFreeSpace(fs::temp_directory_path(), 1024));
    EXPECT(!AudioCache::hasFreeSpace(fs::temp_directory_path(), 1LL << 60));
    EXPECT_EQ(AudioCache::kMinFreeDiskBytes, 1073741824LL);

    std::error_code ec;
    fs::remove(file, ec);
    return ottest::report("containers_test");
}
