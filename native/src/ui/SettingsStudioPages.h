#pragma once

#include "ui/Layout.h"
#include "ui/Shell.h"

namespace ot::ui::detail {

// Retained, scrollable implementations for the four routes in Pass 7.8.
class SettingsStudioPage final : public ScrollPage {
public:
    SettingsStudioPage(Route route, ShellState& state);
    ~SettingsStudioPage() override;

    void syncFromState();
    Route route() const { return route_; }

private:
    struct Impl;
    Route route_;
    ShellState* state_;
    std::unique_ptr<Impl> impl_;
};

bool isSettingsStudioRoute(Route route);

} // namespace ot::ui::detail
