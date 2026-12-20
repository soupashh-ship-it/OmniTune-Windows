#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

// D9-08: Normalize proxy host & port input.
// Strips leading scheme (http://, https://, socks5://, socks5h://), trailing slash/path,
// and splits host:port (including bracketed IPv6 [::1]:8080) pasted into the host box.
struct NormalizedProxy {
    std::string host;
    int port = 0;
    std::string inferredScheme; // optional: "http" or "socks5" if stripped from host
};

NormalizedProxy normalizeProxyHostPort(std::string_view hostInput, std::string_view portInput);

// Securely wipes a string buffer using SecureZeroMemory before clearing.
void secureZeroString(std::string& s);
void secureZeroWString(std::wstring& s);

// D9-22: Storage & Cache disk usage summary and safe directory clearing.
struct StorageSummary {
    uint64_t imageCacheBytes = 0;
    uint64_t catalogCacheBytes = 0;
    uint64_t audioCacheBytes = 0;
    uint64_t crashReportsBytes = 0;
    uint64_t totalDataBytes = 0;
    int crashReportCount = 0;
};

uint64_t directorySizeBytes(const fs::path& dir, int* fileCountOut = nullptr);
StorageSummary computeStorageSummary(const fs::path& dataRoot,
                                     const fs::path& imageCacheDir,
                                     const fs::path& catalogCacheDir,
                                     const fs::path& audioCacheDir,
                                     const fs::path& crashReportsDir);
uint64_t clearDirectoryContents(const fs::path& dir);

// D9-01: Settings deep-link route resolution (e.g. "settings:storage", "settings:appearance", "proxy").
// Returns the card index (0..15) if recognized.
std::optional<std::size_t> resolveSettingsCardIndex(std::string_view slugOrRoute);

// D9-17: Enumerate bundled + installed Windows UI fonts (deduplicated, sorted, optional substring filter).
std::vector<std::wstring> enumerateUiFonts(std::wstring_view query = {});

// D9-23: Validate Phone Remote TCP port (1024..65535).
std::optional<int> parseValidRemotePort(std::string_view text);

// D9-25: Format relative time since last update check (e.g. "Just now", "5m ago", "2h ago", "3d ago", "Never").
std::wstring formatRelativeCheckTime(int64_t lastCheckEpochSec, int64_t nowEpochSec);

} // namespace ot::core
