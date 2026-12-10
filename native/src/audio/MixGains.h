// Mix gains for the two slots the engine can run at once: the outgoing and incoming track of a crossfade, and the
// 20 s preview, which must never be scaled by the main volume/mute path (it has its own gain).
#pragma once

namespace ot::audio {

struct CrossfadeGains {
    float outgoing = 1.0f;
    float incoming = 0.0f;
};

// Equal-power crossfade: outgoing^2 + incoming^2 == 1 across the whole ramp, so the sum never dips or peaks.
// `position` is 0 at the start of the fade and 1 at the end; outside [0,1] it is clamped.
CrossfadeGains crossfadeGains(float position);

// Preview sits in its own slot with its own gain: it is not affected by the main volume/mute, and the main track keeps
// playing underneath at a reduced level (v0.2.1 ducks the main slot to 35% while a preview is audible).
struct PreviewGains {
    float preview = 0.0f;
    float duckedMain = 1.0f;
};

PreviewGains previewGains(bool previewActive, float previewGain, float duckLevel = 0.35f);

// dB to linear, clamped so a broken tag cannot produce an infinite gain.
float dbToLinear(float db, float maxDb = 24.0f);
// ReplayGain application with the peak guard: the gain a track may use so that peak * gain never clips. When the tag
// would push the master over full scale, the gain is reduced to what the peak allows.
float replayGainLinear(float trackGainDb, float trackPeak, float maxBoostDb = 6.0f);

} // namespace ot::audio
