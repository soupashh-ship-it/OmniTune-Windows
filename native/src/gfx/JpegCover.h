#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace ot::gfx {

// Converts a JPEG into the centered, square v0.2.1 playlist-cover representation.
bool normalizePlaylistCoverJpeg(const std::filesystem::path& source, std::vector<uint8_t>& encoded,
                                uint32_t& width, uint32_t& height);

} // namespace ot::gfx
