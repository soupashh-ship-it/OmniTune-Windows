// DSP parity with v0.2.1: 10-band peaking EQ with automatic headroom, transparent look-ahead limiter and WSOLA
// time stretch (3x ceiling). All process interleaved stereo float, -1..1 nominal.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ot::audio {

// RBJ peaking biquad, normalised so a0 == 1.
class BiquadFilter {
public:
    void setPeakingEq(double sampleRate, double centerHz, double q, double gainDb);
    double evaluateMagnitudeSquared(double frequencyHz, double sampleRate) const;
    void reset();
    void processStereo(std::span<float> interleavedStereo) const;

private:
    double _b0 = 1.0, _b1 = 0.0, _b2 = 0.0, _a1 = 0.0, _a2 = 0.0;
    mutable double _z1L = 0.0, _z2L = 0.0, _z1R = 0.0, _z2R = 0.0;
};

class Equalizer10Band {
public:
    static constexpr int kBandCount = 10;
    static const std::array<double, kBandCount>& bandCentersHz();

    // v0.2.1 Equalizer10Band.ComputeHeadroomDb: 1/12-octave sweep 20 Hz..20 kHz, returns a non-positive dB value.
    static double computeHeadroomDb(const std::vector<float>& gainsDb, int sampleRate = 48000);

    void configure(const std::vector<float>& gainsDb, float preampDb, int sampleRate);
    void setEnabled(bool enabled) { _enabled = enabled; }
    bool enabled() const { return _enabled; }
    double autoHeadroomDb() const { return _autoHeadroomDb; }
    void process(std::span<float> interleavedStereo);

private:
    std::array<BiquadFilter, kBandCount> _filters{};
    bool _enabled = false;
    float _preampGain = 1.0f;
    double _autoHeadroomDb = 0.0;
    int _sampleRate = 48000;
};

// 5 ms look-ahead limiter, ceiling -0.3 dBFS (0.966051), attack immediate, 150 ms release.
class LookAheadLimiter {
public:
    static constexpr float kCeilingLinear = 0.966051f;

    explicit LookAheadLimiter(int sampleRate = 48000, int channels = 2) { configure(sampleRate, channels); }

    void configure(int sampleRate, int channels = 2);
    void reset();
    int latencyFrames() const { return _lookAheadFrames; }
    int channels() const { return _channels; }
    void process(std::span<float> interleavedSamples);

private:
    int _sampleRate = 48000;
    int _channels = 2;
    int _lookAheadFrames = 240;
    std::vector<float> _delay;                         // interleaved delay line (_lookAheadFrames * _channels)
    std::vector<std::pair<uint64_t, float>> _peakDeque; // pre-allocated monotonic ring deque for O(1) window max
    std::size_t _dqHead = 0;
    std::size_t _dqTail = 0;
    std::size_t _dqSize = 0;
    uint64_t _frameIndex = 0;
    std::size_t _delayCursor = 0;
    float _releaseStep = 0.0f;
    float _gain = 1.0f;
    float _envelope = 0.0f;
};

// Pitch-preserving time stretch (WSOLA). 3.0x ceiling, same as v0.2.1 WsolaTimeStretch.
class WsolaTimeStretch {
public:
    static constexpr double kMinTempo = 0.5;
    static constexpr double kMaxTempo = 3.0;

    explicit WsolaTimeStretch(int sampleRate = 48000, int channels = 2);

    void setTempo(double tempo);
    double tempo() const { return _tempo; }
    void reset();

    // Feeds input and appends stretched output. Input must be interleaved at the configured channel count.
    void push(std::span<const float> interleavedInput);
    std::size_t availableOutputFrames() const;
    std::size_t read(std::span<float> interleavedOutput);

private:
    void updateLengths();

    int _sampleRate = 48000;
    int _channels = 2;
    double _tempo = 1.0;
    int _frameFrames = 960;
    int _searchFrames = 480;
    std::vector<float> _input;    // interleaved, retained for correlation search
    std::vector<float> _output;   // interleaved, ready to read (finalized hops)
    std::vector<float> _overlap;  // interleaved, pending tail half for overlap-add
    std::size_t _inputReadFrame = 0;
    bool _primed = false;
    std::vector<float> _previousTail;
    std::vector<float> _window;
};

} // namespace ot::audio
