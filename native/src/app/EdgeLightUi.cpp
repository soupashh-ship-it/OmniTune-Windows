#include "app/EdgeLightUi.h"

#include "gfx/Window.h"
#include "ui/Anim.h"
#include "ui/Micro.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ot::app {

namespace {

using edgelight::Perimeter;
using edgelight::Piece;

constexpr size_t kStops = 22;

void beamStops(std::pair<float, gfx::Color> (&out)[kStops], const gfx::Color& accent, float alpha) {
    size_t n = 0;
    const auto add = [&](float d) {
        if (n < kStops) out[n++] = {d, edgelight::beamColor(accent, alpha * edgelight::tailAlpha(d))};
    };
    add(0.0f);
    add(edgelight::kHeadFrac * 0.5f);
    add(edgelight::kHeadFrac);
    for (int k = 1; k <= 18; ++k) add(edgelight::kHeadFrac + 0.05f * static_cast<float>(k));
    add(1.0f);
}

void paintEdge(gfx::Renderer& r, const Perimeter& edge, const Piece& piece, float head, float beam,
               const std::pair<float, gfx::Color> (&stops)[std::size(edgelight::kBands)][kStops]) {
    if (!(piece.s1 - piece.s0 > 0.01f)) return;
    const float sMid = (piece.s0 + piece.s1) * 0.5f;
    for (size_t b = 0; b < std::size(edgelight::kBands); ++b) {
        const edgelight::Band& band = edgelight::kBands[b];
        const edgelight::Sample m = edge.at(sMid, (band.inset0 + band.inset1) * 0.5f);
        const gfx::Point from{m.point.x + m.tangent.x * (head - sMid), m.point.y + m.tangent.y * (head - sMid)};
        const gfx::Point to{m.point.x + m.tangent.x * (head - beam - sMid),
                            m.point.y + m.tangent.y * (head - beam - sMid)};
        r.fillLinearGradient(edge.band(piece, band.inset0, band.inset1), from, to, stops[b], kStops);
    }
}

void paintCorner(gfx::Renderer& r, const Perimeter& edge, const Piece& piece, float head, float beam,
                 const gfx::Color& accent, float alpha) {
    const float a = alpha * edgelight::tailAlpha((head - (piece.s0 + piece.s1) * 0.5f) / beam);
    if (a <= 0.002f) return;
    r.pushClip(edge.cornerBox(piece.segment));
    for (const edgelight::Band& band : edgelight::kBands) {
        if (edge.squareBand(band.inset1)) continue;
        const edgelight::CornerArc arc = edge.arc(piece.segment, (band.inset0 + band.inset1) * 0.5f);
        r.drawArc(arc.center, arc.radius, arc.startDeg + 90.0f * piece.t0, 90.0f * (piece.t1 - piece.t0),
                  edgelight::beamColor(accent, a * band.alpha), band.inset1 - band.inset0);
    }
    r.popClip();
}

} // namespace

void EdgeLightView::paint(gfx::Renderer& r, gfx::Window& window, const gfx::Theme& theme, bool enabled, bool playing,
                          float cornerRadius) {
    edgelight::Inputs in;
    in.enabled = enabled;
    in.playing = playing;
    in.shown = window.isShown();
    in.fullscreen = window.isFullscreen();
    in.animations = ui::motion::systemAnimations();
    in.reducedMotion = ui::motion::reduced();

    _light.step(ui::frame::now(), edgelight::decide(in));
    if (!_light.visible() && !_light.animating()) return;

    const float w = static_cast<float>(r.width()) / std::max(0.5f, r.dpiScale());
    const float h = static_cast<float>(r.height()) / std::max(0.5f, r.dpiScale());
    const Perimeter edge({0.0f, 0.0f, w, h}, cornerRadius);
    const float length = edge.length();
    const float beam = edgelight::beamLength(length);
    if (!(beam > 0.0f)) return;

    const float head = static_cast<float>(_light.phase()) * length;
    if (_light.visible()) {
        const gfx::Color accent = theme.accent;
        const float alpha = edgelight::peakAlpha(theme.light) * _light.visibility();
        std::pair<float, gfx::Color> stops[std::size(edgelight::kBands)][kStops];
        for (size_t b = 0; b < std::size(edgelight::kBands); ++b) {
            beamStops(stops[b], accent, alpha * edgelight::kBands[b].alpha);
        }
        for (const Piece& piece : edge.pieces(head - beam, head)) {
            if (Perimeter::isCorner(piece.segment)) paintCorner(r, edge, piece, head, beam, accent, alpha);
            else paintEdge(r, edge, piece, head, beam, stops);
        }
    }

    if (_light.animating() && window.isShown()) window.invalidateAfter(edgelight::kFrameMs);
}

} // namespace ot::app
