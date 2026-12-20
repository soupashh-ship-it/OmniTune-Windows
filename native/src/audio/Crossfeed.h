// Headphone crossfeed DSP (Wave 2A, D6-11): Bauer stereophonic-to-binaural network ported from ShadeTube 0.18.0
// src/audio/Crossfeed.h. Zero-cost bypass when Off; mono center passes bit-for-bit; denormal & NaN/Inf safe.
#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ot::audio {

enum class CrossfeedPreset { Off, Light, Medium, Strong };

struct CrossfeedParams {
    double cutHz = 0.0;
    double feedDb = 0.0;
};

CrossfeedParams crossfeedParams(CrossfeedPreset p);
const char* crossfeedId(CrossfeedPreset p);
CrossfeedPreset crossfeedFromId(std::string_view id);
double crossfeedLevel(double feedDb);
std::complex<double> crossfeedCross(CrossfeedPreset p, double freqHz, double sampleRate);
std::complex<double> crossfeedDirect(CrossfeedPreset p, double freqHz, double sampleRate);
double crossfeedDelay(CrossfeedPreset p, double freqHz, double sampleRate);

class Crossfeed {
public:
    static constexpr double kRampSeconds = 0.020;

    void configure(uint32_t sampleRate, uint32_t channels);
    void setPreset(CrossfeedPreset p);
    CrossfeedPreset preset() const { return preset_; }
    void reset();
    bool active() const { return channels_ == 2 && (level_ != 0.0 || rampLeft_ > 0); }
    void process(float* interleaved, size_t frames);

private:
    void targets(double& level, double& pole) const;

    uint32_t rate_ = 0;
    uint32_t channels_ = 0;
    CrossfeedPreset preset_ = CrossfeedPreset::Off;
    double level_ = 0.0, levelTarget_ = 0.0, levelStep_ = 0.0;
    double pole_ = 0.0, poleTarget_ = 0.0, poleStep_ = 0.0;
    uint32_t rampLeft_ = 0;
    double lp_ = 0.0, prev_ = 0.0;
};

} // namespace ot::audio
