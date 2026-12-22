// CLI launch options, headless diagnostic commands, and process memory sampling.
#pragma once

#include "core/I18n.h"
#include "ui/Shell.h"
#include "winshell/WinShell.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ot::app {

struct MemorySample {
    double workingSetMb = 0.0;
    double privateMb = 0.0;
};

struct LaunchOptions {
    ot::ui::Route route = ot::ui::Route::Home;
    std::string openCard;
    std::string languageCode;
    std::string routeId;
    std::wstring routeTitle;
    std::filesystem::path screenshot;
    int shotWidth = 1440;
    int shotHeight = 900;
    ot::winshell::Command shellCommand = ot::winshell::Command::None;
    bool perf = false;
    bool benchUi = false;
    bool updated = false;
    bool installed = false;
    bool connect = false;
    bool autostart = false;
    std::string openLink;
    bool playOnLaunch = false;
    bool miniOnLaunch = false;
    uint32_t restartAfterPid = 0;
};

int printUsage();
std::filesystem::path assetsOverrideDir();
void loadI18n(ot::core::I18n& i18n, const std::filesystem::path& overrideDir, std::string_view languageCode);
int dumpPaths();
int dumpParity(const std::filesystem::path& outDir);
int testStream();
MemorySample memorySample();
bool parseLaunchOptions(int argc, wchar_t** argv, LaunchOptions& launch, bool& launchRequested, int& immediateExitCode);

} // namespace ot::app
