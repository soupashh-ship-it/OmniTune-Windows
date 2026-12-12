#include "ui/MiniPlacement.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <string>

namespace ot::ui {

namespace {

int dipToPixels(int dip, int dpi) {
    const int64_t safeDpi = dpi > 0 ? dpi : 96;
    const int64_t pixels = (static_cast<int64_t>(dip) * safeDpi + 48) / 96;
    return static_cast<int>((std::clamp)(pixels, 1LL, static_cast<int64_t>(0x3fffffff)));
}

int64_t distance(int a, int b) {
    return std::llabs(static_cast<int64_t>(a) - static_cast<int64_t>(b));
}

} // namespace

MiniRect snapMiniRect(MiniRect rectangle, MiniRect workArea, int dpi) {
    const int64_t width = static_cast<int64_t>(rectangle.right) - rectangle.left;
    const int64_t height = static_cast<int64_t>(rectangle.bottom) - rectangle.top;
    const int thresholdX = dipToPixels(12, dpi);
    const int thresholdY = dipToPixels(20, dpi);
    const int64_t workWidth = static_cast<int64_t>(workArea.right) - workArea.left;
    const int64_t workHeight = static_cast<int64_t>(workArea.bottom) - workArea.top;

    if (width > 0 && width <= workWidth) {
        if (distance(rectangle.left, workArea.left) <= thresholdX) rectangle.left = workArea.left;
        else if (distance(rectangle.right, workArea.right) <= thresholdX)
            rectangle.left = static_cast<int>(static_cast<int64_t>(workArea.right) - width);
        rectangle.right = static_cast<int>(static_cast<int64_t>(rectangle.left) + width);
    }
    if (height > 0 && height <= workHeight) {
        if (distance(rectangle.top, workArea.top) <= thresholdY) rectangle.top = workArea.top;
        else if (distance(rectangle.bottom, workArea.bottom) <= thresholdY)
            rectangle.top = static_cast<int>(static_cast<int64_t>(workArea.bottom) - height);
        rectangle.bottom = static_cast<int>(static_cast<int64_t>(rectangle.top) + height);
    }
    return rectangle;
}

bool miniRectVisibleOnWorkArea(MiniRect rectangle, MiniRect workArea, int minimumVisibleDip, int dpi) {
    const int64_t visibleWidth = (std::max)(int64_t{0},
        (std::min)(static_cast<int64_t>(rectangle.right), static_cast<int64_t>(workArea.right)) -
        (std::max)(static_cast<int64_t>(rectangle.left), static_cast<int64_t>(workArea.left)));
    const int64_t visibleHeight = (std::max)(int64_t{0},
        (std::min)(static_cast<int64_t>(rectangle.bottom), static_cast<int64_t>(workArea.bottom)) -
        (std::max)(static_cast<int64_t>(rectangle.top), static_cast<int64_t>(workArea.top)));
    const int minimumPixels = dipToPixels(minimumVisibleDip, dpi);
    return visibleWidth >= minimumPixels && visibleHeight >= minimumPixels;
}

std::optional<MiniPosition> readMiniPlayerPlace(const nlohmann::json& places, std::string_view mode) {
    if (!places.is_object() || mode.empty()) return std::nullopt;
    const auto value = places.find(std::string(mode));
    if (value == places.end() || !value->is_array() || value->size() < 2 ||
        !(*value)[0].is_number_integer() || !(*value)[1].is_number_integer()) return std::nullopt;
    try {
        const int64_t x = (*value)[0].get<int64_t>();
        const int64_t y = (*value)[1].get<int64_t>();
        if (x < (std::numeric_limits<int>::min)() || x > (std::numeric_limits<int>::max)() ||
            y < (std::numeric_limits<int>::min)() || y > (std::numeric_limits<int>::max)()) return std::nullopt;
        return MiniPosition{static_cast<int>(x), static_cast<int>(y)};
    } catch (...) {
        return std::nullopt;
    }
}

nlohmann::json writeMiniPlayerPlace(nlohmann::json places, std::string_view mode, int x, int y) {
    if (mode.empty()) return places;
    if (!places.is_object()) places = nlohmann::json::object();
    places[std::string(mode)] = nlohmann::json::array({x, y});
    return places;
}

} // namespace ot::ui
