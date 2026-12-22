#pragma once
// Musical key representation, Camelot/Musical/Open Key conversion, parser, and harmonic compatibility.
// Ported from ShadeTube 0.18.0 (audio/KeyNotation.h). Standalone (std only).
// Key index: 0..11 major (C=0 .. B=11), 12..23 minor (C min=12 .. A min=21 .. B min=23), -1 = none.
#include <string>
#include <string_view>

namespace ot::audio::key {

inline constexpr int kNone = -1;
inline constexpr int kCount = 24;

inline bool valid(int k) { return k >= 0 && k < kCount; }
inline bool isMinor(int k) { return k >= 12; }
inline int tonic(int k) { return k % 12; }
inline int make(int tonicPc, bool minor) { return ((tonicPc % 12 + 12) % 12) + (minor ? 12 : 0); }

int relative(int k);
std::string name(int k);          // "C", "C#m", "Eb", "Bbm" (ID3 TKEY)
std::string camelot(int k);       // "8A" / "8B"
int camelotNumber(int k);         // 1..12 (0 for none)
std::string musical(int k);       // "C maj" / "A min"
std::string openKey(int k);       // "1d" / "1m"

// Formats a stored camelotKey/musicalKey pair according to mode: "camelot" | "musical" | "openkey" | "both".
std::string formatForNotation(std::string_view camelotOrRaw, std::string_view musicalOrRaw, std::string_view mode);

int parse(std::string_view text);
int camelotSteps(int a, int b);
bool compatible(int a, int b);
float harmonicCost(int a, int b);

} // namespace ot::audio::key
