#include "setup/SetupInstall.h"

#include "core/SetupLogic.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <fstream>
#include <limits>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ot::setup {
namespace {

struct FileEntry {
    fs::path relative;
    fs::path full;
};

std::wstring lowerPathKey(const fs::path& p) {
    std::wstring s = p.wstring();
    for (wchar_t& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

fs::path absoluteNormalized(const fs::path& path, std::string& error) {
    std::error_code ec;
    fs::path result = fs::absolute(path, ec).lexically_normal();
    if (ec) {
        error = "Cannot resolve setup file path.";
        return {};
    }
    return result;
}

bool hasReparsePoint(const fs::path& path) {
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool noReparseComponents(const fs::path& path) {
    const fs::path normalized = path.lexically_normal();
    fs::path current = normalized.root_path();
    for (const auto& component : normalized.relative_path()) {
        if (component == L"." || component == L"..") return false;
        current /= component;
        const DWORD attributes = ::GetFileAttributesW(current.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const DWORD error = ::GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) continue;
            return false;
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
    }
    return true;
}

bool validInstallRoot(const fs::path& root, fs::path& absolute, std::string& error) {
    if (root.empty()) {
        error = "Install directory is empty.";
        return false;
    }
    absolute = absoluteNormalized(root, error);
    if (absolute.empty()) return false;
    if (absolute == absolute.root_path() || !noReparseComponents(absolute)) {
        error = "Install directory cannot be a filesystem root or contain a reparse point.";
        return false;
    }
    return true;
}

bool validRelativePath(const fs::path& relative) {
    if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
        return false;
    for (const auto& component : relative) {
        if (component.empty() || component == L"." || component == L"..") return false;
    }
    return true;
}

bool collectPayloadFiles(const fs::path& root, std::vector<FileEntry>& files, std::string& error,
                       bool rejectUnownedFiles = false) {
    files.clear();
    std::error_code ec;
    const auto status = fs::symlink_status(root, ec);
    if (ec == std::errc::no_such_file_or_directory) return true;
    if (ec || !fs::is_directory(status) || hasReparsePoint(root)) {
        error = "Setup file root is missing, unreadable, or a reparse point.";
        return false;
    }

    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    if (ec) {
        error = "Cannot enumerate setup files.";
        return false;
    }
    for (; it != end; it.increment(ec)) {
        if (ec) {
            error = "Cannot enumerate setup files.";
            return false;
        }
        const fs::path full = it->path();
        const DWORD attributes = ::GetFileAttributesW(full.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            error = "Cannot inspect a setup file.";
            return false;
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) it.disable_recursion_pending();
            continue;
        }
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        if ((attributes & FILE_ATTRIBUTE_DEVICE) != 0) {
            error = "Setup source contains an unsupported device entry.";
            return false;
        }
        const fs::path relative = full.lexically_relative(root);
        if (!validRelativePath(relative)) {
            error = "Setup source contains an invalid relative path.";
            return false;
        }
        if (isOwnedInstallFile(relative)) {
            files.push_back({relative, full});
        } else if (rejectUnownedFiles) {
            error = "Setup payload contains a file outside the installer-owned file set.";
            return false;
        }
    }
    if (ec) {
        error = "Cannot finish enumerating setup files.";
        return false;
    }
    return true;
}

bool ensureDirectory(const fs::path& directory, std::string& error) {
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec || !noReparseComponents(directory)) {
        error = "Cannot create a safe setup directory.";
        return false;
    }
    const DWORD attributes = ::GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "Setup directory is not a regular directory.";
        return false;
    }
    return true;
}

bool moveFile(const fs::path& source, const fs::path& destination, std::string& error) {
    if (hasReparsePoint(source) || hasReparsePoint(destination)) {
        error = "Setup cannot replace a reparse-point file.";
        return false;
    }
    if (!ensureDirectory(destination.parent_path(), error)) return false;
    if (!::MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "A setup-owned file could not be moved into place.";
        return false;
    }
    return true;
}

bool copyFileWithProgress(const fs::path& source, const fs::path& destination, uint64_t total,
                          uint64_t& copied, const SetupIoProgressFn& progress, std::string& error) {
    if (!noReparseComponents(source) || !noReparseComponents(destination.parent_path()) || hasReparsePoint(destination)) {
        error = "Setup source or destination path contains a reparse point.";
        return false;
    }
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    if (!input || !output) {
        error = "Cannot prepare a setup-owned file for installation.";
        return false;
    }
    std::array<char, 128 * 1024> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count <= 0) break;
        output.write(buffer.data(), count);
        if (!output) {
            error = "Cannot copy a setup-owned file into the transaction directory.";
            return false;
        }
        copied += static_cast<uint64_t>(count);
        if (progress && !progress(copied, total, "install")) {
            error = "Operation cancelled by user.";
            return false;
        }
    }
    if (input.bad()) {
        error = "Cannot read a setup-owned file for installation.";
        return false;
    }
    output.flush();
    if (!output) {
        error = "Cannot finish copying a setup-owned file.";
        return false;
    }
    return true;
}

bool removeFile(const fs::path& path) {
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
    return ::DeleteFileW(path.c_str()) != FALSE;
}

bool createTransactionDirectory(const fs::path& parent, fs::path& transaction, std::string& error) {
    if (!ensureDirectory(parent, error)) return false;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        transaction = parent / (L".omnitune-setup-txn-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
                                std::to_wstring(attempt));
        std::error_code ec;
        if (fs::create_directory(transaction, ec)) return true;
        if (ec && ec != std::errc::file_exists) {
            error = "Cannot create a setup transaction directory.";
            return false;
        }
    }
    error = "Cannot reserve a unique setup transaction directory.";
    return false;
}

bool discardTransaction(const fs::path& transaction, const fs::path& expectedParent, std::string& error) {
    error.clear();
    const fs::path normalized = absoluteNormalized(transaction, error);
    const fs::path parent = absoluteNormalized(expectedParent, error);
    if (normalized.empty() || parent.empty() || _wcsicmp(normalized.parent_path().c_str(), parent.c_str()) != 0 ||
        normalized.filename().wstring().find(L".omnitune-setup-txn-") != 0 ||
        !noReparseComponents(normalized)) {
        if (error.empty()) error = "Setup transaction cleanup path failed its safety check.";
        return false;
    }
    const DWORD attributes = ::GetFileAttributesW(normalized.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "Setup transaction directory is missing or unsafe.";
        return false;
    }
    std::error_code ec;
    fs::remove_all(normalized, ec);
    if (ec) {
        error = "Cannot remove the setup transaction directory.";
        return false;
    }
    return true;
}

void pruneEmptyDirectories(const fs::path& root, bool removeRootWhenEmpty) {
    std::vector<fs::path> directories;
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec || hasReparsePoint(root)) return;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        const DWORD attributes = ::GetFileAttributesW(it->path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) continue;
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) it.disable_recursion_pending();
            continue;
        }
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) directories.push_back(it->path());
    }
    std::sort(directories.begin(), directories.end(), [](const fs::path& a, const fs::path& b) {
        return a.native().size() > b.native().size();
    });
    for (const auto& directory : directories) {
        if (hasReparsePoint(directory)) continue;
        ec.clear();
        if (fs::is_empty(directory, ec) && !ec) fs::remove(directory, ec);
    }
    if (removeRootWhenEmpty) {
        ec.clear();
        if (fs::is_empty(root, ec) && !ec) fs::remove(root, ec);
    }
}

bool restoreBackups(const std::vector<fs::path>& movedBackups, const fs::path& backupRoot,
                    const fs::path& installRoot, const std::vector<fs::path>& installedFiles) {
    bool restored = true;
    std::error_code ec;
    for (const auto& relative : installedFiles) {
        const fs::path destination = installRoot / relative;
        ec.clear();
        if (fs::exists(destination, ec) && !ec && !removeFile(destination)) restored = false;
    }
    for (auto it = movedBackups.rbegin(); it != movedBackups.rend(); ++it) {
        const fs::path source = backupRoot / *it;
        const fs::path destination = installRoot / *it;
        ec.clear();
        if (fs::exists(source, ec) && !ec) {
            std::string ignored;
            if (!moveFile(source, destination, ignored)) restored = false;
        }
    }
    return restored;
}

} // namespace

bool isOwnedInstallFile(const fs::path& relativePath) {
    if (!validRelativePath(relativePath)) return false;
    std::wstring normalized = relativePath.generic_wstring();
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
    if (normalized.starts_with(L"assets/")) return true;

    const std::wstring name = relativePath.filename().wstring();
    std::wstring foldedName = name;
    std::transform(foldedName.begin(), foldedName.end(), foldedName.begin(),
                   [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
    if (foldedName == L"omnitune.exe" || foldedName == L"omnitunesetup.exe" ||
        foldedName.starts_with(L"omnitune.old-")) return true;

    std::wstring extension = relativePath.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
    return extension == L".dll" || extension == L".pdb" || extension == L".json";
}

namespace {
const fs::path kManifest = L".omnitune-owned-files";

bool validManifestPath(const fs::path& path) {
    if (!validRelativePath(path) || _wcsicmp(path.c_str(), kManifest.c_str()) == 0) return false;
    const auto text = path.generic_wstring();
    return text.find_first_of(L"\r\n:") == std::wstring::npos;
}

bool readOwnership(const fs::path& root, std::vector<FileEntry>& files, std::string& error) {
    files.clear();
    const fs::path manifest = root / kManifest;
    std::error_code ec;
    if (!fs::exists(manifest, ec) && !ec) return true;
    if (ec || !noReparseComponents(manifest) || !fs::is_regular_file(manifest, ec) || ec) {
        error = "Install ownership manifest is unsafe.";
        return false;
    }
    std::ifstream input(manifest, std::ios::binary);
    if (!input) { error = "Cannot read install ownership manifest."; return false; }
    std::string line;
    std::vector<fs::path> seen;
    std::unordered_set<std::wstring> seenKeys;
    while (std::getline(input, line)) {
        if (line.size() > 32768 || seen.size() >= 100000 || line.find('\0') != std::string::npos) {
            error = "Invalid install ownership manifest."; return false;
        }
        const int wideLength = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(),
                                                       static_cast<int>(line.size()), nullptr, 0);
        if (wideLength <= 0) { error = "Invalid install ownership encoding."; return false; }
        std::wstring wide(static_cast<std::size_t>(wideLength), L'\0');
        if (!::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()),
                                   wide.data(), wideLength)) {
            error = "Invalid install ownership encoding."; return false;
        }
        fs::path relative(wide);
        const std::wstring relKey = lowerPathKey(relative);
        if (!validManifestPath(relative) || !noReparseComponents(root / relative) ||
            !seenKeys.insert(relKey).second) { error = "Invalid install ownership path."; return false; }
        seen.push_back(relative);
        const fs::path full = root / relative;
        ec.clear();
        if (fs::is_regular_file(full, ec)) files.push_back({relative, full});
        else if (ec && ec != std::errc::no_such_file_or_directory) {
            error = "Cannot inspect an owned file."; return false;
        }
    }
    if (input.bad()) { error = "Cannot read install ownership manifest."; return false; }
    files.push_back({kManifest, manifest});
    return true;
}

bool writeOwnership(const fs::path& path, const std::vector<FileEntry>& files, std::string& error) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    for (const auto& entry : files) {
        if (!validManifestPath(entry.relative)) { error = "Invalid payload ownership path."; return false; }
        const auto utf8 = entry.relative.generic_u8string();
        output.write(reinterpret_cast<const char*>(utf8.data()), static_cast<std::streamsize>(utf8.size()));
        output.put('\n');
    }
    output.close();
    if (!output) { error = "Cannot write install ownership manifest."; return false; }
    return true;
}
} // namespace

bool installStagedFiles(const fs::path& stagingDirectory, const fs::path& installDirectory,
                        InstallFilesResult& result, std::string& error,
                        const SetupIoProgressFn& progress) {
    result = {};
    error.clear();
    fs::path stageRoot;
    fs::path installRoot;
    if (!validInstallRoot(stagingDirectory, stageRoot, error)) {
        error = "Setup staging directory is not safe.";
        return false;
    }
    if (!validInstallRoot(installDirectory, installRoot, error)) return false;
    if (_wcsicmp(stageRoot.c_str(), installRoot.c_str()) == 0 || ot::core::isPathInside(stageRoot, installRoot) ||
        ot::core::isPathInside(installRoot, stageRoot)) {
        error = "Setup staging and install directories must not overlap.";
        return false;
    }

    std::vector<FileEntry> newFiles;
    std::vector<FileEntry> oldFiles;
    if (!collectPayloadFiles(stageRoot, newFiles, error, true) ||
        !readOwnership(installRoot, oldFiles, error)) return false;
    std::unordered_set<std::wstring> oldKeys;
    oldKeys.reserve(oldFiles.size() + newFiles.size());
    for (const auto& old : oldFiles) oldKeys.insert(lowerPathKey(old.relative));
    // Legacy installations have no manifest. Only replace paths present in the
    // verified new payload, leaving all other files untouched.
    for (const auto& entry : newFiles) {
        const fs::path destination = installRoot / entry.relative;
        if (!noReparseComponents(destination)) { error = "Unsafe install destination."; return false; }
        std::error_code ec;
        const bool exists = fs::exists(destination, ec);
        if (ec || (exists && !fs::is_regular_file(destination, ec))) {
            error = "Invalid install destination."; return false;
        }
        const std::wstring entryKey = lowerPathKey(entry.relative);
        if (exists && !oldKeys.contains(entryKey)) {
            // Do not overwrite an unrelated file in a manifest-managed installation.
            ec.clear();
            if (fs::exists(installRoot / kManifest, ec) && !ec) {
                error = "An unowned file conflicts with the payload.";
                return false;
            }
            oldKeys.insert(entryKey);
            oldFiles.push_back({entry.relative, destination});
        }
    }
    if (newFiles.empty()) {
        error = "Verified setup payload contains no installable OmniTune files.";
        return false;
    }
    const bool hasMainExecutable = std::any_of(newFiles.begin(), newFiles.end(), [](const FileEntry& entry) {
        return entry.relative.parent_path().empty() && _wcsicmp(entry.relative.filename().c_str(), L"OmniTune.exe") == 0;
    });
    const bool hasSetupExecutable = std::any_of(newFiles.begin(), newFiles.end(), [](const FileEntry& entry) {
        return entry.relative.parent_path().empty() &&
               _wcsicmp(entry.relative.filename().c_str(), L"OmniTuneSetup.exe") == 0;
    });
    if (!hasMainExecutable || !hasSetupExecutable) {
        error = !hasMainExecutable ? "OmniTune.exe is missing from the setup payload."
                                  : "OmniTuneSetup.exe is missing from the setup payload.";
        return false;
    }

    uint64_t totalCopyBytes = 0;
    for (const auto& entry : newFiles) {
        std::error_code ec;
        const uint64_t size = fs::file_size(entry.full, ec);
        if (ec || size > (std::numeric_limits<uint64_t>::max)() - totalCopyBytes) {
            error = "Cannot determine the size of the setup payload.";
            return false;
        }
        totalCopyBytes += size;
    }
    if (totalCopyBytes == 0) totalCopyBytes = 1;

    if (!ensureDirectory(installRoot, error)) return false;
    fs::path transaction;
    if (!createTransactionDirectory(installRoot.parent_path(), transaction, error)) return false;
    const fs::path stagedRoot = transaction / L"new";
    const fs::path backupRoot = transaction / L"backup";
    if (!ensureDirectory(stagedRoot, error) || !ensureDirectory(backupRoot, error)) {
        std::string ignored;
        discardTransaction(transaction, installRoot.parent_path(), ignored);
        return false;
    }

    uint64_t copiedBytes = 0;
    for (const auto& entry : newFiles) {
        const fs::path copyPath = stagedRoot / entry.relative;
        if (!ensureDirectory(copyPath.parent_path(), error)) {
            std::string ignored;
            discardTransaction(transaction, installRoot.parent_path(), ignored);
            return false;
        }
        if (!copyFileWithProgress(entry.full, copyPath, totalCopyBytes, copiedBytes, progress, error)) {
            std::string ignored;
            discardTransaction(transaction, installRoot.parent_path(), ignored);
            return false;
        }
    }

    if (!writeOwnership(stagedRoot / kManifest, newFiles, error)) {
        std::string ignored;
        discardTransaction(transaction, installRoot.parent_path(), ignored);
        return false;
    }
    const std::size_t payloadCount = newFiles.size();
    const bool hadManifest = std::any_of(oldFiles.begin(), oldFiles.end(), [](const FileEntry& e) {
        return e.relative == kManifest;
    });
    newFiles.push_back({kManifest, stagedRoot / kManifest});

    std::vector<fs::path> movedBackups;
    movedBackups.reserve(oldFiles.size());
    for (const auto& entry : oldFiles) {
        const fs::path backupPath = backupRoot / entry.relative;
        if (!ensureDirectory(backupPath.parent_path(), error) || !moveFile(entry.full, backupPath, error)) {
            const bool restored = restoreBackups(movedBackups, backupRoot, installRoot, {});
            std::string ignored;
            discardTransaction(transaction, installRoot.parent_path(), ignored);
            if (!restored) error += " Backup rollback was incomplete.";
            return false;
        }
        movedBackups.push_back(entry.relative);
    }

    std::vector<fs::path> installedFiles;
    installedFiles.reserve(newFiles.size());
    for (const auto& entry : newFiles) {
        const fs::path prepared = stagedRoot / entry.relative;
        const fs::path destination = installRoot / entry.relative;
        if (!moveFile(prepared, destination, error)) {
            const bool restored = restoreBackups(movedBackups, backupRoot, installRoot, installedFiles);
            std::string ignored;
            discardTransaction(transaction, installRoot.parent_path(), ignored);
            if (!restored) error += " Install rollback was incomplete.";
            return false;
        }
        installedFiles.push_back(entry.relative);
    }

    for (std::size_t i = 0; i < payloadCount; ++i) {
        const auto& entry = newFiles[i];
        if (oldKeys.contains(lowerPathKey(entry.relative))) ++result.replacedFiles;
        else ++result.copiedFiles;
    }
    result.removedStaleFiles = oldFiles.size() - result.replacedFiles - (hadManifest ? 1 : 0);
    if (!discardTransaction(transaction, installRoot.parent_path(), result.cleanupWarning))
        result.cleanupWarning = "Install succeeded, but temporary backup cleanup failed: " + result.cleanupWarning;
    pruneEmptyDirectories(installRoot, false);
    error.clear();
    return true;
}

bool removeOwnedInstallFiles(const fs::path& installDirectory, bool removeRootWhenEmpty,
                             std::size_t& removedFiles, std::string& error,
                             const fs::path& excludedRelativeFile) {
    removedFiles = 0;
    error.clear();
    fs::path installRoot;
    if (!validInstallRoot(installDirectory, installRoot, error)) return false;
    std::vector<FileEntry> files;
    if (!readOwnership(installRoot, files, error)) return false;
    if (!excludedRelativeFile.empty()) {
        files.erase(std::remove_if(files.begin(), files.end(), [&](const FileEntry& entry) {
            return _wcsicmp(entry.relative.c_str(), excludedRelativeFile.c_str()) == 0;
        }), files.end());
    }
    if (files.empty()) {
        pruneEmptyDirectories(installRoot, removeRootWhenEmpty);
        return true;
    }

    fs::path transaction;
    if (!createTransactionDirectory(installRoot.parent_path(), transaction, error)) return false;
    const fs::path backupRoot = transaction / L"backup";
    if (!ensureDirectory(backupRoot, error)) {
        std::string ignored;
        discardTransaction(transaction, installRoot.parent_path(), ignored);
        return false;
    }
    std::vector<fs::path> movedBackups;
    for (const auto& entry : files) {
        const fs::path backupPath = backupRoot / entry.relative;
        if (!ensureDirectory(backupPath.parent_path(), error) || !moveFile(entry.full, backupPath, error)) {
            const bool restored = restoreBackups(movedBackups, backupRoot, installRoot, {});
            std::string ignored;
            discardTransaction(transaction, installRoot.parent_path(), ignored);
            if (!restored) error += " Uninstall rollback was incomplete.";
            return false;
        }
        movedBackups.push_back(entry.relative);
    }

    if (!discardTransaction(transaction, installRoot.parent_path(), error)) {
        const bool restored = restoreBackups(movedBackups, backupRoot, installRoot, {});
        if (!restored) error += " Uninstall rollback was incomplete.";
        return false;
    }
    removedFiles = static_cast<std::size_t>(std::count_if(files.begin(), files.end(), [](const FileEntry& e) {
        return e.relative != kManifest;
    }));
    pruneEmptyDirectories(installRoot, removeRootWhenEmpty);
    return true;
}

} // namespace ot::setup
