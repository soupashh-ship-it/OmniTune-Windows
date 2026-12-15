#include "TestHarness.h"
#include "core/SetupLogic.h"
#include "core/Version.h"
#include "setup/SetupRegistration.h"

#include <windows.h>
#include <bcrypt.h>
#include <miniz.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kTestUninstallKey[] = L"Software\\OmniTune\\SetupE2E\\Uninstall";
constexpr wchar_t kTestRegistryRoot[] = L"Software\\OmniTune\\SetupE2E";

std::string readBytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

bool writeBytes(const fs::path& path, std::string_view bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.flush();
    return output.good();
}

std::array<uint8_t, 32> hash(std::string_view bytes) {
    std::array<uint8_t, 32> digest{};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE state = nullptr;
    DWORD objectBytes = 0, resultBytes = 0;
    EXPECT(BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)));
    EXPECT(BCRYPT_SUCCESS(::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                                               reinterpret_cast<PUCHAR>(&objectBytes), sizeof objectBytes,
                                               &resultBytes, 0)));
    std::vector<uint8_t> object(objectBytes);
    EXPECT(BCRYPT_SUCCESS(::BCryptCreateHash(algorithm, &state, object.data(), objectBytes, nullptr, 0, 0)));
    EXPECT(BCRYPT_SUCCESS(::BCryptHashData(state, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                                            static_cast<ULONG>(bytes.size()), 0)));
    EXPECT(BCRYPT_SUCCESS(::BCryptFinishHash(state, digest.data(), static_cast<ULONG>(digest.size()), 0)));
    if (state) ::BCryptDestroyHash(state);
    if (algorithm) ::BCryptCloseAlgorithmProvider(algorithm, 0);
    return digest;
}

void appendLe64(std::ofstream& output, uint64_t value) {
    std::array<uint8_t, 8> bytes{};
    for (unsigned index = 0; index < bytes.size(); ++index)
        bytes[index] = static_cast<uint8_t>(value >> (index * 8));
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

std::string makeZip(const fs::path& app, const fs::path& setup, std::string_view manifest) {
    const std::string appBytes = readBytes(app);
    const std::string setupBytes = readBytes(setup);
    EXPECT(!appBytes.empty());
    EXPECT(!setupBytes.empty());
    mz_zip_archive writer{};
    EXPECT(::mz_zip_writer_init_heap(&writer, 0, 64 * 1024));
    EXPECT(::mz_zip_writer_add_mem(&writer, "OmniTune.exe", appBytes.data(), appBytes.size(),
                                   static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));
    EXPECT(::mz_zip_writer_add_mem(&writer, "OmniTuneSetup.exe", setupBytes.data(), setupBytes.size(),
                                   static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));
    EXPECT(::mz_zip_writer_add_mem(&writer, "build.json", manifest.data(), manifest.size(),
                                   static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));
    void* archive = nullptr;
    size_t archiveSize = 0;
    EXPECT(::mz_zip_writer_finalize_heap_archive(&writer, &archive, &archiveSize));
    std::string result;
    if (archive) result.assign(static_cast<const char*>(archive), archiveSize);
    if (archive) ::mz_free(archive);
    EXPECT(::mz_zip_writer_end(&writer));
    return result;
}

fs::path makePackage(const fs::path& folder, const fs::path& setupStub,
                     const std::string& archive, uint64_t unpackedSize) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    EXPECT(!ec);
    if (ec) return {};
    const std::string stub = readBytes(setupStub);
    EXPECT(!stub.empty());
    const std::string metadata = "{\"version\":\"" OT_APP_VERSION "\",\"unpackedSize\":" +
                                 std::to_string(unpackedSize) + "}";
    const fs::path package = folder / L"OmniTuneSetup.exe";
    std::ofstream output(package, std::ios::binary | std::ios::trunc);
    output.write(stub.data(), static_cast<std::streamsize>(stub.size()));
    const uint64_t offset = stub.size();
    output.write(archive.data(), static_cast<std::streamsize>(archive.size()));
    output.write(metadata.data(), static_cast<std::streamsize>(metadata.size()));
    appendLe64(output, offset);
    appendLe64(output, archive.size());
    appendLe64(output, metadata.size());
    const auto digest = hash(archive);
    output.write(reinterpret_cast<const char*>(digest.data()), static_cast<std::streamsize>(digest.size()));
    output.write("OTSETUP1", 8);
    output.flush();
    EXPECT(output.good());
    return package;
}

int runSetup(const fs::path& executable, std::wstring arguments) {
    std::wstring command = L"\"" + executable.wstring() + L"\" " + std::move(arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                          nullptr, nullptr, &startup, &process)) {
        EXPECT(false);
        return -1;
    }
    const DWORD wait = ::WaitForSingleObject(process.hProcess, 60'000);
    if (wait != WAIT_OBJECT_0) {
        ::TerminateProcess(process.hProcess, 1);
        ::WaitForSingleObject(process.hProcess, 5'000);
        EXPECT(false);
        ::CloseHandle(process.hThread);
        ::CloseHandle(process.hProcess);
        return -1;
    }
    DWORD exitCode = 1;
    EXPECT(::GetExitCodeProcess(process.hProcess, &exitCode) != FALSE);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}

bool writeInstallPackage(const fs::path& folder, const fs::path& app, const fs::path& setupStub,
                         std::string_view manifest, fs::path& package) {
    const std::string appBytes = readBytes(app);
    const std::string setupBytes = readBytes(setupStub);
    const std::string manifestBytes(manifest);
    const uint64_t unpackedSize = appBytes.size() + setupBytes.size() + manifestBytes.size();
    const std::string archive = makeZip(app, setupStub, manifest);
    package = makePackage(folder, setupStub, archive, unpackedSize);
    return !archive.empty() && fs::exists(package);
}

bool treeHasReparsePoint(const fs::path& root) {
    const DWORD rootAttributes = ::GetFileAttributesW(root.c_str());
    if (rootAttributes == INVALID_FILE_ATTRIBUTES || (rootAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return true;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        const DWORD attributes = ::GetFileAttributesW(it->path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return true;
    }
    return static_cast<bool>(ec);
}

void testPackageInstallUpgradeAndUninstall(const fs::path& app, const fs::path& setupStub,
                                           const fs::path& screenshotDestination = {}) {
    wchar_t temp[MAX_PATH]{};
    const DWORD tempLength = ::GetTempPathW(MAX_PATH, temp);
    EXPECT(tempLength > 0 && tempLength < MAX_PATH);
    if (tempLength == 0 || tempLength >= MAX_PATH) return;
    const fs::path tempRoot = fs::path(std::wstring(temp, tempLength)).lexically_normal();
    const fs::path root = tempRoot / (L"OmniTuneSetupE2E-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    if (fs::exists(root, ec)) {
        EXPECT(!treeHasReparsePoint(root));
        if (treeHasReparsePoint(root)) return;
        fs::remove_all(root, ec);
    }
    ec.clear();
    fs::create_directories(root / L"packages", ec);
    EXPECT(!ec);
    if (ec) return;
    EXPECT(_wputenv_s(L"OMNITUNE_SETUP_TEST_ROOT", root.wstring().c_str()) == 0);
    ::RegDeleteTreeW(HKEY_CURRENT_USER, kTestRegistryRoot);

    const auto captureScreenshots = [&](const fs::path& destination) {
        std::error_code screenshotError;
        fs::create_directories(destination, screenshotError);
        EXPECT(!screenshotError);
        if (screenshotError) return;
        const DWORD attributes = ::GetFileAttributesW(destination.c_str());
        EXPECT(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0);
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return;
        const std::wstring quoted = L"\"" + destination.wstring() + L"\"";
        EXPECT_EQ(runSetup(setupStub, L"--lang=en --screenshot " + quoted), 0);
        EXPECT_EQ(runSetup(setupStub, L"/UNINSTALL --screenshot " + quoted), 0);
        EXPECT_EQ(runSetup(setupStub, L"/UNINSTALL /REMOVEDATA --screenshot " + quoted), 0);
        for (const wchar_t* name : {L"setup-install.png", L"setup-progress.png", L"setup-uninstall.png",
                                    L"setup-uninstall-confirm.png"}) {
            EXPECT(fs::is_regular_file(destination / name));
        }
    };
    if (!screenshotDestination.empty()) captureScreenshots(screenshotDestination);

    fs::path packageV1, packageV2;
    EXPECT(writeInstallPackage(root / L"packages" / L"v1", app, setupStub, "{\"build\":\"v1\"}", packageV1));
    EXPECT(writeInstallPackage(root / L"packages" / L"v2", app, setupStub, "{\"build\":\"v2\"}", packageV2));
    if (packageV1.empty() || packageV2.empty()) return;

    const fs::path install = root / L"Installed App";
    const std::wstring installArg = L"/D=\"" + install.wstring() + L"\"";
    EXPECT_EQ(runSetup(packageV1, L"/S /NOSTARTMENU " + installArg), 0);
    EXPECT(fs::is_regular_file(install / L"OmniTune.exe"));
    EXPECT(fs::is_regular_file(install / L"OmniTuneSetup.exe"));
    EXPECT_EQ(readBytes(install / L"build.json"), std::string("{\"build\":\"v1\"}"));
    fs::path registeredInstall;
    EXPECT(ot::setup::readInstallDirectory(HKEY_CURRENT_USER, kTestUninstallKey, registeredInstall));
    EXPECT(_wcsicmp(registeredInstall.c_str(), install.c_str()) == 0);

    EXPECT_EQ(runSetup(packageV2, L"/S /NOSTARTMENU " + installArg), 0);
    EXPECT_EQ(readBytes(install / L"build.json"), std::string("{\"build\":\"v2\"}"));
    EXPECT(fs::is_regular_file(install / L"OmniTune.exe"));
    EXPECT(fs::is_regular_file(install / L"OmniTuneSetup.exe"));

    const fs::path fakeLocalAppData = root / L"localappdata";
    EXPECT(writeBytes(fakeLocalAppData / L"OmniTune" / L"settings.json", "keep this on normal uninstall"));
    EXPECT(writeBytes(fakeLocalAppData / L"outside.txt", "keep outside app data"));
    EXPECT_EQ(runSetup(install / L"OmniTuneSetup.exe", L"/S /UNINSTALL"), 0);
    EXPECT(!fs::exists(install / L"OmniTune.exe"));
    EXPECT(fs::is_regular_file(install / L"OmniTuneSetup.exe"));
    EXPECT(fs::is_regular_file(fakeLocalAppData / L"OmniTune" / L"settings.json"));
    EXPECT_EQ(readBytes(root / L"deferred-helper-delete.txt"), (install / L"OmniTuneSetup.exe").string());
    EXPECT(!ot::setup::readInstallDirectory(HKEY_CURRENT_USER, kTestUninstallKey, registeredInstall));

    EXPECT_EQ(runSetup(packageV1, L"/S /NOSTARTMENU " + installArg), 0);
    EXPECT(writeBytes(fakeLocalAppData / L"OmniTune" / L"settings.json", "remove this on request"));
    EXPECT_EQ(runSetup(install / L"OmniTuneSetup.exe", L"/S /UNINSTALL /REMOVEDATA"), 0);
    EXPECT(!fs::exists(fakeLocalAppData / L"OmniTune"));
    EXPECT(fs::is_regular_file(fakeLocalAppData / L"outside.txt"));
    EXPECT(fs::is_regular_file(install / L"OmniTuneSetup.exe"));
    EXPECT_EQ(readBytes(root / L"deferred-helper-delete.txt"), (install / L"OmniTuneSetup.exe").string());
    EXPECT(!ot::setup::readInstallDirectory(HKEY_CURRENT_USER, kTestUninstallKey, registeredInstall));

    ::RegDeleteTreeW(HKEY_CURRENT_USER, kTestRegistryRoot);
    const fs::path absoluteTemp = fs::absolute(tempRoot).lexically_normal();
    const fs::path absoluteRoot = fs::absolute(root).lexically_normal();
    const bool safeCleanup = ot::core::isPathInside(absoluteTemp, absoluteRoot) &&
                             absoluteRoot.filename().wstring().starts_with(L"OmniTuneSetupE2E-") &&
                             !treeHasReparsePoint(absoluteRoot);
    EXPECT(safeCleanup);
    if (safeCleanup) {
        fs::remove_all(absoluteRoot, ec);
        EXPECT(!ec);
    }
    _wputenv_s(L"OMNITUNE_SETUP_TEST_ROOT", L"");
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    EXPECT(argc == 3 || argc == 4);
    if (argc == 3) testPackageInstallUpgradeAndUninstall(argv[1], argv[2]);
    else if (argc == 4) testPackageInstallUpgradeAndUninstall(argv[1], argv[2], argv[3]);
    return ottest::report("setup_e2e_test");
}
