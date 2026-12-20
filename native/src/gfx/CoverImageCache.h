#pragma once
// Asynchronous artwork loader, WIC pixel decoder, bounded disk/memory cache, and dominant-color accent
// extractor matching v0.2.1 / tokens/accent-examples.json. Supports HTTPS URLs (SSRF-guarded + disk-cached
// under AppPaths::imageCache), local images, file:/// URIs, and embedded ID3 APIC / MP4 covr audio tags.

#include "core/Http.h"
#include "gfx/Theme.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::gfx {

struct DecodedCover {
    std::wstring cacheKey;
    std::vector<uint8_t> pbgra;
    int width = 0;
    int height = 0;
    int stride = 0;
    std::optional<Color> accent;
};

// Extracts a saturated, high-contrast UI accent color from 32bpp BGRA/PBGRA pixels.
// Returns std::nullopt for monochrome/grayscale art or empty buffers so the theme accent remains active.
std::optional<Color> extractAccent(const uint8_t* pbgra, int width, int height, int stride);

// Attempts to locate raw embedded image bytes inside an MP3 (ID3v2 APIC/PIC) or MP4/M4A (covr) audio file,
// or returns image bytes directly if `file` is a supported raster image or a folder with cover/folder art.
std::vector<uint8_t> readLocalArtworkBytes(const std::filesystem::path& file);

class CoverImageCache {
public:
    using FetchFn = std::function<ot::core::HttpResponse(std::string_view url)>;

    static constexpr size_t kDefaultBudgetBytes = 64u * 1024 * 1024;
    static constexpr uint64_t kDefaultIdleMs = 20'000;
    static constexpr size_t kMaxDiskBytes = 400u * 1024 * 1024;
    static constexpr uint64_t kRetryBaseMs = 30'000;
    static constexpr uint64_t kRetryCapMs = 300'000;
    static constexpr uint64_t kPermanentRetryBaseMs = 600'000;
    static constexpr uint64_t kPermanentRetryCapMs = 3'600'000;

    static CoverImageCache& get();

    // Frame / route scope lifecycle for LRU last-2-frame shield and 20s idle expiry.
    void beginFrame();
    void beginScope();
    void expire(uint64_t idleMs = kDefaultIdleMs);
    void trim(size_t targetBytes, bool keepVisible = true);
    void setBudgetBytes(size_t budgetBytes);
    size_t budgetBytes() const;
    size_t memoryBytes() const;
    size_t entryCount() const;

    // Non-blocking lookup for paint(): returns cached pixels when ready, schedules async fetch+decode once
    // on miss, and returns nullptr until complete (negative-cached with exponential retry backoff).
    std::shared_ptr<const DecodedCover> request(std::wstring_view source, int targetPx = 256);

    // Synchronous decode/fetch for tests or explicit prewarming.
    std::shared_ptr<const DecodedCover> decodeNow(std::wstring_view source, int targetPx = 256);

    // Non-blocking lookup of extracted pixel accent when the image is already cached; returns nullopt otherwise.
    std::optional<Color> accentOf(std::wstring_view source) const;

    // Async notification called on the UI or worker callback when a pending cover finishes loading.
    void setOnLoaded(std::function<void()> callback);

    // Test / lifecycle hooks.
    void setHttpFetcherForTests(FetchFn fn);
    void setDiskCacheDirForTests(const std::filesystem::path& dir);
    void setNowMsForTests(std::function<double()> nowFn);
    void invalidate(std::wstring_view source);
    void clear();
    void shutdown();

    static int normalizeBucket(int px);
    static std::string upgradeThumbUrlForTarget(std::string_view url, int targetPx);

private:
    CoverImageCache();
    ~CoverImageCache();
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::gfx
