#pragma once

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

bool parseReleaseDocument(const std::string& document, ReleaseInfo& release, std::string& error);
const ReleaseAsset* pickInstallerAsset(const ReleaseInfo& release);
std::string checksumFromNotes(const std::string& notes, const std::string& assetName);
CheckResult checkForUpdates(const std::string& currentVersion, const std::string& apiUrl,
                           std::string& error, const UpdateTransport* transport = nullptr);

// Downloads only GitHub release assets to a unique temp folder, verifies a SHA-256 published by the release,
// and returns the verified installer path. Cancellation is polled while streaming.
bool downloadInstaller(const ReleaseInfo& release, const ReleaseAsset& asset,
                       const std::atomic_bool& cancelled, const ProgressFn& progress,
                       std::filesystem::path& installerPath, std::string& error,
                       const UpdateTransport* transport = nullptr);

// Checks the PE32+ AMD64 GUI header and the embedded CompanyName, ProductName, and ProductVersion strings.
bool verifyProductExecutable(const std::filesystem::path& executable, const std::string& expectedVersion,
                             std::string& error);

bool launchSetup(const std::filesystem::path& setupExe, const std::filesystem::path& installDirectory,
                 std::string& error);

} // namespace ot::updater
