#pragma once

#include "ui/Layout.h"
#include "ui/Shell.h"

namespace ot::ui::detail {

class PodcastEpisodeList : public Widget {
public:
    virtual void updateViewport(float top, float bottom) = 0;
};

void populatePodcastsPage(Column& body, ShellState& state);
void populateSocialPage(Column& body, ShellState& state);
void populateProfilePage(Column& body, ShellState& state);

} // namespace ot::ui::detail
