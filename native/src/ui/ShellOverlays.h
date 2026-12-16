#pragma once
// Retained OverlayLayer modals for OmniTune: CastPicker, RemoteQr, VideoPicker, LyricsPicker,
// RadioCountryMenu, RadioCustomDialog, and LyricsFullscreen.
#include "ui/Shell.h"
#include "ui/Window.h"

namespace ot::ui::detail {

void syncShellModals(Window& window, ShellState& state);

} // namespace ot::ui::detail
