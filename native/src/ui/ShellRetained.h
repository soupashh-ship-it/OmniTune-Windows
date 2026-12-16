#pragma once
// Retained primary ShellRoot widget tree hosting chrome, route ScrollViews, genuine retained TextBox
// widgets, focusable controls, and Window integration for OmniTune.
#include "ui/Shell.h"
#include "ui/Window.h"

namespace ot::ui::detail {

using TransitionSourceFn = const ShellState* (*)(void*);

struct ShellRetainedSession {
    ot::ui::Window* window = nullptr;
    std::weak_ptr<void> windowLifetime;
    std::unique_ptr<ot::ui::Window> ownedWindow;
    class ShellRoot* root = nullptr;
    bool mousePressActive = false;
    bool mouseDownHandled = false;
    bool inputModifiersValid = false;
    bool inputControlPressed = false;
    bool inputShiftPressed = false;
    bool inputAltPressed = false;
};

// Mounts ShellRoot onto an external primary ui::Window (main.cpp or tests).
void mountShellWindowImpl(Window& window, ShellState& state, TransitionSourceFn transitionSource, void* user);
void syncShellWindowImpl(Window& window, ShellState& state);
Window* ensureShellWindowImpl(ShellState& state);
bool dispatchShellInputImpl(ShellState& state, const ShellInput& input);
void paintShellRootImpl(ot::gfx::Renderer& renderer, ShellState& state, const ShellState* transitionFrom);
void syncScrollStateFromPhysics(ShellState& state, float dt);

} // namespace ot::ui::detail
