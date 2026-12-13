#pragma once
// Stateful WinRT song-change toast manager with 256px PNG artwork slot rotation, DWM occlusion gating,
// Next/Like toast button marshalling, and Tray::balloon fallback.

#include "winshell/SongNotification.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ot::winshell {

class SongNotifier {
public:
    enum class Action { Open, Next, Like };

    struct TrackInfo {
        std::string id;
        std::wstring title;
        std::wstring artist;
        std::wstring album;
        std::wstring coverSource;
        bool isSong = true;
        bool playing = false;
        bool canLike = false;
        bool liked = false;
        int64_t positionMs = 0;
        int64_t durationMs = 0;
    };

    SongNotifier();
    ~SongNotifier();
    SongNotifier(const SongNotifier&) = delete;
    SongNotifier& operator=(const SongNotifier&) = delete;

    void init(HWND mainHwnd, UINT callbackMsg);
    void setEnabled(bool enabled);
    void noteMediaControl();
    void onTrackChanged(const TrackInfo& track);
    void updateActiveTrack(const TrackInfo& track);
    void handleTimer(UINT_PTR timerId);
    void pollActions();
    void clearNotification();
    void setFallbackBalloon(std::function<void(const std::wstring& title, const std::wstring& text)> fn);

    std::function<void(Action, const std::string& trackId)> onAction;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ot::winshell
