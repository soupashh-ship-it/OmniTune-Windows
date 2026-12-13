#pragma once
// Hosts OmniTune's Phone Remote LAN HTTP/SSE server, DPAPI pairing store, QR/URL generation,
// /api/library snapshot cache, SSRF-guarded cover proxy, and UI-thread command bridge.

#include "core/AppPaths.h"
#include "core/LikedTracksStore.h"
#include "core/LocalPlaylistStore.h"
#include "core/QueueStore.h"
#include "remote/RemoteState.h"
#include "ui/Shell.h"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ot::app {

class RemoteController {
public:
    static constexpr UINT kCmdMessage = WM_APP + 0x251;
    static constexpr UINT kSyncUiMessage = WM_APP + 0x252;

    using CommandExecutor = std::function<bool(const nlohmann::json& body,
                                               const std::vector<ot::catalog::Track>* listTracks,
                                               std::string* toastError)>;

    RemoteController(HWND hwnd, const ot::core::AppPaths& paths);
    ~RemoteController();

    RemoteController(const RemoteController&) = delete;
    RemoteController& operator=(const RemoteController&) = delete;

    // Applies remoteEnabled / remotePort / remoteAddress; starts or stops listener when allowListen is true.
    void applySettings(ot::ui::ShellState& state, bool allowListen);
    void stop();
    void rotateSecret(ot::ui::ShellState& state);
    bool revokeDevice(ot::ui::ShellState& state, std::string_view deviceId);

    void syncUiState(ot::ui::ShellState& state);

    void publishPlayback(const ot::ui::ShellState& state, const ot::core::QueueStore& queueStore);
    void publishLibrary(const ot::core::LikedTracksStore& liked, const ot::core::LocalPlaylistStore& playlists);

    void handleCmdMessage(LPARAM lparam, const CommandExecutor& exec);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::app
