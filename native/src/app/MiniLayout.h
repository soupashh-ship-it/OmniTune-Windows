#pragma once
// Mini player geometry (ported from ShadeTube app/MiniLayout): modes and sizes, the anchor a mode switch keeps in
// place, snapping to a work area while dragged, square resizing and the remembered placement per mode.
// Plain arithmetic on screen pixels; standalone (windows.h only).
#include "ui/Platform.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::app::mini {

enum class Mode { Strip, Square, Wide };
inline constexpr Mode kModes[] = {Mode::Strip, Mode::Square, Mode::Wide};
const char* modeId(Mode m);
std::optional<Mode> parseMode(std::string_view id);
Mode nextMode(Mode m);

struct SizeDip {
    float w = 0, h = 0;
};
inline constexpr SizeDip kStripSize{380, 56}, kWideSize{520, 168};
inline constexpr float kSquareDefault = 240, kSquareMin = 168, kSquareMax = 480;
SizeDip sizeFor(Mode m, float squareSide = kSquareDefault);
float clampSquare(float side);

inline constexpr float kSnapMargin = 12, kSnapThreshold = 20, kAnchorSlack = 6;

enum class Align { Start, Center, End };
struct Anchor {
    Align h = Align::End, v = Align::End;
    bool operator==(const Anchor&) const = default;
};
Anchor anchorFor(const RECT& window, const RECT& work, int edgePx);
RECT resizeAround(const RECT& window, int w, int h, Anchor a);

RECT snapToWork(const RECT& r, const RECT& work, int marginPx, int thresholdPx);
RECT fitInto(const RECT& r, const RECT& work);
RECT defaultPlace(const RECT& work, int w, int h, int marginPx);

RECT resizeSquare(const RECT& start, int edge, POINT delta, int minPx, int maxPx);

RECT lerpRect(const RECT& a, const RECT& b, float t);

struct Place {
    int x = 0, y = 0;
    float w = 0, h = 0;
};
std::optional<Place> parsePlace(const std::vector<int>& v);
std::vector<int> formatPlace(const Place& p);

} // namespace ot::app::mini
