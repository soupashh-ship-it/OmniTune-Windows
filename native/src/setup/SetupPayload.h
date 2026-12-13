// Reader for the self-extracting OTSETUP1 package trailer emitted by tools/package.ps1.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace ot::setup {

struct PayloadInfo {
    std::string version;
    uint64_t unpackedSize = 0;
    std::array<uint8_t, 32> sha256{};
    uint64_t payloadOffset = 0;
    uint64_t payloadLength = 0;
};

bool readPayloadInfo(const std::filesystem::path& setupExe, PayloadInfo& info, std::string& error);

// Copies only the ZIP payload, verifies its SHA-256, then atomically replaces destination.
bool copyAndVerifyPayload(const std::filesystem::path& setupExe, const PayloadInfo& info,
                          const std::filesystem::path& destination, std::string& error);

// Requires an empty staging directory, verifies the embedded ZIP first, and rejects unsafe archive paths.
bool verifyAndUnpackPayload(const std::filesystem::path& setupExe, const PayloadInfo& info,
                            const std::filesystem::path& stagingDirectory, std::string& error);

} // namespace ot::setup
