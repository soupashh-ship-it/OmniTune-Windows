#include "app/PageTransition.h"
#include "ui/Anim.h"
#include "ui/Micro.h"
#include "ui/PageMotion.h"

#include <cmath>
#include <cstdio>
#include <optional>

using namespace ot::ui;
using ot::gfx::Rect;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (cond) {                                                                       \
            std::printf("  ok    %s\n", #cond);                                           \
        } else {                                                                          \
            std::printf("  FAIL  %s  (line %d)\n", #cond, __LINE__);                      \
            ++g_failures;                                                                 \
        }                                                                                 \
    } while (0)

Rect rectXYWH(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }
Rect offsetRect(const Rect& r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }

bool approx(float a, float b, float eps = 1e-3f) { return std::abs(a - b) <= eps; }

bool sameRect(const Rect& a, const Rect& b, float eps = 1e-3f) {
    return approx(a.left, b.left, eps) && approx(a.top, b.top, eps) &&
           approx(a.width(), b.width(), eps) && approx(a.height(), b.height(), eps);
}

float dist(const Rect& a, const Rect& b) {
    return std::abs(a.left - b.left) + std::abs(a.top - b.top) +
           std::abs(a.width() - b.width()) + std::abs(a.height() - b.height());
}

constexpr double kFrame = 1000.0 / 144.0;

void durations() {
    std::printf("durations\n");
    PageMotion m;
    m.start(PageNav::Push, false, 0);
    CHECK(m.duration() >= 180 && m.duration() <= 240);
    CHECK(m.running(100) && !m.running(m.duration() + 0.1));
    m.start(PageNav::Back, true, 0);
    CHECK(m.shared() && m.duration() >= 180 && m.duration() <= 240);
    m.start(PageNav::Replace, true, 0);
    CHECK(!m.shared() && m.duration() >= 180 && m.duration() <= 240);
    m.start(PageNav::Push, false, 1000, 10);
    CHECK(approx(static_cast<float>(m.duration()), static_cast<float>(PageMotion::kSlideMs * 10)));
    m.stop();
    CHECK(!m.running(1001));
    CHECK(m.incoming(1001).identity());
    CHECK(m.outgoing(1001).alpha == 0);
}

void push() {
    std::printf("push\n");
    PageMotion m;
    m.start(PageNav::Push, false, 0);
    const double d = m.duration();
    CHECK(approx(m.outgoing(0).alpha, 1) && approx(m.outgoing(0).dx, 0));
    CHECK(approx(m.incoming(0).alpha, 0) && approx(m.incoming(0).dx, PageMotion::kInShift));
    bool outMono = true, inMono = true, inAlphaMono = true, outLeft = true, inFromRight = true;
    float pa = 2, pdx = 1, pia = -1, pidx = 1e9f;
    for (double t = 0; t <= d; t += kFrame) {
        const PageLayer o = m.outgoing(t), i = m.incoming(t);
        outMono &= o.alpha <= pa + 1e-6f && o.dx <= pdx + 1e-6f;
        outLeft &= o.dx <= 0;
        inMono &= i.dx <= pidx + 1e-6f;
        inFromRight &= i.dx >= 0;
        inAlphaMono &= i.alpha >= pia - 1e-6f;
        pa = o.alpha;
        pdx = o.dx;
        pia = i.alpha;
        pidx = i.dx;
    }
    CHECK(outMono && outLeft);
    CHECK(inMono && inFromRight && inAlphaMono);
    CHECK(approx(m.outgoing(d * 0.4).alpha, 0) && m.outgoingDone(d * 0.41) && !m.outgoingDone(d * 0.3));
    CHECK(approx(m.outgoing(d * 0.4).dx, -PageMotion::kOutShift));
    CHECK(approx(m.incoming(d * 0.3).alpha, 0));
    CHECK(m.incoming(d * 0.5).dx < PageMotion::kInShift * 0.25f);
    CHECK(m.incoming(d).identity());
}

void back() {
    std::printf("back\n");
    PageMotion p, b;
    p.start(PageNav::Push, false, 0);
    b.start(PageNav::Back, false, 0);
    bool mirrored = true;
    for (double t = 0; t <= p.duration(); t += kFrame) {
        mirrored &= approx(p.outgoing(t).dx, -b.outgoing(t).dx) && approx(p.incoming(t).dx, -b.incoming(t).dx);
        mirrored &= approx(p.outgoing(t).alpha, b.outgoing(t).alpha) && approx(p.incoming(t).alpha, b.incoming(t).alpha);
    }
    CHECK(mirrored);
    CHECK(b.incoming(0).dx < 0 && b.outgoing(b.duration() * 0.3).dx > 0);
}

void sharedAndReplace() {
    std::printf("shared / replace\n");
    PageMotion m;
    m.start(PageNav::Push, true, 0);
    bool still = true;
    for (double t = 0; t <= m.duration(); t += kFrame) still &= m.outgoing(t).dx == 0 && m.incoming(t).dx == 0;
    CHECK(still);
    CHECK(approx(m.outgoing(m.duration() * 0.4).alpha, 0));
    CHECK(m.incoming(m.duration()).identity());
    m.start(PageNav::Replace, false, 0);
    still = true;
    for (double t = 0; t <= m.duration(); t += kFrame) still &= m.incoming(t).dx == 0;
    CHECK(still && approx(m.incoming(0).alpha, 0) && m.incoming(m.duration()).identity());
}

void fly() {
    std::printf("fly\n");
    const Rect from = rectXYWH(100, 500, 150, 150);
    const Rect to = rectXYWH(288, 76, 232, 232);
    CoverFlight f;
    f.start(from, 75, 0);
    CHECK(f.active() && f.phase() == CoverFlight::Phase::Fly && f.targetPresence() == 0);
    float prev = 1e9f;
    bool approach = true, inside = true;
    for (double t = 0; t < CoverFlight::kFlyMs; t += kFrame) {
        f.update(t, CoverFlight::Target{to, 2, true});
        const float dd = dist(f.rect(), to);
        approach &= dd <= prev + 1e-3f;
        prev = dd;
        inside &= f.rect().left >= from.left - 1e-3f && f.rect().left <= to.left + 1e-3f &&
                  f.rect().top <= from.top + 1e-3f && f.rect().top >= to.top - 1e-3f;
        approach &= f.targetPresence() == 0 && f.alpha() == 1 && f.animating();
    }
    CHECK(approach && inside);
    f.update(CoverFlight::kFlyMs, CoverFlight::Target{to, 2, true});
    CHECK(sameRect(f.rect(), to) && approx(f.radius(), 2));
    CHECK(f.phase() == CoverFlight::Phase::Land);

    CoverFlight g;
    g.start(from, 2, 0);
    g.update(60, CoverFlight::Target{to, 2, true});
    const Rect moved = offsetRect(to, 0, -40);
    for (double t = 60; t <= CoverFlight::kFlyMs; t += kFrame) g.update(t, CoverFlight::Target{moved, 2, true});
    g.update(CoverFlight::kFlyMs, CoverFlight::Target{moved, 2, true});
    CHECK(sameRect(g.rect(), moved));

    CoverFlight h;
    h.start(from, 75, 0);
    h.update(CoverFlight::kFlyMs * 0.5, CoverFlight::Target{to, 2, true});
    CHECK(h.radius() < 75 && h.radius() > 2);
}

void land() {
    std::printf("land\n");
    const Rect from = rectXYWH(10, 10, 40, 40);
    const Rect to = rectXYWH(300, 80, 232, 232);
    CoverFlight f;
    f.start(from, 2, 0);
    f.update(CoverFlight::kFlyMs, CoverFlight::Target{to, 2, true});
    CHECK(f.phase() == CoverFlight::Phase::Land && approx(f.alpha(), 1) && approx(f.targetPresence(), 0));
    float pa = 2, pp = -1;
    bool mono = true;
    for (double t = CoverFlight::kFlyMs; t < CoverFlight::kFlyMs + CoverFlight::kLandMs; t += kFrame) {
        f.update(t, CoverFlight::Target{to, 2, true});
        mono &= f.alpha() <= pa + 1e-6f && f.targetPresence() >= pp - 1e-6f && sameRect(f.rect(), to);
        pa = f.alpha();
        pp = f.targetPresence();
    }
    CHECK(mono);
    f.update(CoverFlight::kFlyMs + CoverFlight::kLandMs, CoverFlight::Target{to, 2, true});
    CHECK(!f.active() && f.alpha() == 0 && f.targetPresence() == 1 && !f.animating());
}

void hold() {
    std::printf("hold\n");
    const Rect from = rectXYWH(10, 10, 40, 40);
    const Rect to = rectXYWH(300, 80, 232, 232);
    const double end = CoverFlight::kFlyMs;
    CoverFlight f;
    f.start(from, 2, 0);
    f.update(end, CoverFlight::Target{to, 2, false});
    CHECK(f.phase() == CoverFlight::Phase::Hold && !f.animating() && f.alpha() == 1 && f.targetPresence() == 0);
    CHECK(approx(static_cast<float>(f.wakeAt()), static_cast<float>(end + CoverFlight::kHoldMaxMs)));
    f.update(end + 400, CoverFlight::Target{to, 2, false});
    CHECK(f.phase() == CoverFlight::Phase::Hold && sameRect(f.rect(), to));
    f.update(end + 500, CoverFlight::Target{to, 2, true});
    CHECK(f.phase() == CoverFlight::Phase::Land);

    CoverFlight g;
    g.start(from, 2, 0);
    g.update(end, CoverFlight::Target{to, 2, false});
    g.update(end + 100, CoverFlight::Target{offsetRect(to, 0, -30), 2, false});
    CHECK(g.phase() == CoverFlight::Phase::Land);

    CoverFlight h;
    h.start(from, 2, 0);
    h.update(end, CoverFlight::Target{to, 2, false});
    h.update(end + CoverFlight::kHoldMaxMs - 1, CoverFlight::Target{to, 2, false});
    CHECK(h.phase() == CoverFlight::Phase::Hold);
    h.update(end + CoverFlight::kHoldMaxMs, CoverFlight::Target{to, 2, false});
    CHECK(h.phase() == CoverFlight::Phase::Land);
}

void fade() {
    std::printf("fade\n");
    const Rect from = rectXYWH(10, 10, 40, 40);
    const Rect to = rectXYWH(300, 80, 232, 232);
    CoverFlight f;
    f.start(from, 2, 0);
    f.update(100, CoverFlight::Target{to, 2, true});
    const Rect where = f.rect();
    f.update(110, std::nullopt);
    CHECK(f.phase() == CoverFlight::Phase::Fade && f.targetPresence() == 1 && sameRect(f.rect(), where));
    float pa = 2;
    bool mono = true;
    for (double t = 110; t < 110 + CoverFlight::kLandMs; t += kFrame) {
        f.update(t, std::nullopt);
        mono &= f.alpha() <= pa + 1e-6f && sameRect(f.rect(), where);
        pa = f.alpha();
    }
    CHECK(mono);
    f.update(110 + CoverFlight::kLandMs, std::nullopt);
    CHECK(!f.active());

    CoverFlight g;
    g.start(from, 2, 0);
    g.update(0, std::nullopt);
    CHECK(g.phase() == CoverFlight::Phase::Fade && sameRect(g.rect(), from));

    CoverFlight hld;
    hld.start(from, 2, 0);
    hld.update(CoverFlight::kFlyMs, CoverFlight::Target{to, 2, false});
    hld.update(CoverFlight::kFlyMs + 50, std::nullopt);
    CHECK(hld.phase() == CoverFlight::Phase::Fade);
}

void rate() {
    std::printf("rate\n");
    const Rect from = rectXYWH(10, 600, 150, 150);
    const Rect to = rectXYWH(300, 80, 232, 232);
    CoverFlight a, b;
    a.start(from, 2, 0);
    b.start(from, 2, 0);
    for (double t = 0; t <= 120; t += 1000.0 / 60) a.update(t, CoverFlight::Target{to, 2, true});
    for (double t = 0; t <= 120; t += 1000.0 / 144) b.update(t, CoverFlight::Target{to, 2, true});
    a.update(120, CoverFlight::Target{to, 2, true});
    b.update(120, CoverFlight::Target{to, 2, true});
    CHECK(sameRect(a.rect(), b.rect()));
    CHECK(a.flyProgress() > 0.6f);
}

void pageTransitionOrchestration() {
    std::printf("app PageTransition\n");
    ot::ui::motion::setReduced(false);
    ot::ui::motion::setSystemAnimations(true);
    ot::app::PageTransition::clearOrigins();
    ot::ui::frame::begin(10'000.0);

    const Rect host{0.0f, 0.0f, 1200.0f, 800.0f};
    const Rect origin = rectXYWH(320.0f, 220.0f, 156.0f, 156.0f);
    const Rect dstSlot = rectXYWH(320.0f, 120.0f, 190.0f, 190.0f);

    ot::app::PageTransition pt;
    ot::app::pagetx::arm(ot::app::pagetx::imageCover(1, origin, 8.0f, L"cover://alb-1", "alb-1", true));
    pt.begin(true, PageNav::Push, false, 1, 2, host, std::nullopt, nullptr, true);
    CHECK(pt.flightActive());
    CHECK(pt.flightPhase() == CoverFlight::Phase::Fly);
    pt.update(10'020.0, host,
              [&](ot::app::SharedCover& out) {
                  out = ot::app::pagetx::imageCover(2, dstSlot, 10.0f, L"cover://alb-1", "alb-1", true);
                  return true;
              },
              nullptr);
    CHECK(pt.flightActive() && pt.presenceOf(1) == 0.0f);
    pt.update(10'250.0, host,
              [&](ot::app::SharedCover& out) {
                  out = ot::app::pagetx::imageCover(2, dstSlot, 10.0f, L"cover://alb-1", "alb-1", true);
                  return true;
              },
              nullptr);
    CHECK(pt.flightActive() && pt.flightPhase() == CoverFlight::Phase::Land);
    pt.update(10'400.0, host,
              [&](ot::app::SharedCover& out) {
                  out = ot::app::pagetx::imageCover(2, dstSlot, 10.0f, L"cover://alb-1", "alb-1", true);
                  return true;
              },
              nullptr);
    pt.finishIfIdle();
    CHECK(!pt.flightActive());

    // Back transition remembers origin rect and resolves Target::Match
    const ot::app::SharedCover outCover = ot::app::pagetx::imageCover(2, dstSlot, 10.0f, L"cover://alb-1", "alb-1", true);
    pt.begin(true, PageNav::Back, false, 2, 1, host, outCover,
             [&](const std::string& key, const Rect&, ot::app::SharedCover& out) {
                 if (key != "alb-1") return false;
                 out = ot::app::pagetx::imageCover(1, origin, 8.0f, L"cover://alb-1", "alb-1", true);
                 return true;
             },
             true);
    CHECK(pt.flightActive());

    // Offscreen destination rejects mostlyInside in Target::Slot
    ot::ui::frame::begin(20'000.0);
    ot::app::pagetx::arm(ot::app::pagetx::likedCover(1, origin, 8.0f));
    pt.begin(true, PageNav::Push, false, 1, 3, host, std::nullopt, nullptr, true);
    pt.update(20'000.0, host,
              [](ot::app::SharedCover& out) {
                  out = ot::app::pagetx::likedCover(2, rectXYWH(5000.0f, 5000.0f, 100.0f, 100.0f), 8.0f);
                  return true;
              },
              nullptr);
    CHECK(!pt.flightActive());

    // Setting disabled gates pagetx::enabled and suppresses flight
    ot::app::pagetx::arm(ot::app::pagetx::likedCover(1, origin, 8.0f));
    pt.begin(true, PageNav::Push, false, 1, 4, host, std::nullopt, nullptr, false);
    CHECK(!ot::app::pagetx::enabled(false));
    CHECK(!pt.flightActive());
    ot::app::PageTransition::clearOrigins();
}

} // namespace

int main() {
    durations();
    push();
    back();
    sharedAndReplace();
    fly();
    land();
    hold();
    fade();
    rate();
    pageTransitionOrchestration();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
