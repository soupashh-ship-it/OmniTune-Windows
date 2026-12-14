#include "TestHarness.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

int runSetup(const std::wstring& executable, const std::wstring& arguments) {
    std::wstring command = L"\"" + executable + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                          nullptr, nullptr, &startup, &process)) {
        EXPECT(false);
        return -1;
    }
    const DWORD wait = ::WaitForSingleObject(process.hProcess, 15'000);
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

bool isPng(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    unsigned char signature[8]{};
    const unsigned char expected[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    return file.read(reinterpret_cast<char*>(signature), sizeof signature) &&
           std::equal(std::begin(signature), std::end(signature), std::begin(expected));
}

struct WindowSearch {
    DWORD processId = 0;
    HWND window = nullptr;
};

BOOL CALLBACK findSetupWindow(HWND window, LPARAM parameter) {
    auto& search = *reinterpret_cast<WindowSearch*>(parameter);
    DWORD processId = 0;
    ::GetWindowThreadProcessId(window, &processId);
    if (processId == search.processId && ::IsWindowVisible(window)) {
        search.window = window;
        return FALSE;
    }
    return TRUE;
}

void testInteractiveCancellation(const std::wstring& executable) {
    std::wstring command = L"\"" + executable + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    EXPECT(::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, nullptr, &startup, &process) != FALSE);
    if (!process.hProcess) return;
    WindowSearch search{process.dwProcessId};
    for (int attempt = 0; attempt < 100 && !search.window; ++attempt) {
        ::EnumWindows(&findSetupWindow, reinterpret_cast<LPARAM>(&search));
        if (!search.window) ::Sleep(50);
    }
    EXPECT(search.window != nullptr);
    if (search.window) {
        ::PostMessageW(search.window, WM_KEYDOWN, VK_ESCAPE, 0);
        ::PostMessageW(search.window, WM_KEYUP, VK_ESCAPE, 0);
    } else {
        ::TerminateProcess(process.hProcess, 1);
    }
    const DWORD wait = ::WaitForSingleObject(process.hProcess, 15'000);
    EXPECT(wait == WAIT_OBJECT_0);
    DWORD exitCode = 1;
    if (wait == WAIT_OBJECT_0) {
        EXPECT(::GetExitCodeProcess(process.hProcess, &exitCode) != FALSE);
        EXPECT_EQ(exitCode, static_cast<DWORD>(1602));
    } else {
        ::TerminateProcess(process.hProcess, 1);
        ::WaitForSingleObject(process.hProcess, 5'000);
    }
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
}

void testWizardScreenshots(const std::wstring& executable) {
    wchar_t temp[MAX_PATH]{};
    const DWORD length = ::GetTempPathW(MAX_PATH, temp);
    EXPECT(length > 0 && length < MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    const std::filesystem::path root = std::filesystem::path(temp) /
        (L"OmniTuneSetupWizardTest-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    EXPECT(!ec);
    if (ec) return;
    const std::wstring quotedRoot = L"\"" + root.wstring() + L"\"";
    EXPECT_EQ(runSetup(executable, L"--lang=en --screenshot " + quotedRoot), 0);
    EXPECT(isPng(root / L"setup-install.png"));
    EXPECT(isPng(root / L"setup-progress.png"));
    EXPECT_EQ(runSetup(executable, L"/UNINSTALL --screenshot " + quotedRoot), 0);
    EXPECT(isPng(root / L"setup-uninstall.png"));
    EXPECT_EQ(runSetup(executable, L"/UNINSTALL /REMOVEDATA --screenshot " + quotedRoot), 0);
    EXPECT(isPng(root / L"setup-uninstall-confirm.png"));

    const DWORD attributes = ::GetFileAttributesW(root.c_str());
    EXPECT(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
        std::filesystem::remove_all(root, ec);
    EXPECT(!ec);
}

void testSetupExitCodes(const std::wstring& executable) {
    EXPECT_EQ(runSetup(executable, L"/S /not-a-setup-flag"), 87);
    testWizardScreenshots(executable);
    testInteractiveCancellation(executable);

    HANDLE setupMutex = ::CreateMutexW(nullptr, TRUE, L"Local\\OmniTune.Setup");
    const bool testOwnsMutex = setupMutex && ::GetLastError() != ERROR_ALREADY_EXISTS;
    EXPECT(setupMutex != nullptr);
    if (setupMutex) {
        // An existing mutex owner must produce the Windows Installer already-running code.
        EXPECT_EQ(runSetup(executable, L"/S"), 1618);
        if (testOwnsMutex) ::ReleaseMutex(setupMutex);
        ::CloseHandle(setupMutex);
        if (!testOwnsMutex) return;
    }

    // The build-tree binary has no appended OTSETUP1 payload, so a valid silent install must fail cleanly.
    EXPECT_EQ(runSetup(executable, L"/S"), 1);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    EXPECT_EQ(argc, 2);
    if (argc == 2) testSetupExitCodes(argv[1]);
    return ottest::report("setup_cli_test");
}
