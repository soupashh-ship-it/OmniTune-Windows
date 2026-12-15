#pragma once
// Windows System Media Transport Controls (SMTC) via C++/WinRT. WinRT headers live in Smtc.cpp behind Impl
// so UI callers pay zero header cost, and events marshal cleanly back via PostMessageW + pollEvents().

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ot::winshell {

class Smtc {
public:
    enum class Button { Play, Pause, Next, Previous, Stop };

    struct TrackMetadata {
        std::string id;
        std::string title;
        std::string artist;
        std::string album;
        std::string coverSource; // local file path or http(s) URL
        int trackNumber = 0;
    };

    Smtc();
    ~Smtc();
    Smtc(const Smtc&) = delete;
    Smtc& operator=(const Smtc&) = delete;

    bool init(HWND window, UINT eventWakeMsg);
    bool ready() const;

    void setTrack(const TrackMetadata& meta);
    void setThumbnailPng(const std::string& trackId, const std::vector<uint8_t>& pngBytes);
    void setPlaying(bool playing);
    void setTimeline(int64_t positionMs, int64_t durationMs);
    void setNavigation(bool canPrevious, bool canNext);
    void clear();

    void pollEvents();

    std::function<void(Button)> onButton;
    std::function<void(int64_t positionMs)> onSeek;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace ot::winshell
