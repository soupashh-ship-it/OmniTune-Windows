#pragma once

#include <array>
#include <cstddef>
#include <string_view>

namespace ot::audio {

struct EqPresetDefinition {
    const char* id;
    const wchar_t* label;
    std::array<float, 10> gainsDb;
};

// Shared preset table (v0.2.1 Equalizer10Band.Presets) consumed by both Equalizer DSP and the UI shell without adding
// an ot_ui -> ot_audio link dependency.
inline constexpr std::array<EqPresetDefinition, 15> kEqPresets = {{
    {"flat", L"Flat", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"bass", L"Bass Boost", {6, 5, 4, 2, 0.5f, 0, 0, 0, 0, 0}},
    {"bass-cut", L"Bass Cut", {-6, -5, -4, -2, -0.5f, 0, 0, 0, 0, 0}},
    {"treble", L"Treble Boost", {0, 0, 0, 0, 0, 0.5f, 1.5f, 3, 5, 6}},
    {"treble-cut", L"Treble Cut", {0, 0, 0, 0, 0, -0.5f, -1.5f, -3, -5, -6}},
    {"vocal", L"Vocal", {-2, -2, -1, 1, 3, 4, 3.5f, 2.5f, 1, 0}},
    {"pop", L"Pop", {-1, 0, 1.5f, 3, 3.5f, 2, 0, -0.5f, -0.5f, -1}},
    {"rock", L"Rock", {4.5f, 3.5f, 2, 0, -1, -1, 0.5f, 2, 3, 3.5f}},
    {"hiphop", L"Hip-Hop", {5, 4.5f, 2, 3, -0.5f, -1, 1, -0.5f, 2, 3}},
    {"electronic", L"Electronic", {5, 4, 1.5f, 0, -2, 1.5f, 0.5f, 1.5f, 4, 5}},
    {"jazz", L"Jazz", {3, 2, 1, 2, -1.5f, -1.5f, 0, 1, 2, 3}},
    {"classical", L"Classical", {3, 2.5f, 1.5f, 1, 0, 0, 0, 1, 2, 2.5f}},
    {"acoustic", L"Acoustic", {3, 3, 2, 1, 1.5f, 1, 2, 2.5f, 2, 1}},
    {"loudness", L"Loudness", {4, 3, 1, 0, -1, -0.5f, 0, 1, 3, 3.5f}},
    {"speech", L"Speech", {-4, -3, -1, 1, 3, 4, 4, 3, 1, -1}},
}};

inline std::size_t findEqPresetIndex(std::string_view id) {
    for (std::size_t i = 0; i < kEqPresets.size(); ++i) {
        if (kEqPresets[i].id == id) return i;
    }
    return static_cast<std::size_t>(-1);
}

} // namespace ot::audio
