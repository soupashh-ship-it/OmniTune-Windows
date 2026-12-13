#include "setup/SetupProcess.h"
#include "core/SetupLogic.h"
#include "TestHarness.h"

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

LRESULT CALLBACK helperWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_CLOSE) {
        ::DestroyWindow(window);
        return 0;
    }
    if (message == WM_DESTROY) {
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(window, message, wParam, lParam);
}

int runHelper(const wchar_t* readyEventName) {
    HANDLE ready = ::OpenEventW(EVENT_MODIFY_STATE, FALSE, readyEventName);
    if (!ready) return 20;

    const wchar_t* className = L"OmniTuneSetupProcessTestWindow";
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = helperWindowProc;
    windowClass.hInstance = ::GetModuleHandleW(nullptr);
    windowClass.lpszClassName = className;
    if (!::RegisterClassW(&windowClass) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        ::CloseHandle(ready);
        return 21;
    }
    HWND window = ::CreateWindowExW(0, className, L"OmniTune process test", WS_OVERLAPPED,
                                    0, 0, 100, 100, nullptr, nullptr, windowClass.hInstance, nullptr);
    if (!window) {
        ::CloseHandle(ready);
        return 22;
    }
    ::SetEvent(ready);
    ::CloseHandle(ready);

    MSG message{};
    while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return 0;
}

std::wstring ownExecutablePath() {
    std::wstring value(32768, L'\0');
    const DWORD count = ::GetModuleFileNameW(nullptr, value.data(), static_cast<DWORD>(value.size()));
    if (count == 0 || count >= value.size()) return {};
    value.resize(count);
    return value;
}

struct ChildProcess {
    HANDLE process = nullptr;
    DWORD processId = 0;
};

bool startHelper(const fs::path& executable, const std::wstring& eventName, ChildProcess& child) {
    std::wstring command = L"\"" + executable.wstring() + L"\" --helper \"" + eventName + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION information{};
    if (!::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                          nullptr, executable.parent_path().c_str(), &startup, &information)) return false;
    ::CloseHandle(information.hThread);
    child.process = information.hProcess;
    child.processId = information.dwProcessId;
    return true;
}

bool waitUntilReady(HANDLE ready, ChildProcess& child) {
    if (!ready || !child.process) return false;
    return ::WaitForSingleObject(ready, 10000) == WAIT_OBJECT_0;
}

void closeChild(ChildProcess& child, bool terminate) {
    if (!child.process) return;
    if (terminate && ::WaitForSingleObject(child.process, 0) == WAIT_TIMEOUT) {
        ::TerminateProcess(child.process, 99);
        ::WaitForSingleObject(child.process, 5000);
    }
    ::CloseHandle(child.process);
    child.process = nullptr;
}

void testClosesOnlyMatchingImagePath() {
    const fs::path tempRoot = fs::temp_directory_path() /
        (L"omnitune-setup-process-" + std::to_wstring(::GetCurrentProcessId()));
    const fs::path installRoot = tempRoot / L"Install";
    const fs::path outsideRoot = tempRoot / L"Outside";
    const fs::path source = ownExecutablePath();
    const std::wstring insideReadyName = L"Local\\OmniTune.SetupProcessTest." +
        std::to_wstring(::GetCurrentProcessId()) + L".inside";
    const std::wstring outsideReadyName = L"Local\\OmniTune.SetupProcessTest." +
        std::to_wstring(::GetCurrentProcessId()) + L".outside";

    std::error_code ec;
    EXPECT(!source.empty());
    EXPECT(!fs::exists(tempRoot));
    if (source.empty() || fs::exists(tempRoot)) return;

    HANDLE insideReadyEvent = ::CreateEventW(nullptr, TRUE, FALSE, insideReadyName.c_str());
    HANDLE outsideReadyEvent = ::CreateEventW(nullptr, TRUE, FALSE, outsideReadyName.c_str());
    EXPECT(insideReadyEvent != nullptr);
    EXPECT(outsideReadyEvent != nullptr);
    if (!insideReadyEvent || !outsideReadyEvent) {
        if (insideReadyEvent) ::CloseHandle(insideReadyEvent);
        if (outsideReadyEvent) ::CloseHandle(outsideReadyEvent);
        return;
    }

    const bool installCreated = fs::create_directories(installRoot, ec) && !ec;
    EXPECT(installCreated);
    ec.clear();
    const bool outsideCreated = fs::create_directories(outsideRoot, ec) && !ec;
    EXPECT(outsideCreated);
    const fs::path insideExecutable = installRoot / L"OmniTune.exe";
    const fs::path outsideExecutable = outsideRoot / L"OmniTune.exe";
    bool filesCopied = false;
    if (installCreated && outsideCreated) {
        const bool insideCopied = fs::copy_file(source, insideExecutable, ec) && !ec;
        EXPECT(insideCopied);
        ec.clear();
        const bool outsideCopied = fs::copy_file(source, outsideExecutable, ec) && !ec;
        EXPECT(outsideCopied);
        filesCopied = insideCopied && outsideCopied;
    }

    ChildProcess inside;
    ChildProcess outside;
    const bool insideStarted = filesCopied && startHelper(insideExecutable, insideReadyName, inside);
    EXPECT(insideStarted);
    const bool insideReady = insideStarted && waitUntilReady(insideReadyEvent, inside);
    EXPECT(insideReady);
    const bool outsideStarted = filesCopied && startHelper(outsideExecutable, outsideReadyName, outside);
    EXPECT(outsideStarted);
    const bool outsideReady = outsideStarted && waitUntilReady(outsideReadyEvent, outside);
    EXPECT(outsideReady);

    if (insideReady && outsideReady) {
        ot::setup::CloseProcessesResult result;
        std::string error;
        EXPECT(ot::setup::closeInstallProcesses(installRoot, 3000, result, error));
        EXPECT(error.empty());
        EXPECT_EQ(result.requestedClose, 1u);
        EXPECT_EQ(result.forceStopped, 0u);
        EXPECT(::WaitForSingleObject(inside.process, 5000) == WAIT_OBJECT_0);
        DWORD insideExitCode = 99;
        EXPECT(::GetExitCodeProcess(inside.process, &insideExitCode));
        EXPECT_EQ(insideExitCode, 0u);
        EXPECT(::WaitForSingleObject(outside.process, 0) == WAIT_TIMEOUT);
    }

    closeChild(inside, true);
    closeChild(outside, true);
    ::CloseHandle(insideReadyEvent);
    ::CloseHandle(outsideReadyEvent);

    const fs::path absoluteTemp = fs::absolute(fs::temp_directory_path(), ec).lexically_normal();
    const fs::path absoluteRoot = fs::absolute(tempRoot, ec).lexically_normal();
    const DWORD attributes = ::GetFileAttributesW(absoluteRoot.c_str());
    const bool safeCleanup = !ec && attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
        ot::core::isPathInside(absoluteTemp, absoluteRoot) &&
        absoluteRoot.filename().wstring().starts_with(L"omnitune-setup-process-");
    EXPECT(safeCleanup);
    if (safeCleanup) {
        fs::remove_all(absoluteRoot, ec);
        EXPECT(!ec);
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && _wcsicmp(argv[1], L"--helper") == 0) return runHelper(argv[2]);
    testClosesOnlyMatchingImagePath();
    return ottest::report("setup_process_test");
}
