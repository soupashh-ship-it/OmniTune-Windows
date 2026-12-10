// Output-stage maths shared by the shared and exclusive WASAPI paths, kept free of device state so it is unit
// testable: TPDF dither to the device's bit depth, the cubic volume curve, the 10 ms de-click tail, a bounded volume
// slew, and the classification of exclusive-mode open failures.
#pragma once

#include <cstddef>
#include <cstdint>
#include <windows.h>
#include <audioclient.h>   // AUDCLNT_E_* codes for classifyExclusiveFailure

namespace ot::audio {

// Two independent uniform values in [-0.5, 0.5) LSB, i.e. triangular dither of +-1 LSB. `state` must be non-zero.
float tpdfDither(short& state, float lsb);

// Slider position (0..1) to linear gain. Cubing makes the low end of the slider usable instead of dropping off a cliff.
float cubicVolume(float slider01);

enum class ExclusiveFailure { None, DeviceInUse, UnsupportedFormat, AccessDenied, DeviceInvalidated, Unknown };

// Maps an open failure to what the UI should say and do.
ExclusiveFailure classifyExclusiveFailure(long hr);
const char* exclusiveFailureHint(ExclusiveFailure failure);

// Fades the last `milliseconds` of the block to zero so stopping does not click.
size_t deClickTail(float* interleaved, size_t frames, size_t channels, uint32_t sampleRate, double milliseconds = 10.0);

// Volume changes ramp instead of stepping: at most `maxDbPerSecond` of gain change, so a jump to 0 is a short fade
// rather than a cut. next() returns the gain for a block of `frames`.
class VolumeSlew {
public:
    void configure(uint32_t sampleRate, double maxDbPerSecond = 6.0);
    void reset(float gain);
    float next(size_t frames, float target);
    float current() const { return _gain; }

private:
    uint32_t _rate = 48000;
    double _maxDbPerSecond = 6.0;
    float _gain = 1.0f;
};

} // namespace ot::audio
