#pragma once

#include "ui/Layout.h"
#include "ui/Shell.h"

namespace ot::ui::detail {

void populateListeningStatsPage(Column& body, ShellState& state);
void populateNewReleasesPage(Column& body, ShellState& state);
void populateYearReviewPage(Widget& parent, ShellState& state, const Rect& content);

} // namespace ot::ui::detail
