#pragma once
// Retained OverlayLayer modals for OmniTune: CastPicker, RemoteQr, VideoPicker, LyricsPicker,
// RadioCountryMenu, RadioCustomDialog, and LyricsFullscreen.
#include "ui/Shell.h"
#include "ui/Window.h"

namespace ot::ui::detail {

bool shellOverlayOpenImpl(const Window& window, ShellOverlayId overlay);
void openShellOverlayImpl(Window& window, ShellState& state, ShellOverlayId overlay);
void closeShellOverlayImpl(Window& window, ShellState& state, ShellOverlayId overlay);
void syncShellOverlays(Window& window, ShellState& state);

} // namespace ot::ui::detail
