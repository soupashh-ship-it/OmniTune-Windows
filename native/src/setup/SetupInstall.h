// Safe, testable file deployment primitives for the native installer.
#pragma once

#include <filesystem>
#include <string>
#include "setup/SetupPayload.h"

namespace ot::setup {

namespace fs = std::filesystem;

struct InstallFilesResult {
    std::size_t copiedFiles = 0;
    std::size_t replacedFiles = 0;
    std::size_t removedStaleFiles = 0;
    std::string cleanupWarning;
};

// Mirrors SetupEngine.IsOwnFile from v0.2.1. Paths are relative to the installation root.
bool isOwnedInstallFile(const fs::path& relativePath);

// Copies the setup-owned files from a verified extraction directory. Existing owned files are backed up until
// every replacement is ready; unrelated files in the installation directory are preserved.
bool installStagedFiles(const fs::path& stagingDirectory, const fs::path& installDirectory,
                        InstallFilesResult& result, std::string& error,
                        const SetupIoProgressFn& progress = {});

// Removes only setup-owned regular files, skips reparse points, prunes empty child directories, and optionally
// removes the install root when it becomes empty.
bool removeOwnedInstallFiles(const fs::path& installDirectory, bool removeRootWhenEmpty,
                             std::size_t& removedFiles, std::string& error,
                             const fs::path& excludedRelativeFile = {});

} // namespace ot::setup
