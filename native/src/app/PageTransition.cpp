#include "app/PageTransition.h"

#include "gfx/CoverImageCache.h"
#include "ui/Anim.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace ot::app {

namespace {

PageTransition* g_current = nullptr;

struct Armed {
    SharedCover cover;
    double at = 0.0;
};

std::optional<Armed> g_armed;

struct Origin {
    int pageId = 0;
    int fromId = 0;
    std::string key;
    gfx::Rect rect{};
};

std::vector<Origin> g_origins;

void remember(int pageId, int fromId, const SharedCover& c) {
    if (c.key.empty()) return;
    std::erase_if(g_origins, [&](const Origin& o) { return o.pageId == pageId && o.fromId == fromId; });
    g_origins.push_back({pageId, fromId, c.key, c.rect});
    if (g_origins.size() > 32) g_origins.erase(g_origins.begin());
}

const Origin* findOrigin(int pageId, int fromId) {
    for (auto it = g_origins.rbegin(); it != g_origins.rend(); ++it) {
        if (it->pageId == pageId && it->fromId == fromId) return &*it;
    }
    return nullptr;
}

bool flyable(const SharedCover& c) {
    return !c.rect.empty() && (c.paint || (!c.source.empty() && c.ready));
}

} // namespace

namespace pagetx {

bool enabled(bool settingPageTransitions) {
    if (ui::motion::reduced() || !settingPageTransitions) return false;
    BOOL on = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) && !on) return false;
    return true;
}

double motionScale() {
    wchar_t v[16] = {};
    if (GetEnvironmentVariableW(L"OT_MOTION_SCALE", v, 16) > 0) return std::clamp(_wtof(v), 1.0, 50.0);
    if (GetEnvironmentVariableW(L"SHADETUBE_MOTION_SCALE", v, 16) > 0) return std::clamp(_wtof(v), 1.0, 50.0);
    return 1.0;
}

void arm(SharedCover cover) { g_armed = Armed{std::move(cover), ui::frame::realNow()}; }

float presence(uint64_t ownerId) { return g_current && ownerId != 0 ? g_current->presenceOf(ownerId) : 1.0f; }

bool coverIncoming() { return g_current && g_current->coverIncoming(); }

void drawLikedTile(gfx::Renderer& r, const gfx::Rect& rect, float radius, const gfx::Theme& theme) {
    r.fillRect(rect, theme.accent, radius);
    const float s = std::max(16.0f, std::round(std::min(rect.width(), rect.height()) * 0.31f));
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    r.drawEmbeddedSvg(L"icons/16/heart-filled.svg", {cx - s * 0.5f, cy - s * 0.5f, cx + s * 0.5f, cy + s * 0.5f},
                      theme.onAccent);
}

SharedCover likedCover(uint64_t ownerId, const gfx::Rect& rect, float radius) {
    SharedCover s;
    s.rect = rect;
    s.radius = radius;
    s.ownerId = ownerId;
    s.key = "liked";
    s.paint = [](gfx::Renderer& r, const gfx::Rect& dst, float rad, const gfx::Theme& theme) {
        drawLikedTile(r, dst, rad, theme);
    };
    s.ready = true;
    return s;
}

SharedCover imageCover(uint64_t ownerId, const gfx::Rect& rect, float radius, std::wstring source, std::string key,
                       bool ready) {
    SharedCover s;
    s.rect = rect;
    s.radius = radius;
    s.ownerId = ownerId;
    s.source = std::move(source);
    s.key = std::move(key);
    s.ready = ready;
    return s;
}

} // namespace pagetx

PageTransition::PageTransition() : _prevCurrent(g_current) { g_current = this; }

PageTransition::~PageTransition() {
    if (g_current == this) g_current = _prevCurrent;
}

bool PageTransition::mostlyInside(const gfx::Rect& r, const gfx::Rect& area) {
    if (r.empty()) return false;
    const gfx::Rect i = r.intersect(area);
    return i.width() * i.height() >= r.width() * r.height() * 0.5f;
}

void PageTransition::clearOrigins() { g_origins.clear(); }

float PageTransition::presenceOf(uint64_t ownerId) const {
    if (!_flight.active() || ownerId == 0) return 1.0f;
    if (ownerId == _src.ownerId) return 0.0f;
    if (ownerId == _dst.ownerId) return _flight.targetPresence();
    return 1.0f;
}

bool PageTransition::coverIncoming() const {
    using P = ui::CoverFlight::Phase;
    return _target == Target::Slot && (_flight.phase() == P::Fly || _flight.phase() == P::Hold);
}

void PageTransition::clear() {
    _motion.stop();
    _flight.cancel();
    _target = Target::None;
    _src = _dst = {};
    _matchKey.clear();
    _outAlpha = 1.0f;
    _firstFrame = false;
}

void PageTransition::begin(
    bool hasOutgoing, ui::PageNav nav, bool isForwardHistory, int fromPageId, int toPageId, const gfx::Rect& hostWin,
    std::optional<SharedCover> outgoingSlot,
    const std::function<bool(const std::string& key, const gfx::Rect& nearRect, SharedCover& out)>& findMatch,
    bool settingPageTransitions) {
    const double now = ui::frame::now();
    float fromAlpha = 1.0f;
    if (_motion.running(now)) fromAlpha = std::max(0.0f, _motion.incoming(now).alpha);

    _flight.cancel();
    _target = Target::None;
    _src = _dst = {};
    _matchKey.clear();
    std::optional<Armed> armed;
    armed.swap(g_armed);

    if (!hasOutgoing || !pagetx::enabled(settingPageTransitions)) {
        _motion.stop();
        if (!hasOutgoing && pagetx::enabled(settingPageTransitions)) {
            _nav = ui::PageNav::Replace;
            _start = ui::frame::realNow();
            _scale = pagetx::motionScale();
            _motion.start(_nav, false, _start, _scale);
        }
        return;
    }

    _nav = nav;
    _start = ui::frame::realNow();
    _scale = pagetx::motionScale();
    _outAlpha = fromAlpha;

    if (nav == ui::PageNav::Push && !isForwardHistory && armed && _start - armed->at < 300.0 && flyable(armed->cover)) {
        _src = std::move(armed->cover);
        _target = Target::Slot;
        remember(toPageId, fromPageId, _src);
    } else if (nav == ui::PageNav::Back) {
        if (const Origin* o = findOrigin(fromPageId, toPageId)) {
            if (outgoingSlot && outgoingSlot->ready && flyable(*outgoingSlot) &&
                mostlyInside(outgoingSlot->rect, hostWin)) {
                _src = std::move(*outgoingSlot);
                _target = Target::Match;
                _matchKey = o->key;
                _matchNear = o->rect;
            }
        }
    } else if (nav == ui::PageNav::Push && isForwardHistory) {
        if (const Origin* o = findOrigin(toPageId, fromPageId)) {
            SharedCover s;
            if (findMatch && findMatch(o->key, o->rect, s) && flyable(s)) {
                _src = std::move(s);
                _target = Target::Slot;
            }
        }
    }

    const bool shared = _target != Target::None && _nav != ui::PageNav::Replace;
    if (!shared) _target = Target::None;
    if (shared) {
        _flight.start(_src.rect, _src.radius, _start, _scale);
        _firstFrame = true;
    }
    _motion.start(_nav, shared, _start, _scale);
}

void PageTransition::update(
    double now, const gfx::Rect& hostWin, const std::function<bool(SharedCover& out)>& resolveSlot,
    const std::function<bool(const std::string& key, const gfx::Rect& nearRect, SharedCover& out)>& resolveMatch) {
    if (!_flight.active()) return;

    SharedCover d;
    bool resolved = false;
    if (_target == Target::Slot && resolveSlot) {
        resolved = resolveSlot(d) && mostlyInside(d.rect, hostWin);
    } else if (_target == Target::Match && resolveMatch) {
        resolved = resolveMatch(_matchKey, _matchNear, d) && !d.rect.empty();
    }

    std::optional<ui::CoverFlight::Target> t;
    if (resolved) {
        t = ui::CoverFlight::Target{d.rect, d.radius, d.ready};
        _dst = std::move(d);
    } else {
        _dst.ownerId = 0;
    }

    if (_firstFrame && !t) {
        _flight.cancel();
        _target = Target::None;
        _src = _dst = {};
        _motion.start(_nav, false, _start, _scale);
    } else {
        _flight.update(now, t);
    }
    _firstFrame = false;
}

void PageTransition::drawFlight(gfx::Renderer& r, const gfx::Rect& clipArea, const gfx::Theme& theme) {
    if (!_flight.active() || _flight.alpha() <= 0.004f) return;
    const gfx::Rect rect = _flight.rect();
    if (rect.empty()) return;
    const float radius = std::min(_flight.radius(), std::min(rect.width(), rect.height()) * 0.5f);
    const float alpha = _flight.alpha();

    r.pushClip(clipArea);
    if (_src.paint) {
        r.pushOpacityLayer(rect, alpha);
        _src.paint(r, rect, radius, theme);
        r.popOpacityLayer();
    } else if (_dst.paint && _src.source.empty()) {
        r.pushOpacityLayer(rect, alpha);
        _dst.paint(r, rect, radius, theme);
        r.popOpacityLayer();
    } else {
        const std::wstring& chosenSource = !_dst.source.empty() && _dst.ready ? _dst.source : _src.source;
        const bool painted = !chosenSource.empty() && r.drawCachedCover(chosenSource, rect, alpha, radius);
        if (!painted) {
            if (_dst.paint) {
                r.pushOpacityLayer(rect, alpha);
                _dst.paint(r, rect, radius, theme);
                r.popOpacityLayer();
            } else {
                r.fillRect(rect, theme.bgElevated.mulAlpha(alpha), radius);
            }
        }
    }
    r.popClip();
}

void PageTransition::finishIfIdle() {
    if (!_flight.active() && _target != Target::None) {
        _target = Target::None;
        _src = _dst = {};
    }
}

} // namespace ot::app
