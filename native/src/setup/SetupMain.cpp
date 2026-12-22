#include "core/I18n.h"
#include "core/SetupLogic.h"
#include "core/Util.h"
#include "core/Version.h"
#include "setup/SetupInstall.h"
#include "setup/SetupPayload.h"
#include "setup/SetupProcess.h"
#include "setup/SetupRegistration.h"
#include "setup/SetupWizard.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr int kMsiSuccess = 0;
constexpr int kMsiFailure = 1;
constexpr int kMsiBadCommandLine = 87;
constexpr int kMsiUserExit = 1602;
constexpr int kMsiAlreadyRunning = 1618;

std::wstring_view uninstallRegistryPath() {
#if defined(OT_SETUP_TESTING)
    return L"Software\\OmniTune\\SetupE2E\\Uninstall";
#else
    return ot::setup::kUninstallSubKey;
#endif
}

std::wstring_view runRegistryPath() {
#if defined(OT_SETUP_TESTING)
    return L"Software\\OmniTune\\SetupE2E\\Run";
#else
    return ot::setup::kRunSubKey;
#endif
}

fs::path setupTestRoot(std::string& error) {
#if defined(OT_SETUP_TESTING)
    std::wstring value(32768, L'\0');
    const DWORD length = ::GetEnvironmentVariableW(L"OMNITUNE_SETUP_TEST_ROOT", value.data(),
                                                    static_cast<DWORD>(value.size()));
    if (length == 0 || length >= value.size()) {
        error = "The isolated setup test root is missing.";
        return {};
    }
    value.resize(length);
    std::wstring temp(32768, L'\0');
    const DWORD tempLength = ::GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    if (tempLength == 0 || tempLength >= temp.size()) {
        error = "Cannot resolve the isolated setup test temp root.";
        return {};
    }
    temp.resize(tempLength);
    std::error_code ec;
    const fs::path tempRoot = fs::absolute(fs::path(temp), ec).lexically_normal();
    const fs::path root = fs::absolute(fs::path(value), ec).lexically_normal();
    const DWORD attributes = ::GetFileAttributesW(root.c_str());
    if (ec || tempRoot.empty() || root.empty() || !ot::core::isPathInside(tempRoot, root) ||
        !root.filename().wstring().starts_with(L"OmniTuneSetupE2E-") ||
        attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "The isolated setup test root failed its temp-path or reparse-point check.";
        return {};
    }
    return root;
#else
    (void)error;
    return {};
#endif
}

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

int reportFailure(const ot::core::SetupArgs& args, std::wstring_view message, int code = kMsiFailure) {
    ::OutputDebugStringW((std::wstring(L"OmniTune Setup: ") + std::wstring(message) + L"\n").c_str());
    if (!args.silent) ot::setup::showSetupNotice("OmniTune Setup", ot::core::toUtf8(message), true);
    return code;
}

bool reportSetupProgress(const ot::setup::SetupProgressFn& progress, const ot::setup::SetupCancelFn& cancelled,
                        int percent, std::wstring_view message, std::string& error) {
    if (cancelled && cancelled()) {
        error = "Operation cancelled by user.";
        return false;
    }
    if (progress && !progress(percent, message)) {
        error = "Operation cancelled by user.";
        return false;
    }
    if (cancelled && cancelled()) {
        error = "Operation cancelled by user.";
        return false;
    }
    return true;
}

fs::path defaultInstallDirectory(std::string& error) {
#if defined(OT_SETUP_TESTING)
    const fs::path root = setupTestRoot(error);
    return root.empty() ? fs::path{} : root / L"default-install";
#else
    PWSTR localAppData = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &localAppData)) ||
        !localAppData) {
        error = "Cannot resolve the current user's Local AppData folder.";
        return {};
    }
    fs::path result = fs::path(localAppData) / L"Programs" / L"OmniTune";
    ::CoTaskMemFree(localAppData);
    return result;
#endif
}

fs::path knownFolder(REFKNOWNFOLDERID folderId, std::string& error) {
#if defined(OT_SETUP_TESTING)
    const fs::path root = setupTestRoot(error);
    if (root.empty()) return {};
    if (IsEqualGUID(folderId, FOLDERID_LocalAppData)) return root / L"localappdata";
    if (IsEqualGUID(folderId, FOLDERID_Programs)) return root / L"programs";
    if (IsEqualGUID(folderId, FOLDERID_Desktop)) return root / L"desktop";
    error = "The isolated setup test requested an unsupported known folder.";
    return {};
#endif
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
    auto longNorm = [](const fs::path& path) -> fs::path {
        std::error_code ec;
        const fs::path absPath = fs::absolute(path, ec).lexically_normal();
        if (ec) return {};
        std::wstring buffer(32768, L'\0');
        const DWORD len = ::GetLongPathNameW(absPath.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len > 0 && len < buffer.size()) {
            buffer.resize(len);
            return fs::path(buffer).lexically_normal();
        }
        return absPath;
    };
    const fs::path a = longNorm(first);
    const fs::path b = longNorm(second);
    return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool registerInstalledApp(const ot::core::SetupArgs& args, const fs::path& installDirectory,
                          const std::string& version, const fs::path& previousInstall,
                          bool hadPreviousInstall, std::string& error) {
    std::error_code absEc;
    const fs::path absInstall = fs::absolute(installDirectory, absEc).lexically_normal();
    if (absEc || absInstall.empty()) {
        error = "Cannot resolve the install directory path.";
        return false;
    }
    const fs::path executable = absInstall / L"OmniTune.exe";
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
        if (!ot::setup::setAutostart(HKEY_CURRENT_USER, runRegistryPath(), true, executable, error)) return false;
    } else {
        if (!ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, runRegistryPath(), executable, error)) return false;
        if (hadPreviousInstall && !ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, runRegistryPath(),
                                                                       previousExecutable, error)) return false;
    }

    if (!ot::setup::writeUninstallRegistration(HKEY_CURRENT_USER, uninstallRegistryPath(),
                                               installDirectory, version, error)) return false;

    if (hadPreviousInstall && !sameDirectory(previousInstall, installDirectory)) {
        const bool overlaps = ot::core::isPathInside(previousInstall, installDirectory) ||
                              ot::core::isPathInside(installDirectory, previousInstall);
        std::error_code existsEc;
        if (!overlaps && fs::exists(previousExecutable, existsEc) && !existsEc) {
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
    const fs::path localRoot = knownFolder(FOLDERID_LocalAppData, error);
    if (localRoot.empty()) return false;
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
             std::string& error, fs::path& installedExe, std::string& version,
             const ot::setup::SetupProgressFn& progress, const ot::setup::SetupCancelFn& cancelled) {
    if (!reportSetupProgress(progress, cancelled, 3, ot::setup::setupText("Reading package metadata…"), error)) return false;
    ot::setup::PayloadInfo payload;
    const fs::path setupExe(executablePath());
    if (setupExe.empty() || !ot::setup::readPayloadInfo(setupExe, payload, error)) return false;

    StageDirectory staging;
    if (!reportSetupProgress(progress, cancelled, 6, ot::setup::setupText("Verifying package integrity…"), error) ||
        !staging.create(error)) return false;
    const ot::setup::SetupIoProgressFn ioProgress = [&](uint64_t done, uint64_t total, std::string_view stage) {
        const int inner = total == 0 ? 0 : static_cast<int>((done * 100) / total);
        const bool verifying = stage == "verify";
        const int percent = verifying ? 6 + (inner * 14) / 100 : 20 + (inner * 30) / 100;
        return reportSetupProgress(progress, cancelled, percent,
            ot::setup::setupText(verifying ? "Verifying package checksum…" : "Extracting OmniTune files…"), error);
    };
    if (!ot::setup::verifyAndUnpackPayload(setupExe, payload, staging.path(), error, ioProgress))
        return false;

    fs::path installDirectory;
    if (!args.dir.empty()) installDirectory = ot::core::toWide(args.dir);
    else installDirectory = defaultInstallDirectory(error);
    if (installDirectory.empty()) return false;

    if (!reportSetupProgress(progress, cancelled, 52, ot::setup::setupText("Closing OmniTune before updating…"), error)) return false;
    ot::setup::CloseProcessesResult closeResult;
    if (!ot::setup::closeInstallProcesses(installDirectory, 3000, closeResult, error)) return false;
    if (hadPreviousInstall && !sameDirectory(previousInstall, installDirectory) &&
        !ot::setup::closeInstallProcesses(previousInstall, 3000, closeResult, error)) return false;

    ot::setup::InstallFilesResult result;
    const ot::setup::SetupIoProgressFn installProgress = [&](uint64_t done, uint64_t total, std::string_view) {
        const int inner = total == 0 ? 0 : static_cast<int>((done * 100) / total);
        return reportSetupProgress(progress, cancelled, 55 + (inner * 38) / 100,
                                   ot::setup::setupText("Installing application files…"), error);
    };
    if (!ot::setup::installStagedFiles(staging.path(), installDirectory, result, error, installProgress)) return false;
    std::error_code absEc;
    const fs::path absInstall = fs::absolute(installDirectory, absEc).lexically_normal();
    if (absEc || absInstall.empty()) {
        error = "Cannot resolve the install directory path.";
        return false;
    }
    installedExe = absInstall / L"OmniTune.exe";
    version = payload.version;
    if (!result.cleanupWarning.empty()) ::OutputDebugStringW(ot::core::toWide(result.cleanupWarning).c_str());
    return true;
}

bool uninstall(const ot::core::SetupArgs& args, std::string& error, fs::path& installDirectory,
               bool& helperRemovalDeferred, const ot::setup::SetupProgressFn& progress,
               const ot::setup::SetupCancelFn& cancelled) {
    helperRemovalDeferred = false;
    if (!ot::setup::readInstallDirectory(HKEY_CURRENT_USER, uninstallRegistryPath(), installDirectory))
        installDirectory = defaultInstallDirectory(error);
    if (installDirectory.empty()) return false;

    if (!reportSetupProgress(progress, cancelled, 10, ot::setup::setupText("Closing OmniTune…"), error)) return false;
    ot::setup::CloseProcessesResult closeResult;
    if (!ot::setup::closeInstallProcesses(installDirectory, 3000, closeResult, error)) return false;

    std::size_t removed = 0;
    const fs::path currentExecutable(executablePath());
    const bool runningInstalledSetup = !currentExecutable.empty() &&
        _wcsicmp(currentExecutable.filename().c_str(), L"OmniTuneSetup.exe") == 0 &&
        sameDirectory(currentExecutable.parent_path(), installDirectory);
    const fs::path excludedHelper = runningInstalledSetup ? fs::path(L"OmniTuneSetup.exe") : fs::path{};
    if (!reportSetupProgress(progress, cancelled, 35,
                             ot::setup::setupText(args.removeData ? "Removing OmniTune and saved data…" :
                                                                          "Removing application files…"),
                             error)) return false;
    if (!ot::setup::removeOwnedInstallFiles(installDirectory, true, removed, error, excludedHelper)) return false;
    if (args.removeData && !removeUserData(installDirectory, error)) return false;

    const fs::path executable = installDirectory / L"OmniTune.exe";
    const fs::path programs = knownFolder(FOLDERID_Programs, error);
    if (programs.empty()) return false;
    const fs::path desktop = knownFolder(FOLDERID_Desktop, error);
    if (desktop.empty()) return false;
    if (!ot::setup::removeShortcutIfTargets(programs / L"OmniTune.lnk", executable, error) ||
        !ot::setup::removeShortcutIfTargets(desktop / L"OmniTune.lnk", executable, error) ||
        !ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, runRegistryPath(), executable, error)) return false;
    if (runningInstalledSetup) {
#if defined(OT_SETUP_TESTING)
        const fs::path isolatedRoot = setupTestRoot(error);
        if (isolatedRoot.empty()) return false;
        std::ofstream marker(isolatedRoot / L"deferred-helper-delete.txt", std::ios::binary | std::ios::trunc);
        marker << ot::core::toUtf8(currentExecutable.wstring());
        if (!marker.good()) {
            error = "Cannot record the isolated deferred setup-helper removal.";
            return false;
        }
#else
        bool scheduled = ::MoveFileExW(currentExecutable.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) != FALSE;
        if (!scheduled) {
            wchar_t sysDir[MAX_PATH]{};
            const UINT sysLen = ::GetSystemDirectoryW(sysDir, MAX_PATH);
            if (sysLen > 0 && sysLen < MAX_PATH) {
                const fs::path psExe = fs::path(sysDir) / L"WindowsPowerShell\\v1.0\\powershell.exe";
                ::SetEnvironmentVariableW(L"OT_DELETE_HELPER", currentExecutable.c_str());
                std::wstring cmd =
                    L"\"" + psExe.wstring() +
                    L"\" -NoProfile -NonInteractive -WindowStyle Hidden -Command "
                    L"\"Start-Sleep -Milliseconds 1200; if ($env:OT_DELETE_HELPER -and (Test-Path -LiteralPath $env:OT_DELETE_HELPER)) "
                    L"{ Remove-Item -LiteralPath $env:OT_DELETE_HELPER -Force -ErrorAction SilentlyContinue }\"";
                STARTUPINFOW si{};
                si.cb = sizeof si;
                PROCESS_INFORMATION pi{};
                if (::CreateProcessW(psExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                     CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
                    ::CloseHandle(pi.hThread);
                    ::CloseHandle(pi.hProcess);
                    scheduled = true;
                }
                ::SetEnvironmentVariableW(L"OT_DELETE_HELPER", nullptr);
            }
        }
        if (!scheduled) {
            error = "OmniTune was removed, but Windows could not schedule its running setup helper for deletion.";
            return false;
        }
#endif
        helperRemovalDeferred = true;
    }
    if (!ot::setup::removeUninstallRegistration(HKEY_CURRENT_USER, uninstallRegistryPath(), error)) return false;
    return true;
}

int runSetup() {
    const auto parsed = ot::core::parseSetupArgs(commandLineArguments());
    if (!parsed.ok) return reportFailure(parsed.args, ot::core::toWide(parsed.error), kMsiBadCommandLine);
    ot::core::SetupArgs args = parsed.args;
    if (args.help) {
        ot::setup::showSetupNotice("OmniTune Setup",
            "OmniTune Setup\n\n/S, /SILENT or /QUIET  Install or uninstall without prompts\n"
            "/D=<path>               Choose the install directory\n/DESKTOP               Create a desktop shortcut\n"
            "/NOSTARTMENU           Skip the Start menu shortcut\n/AUTOSTART              Start OmniTune when you sign in\n"
            "/LAUNCH                 Launch OmniTune after installation\n/UNINSTALL              Remove OmniTune\n"
            "/REMOVEDATA             Also remove saved settings and data\n/UPDATED                Show the update completion banner\n"
            "/LANG=<code>            Choose a language", false);
        return kMsiSuccess;
    }

    std::string error;
#if defined(OT_SETUP_TESTING)
    if (setupTestRoot(error).empty()) return reportFailure(args, ot::core::toWide(error));
#endif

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
    fs::path path;

    fs::path initialTarget;
    fs::path existingInstall;
    const bool hasExistingInstall =
        ot::setup::readInstallDirectory(HKEY_CURRENT_USER, uninstallRegistryPath(), existingInstall);
    if (args.uninstall) {
        initialTarget = hasExistingInstall ? existingInstall : defaultInstallDirectory(error);
    } else if (!args.dir.empty()) {
        initialTarget = ot::core::toWide(args.dir);
    } else {
        initialTarget = defaultInstallDirectory(error);
    }
    if (initialTarget.empty()) return reportFailure(args, ot::core::toWide(error));

    ot::setup::PayloadInfo embeddedPayload;
    {
        std::string payloadIgnoreErr;
        const fs::path selfExe(executablePath());
        if (!selfExe.empty()) (void)ot::setup::readPayloadInfo(selfExe, embeddedPayload, payloadIgnoreErr);
    }

    const auto performOperation = [&](ot::setup::SetupWizardResult& choice,
                                      const ot::setup::SetupProgressFn& progress,
                                      const ot::setup::SetupCancelFn& cancelled,
                                      std::string& operationError) {
        if (args.uninstall || choice.requestedUninstall) {
            args.uninstall = true;
            args.removeData = choice.removeData;
            bool helperRemovalDeferred = false;
            if (!uninstall(args, operationError, path, helperRemovalDeferred, progress, cancelled)) return false;
            if (helperRemovalDeferred)
                choice.completionMessage = ot::setup::setupText(
                    "OmniTune was removed. Windows will remove its setup helper after you restart.");
            return true;
        }

        args.dir = ot::core::toUtf8(choice.installDirectory.wstring());
        args.noStartMenu = !choice.startMenu;
        args.desktop = choice.desktop;
        args.autostart = choice.autostart;
        const fs::path target = args.dir.empty() ? defaultInstallDirectory(operationError)
                                                  : fs::path(ot::core::toWide(args.dir));
        if (target.empty()) return false;
        fs::path previousInstall;
        const bool hadPreviousInstall = ot::setup::readInstallDirectory(HKEY_CURRENT_USER,
                                                                         uninstallRegistryPath(),
                                                                         previousInstall);
        std::string version;
        if (!install(args, previousInstall, hadPreviousInstall, operationError, path, version,
                     progress, cancelled)) return false;
        if (!registerInstalledApp(args, path.parent_path(), version, previousInstall, hadPreviousInstall,
                                  operationError)) return false;
        if (args.launch || (!args.silent && choice.launchWhenDone)) {
            const wchar_t* launchArgs = args.updated ? L"--updated" : L"";
            const HINSTANCE launched =
                ::ShellExecuteW(nullptr, L"open", path.c_str(), launchArgs, path.parent_path().c_str(), SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(launched) <= 32) {
                const std::string msg = "OmniTune was installed, but could not be launched automatically (error " +
                                        std::to_string(reinterpret_cast<INT_PTR>(launched)) + ").";
                ::OutputDebugStringW((ot::core::toWide(msg) + L"\n").c_str());
                if (!args.silent) {
                    ot::setup::showSetupNotice("OmniTune Setup", msg, true);
                } else {
                    operationError = msg;
                    return false;
                }
            }
        }
        return true;
    };

    ot::setup::SetupWizardOptions wizardOptions;
    wizardOptions.uninstall = args.uninstall;
    wizardOptions.installDirectory = initialTarget;
    wizardOptions.startMenu = !args.noStartMenu;
    wizardOptions.desktop = args.desktop;
    wizardOptions.autostart = args.autostart;
    wizardOptions.launchWhenDone = true;
    wizardOptions.removeData = args.removeData;
    wizardOptions.alreadyInstalled = hasExistingInstall;
    wizardOptions.packageVersion = embeddedPayload.version.empty() ? std::string(OT_APP_VERSION) : embeddedPayload.version;
    wizardOptions.packageSizeBytes = embeddedPayload.unpackedSize;
    if (!args.screenshotDir.empty()) {
        wizardOptions.screenshotDirectory = ot::core::toWide(args.screenshotDir);
        const auto capture = ot::setup::runSetupWizard(wizardOptions);
        return capture.screenshotCaptured ? kMsiSuccess
            : reportFailure(args, L"Could not capture the setup wizard screenshot.");
    }

    if (!args.silent) {
        const auto choice = ot::setup::runSetupWizard(wizardOptions, performOperation);
        if (choice.cancelled || !choice.accepted) return kMsiUserExit;
        if (!choice.operationCompleted) return reportFailure(args, ot::core::toWide(choice.error));
        return kMsiSuccess;
    }

    ot::setup::SetupWizardResult choice;
    choice.installDirectory = initialTarget;
    choice.startMenu = !args.noStartMenu;
    choice.desktop = args.desktop;
    choice.autostart = args.autostart;
    choice.removeData = args.removeData;
    if (!performOperation(choice, {}, {}, error)) {
        if (error == "Operation cancelled by user.") return kMsiUserExit;
        return reportFailure(args, ot::core::toWide(error));
    }
    return kMsiSuccess;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const int result = runSetup();
    if (SUCCEEDED(com)) ::CoUninitialize();
    return result;
}
