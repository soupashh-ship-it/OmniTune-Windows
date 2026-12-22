#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/Http.h"

namespace ot::updater {

struct ReleaseAsset {
    std::string name;
    std::string url;
    int64_t size = 0;
    std::string sha256;
    std::string signature;   // optional detached ECDSA P-256 signature (hex or base64, raw r||s)
};

struct ReleaseInfo {
    std::string tag;
    std::string version;
    std::string name;
    std::string notes;
    std::string pageUrl;
    std::vector<ReleaseAsset> assets;
};

enum class CheckStatus { UpToDate, Available, NoReleases };

struct CheckResult {
    CheckStatus status = CheckStatus::NoReleases;
    ReleaseInfo release;
};

using ProgressFn = std::function<void(int64_t done, int64_t total)>;

struct UpdateTransport {
    std::function<core::HttpResponse(std::string_view,
        const std::vector<std::pair<std::string, std::string>>&)> get;
    std::function<bool(std::string_view, const std::vector<std::pair<std::string, std::string>>&,
        const std::function<bool(const core::HttpStreamInfo&)>&,
        const std::function<bool(std::span<const uint8_t>)>&, const std::function<bool()>&,
        std::string*)> stream;
};

constexpr const char* kLatestReleaseUrl =
    "https://api.github.com/repos/soupashh-ship-it/OmniTune-Windows/releases/latest";

// Compile-time pinned ECDSA P-256 public key (128 hex chars for raw X||Y, or 130 hex chars for 04||X||Y).
// Leave empty until a production signing keypair is provisioned. Whenever non-empty, OR when
// OT_UPDATER_REQUIRE_SIGNATURE is defined to 1, detached P-256 signatures (or valid Authenticode)
// are strictly enforced and missing/invalid signatures fail closed.
constexpr const char* kPinnedReleasePublicKeyHex = "";

#ifndef OT_UPDATER_REQUIRE_SIGNATURE
#define OT_UPDATER_REQUIRE_SIGNATURE 0
#endif

bool parseReleaseDocument(const std::string& document, ReleaseInfo& release, std::string& error);
const ReleaseAsset* pickInstallerAsset(const ReleaseInfo& release);
std::string checksumFromNotes(const std::string& notes, const std::string& assetName);
std::string signatureFromNotes(const std::string& notes, const std::string& assetName);
CheckResult checkForUpdates(const std::string& currentVersion, const std::string& apiUrl,
                            std::string& error, const UpdateTransport* transport = nullptr);

// SHA-256 helpers used for release digest and ECDSA signature verification.
bool sha256Bytes(std::span<const uint8_t> data, std::array<uint8_t, 32>& digestOut);
bool sha256File(const std::filesystem::path& path, std::array<uint8_t, 32>& digestOut, std::string& error);

// Cryptographic verification helpers:
//  - verifyEcdsaP256Digest: verifies raw 64-byte r||s signature over a 32-byte SHA-256 digest via CNG.
//  - verifyEcdsaP256Signature: hashes `data` with SHA-256 and verifies raw 64-byte r||s signature via CNG.
//  - verifyEcdsaP256SignatureHex: decodes hex/base64 signature and hex X||Y (or 04||X||Y) public key.
//  - verifyAuthenticodeSignature: checks Windows Authenticode via WinVerifyTrust (chain + revocation).
bool verifyEcdsaP256Digest(std::span<const uint8_t> digest32,
                           std::span<const uint8_t> signatureRS,
                           std::span<const uint8_t> publicKeyXY,
                           std::string& error);
bool verifyEcdsaP256Signature(std::span<const uint8_t> data,
                              std::span<const uint8_t> signatureRS,
                              std::span<const uint8_t> publicKeyXY,
                              std::string& error);
bool verifyEcdsaP256SignatureHex(std::span<const uint8_t> digest32,
                                 std::string_view signatureHexOrB64,
                                 std::string_view publicKeyHex,
                                 std::string& error);
bool verifyAuthenticodeSignature(const std::filesystem::path& executable,
                                 bool& hasSignature,
                                 std::string& error);

// Downloads only GitHub release assets to a unique temp folder, verifies SHA-256 and cryptographic
// signature (when pinned/required or Authenticode-signed), and returns the verified installer path.
bool downloadInstaller(const ReleaseInfo& release, const ReleaseAsset& asset,
                       const std::atomic_bool& cancelled, const ProgressFn& progress,
                       std::filesystem::path& installerPath, std::string& error,
                       const UpdateTransport* transport = nullptr);

// Checks the PE32+ AMD64 header, embedded version identity, Windows Authenticode (fail-closed whenever
// a signature is present), and pinned ECDSA P-256 signature (fail-closed when pinned key is configured
// or OT_UPDATER_REQUIRE_SIGNATURE == 1).
bool verifyProductExecutable(const std::filesystem::path& executable, const std::string& expectedVersion,
                             std::string& error);
bool verifyProductExecutable(const std::filesystem::path& executable, const std::string& expectedVersion,
                             std::string_view signatureHexOrB64, std::string_view pinnedPublicKeyHex,
                             std::string& error, bool skipPinnedSignatureCheck = false);

bool launchSetup(const std::filesystem::path& setupExe, const std::filesystem::path& installDirectory,
                 std::string& error);

} // namespace ot::updater
