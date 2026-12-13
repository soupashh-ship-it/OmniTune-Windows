#include "setup/SetupProcess.h"

#include <tlhelp32.h>

#include <utility>
#include <vector>

namespace ot::setup {
namespace {

struct ProcessHandle {
    HANDLE value = nullptr;

    ProcessHandle() = default;
    explicit ProcessHandle(HANDLE handle) : value(handle) {}
    ~ProcessHandle() { if (value) ::CloseHandle(value); }
    ProcessHandle(const ProcessHandle&) = delete;
    ProcessHandle& operator=(const ProcessHandle&) = delete;
    ProcessHandle(ProcessHandle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    ProcessHandle& operator=(ProcessHandle&& other) noexcept {
        if (this == &other) return *this;
        if (value) ::CloseHandle(value);
        value = std::exchange(other.value, nullptr);
        return *this;
    }
};

struct VerifiedProcess {
    DWORD processId = 0;
    ProcessHandle handle;
};

bool normalizedPath(const fs::path& input, fs::path& output) {
    std::error_code ec;
    output = fs::weakly_canonical(input, ec);
    if (ec) return false;
    output.make_preferred();
    return true;
}

bool samePath(const fs::path& first, const fs::path& second) {
    std::wstring left = first.native();
    std::wstring right = second.native();
    for (wchar_t& character : left) if (character == L'/') character = L'\\';
    for (wchar_t& character : right) if (character == L'/') character = L'\\';
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool processImagePath(HANDLE process, fs::path& path) {
    std::wstring image(32768, L'\0');
    DWORD length = static_cast<DWORD>(image.size());
    if (!::QueryFullProcessImageNameW(process, 0, image.data(), &length) || length == 0 || length >= image.size())
        return false;
    image.resize(length);
    return normalizedPath(fs::path(image), path);
}

struct WindowCloseContext {
    DWORD processId;
    bool posted = false;
};

BOOL CALLBACK closeProcessWindow(HWND window, LPARAM parameter) {
    auto* context = reinterpret_cast<WindowCloseContext*>(parameter);
    DWORD processId = 0;
    ::GetWindowThreadProcessId(window, &processId);
    if (processId == context->processId && ::PostMessageW(window, WM_CLOSE, 0, 0)) context->posted = true;
    return TRUE;
}

void postThreadQuit(DWORD processId) {
    HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;

    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (::Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == processId) ::PostThreadMessageW(entry.th32ThreadID, WM_QUIT, 0, 0);
            entry.dwSize = sizeof(entry);
        } while (::Thread32Next(snapshot, &entry));
    }
    ::CloseHandle(snapshot);
}

} // namespace

bool closeInstallProcesses(const fs::path& installDirectory, DWORD gracefulWaitMs,
                           CloseProcessesResult& result, std::string& error) {
    result = {};
    fs::path installRoot;
    if (installDirectory.empty() || !normalizedPath(installDirectory, installRoot)) {
        error = "Cannot resolve the install directory before closing OmniTune.";
        return false;
    }
    fs::path expectedImage;
    if (!normalizedPath(installRoot / L"OmniTune.exe", expectedImage)) {
        error = "Cannot resolve the installed OmniTune executable path.";
        return false;
    }

    HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        error = "Cannot enumerate running processes before changing the installation.";
        return false;
    }

    std::vector<VerifiedProcess> matches;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (::Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"OmniTune.exe") == 0 &&
                entry.th32ProcessID != ::GetCurrentProcessId()) {
                HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
                                               FALSE, entry.th32ProcessID);
                if (process) {
                    fs::path image;
                    if (processImagePath(process, image) && samePath(image, expectedImage))
                        matches.push_back(VerifiedProcess{entry.th32ProcessID, ProcessHandle(process)});
                    else
                        ::CloseHandle(process);
                }
            }
            entry.dwSize = sizeof(entry);
        } while (::Process32NextW(snapshot, &entry));
    }
    ::CloseHandle(snapshot);

    for (const VerifiedProcess& process : matches) {
        WindowCloseContext context{process.processId};
        ::EnumWindows(closeProcessWindow, reinterpret_cast<LPARAM>(&context));
        if (!context.posted) postThreadQuit(process.processId);
        ++result.requestedClose;
    }

    const ULONGLONG closeDeadline = ::GetTickCount64() + gracefulWaitMs;
    for (const VerifiedProcess& process : matches) {
        const ULONGLONG now = ::GetTickCount64();
        const DWORD remaining = now >= closeDeadline ? 0 : static_cast<DWORD>(closeDeadline - now);
        const DWORD wait = ::WaitForSingleObject(process.handle.value, remaining);
        if (wait == WAIT_OBJECT_0) continue;
        if (wait != WAIT_TIMEOUT) {
            error = "Cannot wait for a running OmniTune process to close.";
            return false;
        }
        if (!::TerminateProcess(process.handle.value, 1)) {
            if (::WaitForSingleObject(process.handle.value, 0) == WAIT_OBJECT_0) continue;
            error = "A running OmniTune process could not be stopped before changing the installation.";
            return false;
        }
        ++result.forceStopped;
        if (::WaitForSingleObject(process.handle.value, 5000) != WAIT_OBJECT_0) {
            error = "A forced OmniTune process stop did not complete.";
            return false;
        }
    }
    return true;
}

} // namespace ot::setup
