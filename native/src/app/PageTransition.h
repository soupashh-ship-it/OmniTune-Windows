#pragma once

#include "gfx/Renderer.h"
#include "gfx/Theme.h"
#include "ui/PageMotion.h"

#include <functional>
#include <optional>
#include <string>

namespace ot::app {

struct SharedCover {
    gfx::Rect rect{};
    float radius = 2.0f;
    std::wstring source;
    std::string key;
    std::function<void(gfx::Renderer&, const gfx::Rect&, float radius, const gfx::Theme&)> paint;
    uint64_t ownerId = 0;
    bool ready = true;
};

namespace pagetx {

bool enabled(bool settingPageTransitions = true);
void arm(SharedCover cover);
float presence(uint64_t ownerId);
bool coverIncoming();
double motionScale();
void drawLikedTile(gfx::Renderer& r, const gfx::Rect& rect, float radius, const gfx::Theme& theme);
SharedCover likedCover(uint64_t ownerId, const gfx::Rect& rect, float radius);
SharedCover imageCover(uint64_t ownerId, const gfx::Rect& rect, float radius, std::wstring source, std::string key,
                       bool ready);

} // namespace pagetx

class PageTransition {
public:
    enum class Target { None, Slot, Match };

    PageTransition();
    ~PageTransition();
    PageTransition(const PageTransition&) = delete;
    PageTransition& operator=(const PageTransition&) = delete;

    void begin(bool hasOutgoing, ui::PageNav nav, bool isForwardHistory, int fromPageId, int toPageId,
               const gfx::Rect& hostWin, std::optional<SharedCover> outgoingSlot,
               const std::function<bool(const std::string& key, const gfx::Rect& nearRect, SharedCover& out)>& findMatch,
               bool settingPageTransitions = true);

    void update(double now, const gfx::Rect& hostWin, const std::function<bool(SharedCover& out)>& resolveSlot,
                const std::function<bool(const std::string& key, const gfx::Rect& nearRect, SharedCover& out)>&
                    resolveMatch);

    void clear();

    bool pagesRunning(double now) const { return _motion.running(now); }
    ui::PageLayer outgoing(double now) const { return _motion.outgoing(now); }
    ui::PageLayer incoming(double now) const { return _motion.incoming(now); }
    ui::PageNav nav() const { return _nav; }
    float outAlpha() const { return _outAlpha; }

    bool flightActive() const { return _flight.active(); }
    bool flightAnimating() const { return _flight.animating(); }
    ui::CoverFlight::Phase flightPhase() const { return _flight.phase(); }
    double flightWakeAt() const { return _flight.wakeAt(); }
    gfx::Rect flightRect() const { return _flight.rect(); }
    float flightRadius() const { return _flight.radius(); }
    float flightAlpha() const { return _flight.alpha(); }

    void drawFlight(gfx::Renderer& r, const gfx::Rect& clipArea, const gfx::Theme& theme);

    float presenceOf(uint64_t ownerId) const;
    bool coverIncoming() const;
    void finishIfIdle();

    static bool mostlyInside(const gfx::Rect& r, const gfx::Rect& area);
    static void clearOrigins();

private:
    ui::PageMotion _motion;
    ui::CoverFlight _flight;
    ui::PageNav _nav = ui::PageNav::Replace;
    double _start = 0.0;
    double _scale = 1.0;
    float _outAlpha = 1.0f;
    SharedCover _src{};
    SharedCover _dst{};
    Target _target = Target::None;
    std::string _matchKey;
    gfx::Rect _matchNear{};
    bool _firstFrame = false;
    PageTransition* _prevCurrent = nullptr;
};

} // namespace ot::app
