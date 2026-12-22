#include "setup/SetupRegistration.h"
#include "core/AppPaths.h"
#include "core/Version.h"

#include <windows.h>
#include <shobjidl.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

namespace ot::setup {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring quotedExecutable(const fs::path& executable) {
    return L"\"" + executable.wstring() + L"\"";
}

bool readStringValue(HKEY root, std::wstring_view subKey, const wchar_t* name, std::wstring& value) {
    const std::wstring keyName(subKey);
    DWORD type = 0;
    DWORD bytes = 0;
    if (::RegGetValueW(root, keyName.c_str(), name, RRF_RT_REG_SZ, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes > 1u << 20) return false;
    std::wstring buffer((bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t), L'\0');
    bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    if (::RegGetValueW(root, keyName.c_str(), name, RRF_RT_REG_SZ, &type, buffer.data(), &bytes) != ERROR_SUCCESS)
        return false;
    buffer.resize(wcsnlen_s(buffer.data(), buffer.size()));
    value = std::move(buffer);
    return true;
}

bool writeString(HKEY key, const wchar_t* name, std::wstring_view value) {
    const std::wstring terminated(value);
    const DWORD bytes = static_cast<DWORD>((terminated.size() + 1) * sizeof(wchar_t));
    return ::RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(terminated.c_str()), bytes) ==
           ERROR_SUCCESS;
}

bool writeDword(HKEY key, const wchar_t* name, DWORD value) {
    return ::RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value)) ==
           ERROR_SUCCESS;
}

DWORD estimatedSizeKb(const fs::path& root) {
    uint64_t total = 0;
    std::error_code ec;
    if (fs::is_directory(root, ec) && !ec) {
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec; it.increment(ec)) {
            const DWORD attributes = ::GetFileAttributesW(it->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) continue;
            if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) it.disable_recursion_pending();
                continue;
            }
            if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            const uint64_t size = it->file_size(ec);
            if (ec) { ec.clear(); continue; }
            if (size > (std::numeric_limits<uint64_t>::max)() - total) {
                total = (std::numeric_limits<uint64_t>::max)();
                break;
            }
            total += size;
        }
    }
    const uint64_t kb = (std::max<uint64_t>)(1024, total / 1024);
    return static_cast<DWORD>((std::min<uint64_t>)(kb, (std::numeric_limits<DWORD>::max)()));
}

fs::path normalizedAbsolute(const fs::path& path) {
    std::error_code ec;
    const fs::path result = fs::absolute(path, ec).lexically_normal();
    return ec ? fs::path{} : result;
}

fs::path resolveLongNormalized(const fs::path& path) {
    const fs::path result = normalizedAbsolute(path);
    if (result.empty()) return {};
    auto toLong = [](const fs::path& candidate) -> fs::path {
        std::wstring buffer(32768, L'\0');
        const DWORD len = ::GetLongPathNameW(candidate.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len > 0 && len < buffer.size()) {
            buffer.resize(len);
            return fs::path(buffer).lexically_normal();
        }
        return {};
    };
    if (const fs::path fullLong = toLong(result); !fullLong.empty()) return fullLong;
    fs::path probe = result;
    std::vector<fs::path> suffix;
    while (probe.has_parent_path() && probe != probe.parent_path()) {
        suffix.push_back(probe.filename());
        probe = probe.parent_path();
        if (const fs::path baseLong = toLong(probe); !baseLong.empty()) {
            fs::path resolved = baseLong;
            for (auto it = suffix.rbegin(); it != suffix.rend(); ++it) resolved /= *it;
            return resolved.lexically_normal();
        }
    }
    return result;
}

bool equalPath(const fs::path& first, const fs::path& second) {
    const fs::path a = resolveLongNormalized(first);
    const fs::path b = resolveLongNormalized(second);
    return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool runValueTargets(std::wstring_view command, const fs::path& executable) {
    while (!command.empty() && iswspace(command.front())) command.remove_prefix(1);
    std::wstring_view target;
    if (!command.empty() && command.front() == L'"') {
        command.remove_prefix(1);
        const std::size_t closing = command.find(L'"');
        if (closing == std::wstring_view::npos) return false;
        target = command.substr(0, closing);
    } else {
        const std::size_t end = command.find_first_of(L" \t");
        target = command.substr(0, end);
    }
    return !target.empty() && equalPath(fs::path(target), executable);
}

bool equalsInsensitive(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() &&
           ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
               CSTR_EQUAL;
}

bool isGuardedSandboxHkcuKey(HKEY root, std::wstring_view subKey) {
    return root == HKEY_CURRENT_USER && ot::core::AppPaths::isSandboxDataDir() &&
           (equalsInsensitive(subKey, kUninstallSubKey) || equalsInsensitive(subKey, kRunSubKey));
}

bool removeRunValue(HKEY root, std::wstring_view subKey, std::string& error) {
    const std::wstring keyName(subKey);
    HKEY key = nullptr;
    const LSTATUS opened = ::RegOpenKeyExW(root, keyName.c_str(), 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) {
        error = "Cannot open the current user's startup registry key.";
        return false;
    }
    const LSTATUS deleted = ::RegDeleteValueW(key, L"OmniTune");
    ::RegCloseKey(key);
    if (deleted == ERROR_SUCCESS || deleted == ERROR_FILE_NOT_FOUND) return true;
    error = "Cannot remove the OmniTune startup registry value.";
    return false;
}

} // namespace

bool readInstallDirectory(HKEY root, std::wstring_view subKey, fs::path& installDirectory) {
    std::wstring value;
    if (!readStringValue(root, subKey, L"InstallLocation", value) || value.empty()) return false;
    installDirectory = fs::path(value).lexically_normal();
    return true;
}

bool writeUninstallRegistration(HKEY root, std::wstring_view subKey, const fs::path& installDirectory,
                                std::string_view version, std::string& error) {
    error.clear();
    if (isGuardedSandboxHkcuKey(root, subKey)) return true;
    const fs::path normalizedInstall = normalizedAbsolute(installDirectory);
    if (normalizedInstall.empty()) {
        error = "Cannot resolve the install directory for registration.";
        return false;
    }
    const fs::path executable = normalizedInstall / L"OmniTune.exe";
    const fs::path setupExecutable = normalizedInstall / L"OmniTuneSetup.exe";
    const std::wstring keyName(subKey);
    HKEY key = nullptr;
    DWORD disposition = 0;
    if (::RegCreateKeyExW(root, keyName.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, &disposition) !=
        ERROR_SUCCESS) {
        error = "Cannot create the current user's uninstall registry key.";
        return false;
    }

    const std::wstring versionWide = [&] {
        if (version.empty()) return std::wstring(OT_APP_VERSION_WIDE);
        const int count = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, version.data(),
                                                static_cast<int>(version.size()), nullptr, 0);
        if (count <= 0) return std::wstring{};
        std::wstring converted(static_cast<std::size_t>(count), L'\0');
        if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, version.data(),
                                  static_cast<int>(version.size()), converted.data(), count) != count) return std::wstring{};
        return converted;
    }();
    const std::wstring icon = executable.wstring() + L",0";
    const std::wstring uninstall = quotedExecutable(setupExecutable) + L" /UNINSTALL";
    const std::wstring quietUninstall = uninstall + L" /S";
    const bool success = !versionWide.empty() && writeString(key, L"DisplayName", L"OmniTune") &&
                         writeString(key, L"DisplayVersion", versionWide) &&
                         writeString(key, L"Publisher", L"OmniTune") && writeString(key, L"DisplayIcon", icon) &&
                         writeString(key, L"InstallLocation", normalizedInstall.wstring()) &&
                         writeString(key, L"UninstallString", uninstall) &&
                         writeString(key, L"QuietUninstallString", quietUninstall) &&
                         writeDword(key, L"EstimatedSize", estimatedSizeKb(normalizedInstall)) &&
                         writeDword(key, L"NoModify", 1) && writeDword(key, L"NoRepair", 1);
    ::RegCloseKey(key);
    if (!success) error = "Cannot write the current user's uninstall registration.";
    return success;
}

bool removeUninstallRegistration(HKEY root, std::wstring_view subKey, std::string& error) {
    error.clear();
    if (isGuardedSandboxHkcuKey(root, subKey)) return true;
    const std::wstring keyName(subKey);
    const LSTATUS status = ::RegDeleteTreeW(root, keyName.c_str());
    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return true;
    error = "Cannot remove the current user's uninstall registration.";
    return false;
}

bool setAutostart(HKEY root, std::wstring_view runSubKey, bool enabled, const fs::path& executable,
                  std::string& error) {
    error.clear();
    if (isGuardedSandboxHkcuKey(root, runSubKey)) return true;
    if (!enabled) return removeAutostartIfTargets(root, runSubKey, executable, error);

    const std::wstring keyName(runSubKey);
    HKEY key = nullptr;
    if (::RegCreateKeyExW(root, keyName.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        error = "Cannot open the current user's startup registry key.";
        return false;
    }
    const std::wstring command = quotedExecutable(executable) + L" --autostart";
    const bool success = writeString(key, L"OmniTune", command);
    ::RegCloseKey(key);
    if (!success) error = "Cannot save OmniTune's startup registry value.";
    return success;
}

bool removeAutostartIfTargets(HKEY root, std::wstring_view runSubKey, const fs::path& executable,
                              std::string& error) {
    error.clear();
    if (isGuardedSandboxHkcuKey(root, runSubKey)) return true;
    std::wstring command;
    if (!readStringValue(root, runSubKey, L"OmniTune", command) || !runValueTargets(command, executable)) return true;
    return removeRunValue(root, runSubKey, error);
}

bool createShortcut(const fs::path& shortcutPath, const fs::path& executable, std::string& error) {
    error.clear();
    ComPtr<IShellLinkW> link;
    HRESULT hr = ::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()));
    if (FAILED(hr) || FAILED(link->SetPath(executable.c_str())) ||
        FAILED(link->SetWorkingDirectory(executable.parent_path().c_str())) ||
        FAILED(link->SetDescription(L"OmniTune Music Player")) || FAILED(link->SetIconLocation(executable.c_str(), 0))) {
        error = "Cannot create an OmniTune shortcut.";
        return false;
    }

    ComPtr<IPropertyStore> properties;
    hr = link.As(&properties);
    if (FAILED(hr)) {
        error = "Cannot set the OmniTune shortcut application identity.";
        return false;
    }
    const PROPERTYKEY appIdKey{{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
    PROPVARIANT appId;
    ::PropVariantInit(&appId);
    hr = ::InitPropVariantFromString(kAppUserModelId, &appId);
    if (SUCCEEDED(hr)) hr = properties->SetValue(appIdKey, appId);
    if (SUCCEEDED(hr)) hr = properties->Commit();
    ::PropVariantClear(&appId);
    if (FAILED(hr)) {
        error = "Cannot save the OmniTune shortcut application identity.";
        return false;
    }

    std::error_code ec;
    fs::create_directories(shortcutPath.parent_path(), ec);
    if (ec) {
        error = "Cannot create the shortcut directory.";
        return false;
    }
    ComPtr<IPersistFile> persisted;
    if (FAILED(link.As(&persisted)) || FAILED(persisted->Save(shortcutPath.c_str(), TRUE))) {
        error = "Cannot save the OmniTune shortcut.";
        return false;
    }
    return true;
}

bool shortcutTargets(const fs::path& shortcutPath, const fs::path& executable) {
    ComPtr<IShellLinkW> link;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()))))
        return false;
    ComPtr<IPersistFile> persisted;
    if (FAILED(link.As(&persisted)) || FAILED(persisted->Load(shortcutPath.c_str(), STGM_READ))) return false;
    std::array<wchar_t, 32768> target{};
    if (FAILED(link->GetPath(target.data(), static_cast<int>(target.size()), nullptr, SLGP_RAWPATH))) return false;
    return equalPath(fs::path(target.data()), executable);
}

bool removeShortcutIfTargets(const fs::path& shortcutPath, const fs::path& executable, std::string& error) {
    error.clear();
    std::error_code ec;
    if (!fs::exists(shortcutPath, ec)) return !ec;
    if (ec || !shortcutTargets(shortcutPath, executable)) return !ec;
    if (!fs::remove(shortcutPath, ec) || ec) {
        error = "Cannot remove an OmniTune shortcut.";
        return false;
    }
    return true;
}

} // namespace ot::setup
