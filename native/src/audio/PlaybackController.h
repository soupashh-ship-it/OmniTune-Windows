#pragma once

#include "audio/AudioEngine.h"
#include "audio/Wasapi.h"

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ot::audio {

struct PlaybackSnapshot {
    std::filesystem::path file;
    std::string title;
    std::string artist;
    std::string error;
    int64_t positionMs = 0;
    int64_t durationMs = -1;
    bool playing = false;
    bool active = false;
};

// Owns the decoder engine and the WASAPI render client for one locally opened track.
class PlaybackController {
public:
    PlaybackController() = default;
    ~PlaybackController();
    PlaybackController(const PlaybackController&) = delete;
    PlaybackController& operator=(const PlaybackController&) = delete;

    bool playFile(const std::filesystem::path& file, std::string title, std::string artist,
                  int64_t durationHintMs, std::wstring_view outputDeviceId, bool exclusive, float volume,
                  std::string* error = nullptr);
    void toggle();
    void pause();
    void seekMs(int64_t positionMs);
    void stop();
    void setVolume(float volume);
    void setSpeech(SpeechDsp speech);
    void setEqualizer(const EqSettings& settings);
    void setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles);
    PlaybackSnapshot snapshot();

private:
    std::size_t render(float* stereo, std::size_t frames);

    AudioEngine _engine;
    WasapiOutput _output;
    std::filesystem::path _file;
    std::string _title;
    std::string _artist;
    std::string _error;
    int64_t _durationHintMs = -1;
    SpeechDsp _speech{};
    std::vector<float> _sourceBuffer;
};

} // namespace ot::audio
