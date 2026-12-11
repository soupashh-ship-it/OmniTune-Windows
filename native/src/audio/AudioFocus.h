// Headphones, Bluetooth and calls. Ported from ShadeTube 0.14.5 src/app/AudioFocus and OmniTune v0.2.1
// AudioFocusWatcher.
//
//  - Output lost: when the device OmniTune plays on goes away (unplugged, switched off, a Bluetooth headset out of
//    range) or Windows' default output moves away from headphones / a headset / a Bluetooth device while it is
//    followed, playback pauses instead of going on through the speakers (pauseOnLoss, on by default). With
//    resumeOnReturn (off by default) it players again when that device is back within 30 minutes, as long as nothing
//    else started or paused playback meanwhile. Plugging headphones in never pauses.
//  - Calls: Windows announces the start and end of communications streams (Teams, Zoom, Discord calls) through
//    IAudioSessionManager2::RegisterDuckNotification. callMode "duck" lowers the volume during the call, "pause"
//    pauses and plays again afterwards (only when it was OmniTune that paused), "none" leaves it to Windows' own
//    Communications setting. With duck / pause the session opts out of Windows' attenuation so the two never stack.
//
// Rules is the pure decision part (tests feed it fake events). Watcher is the COM side on a thread of its own (MTA, as
// Windows wants for session notifications) reporting events through a callback on that thread.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace ot::audio::focus {

enum class CallMode { Nothing, Duck, Pause };
CallMode callModeFromSetting(const std::string& value);   // "duck" | "pause" | anything else = Nothing
const char* settingValue(CallMode mode);

// A render endpoint. personal: headphones, a headset or handset (EndpointFormFactor), or a Bluetooth device.
struct Device {
    std::wstring id;
    bool personal = false;
};

enum class Action { None, Pause, Resume, Duck, Unduck };
const char* actionName(Action action);

// The decisions. Times are milliseconds of any monotonic clock. `playing`: the player plays (or buffers); `paused`:
// it is paused with something loaded (what a resume continues).
class Rules {
public:
    struct Options {
        bool pauseOnLoss = true;
        bool resumeOnReturn = false;
        CallMode calls = CallMode::Nothing;
        int64_t resumeWindowMs = 30 * 60 * 1000;
    };
    Options options;

    // Start (no decision): the Windows default output, the device the user picked ("" = follow the default) and
    // whether that one is present now.
    void init(const Device& defaultDevice, const std::wstring& preferred, bool preferredActive);
    void setPreferred(const std::wstring& id, bool active);
    // The device the engine plays on: the preferred one while present, else the default.
    std::wstring inUse() const;
    bool followsDefault() const { return preferred_.empty() || !preferredActive_; }

    Action defaultChanged(const Device& newDefault, bool playing, bool paused, int64_t nowMs);
    Action deviceState(const Device& device, bool active, bool playing, bool paused, int64_t nowMs);
    Action callStarted(bool playing);
    Action callEnded(bool paused);
    // Playback was started / paused by something else (the user, a remote, a command): nothing is resumed on our
    // behalf any more.
    void userChangedPlayback();

    // State (tests, logs).
    const std::wstring& pausedFor() const { return pausedFor_; }   // "" = no resume pending
    bool ducked() const { return ducked_; }
    bool pausedForCall() const { return callPaused_; }

private:
    bool personal(const std::wstring& id) const;
    void learn(const Device& device);
    Action lost(const std::wstring& id, bool playing, int64_t nowMs);
    Action returned(const std::wstring& id, bool paused, int64_t nowMs);

    Device default_;
    std::wstring preferred_;
    bool preferredActive_ = false;
    std::unordered_map<std::wstring, bool> personal_;   // id -> personal, as last seen
    std::wstring previous_;         // the device in use before the default last moved
    int64_t switchedAt_ = 0;
    std::wstring pausedFor_;
    int64_t pausedAt_ = 0;
    bool ducked_ = false;
    bool callPaused_ = false;
};

// The COM side. Events are reported on the watcher's own thread (post them to the UI thread there).
class Watcher {
public:
    struct Event {
        enum class Kind { Init, DefaultChanged, StateChanged, CallStarted, CallEnded } kind = Kind::Init;
        Device device;          // Init / DefaultChanged: the default device; StateChanged: that device
        bool active = false;    // StateChanged: the device is active now; Init: the preferred device is present
    };
    // `preferred`: the device picked in Settings ("" = the default). `optOut`: opt OmniTune's session out of Windows'
    // own call attenuation (the call setting is duck / pause).
    Watcher(std::function<void(const Event&)> sink, std::wstring preferred, bool optOut);
    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;
    void setPreferred(std::wstring id);   // re-registers the call notification on the device in use
    void setOptOut(bool optOut);
    bool running() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ot::audio::focus
