#pragma once

#include "ui/Layout.h"
#include "ui/Shell.h"
#include "ui/Widget.h"

namespace ot::ui::detail {

struct LocalFilesHeaderLayout {
    gfx::Rect filter;
    float viewportTop = 0.0f;
};

struct DownloadsHeaderLayout {
    gfx::Rect url;
    float viewportTop = 0.0f;
};

LocalFilesHeaderLayout populateLocalFilesHeader(Widget& parent, ShellState& state, const gfx::Rect& content);
DownloadsHeaderLayout populateDownloadsHeader(Widget& parent, ShellState& state, const gfx::Rect& content);
void populateLocalFilesBody(Column& body, ShellState& state);
void populateDownloadsBody(Column& body, ShellState& state);

} // namespace ot::ui::detail
