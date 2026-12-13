// Process shutdown used before replacing or removing an installed OmniTune executable.
#pragma once

#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <string>

namespace ot::setup {

namespace fs = std::filesystem;

struct CloseProcessesResult {
    std::size_t requestedClose = 0;
    std::size_t forceStopped = 0;
};

// Signals only processes whose resolved image path is exactly <installDirectory>\\OmniTune.exe.
// It posts WM_CLOSE/WM_QUIT first and terminates only a verified process that does not exit in time.
bool closeInstallProcesses(const fs::path& installDirectory, DWORD gracefulWaitMs,
                           CloseProcessesResult& result, std::string& error);

} // namespace ot::setup
