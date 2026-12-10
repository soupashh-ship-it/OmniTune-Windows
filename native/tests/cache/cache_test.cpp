// AudioCacheStore: v0.2.1 naming, index persistence, hash-verified reuse and rejection of damaged files.
#include "audio/StreamResolver.h"
#include "TestHarness.h"

#include <windows.h>

#include <fstream>
#include <vector>

using ot::audio::AudioCache;
using ot::audio::AudioCacheStore;
namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    wchar_t buf[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buf);
    const fs::path dir = fs::path(buf) / ("omnitune-cache-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

fs::path writePayload(const fs::path& file, std::size_t bytes, char fill) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const std::vector<char> payload(bytes, fill);
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    return file;
}

} // namespace

int main() {
    const fs::path dir = tempDir();

    // Names follow v0.2.1: "{videoId}-{itag}.{ext}".
    const fs::path file = dir / AudioCache::fileNameFor("vid123", 251, ".webm");
    EXPECT_EQ(file.filename().string(), std::string("vid123-251.webm"));
    writePayload(file, 8192, 'A');

    {
        AudioCacheStore store(dir);
        EXPECT_EQ(store.records().size(), static_cast<std::size_t>(0));
        EXPECT(!store.tryGet("vid123", 251).has_value());   // file on disk but not indexed yet

        std::string error;
        EXPECT(store.put("vid123", 251, file, &error));
        EXPECT_EQ(store.records().size(), static_cast<std::size_t>(1));

        const auto hit = store.tryGet("vid123", 251);
        EXPECT(hit.has_value());
        EXPECT_EQ(hit->filename().string(), file.filename().string());

        // A different itag must not resolve to this entry.
        EXPECT(!store.tryGet("vid123", 140).has_value());
    }

    // The index survives a new instance (persisted, not in-memory only).
    {
        AudioCacheStore reopened(dir);
        EXPECT_EQ(reopened.records().size(), static_cast<std::size_t>(1));
        EXPECT(reopened.tryGet("vid123", 251).has_value());
        EXPECT(fs::exists(AudioCacheStore::indexPathFor(dir)));
    }

    // Integrity: a truncated file and a byte-flipped file are both rejected instead of being played.
    {
        AudioCacheStore store(dir);
        writePayload(file, 4096, 'A');   // shorter than the recorded length
        EXPECT(!store.tryGet("vid123", 251).has_value());

        writePayload(file, 8192, 'B');   // right length, different content
        EXPECT(!store.tryGet("vid123", 251).has_value());
    }

    // An empty download is never registered (guards against caching a failed transfer).
    {
        AudioCacheStore store(dir);
        const fs::path empty = dir / "empty.webm";
        writePayload(empty, 0, 'x');
        std::string error;
        EXPECT(!store.put("other", 140, empty, &error));
        EXPECT(!error.empty());
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    return ottest::report("cache_test");
}
