#include "setup/SetupInstall.h"
#include "core/SetupLogic.h"
#include "TestHarness.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path taskTempRoot() {
    return fs::temp_directory_path() /
           (L"omnitune-setup-install-" + std::to_wstring(::GetCurrentProcessId()));
}

bool writeText(const fs::path& path, const std::string& contents) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    return output.good();
}

std::string readText(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void testOwnershipFilter() {
    EXPECT(ot::setup::isOwnedInstallFile(L"OmniTune.exe"));
    EXPECT(ot::setup::isOwnedInstallFile(L"OmniTune.old-0.2.0.exe"));
    EXPECT(ot::setup::isOwnedInstallFile(L"OmniTuneSetup.exe"));
    EXPECT(ot::setup::isOwnedInstallFile(L"assets/custom.dat"));
    EXPECT(ot::setup::isOwnedInstallFile(L"third-party/codec.DLL"));
    EXPECT(ot::setup::isOwnedInstallFile(L"config/settings.JSON"));
    EXPECT(!ot::setup::isOwnedInstallFile(L"readme.txt"));
    EXPECT(!ot::setup::isOwnedInstallFile(L"music/song.mp3"));
    EXPECT(!ot::setup::isOwnedInstallFile(L"../OmniTune.exe"));
}

void testInstallAndOwnedCleanup() {
    const fs::path root = taskTempRoot();
    const fs::path stage = root / L"verified-stage";
    const fs::path install = root / L"Programs" / L"OmniTune";
    const fs::path freshInstall = root / L"Fresh" / L"OmniTune";
    const fs::path outside = root / L"user-files";
    std::error_code ec;
    fs::remove_all(root, ec);
    ec.clear();
    fs::create_directories(stage, ec);
    fs::create_directories(install / L"assets" / L"tokens", ec);
    fs::create_directories(install / L"plugins", ec);
    fs::create_directories(outside, ec);
    EXPECT(!ec);

    EXPECT(writeText(stage / L"OmniTune.exe", "native-v2"));
    EXPECT(writeText(stage / L"OmniTuneSetup.exe", "setup-stub"));
    EXPECT(writeText(stage / L"omnitune.dll", "new-dll"));
    EXPECT(writeText(stage / L"assets" / L"tokens" / L"tokens.dark.json", "new-theme"));

    EXPECT(writeText(install / L"OmniTune.exe", "native-v1"));
    EXPECT(writeText(install / L"stale.dll", "old-dll"));
    EXPECT(writeText(install / L"assets" / L"tokens" / L"tokens.dark.json", "old-theme"));
    EXPECT(writeText(install / L"assets" / L"retired.dat", "old-asset"));
    EXPECT(writeText(install / L"plugins" / L"readme.txt", "user note"));
    EXPECT(writeText(install / L"favorite.mp3", "user audio"));
    for (const auto& name : {L"other.dll", L"other.json", L"other.pdb", L"assets/user_file.txt"})
        EXPECT(writeText(install / name, "unrelated"));


    ot::setup::InstallFilesResult result;
    std::string error;

    // Unknown payload files and payloads missing the required root executable are rejected before installation.
    const fs::path rejectedInstall = root / L"Rejected" / L"OmniTune";
    EXPECT(writeText(stage / L"credits.txt", "unexpected payload entry"));
    EXPECT(!ot::setup::installStagedFiles(stage, rejectedInstall, result, error));
    EXPECT(!fs::exists(rejectedInstall));
    fs::remove(stage / L"credits.txt", ec);
    EXPECT(!ec);

    const fs::path missingExeStage = root / L"missing-exe-stage";
    const fs::path missingExeInstall = root / L"Missing" / L"OmniTune";
    EXPECT(writeText(missingExeStage / L"helper.dll", "helper"));
    EXPECT(!ot::setup::installStagedFiles(missingExeStage, missingExeInstall, result, error));
    EXPECT(!fs::exists(missingExeInstall));

    const fs::path missingSetupStage = root / L"missing-setup-stage";
    const fs::path missingSetupInstall = root / L"MissingSetup" / L"OmniTune";
    EXPECT(writeText(missingSetupStage / L"OmniTune.exe", "app-only"));
    EXPECT(!ot::setup::installStagedFiles(missingSetupStage, missingSetupInstall, result, error));
    EXPECT(!fs::exists(missingSetupInstall));

    EXPECT(ot::setup::installStagedFiles(stage, freshInstall, result, error));
    EXPECT(error.empty());
    EXPECT_EQ(result.copiedFiles, 4u);
    EXPECT_EQ(result.replacedFiles, 0u);
    EXPECT_EQ(result.removedStaleFiles, 0u);
    std::size_t freshRemoved = 0;
    EXPECT(ot::setup::removeOwnedInstallFiles(freshInstall, true, freshRemoved, error, L"OmniTuneSetup.exe"));
    EXPECT_EQ(freshRemoved, 3u);
    EXPECT(fs::exists(freshInstall / L"OmniTuneSetup.exe"));
    EXPECT(fs::remove(freshInstall / L"OmniTuneSetup.exe", ec));
    EXPECT(!ec);
    EXPECT(fs::remove(freshInstall, ec));
    EXPECT(!ec);
    EXPECT(!fs::exists(freshInstall));

    const auto cancelCopy = [](uint64_t, uint64_t, std::string_view) { return false; };
    EXPECT(!ot::setup::installStagedFiles(stage, install, result, error, cancelCopy));
    EXPECT(error.find("cancelled") != std::string::npos);
    EXPECT_EQ(readText(install / L"OmniTune.exe"), std::string("native-v1"));
    EXPECT(fs::exists(install / L"stale.dll"));

    EXPECT(ot::setup::installStagedFiles(stage, install, result, error));
    EXPECT(error.empty());
    EXPECT_EQ(result.copiedFiles, 2u);
    EXPECT_EQ(result.replacedFiles, 2u);
    EXPECT_EQ(result.removedStaleFiles, 0u);
    EXPECT_EQ(readText(install / L"OmniTune.exe"), std::string("native-v2"));
    EXPECT_EQ(readText(install / L"OmniTuneSetup.exe"), std::string("setup-stub"));
    EXPECT_EQ(readText(install / L"omnitune.dll"), std::string("new-dll"));
    EXPECT_EQ(readText(install / L"assets" / L"tokens" / L"tokens.dark.json"), std::string("new-theme"));
    EXPECT_EQ(readText(install / L"stale.dll"), std::string("old-dll"));
    EXPECT_EQ(readText(install / L"assets" / L"retired.dat"), std::string("old-asset"));
    EXPECT_EQ(readText(install / L"plugins" / L"readme.txt"), std::string("user note"));
    EXPECT_EQ(readText(install / L"favorite.mp3"), std::string("user audio"));

    // Stage and destination overlap is rejected before any destination mutation.
    EXPECT(!ot::setup::installStagedFiles(stage, stage / L"nested", result, error));

    // If Windows allows an unprivileged directory symlink, cleanup must not traverse into its target.
    const fs::path linkTarget = outside / L"OmniTune.exe";
    const fs::path linkDirectory = install / L"linked-user-data";
    EXPECT(writeText(linkTarget, "outside user file"));
    const DWORD linkFlags = SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
    const bool linked = ::CreateSymbolicLinkW(linkDirectory.c_str(), outside.c_str(), linkFlags) != FALSE;

    std::size_t removed = 0;
    EXPECT(ot::setup::removeOwnedInstallFiles(install, false, removed, error));
    EXPECT_EQ(removed, 4u);
    EXPECT(!fs::exists(install / L"OmniTune.exe"));
    EXPECT(!fs::exists(install / L"OmniTuneSetup.exe"));
    EXPECT(!fs::exists(install / L"omnitune.dll"));
    EXPECT(!fs::exists(install / L"assets" / L"tokens" / L"tokens.dark.json"));
    EXPECT_EQ(readText(linkTarget), std::string("outside user file"));
    for (const auto& name : {L"other.dll", L"other.json", L"other.pdb", L"assets/user_file.txt"})
        EXPECT_EQ(readText(install / name), std::string("unrelated"));

    if (linked) {
        EXPECT(fs::exists(linkDirectory));
        fs::remove(linkDirectory, ec);
        EXPECT(!ec);
    }

    fs::remove(install / L"plugins" / L"readme.txt", ec);
    EXPECT(!ec);
    for (const auto& name : {L"other.dll", L"other.json", L"other.pdb", L"assets/user_file.txt",
                             L"stale.dll", L"assets/retired.dat"}) {
        fs::remove(install / name, ec);
        EXPECT(!ec);
    }
    fs::remove(install / L"favorite.mp3", ec);
    EXPECT(!ec);
    EXPECT(ot::setup::removeOwnedInstallFiles(install, true, removed, error));
    EXPECT(!fs::exists(install));

    // Cleanup is deliberately confined to this task's named temporary root.
    const fs::path tempRoot = fs::temp_directory_path().lexically_normal();
    const fs::path normalizedRoot = fs::absolute(root).lexically_normal();
    const bool safeCleanup = ot::core::isPathInside(tempRoot, normalizedRoot) &&
                             normalizedRoot.filename().wstring().starts_with(L"omnitune-setup-install-");
    EXPECT(safeCleanup);
    if (safeCleanup) {
        fs::remove_all(normalizedRoot, ec);
        EXPECT(!ec);
    }
}

} // namespace

int main() {
    testOwnershipFilter();
    testInstallAndOwnedCleanup();
    return ottest::report("setup_install_test");
}
