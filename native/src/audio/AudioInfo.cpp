#include "audio/AudioInfo.h"

#include <array>
#include <cstdio>

namespace ot::audio {

std::vector<int> supportedProbeRates() { return {192000, 176400, 96000, 88200, 48000, 44100, 32000, 22050}; }

std::string engineSummary() {
    char buf[160];
    std::snprintf(buf, sizeof buf, "WASAPI shared+exclusive, DSP chain ready, probe rates %zu", supportedProbeRates().size());
    return buf;
}

} // namespace ot::audio
