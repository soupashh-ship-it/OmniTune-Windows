// Bounded, in-memory ZIP reader backed by vendored miniz.
// Never extracts archive paths to disk, rejects Zip Slip traversal/control paths,
// and caps entry count and expanded byte totals to guard against Zip Bombs.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct SafeZipLimits {
    uint32_t maxEntries = 50'000;
    uint64_t maxEntryBytes = 128ull * 1024 * 1024;
    uint64_t maxExpandedBytes = 512ull * 1024 * 1024;
};

struct SafeZipStats {
    uint32_t visited = 0;
    uint32_t rejectedPaths = 0;
    uint32_t rejectedOversized = 0;
    uint32_t rejectedOther = 0;
    uint64_t expandedBytes = 0;
    bool openFailed = false;
    std::string error;
};

// Rejects empty paths, absolute/rooted paths, drive letters, `..` traversal,
// backslashes used for traversal, NUL bytes, and ASCII control characters.
bool isSafeZipEntryPath(std::string_view entryName);

// Visits every safe, non-directory, unencrypted member whose entryName passes `accept`.
// Data is extracted to memory only and passed by value to `visit(entryName, bytes)`.
SafeZipStats visitSafeZipEntries(
    const fs::path& zipFile,
    const std::function<bool(std::string_view entryName)>& accept,
    const std::function<void(std::string_view entryName, std::string bytes)>& visit,
    const SafeZipLimits& limits = {});

// Same as above, but reads from an in-memory ZIP buffer (useful for unit tests and piped data).
SafeZipStats visitSafeZipBuffer(
    const void* data,
    size_t size,
    const std::function<bool(std::string_view entryName)>& accept,
    const std::function<void(std::string_view entryName, std::string bytes)>& visit,
    const SafeZipLimits& limits = {});

} // namespace ot::core
