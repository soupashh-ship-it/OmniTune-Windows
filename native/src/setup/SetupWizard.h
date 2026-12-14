#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ot::setup {

struct SetupWizardOptions {
    bool uninstall = false;
    std::filesystem::path installDirectory;
    bool startMenu = true;
    bool desktop = false;
    bool autostart = false;
    bool removeData = false;
    std::filesystem::path screenshotDirectory;
};

struct SetupWizardResult {
    bool accepted = false;
    bool screenshotCaptured = false;
    bool operationCompleted = false;
    bool cancelled = false;
    std::filesystem::path installDirectory;
    bool startMenu = true;
    bool desktop = false;
    bool autostart = false;
    bool removeData = false;
    bool darkTheme = true;
    bool reduceMotion = false;
    std::string error;
    std::wstring completionMessage;
};

using SetupProgressFn = std::function<bool(int percent, std::wstring_view message)>;
using SetupCancelFn = std::function<bool()>;
using SetupOperationFn = std::function<bool(SetupWizardResult&, const SetupProgressFn&,
                                             const SetupCancelFn&, std::string& error)>;

std::wstring setupText(std::string_view key);

// Displays the native D2D setup page. When screenshotDirectory is set, paints a named PNG and returns
// without performing installation or uninstall operations.
SetupWizardResult runSetupWizard(const SetupWizardOptions& options, SetupOperationFn operation = {});
void showSetupNotice(std::string title, std::string message, bool error = false);

} // namespace ot::setup
