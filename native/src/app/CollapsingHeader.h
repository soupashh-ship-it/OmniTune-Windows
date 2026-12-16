#pragma once

#include "app/HeaderCollapse.h"
#include "ui/Anim.h"

#include <optional>
#include <string>

namespace ot::app {

class HeaderTintAnimator {
public:
    void setSource(std::wstring sourceKey, std::optional<gfx::Color> color);
    void reset();
    void markPainted() { _painted = true; }
    gfx::Color washColor(const gfx::Theme& theme) const;
    void paintTint(gfx::Renderer& r, const gfx::Rect& page, const collapse::Frame& f, float amount,
                   const gfx::Theme& theme);
    bool fading() const { return _fade.running(); }
    const std::wstring& sourceKey() const { return _sourceKey; }

private:
    void applyColor(std::optional<gfx::Color> c);

    std::wstring _sourceKey;
    std::optional<gfx::Color> _from;
    std::optional<gfx::Color> _to;
    ui::Anim _fade{1.0f};
    bool _painted = false;
};

} // namespace ot::app
