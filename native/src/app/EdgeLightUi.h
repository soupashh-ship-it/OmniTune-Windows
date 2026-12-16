#pragma once

#include "app/EdgeLight.h"
#include "gfx/Renderer.h"
#include "gfx/Theme.h"

namespace ot::gfx {
class Window;
}

namespace ot::app {

class EdgeLightView {
public:
    void paint(gfx::Renderer& r, gfx::Window& window, const gfx::Theme& theme, bool enabled, bool playing,
               float cornerRadius);

private:
    edgelight::Light _light;
};

} // namespace ot::app
