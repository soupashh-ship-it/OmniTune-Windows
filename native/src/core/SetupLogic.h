// Installer logic that is worth testing without a UI: v0.2.1 SetupArgs parsing/validation, version comparison and
// the trailing-separator path containment check that stops Zip-Slip sibling escapes.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct SetupArgs {
    bool silent = false;
    bool desktop = false;
    bool noStartMenu = false;
    bool autostart = false;
    bool launch = false;
    bool uninstall = false;
    bool removeData = false;
    bool updated = false;
    bool help = false;
    std::string dir;
    std::string lang;
    std::string screenshotDir;
};

struct SetupParseResult {
    bool ok = false;
    SetupArgs args;
    std::string error;
};

SetupParseResult parseSetupArgs(const std::vector<std::string>& rawArgs);

// "0.2.0" vs "0.1.5" -> >0. Pre-release suffixes after '-' are ignored for ordering like v0.2.1.
int compareVersions(std::string_view a, std::string_view b);
std::string normalizeVersion(std::string_view version);   // "v0.2.0+abc" -> "0.2.0"

// True only when candidate is strictly inside root (both normalised, trailing separator enforced).
bool isPathInside(const fs::path& root, const fs::path& candidate);

} // namespace ot::core
