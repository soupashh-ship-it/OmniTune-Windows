#pragma once

#include <cstdint>
#include <string>

namespace ot::ui {

class CollapsingHeader;
class Column;
struct ShellState;

namespace detail {

std::wstring formatCompactListeners(int64_t count);
void populateArtistPage(CollapsingHeader& page, ShellState& state);
void populateTrackInfoPage(Column& body, ShellState& state);

} // namespace detail
} // namespace ot::ui
