#include "audio/WasapiMath.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ot::audio {

namespace {

float nextUniform(short& state) {
    // xorshift16: cheap, deterministic, good enough for dither.
    uint16_t x = static_cast<uint16_t>(state);
    if (x == 0) x = 0x9E37u;
    x ^= static_cast<uint16_t>(x << 7);
    x ^= static_cast<uint16_t>(x >> 9);
    x ^= static_cast<uint16_t>(x << 8);
    state = static_cast<short>(x);
    return static_cast<float>(x) / 65536.0f - 0.5f;
}

} // namespace

float tpdfDither(short& state, float lsb) {
    return (nextUniform(state) + nextUniform(state)) * lsb;
}

float cubicVolume(float slider01) {
    const float value = std::clamp(slider01, 0.0f, 1.0f);
    return value * value * value;
}

ExclusiveFailure classifyExclusiveFailure(long hr) {
    if (hr == S_OK) return ExclusiveFailure::None;
    const auto code = static_cast<uint32_t>(hr);

    if (code == static_cast<uint32_t>(AUDCLNT_E_DEVICE_IN_USE) ||
        code == static_cast<uint32_t>(AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED)) {
        return ExclusiveFailure::DeviceInUse;
    }
    if (code == static_cast<uint32_t>(AUDCLNT_E_UNSUPPORTED_FORMAT) ||
        code == static_cast<uint32_t>(AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED)) {
        return ExclusiveFailure::UnsupportedFormat;
    }
    if (code == static_cast<uint32_t>(E_ACCESSDENIED)) return ExclusiveFailure::AccessDenied;
    if (code == static_cast<uint32_t>(AUDCLNT_E_RESOURCES_INVALIDATED) ||
        code == static_cast<uint32_t>(AUDCLNT_E_DEVICE_INVALIDATED)) {
        return ExclusiveFailure::DeviceInvalidated;
    }
    return ExclusiveFailure::Unknown;
}

const char* exclusiveFailureHint(ExclusiveFailure failure) {
    switch (failure) {
        case ExclusiveFailure::None: return "";
        case ExclusiveFailure::DeviceInUse: return "another app owns this device in exclusive mode";
        case ExclusiveFailure::UnsupportedFormat: return "the device refused this sample rate / format";
        case ExclusiveFailure::AccessDenied: return "exclusive access is not permitted for this device";
        case ExclusiveFailure::DeviceInvalidated: return "the device was removed or its format changed";
        default: return "the device could not be opened in exclusive mode";
    }
}

size_t deClickTail(float* interleaved, size_t frames, size_t channels, uint32_t sampleRate, double milliseconds) {
    if (!interleaved || frames == 0 || channels == 0 || sampleRate == 0) return 0;
    const size_t tail = std::min<size_t>(frames,
                                         static_cast<size_t>(std::lround(sampleRate * milliseconds / 1000.0)));
    if (tail == 0) return 0;
    for (size_t i = 0; i < tail; ++i) {
        // 1 at the start of the tail, 0 at the very end.
        const float gain = 1.0f - static_cast<float>(i + 1) / static_cast<float>(tail);
        float* frame = interleaved + (frames - tail + i) * channels;
        for (size_t c = 0; c < channels; ++c) frame[c] *= gain;
    }
    return tail;
}

void VolumeSlew::configure(uint32_t sampleRate, double maxDbPerSecond) {
    _rate = sampleRate == 0 ? 48000 : sampleRate;
    _maxDbPerSecond = maxDbPerSecond > 0.0 ? maxDbPerSecond : 6.0;
}

void VolumeSlew::reset(float gain) {
    _gain = std::clamp(gain, 0.0f, 4.0f);
}

float VolumeSlew::next(size_t frames, float target) {
    const float goal = std::clamp(target, 0.0f, 4.0f);
    if (frames == 0) return _gain;

    // Allowed change for this block, in dB, converted to a linear ratio around the current gain.
    const double seconds = static_cast<double>(frames) / static_cast<double>(_rate);
    const double allowedDb = _maxDbPerSecond * seconds;
    const double allowedRatio = std::pow(10.0, allowedDb / 20.0) - 1.0;

    const double delta = static_cast<double>(goal) - _gain;
    const double limit = allowedRatio * std::max(0.001, static_cast<double>(_gain));
    if (std::fabs(delta) <= limit) {
        _gain = goal;
    } else {
        _gain = static_cast<float>(_gain + (delta > 0 ? limit : -limit));
    }
    // Never undershoot into negative gain, and land exactly when close.
    if (_gain < 0.0f) _gain = 0.0f;
    if (std::fabs(_gain - goal) < 1e-4f) _gain = goal;
    return _gain;
}

} // namespace ot::audio
