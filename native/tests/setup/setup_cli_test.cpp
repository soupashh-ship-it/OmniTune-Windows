#include "TestHarness.h"

#include <windows.h>

#include <string>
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

void testSetupExitCodes(const std::wstring& executable) {
    EXPECT_EQ(runSetup(executable, L"/S /not-a-setup-flag"), 87);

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
