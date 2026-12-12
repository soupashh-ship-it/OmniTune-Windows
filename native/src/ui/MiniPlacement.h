#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string_view>

namespace ot::ui {

struct MiniRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct MiniPosition {
    int x = 0;
    int y = 0;
};

MiniRect snapMiniRect(MiniRect rectangle, MiniRect workArea, int dpi);
bool miniRectVisibleOnWorkArea(MiniRect rectangle, MiniRect workArea, int minimumVisibleDip = 48, int dpi = 96);
std::optional<MiniPosition> readMiniPlayerPlace(const nlohmann::json& places, std::string_view mode);
nlohmann::json writeMiniPlayerPlace(nlohmann::json places, std::string_view mode, int x, int y);

} // namespace ot::ui
