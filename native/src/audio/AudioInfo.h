// Audio engine capability probe. Real DSP/output modules land here in Phase 1; this header is the seam the CLI
// diagnostic uses so it never has to know which backends are compiled in.
#pragma once

#include <string>
#include <vector>

namespace ot::audio {

struct AudioFormatInfo {
    int sampleRate = 0;
    int channels = 0;
    int bitsPerSample = 0;
    std::wstring name;   // device (share mode) friendly name
};

// Sample rates the exclusive-mode prober must try, highest fidelity first (v0.2.1 probes the track's native rate).
std::vector<int> supportedProbeRates();

// Human-readable one-liner for --test-stream output.
std::string engineSummary();

} // namespace ot::audio
