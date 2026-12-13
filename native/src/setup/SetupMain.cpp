#include "core/I18n.h"
#include "core/SetupLogic.h"
#include "core/Util.h"
#include "setup/SetupInstall.h"
#include "setup/SetupPayload.h"
#include "setup/SetupProcess.h"
#include "setup/SetupRegistration.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr int kMsiSuccess = 0;
constexpr int kMsiFailure = 1;
constexpr int kMsiBadCommandLine = 87;
constexpr int kMsiUserExit = 1602;
constexpr int kMsiAlreadyRunning = 1618;

std::wstring executablePath() {
    std::wstring path(32768, L'\0');
    const DWORD count = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (count == 0 || count >= path.size()) return {};
    path.resize(count);
    return path;
}

std::vector<std::string> commandLineArguments() {
    std::vector<std::string> result;
    int count = 0;
    LPWSTR* arguments = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    if (!arguments) return result;
    for (int index = 1; index < count; ++index) result.push_back(ot::core::toUtf8(arguments[index]));
    ::LocalFree(arguments);
    return result;
}

void showMessage(std::wstring_view message, const wchar_t* title, UINT flags = MB_OK | MB_ICONINFORMATION) {
    ::MessageBoxW(nullptr, std::wstring(message).c_str(), title, flags | MB_SETFOREGROUND);
}

int reportFailure(const ot::core::SetupArgs& args, std::wstring_view message, int code = kMsiFailure) {
    ::OutputDebugStringW((std::wstring(L"OmniTune Setup: ") + std::wstring(message) + L"\n").c_str());
    if (!args.silent) showMessage(message, L"OmniTune Setup", MB_OK | MB_ICONERROR);
    return code;
}

fs::path defaultInstallDirectory(std::string& error) {
    PWSTR localAppData = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &localAppData)) ||
        !localAppData) {
        error = "Cannot resolve the current user's Local AppData folder.";
        return {};
    }
    fs::path result = fs::path(localAppData) / L"Programs" / L"OmniTune";
    ::CoTaskMemFree(localAppData);
    return result;
}

fs::path knownFolder(REFKNOWNFOLDERID folderId, std::string& error) {
    PWSTR path = nullptr;
    if (FAILED(::SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &path)) || !path) {
        error = "Cannot resolve a Windows user folder.";
        return {};
    }
    fs::path result(path);
    ::CoTaskMemFree(path);
    return result;
}

bool sameDirectory(const fs::path& first, const fs::path& second) {
    std::error_code ec;
    const fs::path a = fs::absolute(first, ec).lexically_normal();
    if (ec) return false;
    const fs::path b = fs::absolute(second, ec).lexically_normal();
    return !ec && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool registerInstalledApp(const ot::core::SetupArgs& args, const fs::path& installDirectory,
                          const std::string& version, const fs::path& previousInstall,
                          bool hadPreviousInstall, std::string& error) {
    const fs::path executable = fs::absolute(installDirectory).lexically_normal() / L"OmniTune.exe";
    const fs::path previousExecutable = previousInstall / L"OmniTune.exe";
    const fs::path programs = knownFolder(FOLDERID_Programs, error);
    if (programs.empty()) return false;
    const fs::path startMenuShortcut = programs / L"OmniTune.lnk";
    const fs::path desktop = knownFolder(FOLDERID_Desktop, error);
    if (desktop.empty()) return false;
    const fs::path desktopShortcut = desktop / L"OmniTune.lnk";

    if (args.noStartMenu) {
        if (hadPreviousInstall &&
            !ot::setup::removeShortcutIfTargets(startMenuShortcut, previousExecutable, error)) return false;
        if (!ot::setup::removeShortcutIfTargets(startMenuShortcut, executable, error)) return false;
    } else if (!ot::setup::createShortcut(startMenuShortcut, executable, error)) {
        return false;
    }

    if (args.desktop) {
        if (!ot::setup::createShortcut(desktopShortcut, executable, error)) return false;
    } else {
        if (hadPreviousInstall &&
            !ot::setup::removeShortcutIfTargets(desktopShortcut, previousExecutable, error)) return false;
        if (!ot::setup::removeShortcutIfTargets(desktopShortcut, executable, error)) return false;
    }

    if (args.autostart) {
        if (!ot::setup::setAutostart(HKEY_CURRENT_USER, ot::setup::kRunSubKey, true, executable, error)) return false;
    } else {
        if (!ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, ot::setup::kRunSubKey, executable, error)) return false;
        if (hadPreviousInstall && !ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, ot::setup::kRunSubKey,
                                                                       previousExecutable, error)) return false;
    }

    if (!ot::setup::writeUninstallRegistration(HKEY_CURRENT_USER, ot::setup::kUninstallSubKey,
                                               installDirectory, version, error)) return false;

    if (hadPreviousInstall && !sameDirectory(previousInstall, installDirectory)) {
        const bool overlaps = ot::core::isPathInside(previousInstall, installDirectory) ||
                              ot::core::isPathInside(installDirectory, previousInstall);
        if (!overlaps && fs::exists(previousExecutable)) {
            std::size_t removed = 0;
            std::string cleanupError;
            if (!ot::setup::removeOwnedInstallFiles(previousInstall, true, removed, cleanupError)) {
                ::OutputDebugStringW((L"OmniTune Setup left old install files: " + ot::core::toWide(cleanupError) +
                                      L"\n").c_str());
            }
        }
    }
    return true;
}

class StageDirectory final {
public:
    bool create(std::string& error) {
        std::wstring temp(32768, L'\0');
        const DWORD length = ::GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
        if (length == 0 || length >= temp.size()) {
            error = "Cannot resolve the temporary directory.";
            return false;
        }
        temp.resize(length);
        _tempRoot = fs::path(temp).lexically_normal();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            _path = _tempRoot / (L"OmniTuneSetupStage-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
                                 std::to_wstring(attempt));
            if (::CreateDirectoryW(_path.c_str(), nullptr)) return true;
            if (::GetLastError() != ERROR_ALREADY_EXISTS) break;
        }
        error = "Cannot create a private setup staging directory.";
        return false;
    }

    ~StageDirectory() {
        if (_path.empty()) return;
        std::error_code ec;
        const fs::path absoluteTemp = fs::absolute(_tempRoot, ec).lexically_normal();
        if (ec) return;
        const fs::path absoluteStage = fs::absolute(_path, ec).lexically_normal();
        if (ec || !ot::core::isPathInside(absoluteTemp, absoluteStage) ||
            !absoluteStage.filename().wstring().starts_with(L"OmniTuneSetupStage-") ||
            isReparsePoint(absoluteStage)) return;
        fs::remove_all(absoluteStage, ec);
    }

    const fs::path& path() const { return _path; }

private:
    static bool isReparsePoint(const fs::path& path) {
        const DWORD attributes = ::GetFileAttributesW(path.c_str());
        return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    }

    fs::path _tempRoot;
    fs::path _path;
};

bool removeUserData(const fs::path& installDirectory, std::string& error) {
    PWSTR localAppData = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &localAppData)) ||
        !localAppData) {
        error = "Cannot resolve the current user's Local AppData folder.";
        return false;
    }
    const fs::path localRoot(localAppData);
    ::CoTaskMemFree(localAppData);
    const fs::path dataDirectory = (localRoot / L"OmniTune").lexically_normal();
    std::error_code ec;
    const fs::path absoluteLocal = fs::absolute(localRoot, ec).lexically_normal();
    if (ec) {
        error = "Cannot resolve the current user's data directory.";
        return false;
    }
    const fs::path absoluteData = fs::absolute(dataDirectory, ec).lexically_normal();
    if (ec || !ot::core::isPathInside(absoluteLocal, absoluteData) ||
        _wcsicmp(absoluteData.filename().c_str(), L"OmniTune") != 0) {
        error = "User data path failed its safety check.";
        return false;
    }
    const fs::path absoluteInstall = fs::absolute(installDirectory, ec).lexically_normal();
    if (ec || _wcsicmp(absoluteInstall.c_str(), absoluteData.c_str()) == 0 ||
        ot::core::isPathInside(absoluteData, absoluteInstall)) {
        error = "Install directory overlaps the user data directory; user data was kept.";
        return false;
    }
    const DWORD attributes = ::GetFileAttributesW(absoluteData.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD lastError = ::GetLastError();
        if (lastError == ERROR_FILE_NOT_FOUND || lastError == ERROR_PATH_NOT_FOUND) return true;
        error = "Cannot inspect the user data directory.";
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = "User data path is not a regular directory; user data was kept.";
        return false;
    }
    fs::remove_all(absoluteData, ec);
    if (ec) {
        error = "Cannot remove all of the current user's OmniTune data.";
        return false;
    }
    return true;
}

bool install(const ot::core::SetupArgs& args, const fs::path& previousInstall, bool hadPreviousInstall,
             std::string& error, fs::path& installedExe, std::string& version) {
    ot::setup::PayloadInfo payload;
    const fs::path setupExe(executablePath());
    if (setupExe.empty() || !ot::setup::readPayloadInfo(setupExe, payload, error)) return false;

    StageDirectory staging;
    if (!staging.create(error) || !ot::setup::verifyAndUnpackPayload(setupExe, payload, staging.path(), error))
        return false;

    fs::path installDirectory;
    if (!args.dir.empty()) installDirectory = ot::core::toWide(args.dir);
    else installDirectory = defaultInstallDirectory(error);
    if (installDirectory.empty()) return false;

    ot::setup::CloseProcessesResult closeResult;
    if (!ot::setup::closeInstallProcesses(installDirectory, 3000, closeResult, error)) return false;
    if (hadPreviousInstall && !sameDirectory(previousInstall, installDirectory) &&
        !ot::setup::closeInstallProcesses(previousInstall, 3000, closeResult, error)) return false;

    ot::setup::InstallFilesResult result;
    if (!ot::setup::installStagedFiles(staging.path(), installDirectory, result, error)) return false;
    installedExe = fs::absolute(installDirectory).lexically_normal() / L"OmniTune.exe";
    version = payload.version;
    if (!result.cleanupWarning.empty()) ::OutputDebugStringW(ot::core::toWide(result.cleanupWarning).c_str());
    return true;
}

bool uninstall(const ot::core::SetupArgs& args, std::string& error, fs::path& installDirectory,
               bool& helperRemovalDeferred) {
    helperRemovalDeferred = false;
    if (!ot::setup::readInstallDirectory(HKEY_CURRENT_USER, ot::setup::kUninstallSubKey, installDirectory))
        installDirectory = defaultInstallDirectory(error);
    if (installDirectory.empty()) return false;

    if (!args.silent) {
        const wchar_t* prompt = args.removeData
                                    ? L"Uninstall OmniTune and remove its saved settings and data?"
                                    : L"Uninstall OmniTune? Your saved settings and data will be kept.";
        const int choice = ::MessageBoxW(nullptr, prompt, L"OmniTune Setup", MB_YESNO | MB_ICONQUESTION |
                                                                        MB_DEFBUTTON2 | MB_SETFOREGROUND);
        if (choice != IDYES) {
            error = "Uninstall was cancelled.";
            return false;
        }
    }

    ot::setup::CloseProcessesResult closeResult;
    if (!ot::setup::closeInstallProcesses(installDirectory, 3000, closeResult, error)) return false;

    std::size_t removed = 0;
    const fs::path currentExecutable(executablePath());
    const bool runningInstalledSetup = !currentExecutable.empty() &&
        _wcsicmp(currentExecutable.filename().c_str(), L"OmniTuneSetup.exe") == 0 &&
        sameDirectory(currentExecutable.parent_path(), installDirectory);
    const fs::path excludedHelper = runningInstalledSetup ? fs::path(L"OmniTuneSetup.exe") : fs::path{};
    if (!ot::setup::removeOwnedInstallFiles(installDirectory, true, removed, error, excludedHelper)) return false;
    if (args.removeData && !removeUserData(installDirectory, error)) return false;

    const fs::path executable = installDirectory / L"OmniTune.exe";
    const fs::path programs = knownFolder(FOLDERID_Programs, error);
    if (programs.empty()) return false;
    const fs::path desktop = knownFolder(FOLDERID_Desktop, error);
    if (desktop.empty()) return false;
    if (!ot::setup::removeShortcutIfTargets(programs / L"OmniTune.lnk", executable, error) ||
        !ot::setup::removeShortcutIfTargets(desktop / L"OmniTune.lnk", executable, error) ||
        !ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, ot::setup::kRunSubKey, executable, error)) return false;
    if (runningInstalledSetup) {
        if (!::MoveFileExW(currentExecutable.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) {
            error = "OmniTune was removed, but Windows could not schedule its running setup helper for deletion.";
            return false;
        }
        helperRemovalDeferred = true;
    }
    if (!ot::setup::removeUninstallRegistration(HKEY_CURRENT_USER, ot::setup::kUninstallSubKey, error)) return false;
    return true;
}

int runSetup() {
    const auto parsed = ot::core::parseSetupArgs(commandLineArguments());
    if (!parsed.ok) return reportFailure(parsed.args, ot::core::toWide(parsed.error), kMsiBadCommandLine);
    const ot::core::SetupArgs& args = parsed.args;
    if (args.help) {
        showMessage(L"OmniTune Setup\n\n/S, /SILENT or /QUIET  Install or uninstall without prompts\n"
                    L"/D=<path>               Choose the install directory\n/DESKTOP               Create a desktop shortcut\n"
                    L"/NOSTARTMENU           Skip the Start menu shortcut\n/AUTOSTART              Start OmniTune when you sign in\n"
                    L"/LAUNCH                 Launch OmniTune after installation\n/UNINSTALL              Remove OmniTune\n"
                    L"/REMOVEDATA             Also remove saved settings and data\n/LANG=<code>            Choose a language",
                    L"OmniTune Setup");
        return kMsiSuccess;
    }

    if (!args.screenshotDir.empty())
        return reportFailure(args, L"Setup screenshot capture is not available until the installer window is enabled.");

    HANDLE mutex = ::CreateMutexW(nullptr, TRUE, L"Local\\OmniTune.Setup");
    if (!mutex) return reportFailure(args, L"Cannot create the OmniTune Setup mutex.");
    if (::GetLastError() == ERROR_ALREADY_EXISTS) {
        ::CloseHandle(mutex);
        return kMsiAlreadyRunning;
    }

    struct MutexCloser {
        HANDLE handle;
        ~MutexCloser() { if (handle) ::CloseHandle(handle); }
    } closeMutex{mutex};

    ot::core::I18n::get().loadEmbedded(args.lang);
    std::string error;
    fs::path path;
    if (args.uninstall) {
        bool helperRemovalDeferred = false;
        if (!uninstall(args, error, path, helperRemovalDeferred)) {
            if (!args.silent && error == "Uninstall was cancelled.") return kMsiUserExit;
            return reportFailure(args, ot::core::toWide(error));
        }
        if (!args.silent) {
            const wchar_t* message = helperRemovalDeferred
                ? L"OmniTune was uninstalled. Windows will remove the setup helper after you restart."
                : L"OmniTune was uninstalled.";
            showMessage(message, L"OmniTune Setup");
        }
        return kMsiSuccess;
    }

    fs::path target = args.dir.empty() ? defaultInstallDirectory(error) : fs::path(ot::core::toWide(args.dir));
    if (target.empty()) return reportFailure(args, ot::core::toWide(error));
    if (!args.silent) {
        const std::wstring prompt = L"Install OmniTune for this user at:\n\n" + target.wstring() + L"?";
        const int choice = ::MessageBoxW(nullptr, prompt.c_str(), L"OmniTune Setup", MB_YESNO | MB_ICONQUESTION |
                                                                           MB_DEFBUTTON2 | MB_SETFOREGROUND);
        if (choice != IDYES) return kMsiUserExit;
    }
    fs::path previousInstall;
    const bool hadPreviousInstall = ot::setup::readInstallDirectory(HKEY_CURRENT_USER, ot::setup::kUninstallSubKey,
                                                                    previousInstall);
    std::string version;
    if (!install(args, previousInstall, hadPreviousInstall, error, path, version))
        return reportFailure(args, ot::core::toWide(error));
    if (!registerInstalledApp(args, path.parent_path(), version, previousInstall, hadPreviousInstall, error))
        return reportFailure(args, ot::core::toWide(error));
    if (!args.silent) showMessage(L"OmniTune was installed successfully.", L"OmniTune Setup");
    if (args.launch) ::ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, path.parent_path().c_str(), SW_SHOWNORMAL);
    return kMsiSuccess;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const int result = runSetup();
    if (SUCCEEDED(com)) ::CoUninitialize();
    return result;
}
