#pragma once

#include "ui/Layout.h"
#include "ui/Shell.h"

namespace ot::ui::detail {

bool isCollectionPageRoute(Route route);
void populateCollectionPage(Column& body, ShellState& state);

} // namespace ot::ui::detail
