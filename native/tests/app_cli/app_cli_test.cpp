#include "TestHarness.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

bool run(const fs::path& executable, const std::wstring& arguments, DWORD& exitCode) {
    std::wstring command = L"\"" + executable.wstring() + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                          CREATE_NO_WINDOW, nullptr, executable.parent_path().c_str(), &startup, &process))
        return false;
    const DWORD wait = ::WaitForSingleObject(process.hProcess, 30'000);
    const bool exited = wait == WAIT_OBJECT_0 && ::GetExitCodeProcess(process.hProcess, &exitCode) != FALSE;
    if (wait != WAIT_OBJECT_0) ::TerminateProcess(process.hProcess, 1);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return exited;
}

bool isPng(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    unsigned char signature[8]{};
    return input.read(reinterpret_cast<char*>(signature), sizeof signature) &&
           signature[0] == 0x89 && signature[1] == 'P' && signature[2] == 'N' && signature[3] == 'G';
}

bool treeHasReparsePoint(const fs::path& root) {
    const DWORD attributes = ::GetFileAttributesW(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return true;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        const DWORD childAttributes = ::GetFileAttributesW(it->path().c_str());
        if (childAttributes == INVALID_FILE_ATTRIBUTES || (childAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            return true;
    }
    return static_cast<bool>(ec);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    EXPECT_EQ(argc, 2);
    if (argc != 2) return ottest::report("app_cli_test");

    const fs::path executable(argv[1]);
    DWORD code = 1;
    EXPECT(run(executable, L"--version", code));
    EXPECT_EQ(code, 0u);

    wchar_t temp[MAX_PATH]{};
    const DWORD tempLength = ::GetTempPathW(MAX_PATH, temp);
    EXPECT(tempLength > 0 && tempLength < MAX_PATH);
    if (tempLength == 0 || tempLength >= MAX_PATH) return ottest::report("app_cli_test");
    const fs::path root = fs::path(temp) / (L"OmniTuneAppCli-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(root, ec);
    EXPECT(!ec);
    if (ec) return ottest::report("app_cli_test");

    const fs::path data = root / L"data";
    const fs::path screenshots = root / L"screenshots";
    fs::create_directories(data, ec);
    fs::create_directories(screenshots, ec);
    EXPECT(!ec);
    EXPECT(::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", data.c_str()) != FALSE);

    code = 1;
    EXPECT(run(executable,
               L"--route Artist artist-fixture \"Fixture Artist\" --screenshot \"" + screenshots.wstring() + L"\"",
               code));
    EXPECT_EQ(code, 0u);
    EXPECT(isPng(screenshots / L"artist.png"));

    code = 1;
    EXPECT(run(executable,
               L"--connect --installed --updated --autostart --lang=de --route smart-lists --screenshot \"" +
                   screenshots.wstring() + L"\"",
               code));
    EXPECT_EQ(code, 0u);
    EXPECT(isPng(screenshots / L"smart-lists.png"));

    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", nullptr);
    const DWORD attributes = ::GetFileAttributesW(root.c_str());
    fs::path tempRoot = fs::absolute(fs::path(temp)).lexically_normal();
    if (tempRoot.filename().empty()) tempRoot = tempRoot.parent_path();
    const fs::path absoluteRoot = fs::absolute(root).lexically_normal();
    const bool safeCleanup = attributes != INVALID_FILE_ATTRIBUTES &&
                             (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                             absoluteRoot.parent_path() == tempRoot &&
                             root.filename().wstring().starts_with(L"OmniTuneAppCli-") &&
                             !treeHasReparsePoint(absoluteRoot);
    EXPECT(safeCleanup);
    if (safeCleanup) fs::remove_all(root, ec);
    EXPECT(!ec);
    return ottest::report("app_cli_test");
}
