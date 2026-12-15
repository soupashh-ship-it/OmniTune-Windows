#pragma once
// Hosts Checkpoint 3H controllers for the native app window:
// Casting (Chromecast / DLNA / Sonos), Listen Together (E2E Jam), Taste Blend, and Podcasts UI/worker orchestration.

#include "cast/CastRenderer.h"
#include "catalog/Models.h"
#include "core/AppPaths.h"
#include "core/HistoryStore.h"
#include "core/LikedTracksStore.h"
#include "core/QueueStore.h"
#include "core/Settings.h"
#include "podcasts/PodcastService.h"
#include "social/BlendService.h"
#include "social/ListenTogether.h"
#include "ui/Shell.h"

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ot::app {

struct SocialPlaybackActions {
    std::function<bool(const std::filesystem::path& file, std::string_view title, std::string_view artist,
                       int64_t durationMs, int64_t startMs, std::string_view trackId)>
        playLocalFile;
    std::function<void()> pauseLocal;
    std::function<void()> toggleLocal;
    std::function<void(int64_t ms)> seekLocal;
    std::function<void()> advanceQueue;
    std::function<bool(const ot::catalog::Track& track)> enqueueTrack;
    std::function<bool(const ot::catalog::Track* current, const std::vector<ot::catalog::Track>& queue,
                       int64_t posMs, bool playing)>
        applyJamRemoteState;
    std::function<bool(std::vector<ot::catalog::Track> tracks)> replaceQueueAndPlayFirst;
};

class SocialPodcastController {
public:
    static constexpr UINT kCastMessage = WM_APP + 0x2A1;
    static constexpr UINT kSocialMessage = WM_APP + 0x2A2;
    static constexpr UINT kPodcastMessage = WM_APP + 0x2A3;

    SocialPodcastController(HWND hwnd, const ot::core::AppPaths& paths, ot::core::Settings& settings,
                            const ot::core::HistoryStore& history, const ot::core::LikedTracksStore& liked,
                            const ot::core::QueueStore& queues);
    ~SocialPodcastController();

    SocialPodcastController(const SocialPodcastController&) = delete;
    SocialPodcastController& operator=(const SocialPodcastController&) = delete;

    void initialize(ot::ui::ShellState& state, bool allowBackgroundNetwork);
    void stop();

    bool isCastConnected() const;
    bool isJamHost() const;

    bool handleWindowMessage(UINT message, WPARAM wparam, LPARAM lparam, ot::ui::ShellState& state,
                             const SocialPlaybackActions& actions);
    bool drainRequests(ot::ui::ShellState& state, const SocialPlaybackActions& actions);
    void syncPeriodic(ot::ui::ShellState& state, int64_t nowMs, const std::string& activeTrackId);
    void onLocalTrackStarted(const ot::ui::ShellState& state);
    void updateDownloadsDirectory(const std::filesystem::path& dir);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::app
