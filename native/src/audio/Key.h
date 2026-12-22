#pragma once
// Musical key and energy estimator ported from ShadeTube 0.18.0 (audio/Key.h):
// runs on the same decoded mono excerpt as Tempo (audio/Tempo: 11.025 kHz mono, >= 4 s).
// Standalone (ot_audio; tests/key). Notation, Camelot/Open Key codes, and compatibility: audio/KeyNotation.h.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ot::audio::key {

inline constexpr double kMinCorrelation = 0.45;
inline constexpr double kMinContrast = 0.12;

struct Estimate {
    int key = -1;              // 0..23 (audio/KeyNotation.h), -1 = no key found
    double confidence = 0;     // correlation of the best key (0..1)
    double margin = 0;         // (best - second best) / best
    double tuningCents = 0;    // deviation against A = 440 Hz
    double contrast = 0;       // chroma coefficient of variation
    std::vector<double> chroma;
    std::vector<double> scores;
};

struct Analysis {
    Estimate key;
    double energy = -1;        // 0..1, -1 = not measured (too short)
    double loudnessDb = 0;     // RMS of the excerpt, dBFS
    double centroidHz = 0;
    double onsetDensity = 0;
};

Estimate estimateKey(const float* mono, size_t frames, uint32_t rate);
double estimateEnergy(const float* mono, size_t frames, uint32_t rate, double* loudnessDb = nullptr,
                      double* centroidHz = nullptr, double* onsetDensity = nullptr);
Analysis analyze(const float* mono, size_t frames, uint32_t rate);

} // namespace ot::audio::key
