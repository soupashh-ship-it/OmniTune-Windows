#pragma once
// Shared overlay surface: tokens radius, 1 px hairline.strong outline, two-layer shadow and the acrylic material
// (wrapping ot::gfx::Acrylic) with its opaque fallback.
#include "gfx/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"

#include <cstddef>
#include <cstdint>

namespace ot::ui {

class Window;

namespace overlay {

// Duration of an overlay animation: ms, or 0 with reduce-motion or Windows' animation effects off.
double duration(double ms);
bool animated();
float radius();
bool acrylicAllowed();

enum class Elevation { Tooltip, Menu, Toast, Dialog };
Color surfaceColor(Elevation e);
void paintShadow(Canvas& c, const Rect& r, Elevation e);

} // namespace overlay

class Acrylic {
public:
    Acrylic();
    ~Acrylic();
    Acrylic(const Acrylic&) = delete;
    Acrylic& operator=(const Acrylic&) = delete;

    void capture(Canvas& c, Window& w, const Rect& area, Color surface);
    void paint(Canvas& c, const Rect& r, float radius, Color surface) const;
    void release();
    bool ready() const { return impl_.ready(); }

    static int captureCount();
    static size_t liveBytes();

private:
    bool needsCapture(Window& w, const Rect& area, Color surface, float scale, uint64_t themeHash);

    gfx::Acrylic impl_;
    Rect area_{};          // requested surface union (window DIPs)
    Rect captured_{};      // plus the blur margin
    Color surface_{};
    float scale_ = 0;
    uint64_t device_ = 0, theme_ = 0, content_ = 0, seen_ = 0;
    double capturedAt_ = 0, seenAt_ = 0;
    bool has_ = false;
};

// Shadow, material (or the opaque surface color without one) and the 1 px outline of an overlay surface.
void paintOverlaySurface(Canvas& c, const Rect& r, overlay::Elevation e, const Acrylic* material);

} // namespace ot::ui
