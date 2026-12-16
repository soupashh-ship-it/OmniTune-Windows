#include "ui/Acrylic.h"

#include "gfx/Device.h"
#include "gfx/Theme.h"
#include "ui/Micro.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <windows.h>

namespace ot::ui {

namespace {

uint64_t hashTheme() {
    const gfx::Theme& t = currentTheme();
    uint64_t h = t.light ? 0x517cc1b727220a95ull : 0x100000001b3ull;
    const auto addColor = [&h](const Color& c) {
        const auto add = [&h](float v) {
            const uint32_t q = static_cast<uint32_t>(std::clamp(std::lround(v * 255.0f), 0l, 255l));
            h ^= q + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        };
        add(c.r); add(c.g); add(c.b); add(c.a);
    };
    addColor(t.bgBase); addColor(t.bgElevated); addColor(t.bgOverlay); addColor(t.accent);
    return h;
}

bool contains(const Rect& outer, const Rect& inner) {
    constexpr float e = 0.5f;
    return inner.left >= outer.left - e && inner.top >= outer.top - e && inner.right <= outer.right + e &&
           inner.bottom <= outer.bottom + e;
}

} // namespace

namespace overlay {

bool animated() {
    if (motion::reduced() || !motion::systemAnimations()) return false;
    BOOL on = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) on = TRUE;
    return on != FALSE;
}

double duration(double ms) { return animated() ? ms : 0.0; }

float radius() { return radii().menu > 2.f ? radii().menu : 14.f; }

bool acrylicAllowed() {
    static double checkedAt = -1e9;
    static bool allowed = true;
    wchar_t env[16]{};
    if (GetEnvironmentVariableW(L"OMNITUNE_ACRYLIC", env, 16) > 0 ||
        GetEnvironmentVariableW(L"SHADETUBE_ACRYLIC", env, 16) > 0) {
        const std::wstring_view s(env);
        if (s == L"force") return true;
        if (s == L"off") return false;
    }
    const double now = frame::realNow();
    if (now - checkedAt < 1000) return allowed;
    checkedAt = now;
    DWORD value = 1, size = sizeof value;
    const bool transparency =
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS ||
        value != 0;
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof hc;
    const bool highContrast =
        SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    allowed = transparency && !highContrast;
    return allowed;
}

Color surfaceColor(Elevation e) {
    const auto& c = colors();
    switch (e) {
    case Elevation::Menu: return c.bgOverlay;
    case Elevation::Dialog: return c.bgRaised;
    default: return c.bgElevated;
    }
}

void paintShadow(Canvas& c, const Rect& r, Elevation e) {
    const auto& col = colors();
    const float rad = radius();
    switch (e) {
    case Elevation::Tooltip:
        c.shadow(r, rad, 3, 1, col.shadowToast.mulAlpha(0.35f));
        c.shadow(r, rad, 12, 4, col.shadowToast.mulAlpha(0.45f));
        break;
    case Elevation::Menu:
        c.shadow(r, rad, 4, 1, col.shadowMenu.mulAlpha(0.4f));
        c.shadow(r, rad, 32, 12, col.shadowMenu.mulAlpha(0.75f));
        break;
    case Elevation::Toast:
        c.shadow(r, rad, 4, 1, col.shadowToast.mulAlpha(0.4f));
        c.shadow(r, rad, 24, 8, col.shadowToast.mulAlpha(0.8f));
        break;
    case Elevation::Dialog:
        c.shadow(r, rad, 6, 2, col.shadowDialog.mulAlpha(0.4f));
        c.shadow(r, rad, 64, 24, col.shadowDialog.mulAlpha(0.8f));
        break;
    }
}

} // namespace overlay

Acrylic::Acrylic() = default;
Acrylic::~Acrylic() { release(); }

int Acrylic::captureCount() { return gfx::Acrylic::captureCount(); }
size_t Acrylic::liveBytes() { return gfx::Acrylic::liveBytes(); }

void Acrylic::release() {
    impl_.release();
    has_ = false;
}

bool Acrylic::needsCapture(Window& w, const Rect& area, Color surface, float scale, uint64_t themeHash) {
    if (!has_ || !impl_.ready()) return true;
    if (device_ != gfx::Device::get().generation() || theme_ != themeHash) return true;
    if (std::fabs(scale_ - scale) > 0.01f) return true;
    if (std::fabs(surface_.r - surface.r) > 0.005f || std::fabs(surface_.g - surface.g) > 0.005f ||
        std::fabs(surface_.b - surface.b) > 0.005f || std::fabs(surface_.a - surface.a) > 0.005f)
        return true;
    if (!contains(area_, area)) return true;
    const uint64_t change = w.lastChangeIn(content_, area_.inset(-gfx::Acrylic::kMarginDip));
    if (!change) {
        content_ = w.contentGeneration();
        return false;
    }
    const double now = frame::realNow();
    if (change != seen_) {
        seen_ = change;
        seenAt_ = now;
    }
    const double due = std::min(seenAt_ + gfx::Acrylic::kSettleMs, capturedAt_ + gfx::Acrylic::kMaxStaleMs);
    if (now >= due) return true;
    w.invalidateAfter(due - now + 1);
    return false;
}

void Acrylic::capture(Canvas& c, Window& w, const Rect& area, Color surface) {
    if (area.empty()) return;
    if (!overlay::acrylicAllowed()) {
        release();
        return;
    }
    const float scale = std::max(0.25f, c.renderer().dpiScale());
    const uint64_t themeHash = hashTheme();
    if (!needsCapture(w, area, surface, scale, themeHash)) return;
    impl_.release();
    const double now = frame::realNow();
    impl_.capture(c.renderer(), area, surface, themeHash, w.contentGeneration(), now, true, currentTheme().light);
    if (impl_.ready()) {
        has_ = true;
        area_ = area;
        captured_ = area.inset(-gfx::Acrylic::kMarginDip);
        surface_ = surface;
        scale_ = scale;
        device_ = gfx::Device::get().generation();
        theme_ = themeHash;
        content_ = seen_ = w.contentGeneration();
        capturedAt_ = seenAt_ = now;
    } else {
        has_ = false;
    }
}

void Acrylic::paint(Canvas& c, const Rect& r, float radius, Color surface) const {
    if (has_) {
        impl_.paint(c.renderer(), r, radius, colors().bgBase, surface, currentTheme().light);
    } else {
        c.fillRounded(r, radius, surface);
    }
}

void paintOverlaySurface(Canvas& c, const Rect& r, overlay::Elevation e, const Acrylic* material) {
    if (r.empty()) return;
    const float rad = overlay::radius();
    const Color surface = overlay::surfaceColor(e);
    overlay::paintShadow(c, r, e);
    if (material) material->paint(c, r, rad, surface);
    else c.fillRounded(r, rad, surface);
    c.strokeRounded(r, rad, colors().hairStrong);
}

} // namespace ot::ui
