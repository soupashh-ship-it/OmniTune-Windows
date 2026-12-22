#include "audio/Dsp.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ot::audio {

namespace {
constexpr double kPi = 3.14159265358979323846;

double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
} // namespace

// ---- BiquadFilter ---------------------------------------------------------------------------------

void BiquadFilter::setPeakingEq(double sampleRate, double centerHz, double q, double gainDb) {
    const double a = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * centerHz / sampleRate;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double cosW0 = std::cos(w0);

    const double b0 = 1.0 + alpha * a;
    const double b1 = -2.0 * cosW0;
    const double b2 = 1.0 - alpha * a;
    const double a0 = 1.0 + alpha / a;
    const double a1 = -2.0 * cosW0;
    const double a2 = 1.0 - alpha / a;

    _b0 = b0 / a0;
    _b1 = b1 / a0;
    _b2 = b2 / a0;
    _a1 = a1 / a0;
    _a2 = a2 / a0;
}

double BiquadFilter::evaluateMagnitudeSquared(double frequencyHz, double sampleRate) const {
    const double w = 2.0 * kPi * frequencyHz / sampleRate;
    const double cos1 = std::cos(w), sin1 = std::sin(w);
    const double cos2 = std::cos(2.0 * w), sin2 = std::sin(2.0 * w);

    const double numRe = _b0 + _b1 * cos1 + _b2 * cos2;
    const double numIm = -(_b1 * sin1 + _b2 * sin2);
    const double denRe = 1.0 + _a1 * cos1 + _a2 * cos2;
    const double denIm = -(_a1 * sin1 + _a2 * sin2);

    const double num = numRe * numRe + numIm * numIm;
    const double den = denRe * denRe + denIm * denIm;
    return den <= 1e-20 ? 0.0 : num / den;
}

void BiquadFilter::reset() { _z1L = _z2L = _z1R = _z2R = 0.0; }

void BiquadFilter::processStereo(std::span<float> interleavedStereo) const {
    for (std::size_t i = 0; i + 1 < interleavedStereo.size(); i += 2) {
        double xL = interleavedStereo[i];
        if (!std::isfinite(xL)) xL = 0.0;
        double yL = _b0 * xL + _z1L;
        _z1L = _b1 * xL - _a1 * yL + _z2L;
        _z2L = _b2 * xL - _a2 * yL;
        if (!std::isfinite(yL) || !std::isfinite(_z1L) || !std::isfinite(_z2L)) {
            _z1L = _z2L = 0.0;
            yL = 0.0;
        } else {
            if (std::abs(_z1L) < 1e-20) _z1L = 0.0;
            if (std::abs(_z2L) < 1e-20) _z2L = 0.0;
        }
        interleavedStereo[i] = static_cast<float>(yL);

        double xR = interleavedStereo[i + 1];
        if (!std::isfinite(xR)) xR = 0.0;
        double yR = _b0 * xR + _z1R;
        _z1R = _b1 * xR - _a1 * yR + _z2R;
        _z2R = _b2 * xR - _a2 * yR;
        if (!std::isfinite(yR) || !std::isfinite(_z1R) || !std::isfinite(_z2R)) {
            _z1R = _z2R = 0.0;
            yR = 0.0;
        } else {
            if (std::abs(_z1R) < 1e-20) _z1R = 0.0;
            if (std::abs(_z2R) < 1e-20) _z2R = 0.0;
        }
        interleavedStereo[i + 1] = static_cast<float>(yR);
    }
}

// ---- Equalizer10Band ------------------------------------------------------------------------------

const std::array<double, Equalizer10Band::kBandCount>& Equalizer10Band::bandCentersHz() {
    static const std::array<double, kBandCount> centers = {31.0,  62.0,  125.0, 250.0, 500.0,
                                                           1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
    return centers;
}

double Equalizer10Band::computeHeadroomDb(const std::vector<float>& gainsDb, int sampleRate) {
    std::array<BiquadFilter, kBandCount> temp;
    for (int i = 0; i < kBandCount; ++i) {
        const double gain = i < static_cast<int>(gainsDb.size()) ? clampd(gainsDb[i], -12.0, 12.0) : 0.0;
        temp[i].setPeakingEq(sampleRate, bandCentersHz()[i], 1.41, gain);
    }

    double maxDb = 0.0;
    for (double f = 20.0; f <= 20000.0; f *= std::pow(2.0, 1.0 / 12.0)) {
        double magnitudeSquared = 1.0;
        for (const auto& filter : temp) magnitudeSquared *= filter.evaluateMagnitudeSquared(f, sampleRate);
        const double db = 10.0 * std::log10(std::max(1e-12, magnitudeSquared));
        if (db > maxDb) maxDb = db;
    }
    return -maxDb;
}

void Equalizer10Band::configure(const std::vector<float>& gainsDb, float preampDb, int sampleRate) {
    _sampleRate = sampleRate > 0 ? sampleRate : 48000;
    for (int i = 0; i < kBandCount; ++i) {
        const double gain = i < static_cast<int>(gainsDb.size()) ? clampd(gainsDb[i], -12.0, 12.0) : 0.0;
        _filters[i].setPeakingEq(_sampleRate, bandCentersHz()[i], 1.41, gain);
        _filters[i].reset();
    }
    _autoHeadroomDb = computeHeadroomDb(gainsDb, _sampleRate);
    const double totalPreamp = clampd(preampDb, -15.0, 15.0) + _autoHeadroomDb;
    _preampGain = static_cast<float>(std::pow(10.0, totalPreamp / 20.0));
}

void Equalizer10Band::process(std::span<float> interleavedStereo) {
    if (!_enabled) return;
    if (std::abs(_preampGain - 1.0f) > 0.001f) {
        for (float& sample : interleavedStereo) sample *= _preampGain;
    }
    for (auto& filter : _filters) filter.processStereo(interleavedStereo);
}

// ---- LookAheadLimiter -----------------------------------------------------------------------------

void LookAheadLimiter::configure(int sampleRate, int channels) {
    _sampleRate = static_cast<int>(clampd(sampleRate, 8000, 384000));
    _channels = static_cast<int>(clampd(channels, 1, 16));
    _lookAheadFrames = std::max(16, static_cast<int>(std::lround(_sampleRate * 0.005)));
    _delay.assign(static_cast<size_t>(_lookAheadFrames) * static_cast<size_t>(_channels), 0.0f);
    _peakDeque.assign(static_cast<size_t>(_lookAheadFrames) + 1, {0, 0.0f});
    _releaseStep = 1.0f / std::max(1.0f, static_cast<float>(_sampleRate) * 0.150f);
    reset();
}

void LookAheadLimiter::reset() {
    std::fill(_delay.begin(), _delay.end(), 0.0f);
    std::fill(_peakDeque.begin(), _peakDeque.end(), std::pair<uint64_t, float>{0, 0.0f});
    _dqHead = 0;
    _dqTail = 0;
    _dqSize = 0;
    _frameIndex = 0;
    _delayCursor = 0;
    _gain = 1.0f;
    _envelope = 1.0f;
}

void LookAheadLimiter::process(std::span<float> interleavedSamples) {
    if (_channels <= 0 || _lookAheadFrames <= 0 || _peakDeque.empty()) return;
    const std::size_t ch = static_cast<std::size_t>(_channels);
    const std::size_t frames = interleavedSamples.size() / ch;
    const std::size_t cap = _peakDeque.size();
    const uint64_t window = static_cast<uint64_t>(_lookAheadFrames);

    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::size_t i = frame * ch;
        float peak = 0.0f;
        for (std::size_t c = 0; c < ch; ++c) {
            float sample = interleavedSamples[i + c];
            if (!std::isfinite(sample)) {
                sample = 0.0f;
                interleavedSamples[i + c] = 0.0f;
            }
            const float absVal = std::abs(sample);
            if (absVal > peak) peak = absVal;
        }

        // O(1) amortized sliding-window maximum via pre-allocated monotonic ring deque.
        while (_dqSize > 0 && _frameIndex >= _peakDeque[_dqHead].first + window) {
            _dqHead = (_dqHead + 1) % cap;
            --_dqSize;
        }
        while (_dqSize > 0) {
            const std::size_t back = (_dqTail + cap - 1) % cap;
            if (_peakDeque[back].second <= peak) {
                _dqTail = back;
                --_dqSize;
            } else {
                break;
            }
        }
        _peakDeque[_dqTail] = {_frameIndex, peak};
        _dqTail = (_dqTail + 1) % cap;
        ++_dqSize;
        const float windowPeak = _peakDeque[_dqHead].second;
        ++_frameIndex;

        const float target = windowPeak > kCeilingLinear ? kCeilingLinear / windowPeak : 1.0f;
        if (!std::isfinite(_envelope)) _envelope = 1.0f;
        _envelope = std::min(1.0f, std::max(target, _envelope - _releaseStep));   // instant attack, 150 ms release
        _gain = std::min(target, _envelope);
        if (!std::isfinite(_gain)) _gain = 1.0f;

        const std::size_t delayIndex = _delayCursor * ch;
        for (std::size_t c = 0; c < ch; ++c) {
            const float outSample = _delay[delayIndex + c] * _gain;
            _delay[delayIndex + c] = interleavedSamples[i + c];
            interleavedSamples[i + c] = std::isfinite(outSample)
                                            ? std::clamp(outSample, -kCeilingLinear, kCeilingLinear)
                                            : 0.0f;
        }
        _delayCursor = (_delayCursor + 1) % static_cast<std::size_t>(_lookAheadFrames);
    }
}

// ---- WsolaTimeStretch -----------------------------------------------------------------------------

WsolaTimeStretch::WsolaTimeStretch(int sampleRate, int channels)
    : _sampleRate(sampleRate > 0 ? sampleRate : 48000), _channels(channels > 0 ? channels : 2) {
    updateLengths();
}

void WsolaTimeStretch::updateLengths() {
    _frameFrames = std::max(128, static_cast<int>(_sampleRate * 0.020));   // 20 ms analysis window
    _searchFrames = std::max(64, static_cast<int>(_sampleRate * 0.010));   // +-10 ms correlation search
    _window.resize(static_cast<size_t>(_frameFrames));
    for (int i = 0; i < _frameFrames; ++i) {
        // Periodic Hann window so overlapping halves sum to exactly 1.0.
        _window[static_cast<size_t>(i)] =
            0.5f - 0.5f * std::cos(2.0f * static_cast<float>(kPi) * static_cast<float>(i) /
                                  static_cast<float>(_frameFrames));
    }
    reset();
}

void WsolaTimeStretch::reset() {
    _input.clear();
    _output.clear();
    _inputReadFrame = 0;
    _primed = false;
    _overlap.assign(static_cast<size_t>(_frameFrames / 2) * _channels, 0.0f);
    _previousTail.assign(static_cast<size_t>(_frameFrames / 2) * _channels, 0.0f);
}

void WsolaTimeStretch::setTempo(double tempo) {
    const double clamped = clampd(tempo, kMinTempo, kMaxTempo);
    if (std::abs(clamped - _tempo) < 0.001) return;
    _tempo = clamped;
}

void WsolaTimeStretch::push(std::span<const float> interleavedInput) {
    if (interleavedInput.empty() || _channels <= 0) return;
    if (std::abs(_tempo - 1.0) < 1e-6) {
        // Unity: pass through without wiping any already-buffered output.
        _output.insert(_output.end(), interleavedInput.begin(), interleavedInput.end());
        _input.clear();
        _inputReadFrame = 0;
        _primed = false;
        std::fill(_overlap.begin(), _overlap.end(), 0.0f);
        std::fill(_previousTail.begin(), _previousTail.end(), 0.0f);
        return;
    }

    _input.insert(_input.end(), interleavedInput.begin(), interleavedInput.end());

    const std::size_t ch = static_cast<std::size_t>(_channels);
    const std::size_t frameFrames = static_cast<std::size_t>(_frameFrames);
    const std::size_t hopOut = frameFrames / 2;
    const std::size_t hopOutSamples = hopOut * ch;
    const std::size_t frameSamples = frameFrames * ch;
    const std::size_t searchSamples = static_cast<std::size_t>(_searchFrames) * ch;
    const std::size_t hopIn = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(hopOut * _tempo)));

    while ((_inputReadFrame * ch) + frameSamples + searchSamples <= _input.size()) {
        const std::size_t base = _inputReadFrame * ch;

        std::size_t bestOffset = 0;
        if (_primed && _previousTail.size() == hopOutSamples) {
            // Normalized-energy-safe cross-correlation on first half against previous frame's second half.
            double bestScore = -1e30;
            for (std::size_t offset = 0; offset <= searchSamples; offset += ch) {
                double dot = 0.0;
                for (std::size_t s = 0; s < hopOutSamples; ++s) {
                    dot += static_cast<double>(_input[base + offset + s]) * static_cast<double>(_previousTail[s]);
                }
                if (dot > bestScore) {
                    bestScore = dot;
                    bestOffset = offset;
                }
            }
        }

        const std::size_t src = base + bestOffset;
        if (!_primed) {
            // First window: save the second half into _overlap/_previousTail directly so no fade-in dip occurs.
            for (std::size_t s = 0; s < hopOutSamples; ++s) {
                _output.push_back(_input[src + s]);
                _overlap[s] = _input[src + hopOutSamples + s] * _window[hopOut + (s / ch)];
                _previousTail[s] = _input[src + hopOutSamples + s];
            }
            _primed = true;
        } else {
            // Overlap-add first half onto _overlap and emit hopOut finalized frames.
            const std::size_t outBase = _output.size();
            _output.resize(outBase + hopOutSamples);
            for (std::size_t s = 0; s < hopOutSamples; ++s) {
                const float w0 = _window[s / ch];
                _output[outBase + s] = _overlap[s] + _input[src + s] * w0;
            }
            // Second half becomes next overlap tail (bounds-safe: src + frameSamples <= _input.size()).
            for (std::size_t s = 0; s < hopOutSamples; ++s) {
                const float w1 = _window[hopOut + (s / ch)];
                const float sample = _input[src + hopOutSamples + s];
                _overlap[s] = sample * w1;
                _previousTail[s] = sample;
            }
        }

        _inputReadFrame += hopIn;
    }

    // Compact consumed input so memory stays bounded during long playback sessions.
    if (_inputReadFrame > frameFrames * 4) {
        const std::size_t dropSamples = _inputReadFrame * ch;
        if (dropSamples <= _input.size()) {
            _input.erase(_input.begin(), _input.begin() + static_cast<std::ptrdiff_t>(dropSamples));
            _inputReadFrame = 0;
        }
    }
}

std::size_t WsolaTimeStretch::availableOutputFrames() const { return _output.size() / static_cast<std::size_t>(_channels); }

std::size_t WsolaTimeStretch::read(std::span<float> interleavedOutput) {
    const std::size_t ch = static_cast<std::size_t>(_channels);
    const std::size_t wantFrames = interleavedOutput.size() / ch;
    const std::size_t availFrames = _output.size() / ch;
    const std::size_t frames = std::min(wantFrames, availFrames);
    const std::size_t count = frames * ch;
    std::copy_n(_output.begin(), static_cast<std::ptrdiff_t>(count), interleavedOutput.begin());
    _output.erase(_output.begin(), _output.begin() + static_cast<std::ptrdiff_t>(count));
    return frames;
}

} // namespace ot::audio
