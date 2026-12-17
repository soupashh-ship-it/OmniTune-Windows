#pragma once

#include "ui/Layout.h"
#include "ui/Shell.h"

namespace ot::ui::detail {

void populateRadioPage(Column& body, ShellState& state);
void populateStationMixPage(Column& body, ShellState& state);
void populateSmartListsPage(Column& body, ShellState& state);

} // namespace ot::ui::detail
