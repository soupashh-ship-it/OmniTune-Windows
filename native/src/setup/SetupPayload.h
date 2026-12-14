// Reader for the self-extracting OTSETUP1 package trailer emitted by tools/package.ps1.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ot::setup {

using SetupIoProgressFn = std::function<bool(uint64_t done, uint64_t total, std::string_view stage)>;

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
                          const std::filesystem::path& destination, std::string& error,
                          const SetupIoProgressFn& progress = {});

// Requires an empty staging directory, verifies the embedded ZIP first, and rejects unsafe archive paths.
bool verifyAndUnpackPayload(const std::filesystem::path& setupExe, const PayloadInfo& info,
                            const std::filesystem::path& stagingDirectory, std::string& error,
                            const SetupIoProgressFn& progress = {});

// Extracts an already hash-verified ZIP into a new, empty staging directory using the same path and expansion
// limits as OTSETUP1 payloads. expectedUnpackedSize may be zero when the ZIP publisher did not declare it.
bool extractVerifiedZip(const std::filesystem::path& zipFile, uint64_t expectedUnpackedSize,
                        const std::filesystem::path& stagingDirectory, std::string& error);

} // namespace ot::setup
