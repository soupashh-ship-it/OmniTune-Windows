#include "audio/AudioCache.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>

namespace ot::audio {

namespace {
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

void mix(uint64_t& hash, const unsigned char* data, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        hash ^= data[i];
        hash *= kFnvPrime;
    }
}
} // namespace

std::string AudioCache::qualityProfile(std::string_view codec, bool highQuality) {
    std::string lowered(codec);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool webm = lowered.find("opus") != std::string::npos || lowered.find("vorbis") != std::string::npos ||
                      lowered.find("webm") != std::string::npos;
    return std::string(webm ? "w" : "m") + (highQuality ? "h" : "l");
}

std::string AudioCache::safeVideoId(std::string_view videoId) {
    std::string out;
    out.reserve(videoId.size());
    for (const char c : videoId) {
        const unsigned char u = static_cast<unsigned char>(c);
        const bool keep = std::isalnum(u) || c == '-' || c == '_';
        out.push_back(keep ? c : '_');
    }
    return out.empty() ? "unknown" : out;
}

std::string AudioCache::fileNameFor(std::string_view videoId, int itag, std::string_view extension) {
    const std::string safe = safeVideoId(videoId);
    std::string ext(extension);
    if (!ext.empty() && ext.front() != '.') ext.insert(ext.begin(), '.');
    return itag > 0 ? safe + "-" + std::to_string(itag) + ext : safe + ext;
}

std::string AudioCache::makeKey(std::string_view videoId, int itag) {
    return std::string(videoId) + ":" + std::to_string(itag);
}

uint64_t AudioCache::sampledFnv1a64(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return 0;

    in.seekg(0, std::ios::end);
    const int64_t length = static_cast<int64_t>(in.tellg());
    if (length < 0) return 0;
    in.seekg(0, std::ios::beg);

    uint64_t hash = kFnvOffsetBasis;

    std::array<unsigned char, 8> lengthBytes{};
    for (int i = 0; i < 8; ++i) lengthBytes[static_cast<size_t>(i)] = static_cast<unsigned char>((length >> (8 * i)) & 0xFF);
    mix(hash, lengthBytes.data(), lengthBytes.size());

    std::array<unsigned char, 4096> buffer{};
    const std::array<int64_t, 3> offsets = length <= 12288 ? std::array<int64_t, 3>{0, -1, -1}
                                                           : std::array<int64_t, 3>{0, (length - 4096) / 2, length - 4096};
    for (const int64_t offset : offsets) {
        if (offset < 0) continue;
        in.clear();
        in.seekg(offset, std::ios::beg);
        if (!in) continue;
        const int64_t remaining = length - offset;
        in.read(reinterpret_cast<char*>(buffer.data()), std::min<int64_t>(4096, remaining));
        const std::streamsize read = in.gcount();
        if (read > 0) mix(hash, buffer.data(), static_cast<std::size_t>(read));
    }
    return hash;
}

bool AudioCache::hasFreeSpace(const fs::path& directory, int64_t requiredBytes) {
    std::error_code ec;
    const fs::space_info info = fs::space(directory, ec);
    if (ec) return false;
    return static_cast<int64_t>(info.available) >= requiredBytes;
}

} // namespace ot::audio
