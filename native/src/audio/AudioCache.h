// AudioCache parity: file naming ({safe video id}-{itag}{ext}), quality-profile isolation (wh/wl/mh/ml),
// sampled 64-bit FNV-1a verification and the 1 GiB free-space guard.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ot::audio {

namespace fs = std::filesystem;

class AudioCache {
public:
    static constexpr int64_t kMinFreeDiskBytes = 1024LL * 1024 * 1024;   // 1 GiB

    // "w"/"m" (webm/aac family) + "h"/"l" quality => wh | wl | mh | ml.
    static std::string qualityProfile(std::string_view codec, bool highQuality);

    static std::string safeVideoId(std::string_view videoId);
    static std::string fileNameFor(std::string_view videoId, int itag, std::string_view extension);
    static std::string makeKey(std::string_view videoId, int itag);

    // Length + head/mid/tail 4 KB blocks, little-endian FNV-1a 64 (v0.2.1 ComputeSampledFnv1a64).
    static uint64_t sampledFnv1a64(const fs::path& file);

    static bool hasFreeSpace(const fs::path& directory, int64_t requiredBytes);
};

} // namespace ot::audio
