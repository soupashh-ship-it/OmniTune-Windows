#pragma once

namespace ot::ui {

class CollapsingHeader;
class Column;
struct ShellState;

namespace detail {

void populateArtistPage(CollapsingHeader& page, ShellState& state);
void populateTrackInfoPage(Column& body, ShellState& state);

} // namespace detail
} // namespace ot::ui
