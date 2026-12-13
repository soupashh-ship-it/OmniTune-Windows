#include "setup/SetupRegistration.h"
#include "core/SetupLogic.h"
#include "TestHarness.h"

#include <windows.h>
#include <propvarutil.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

bool registryString(const std::wstring& keyName, const wchar_t* valueName, std::wstring& value) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (::RegGetValueW(HKEY_CURRENT_USER, keyName.c_str(), valueName, RRF_RT_REG_SZ, &type, nullptr, &bytes) !=
        ERROR_SUCCESS) return false;
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    if (::RegGetValueW(HKEY_CURRENT_USER, keyName.c_str(), valueName, RRF_RT_REG_SZ, &type, buffer.data(), &bytes) !=
        ERROR_SUCCESS) return false;
    buffer.resize(wcsnlen_s(buffer.data(), buffer.size()));
    value = std::move(buffer);
    return true;
}

bool hasExpectedAppId(const fs::path& shortcutPath) {
    ComPtr<IShellLinkW> link;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()))))
        return false;
    ComPtr<IPersistFile> persisted;
    if (FAILED(link.As(&persisted)) || FAILED(persisted->Load(shortcutPath.c_str(), STGM_READ))) return false;
    ComPtr<IPropertyStore> properties;
    if (FAILED(link.As(&properties))) return false;
    const PROPERTYKEY appIdKey{{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
    PROPVARIANT value;
    ::PropVariantInit(&value);
    const HRESULT hr = properties->GetValue(appIdKey, &value);
    const bool matches = SUCCEEDED(hr) && value.vt == VT_LPWSTR && value.pwszVal &&
                         _wcsicmp(value.pwszVal, ot::setup::kAppUserModelId) == 0;
    ::PropVariantClear(&value);
    return matches;
}

void testRegistryAndShortcuts() {
    const std::wstring testKey = L"Software\\OmniTune\\SetupTests\\" + std::to_wstring(::GetCurrentProcessId());
    const std::wstring uninstallKey = testKey + L"\\Uninstall";
    const std::wstring runKey = testKey + L"\\Run";
    const fs::path tempRoot = fs::temp_directory_path() /
        (L"omnitune-setup-registration-" + std::to_wstring(::GetCurrentProcessId()));
    const fs::path install = tempRoot / L"Programs" / L"OmniTune";
    const fs::path executable = install / L"OmniTune.exe";
    const fs::path alternateExecutable = tempRoot / L"Other" / L"OmniTune.exe";
    const fs::path shortcut = tempRoot / L"Shortcuts" / L"OmniTune.lnk";

    std::error_code ec;
    EXPECT(!fs::exists(tempRoot));
    if (fs::exists(tempRoot)) return;
    fs::create_directories(install, ec);
    EXPECT(!ec);
    fs::create_directories(alternateExecutable.parent_path(), ec);
    EXPECT(!ec);
    {
        std::ofstream output(executable, std::ios::binary | std::ios::trunc);
        output << "MZ OmniTune";
        EXPECT(output.good());
    }
    {
        std::ofstream output(alternateExecutable, std::ios::binary | std::ios::trunc);
        output << "MZ Other";
        EXPECT(output.good());
    }

    std::string error;
    EXPECT(ot::setup::writeUninstallRegistration(HKEY_CURRENT_USER, uninstallKey, install, "0.4.2", error));
    EXPECT(error.empty());
    fs::path storedInstall;
    EXPECT(ot::setup::readInstallDirectory(HKEY_CURRENT_USER, uninstallKey, storedInstall));
    EXPECT(_wcsicmp(storedInstall.c_str(), fs::absolute(install).lexically_normal().c_str()) == 0);

    std::wstring registryValue;
    EXPECT(registryString(uninstallKey, L"DisplayName", registryValue));
    EXPECT_EQ(registryValue, std::wstring(L"OmniTune"));
    EXPECT(registryString(uninstallKey, L"DisplayVersion", registryValue));
    EXPECT_EQ(registryValue, std::wstring(L"0.4.2"));
    EXPECT(registryString(uninstallKey, L"UninstallString", registryValue));
    EXPECT(registryValue.starts_with(L"\""));
    EXPECT(registryValue.find(L"OmniTuneSetup.exe\" /UNINSTALL") != std::wstring::npos);
    EXPECT(registryValue.find(L" --uninstall") == std::wstring::npos);
    EXPECT(registryString(uninstallKey, L"QuietUninstallString", registryValue));
    EXPECT(registryValue.find(L"OmniTuneSetup.exe\" /UNINSTALL /S") != std::wstring::npos);
    DWORD noModify = 0;
    DWORD type = 0;
    DWORD bytes = sizeof(noModify);
    EXPECT(::RegGetValueW(HKEY_CURRENT_USER, uninstallKey.c_str(), L"NoModify", RRF_RT_REG_DWORD, &type,
                          &noModify, &bytes) == ERROR_SUCCESS);
    EXPECT_EQ(noModify, 1u);

    EXPECT(ot::setup::setAutostart(HKEY_CURRENT_USER, runKey, true, executable, error));
    EXPECT(registryString(runKey, L"OmniTune", registryValue));
    EXPECT(registryValue.find(L" --autostart") != std::wstring::npos);
    EXPECT(ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, runKey, alternateExecutable, error));
    EXPECT(registryString(runKey, L"OmniTune", registryValue));
    EXPECT(ot::setup::removeAutostartIfTargets(HKEY_CURRENT_USER, runKey, executable, error));
    EXPECT(!registryString(runKey, L"OmniTune", registryValue));

    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    EXPECT(SUCCEEDED(com));
    if (SUCCEEDED(com)) {
        EXPECT(ot::setup::createShortcut(shortcut, executable, error));
        EXPECT(error.empty());
        EXPECT(ot::setup::shortcutTargets(shortcut, executable));
        EXPECT(hasExpectedAppId(shortcut));
        EXPECT(!ot::setup::shortcutTargets(shortcut, alternateExecutable));
        EXPECT(ot::setup::removeShortcutIfTargets(shortcut, alternateExecutable, error));
        EXPECT(fs::exists(shortcut));
        EXPECT(ot::setup::removeShortcutIfTargets(shortcut, executable, error));
        EXPECT(!fs::exists(shortcut));
        ::CoUninitialize();
    }

    EXPECT(ot::setup::removeUninstallRegistration(HKEY_CURRENT_USER, uninstallKey, error));
    EXPECT(!ot::setup::readInstallDirectory(HKEY_CURRENT_USER, uninstallKey, storedInstall));
    ::RegDeleteTreeW(HKEY_CURRENT_USER, testKey.c_str());

    const fs::path tempBase = fs::temp_directory_path().lexically_normal();
    const fs::path normalizedTempRoot = fs::absolute(tempRoot).lexically_normal();
    const bool safeCleanup = ot::core::isPathInside(tempBase, normalizedTempRoot) &&
                             normalizedTempRoot.filename().wstring().starts_with(L"omnitune-setup-registration-");
    EXPECT(safeCleanup);
    if (safeCleanup) {
        fs::remove_all(normalizedTempRoot, ec);
        EXPECT(!ec);
    }
}

} // namespace

int main() {
    testRegistryAndShortcuts();
    return ottest::report("setup_registration_test");
}
