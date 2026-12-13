// Per-user Add/Remove Programs registration, Run key, and shortcuts used by native setup.
#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace ot::setup {

namespace fs = std::filesystem;

inline constexpr wchar_t kUninstallSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\OmniTune";
inline constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kAppUserModelId[] = L"OmniTune.Desktop";

bool readInstallDirectory(HKEY root, std::wstring_view subKey, fs::path& installDirectory);
bool writeUninstallRegistration(HKEY root, std::wstring_view subKey, const fs::path& installDirectory,
                                std::string_view version, std::string& error);
bool removeUninstallRegistration(HKEY root, std::wstring_view subKey, std::string& error);

bool setAutostart(HKEY root, std::wstring_view runSubKey, bool enabled, const fs::path& executable,
                  std::string& error);
bool removeAutostartIfTargets(HKEY root, std::wstring_view runSubKey, const fs::path& executable,
                              std::string& error);

bool createShortcut(const fs::path& shortcutPath, const fs::path& executable, std::string& error);
bool shortcutTargets(const fs::path& shortcutPath, const fs::path& executable);
bool removeShortcutIfTargets(const fs::path& shortcutPath, const fs::path& executable, std::string& error);

} // namespace ot::setup
