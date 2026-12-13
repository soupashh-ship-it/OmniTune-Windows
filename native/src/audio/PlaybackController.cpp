#include "audio/PlaybackController.h"

#include "core/Util.h"

#include <algorithm>
#include <utility>

namespace ot::audio {

PlaybackController::~PlaybackController() { stop(); }

bool PlaybackController::playFile(const std::filesystem::path& file, std::string title, std::string artist,
                                  int64_t durationHintMs, std::wstring_view outputDeviceId, bool exclusive,
                                  float volume, std::string* error) {
    stop();
    _error.clear();
    std::string engineError;
    if (!_engine.open(file, &engineError)) {
        _error = engineError.empty() ? "could not open the audio file" : std::move(engineError);
        if (error) *error = _error;
        return false;
    }
    _engine.setOutputDeviceId(outputDeviceId);

    if (!_output.open(outputDeviceId, static_cast<int>(_engine.sampleRate()), 2, exclusive)) {
        _error = ot::core::toUtf8(_output.lastError());
        _engine.close();
        if (error) *error = _error;
        return false;
    }

    _file = file;
    _title = std::move(title);
    _artist = std::move(artist);
    _durationHintMs = durationHintMs;
    _engine.setSpeech(_speech);
    _engine.setVolume(volume);
    if (!_output.startRender([this](float* out, std::size_t frames) { return render(out, frames); })) {
        _error = "could not start the audio output thread";
        _output.close();
        _engine.close();
        _file.clear();
        _title.clear();
        _artist.clear();
        if (error) *error = _error;
        return false;
    }
    _engine.play();
    if (error) error->clear();
    return true;
}

void PlaybackController::toggle() {
    if (_file.empty()) return;
    if (_engine.playing()) {
        _engine.pause();
        return;
    }
    const int64_t duration = _engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs;
    if (duration > 0 && _engine.positionMs() >= duration) _engine.seekMs(0);
    _engine.play();
}

void PlaybackController::pause() { _engine.pause(); }

void PlaybackController::seekMs(int64_t positionMs) {
    if (_file.empty()) return;
    if (positionMs < 0) positionMs = 0;
    const int64_t duration = _engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs;
    if (duration > 0) positionMs = (std::min)(positionMs, duration);
    _engine.seekMs(positionMs);
}

void PlaybackController::stop() {
    _engine.pause();
    if (_output.isOpen()) _output.stopRender();
    if (_output.isOpen()) _output.drainWithFade(10);
    _output.close();
    _engine.close();
    _file.clear();
    _title.clear();
    _artist.clear();
    _durationHintMs = -1;
    _sourceBuffer.clear();
    _error.clear();
}

void PlaybackController::setVolume(float volume) { _engine.setVolume(volume); }

void PlaybackController::setSpeech(SpeechDsp speech) {
    _speech = speech;
    _engine.setSpeech(speech);
}

void PlaybackController::setEqualizer(const EqSettings& settings) { _engine.setEqualizer(settings); }

void PlaybackController::setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles) {
    _engine.setDeviceEqProfiles(std::move(profiles));
}

PlaybackSnapshot PlaybackController::snapshot() {
    const EngineStats stats = _engine.stats();
    const int64_t duration = _engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs;
    const int64_t position = (std::max<int64_t>)(0, _engine.positionMs());
    const bool drained = duration > 0 ? position >= duration : stats.eof && stats.framesRead >= stats.framesDecoded;
    if (drained && _engine.playing()) _engine.pause();
    return {_file, _title, _artist, _error, position, duration, _engine.playing(), !_file.empty()};
}

std::size_t PlaybackController::render(float* stereo, std::size_t frames) {
    if (!stereo || frames == 0) return 0;
    const uint32_t channels = (std::max<uint32_t>)(1, _engine.channels());
    if (channels == 2) return _engine.read(stereo, frames);

    _sourceBuffer.resize(frames * channels);
    const std::size_t readFrames = _engine.read(_sourceBuffer.data(), frames);
    for (std::size_t frame = 0; frame < readFrames; ++frame) {
        const float* source = _sourceBuffer.data() + frame * channels;
        float left = source[0];
        float right = channels > 1 ? source[1] : source[0];
        constexpr float kSurroundGain = 0.70710678f;
        if (channels == 3 || channels == 5 || channels == 6 || channels == 8) {
            left += source[2] * kSurroundGain;
            right += source[2] * kSurroundGain;
        }
        if (channels == 4 || channels == 5) {
            left += source[channels == 4 ? 2 : 3] * kSurroundGain;
            right += source[channels == 4 ? 3 : 4] * kSurroundGain;
        } else if (channels == 6 || channels == 8) {
            left += source[4] * kSurroundGain;
            right += source[5] * kSurroundGain;
            if (channels == 8) {
                left += source[6] * kSurroundGain;
                right += source[7] * kSurroundGain;
            }
        }
        stereo[frame * 2] = std::clamp(left, -1.0f, 1.0f);
        stereo[frame * 2 + 1] = std::clamp(right, -1.0f, 1.0f);
    }
    return readFrames;
}

} // namespace ot::audio
