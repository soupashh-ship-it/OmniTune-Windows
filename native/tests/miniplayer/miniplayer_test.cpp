// miniplayer_test: checks for app/MiniLayout (the mini player's geometry).
//   modes / anchor / resize / snap / fit / square / lerp / places
#include "app/MiniLayout.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

using namespace ot::app;

static int g_failures = 0;
#define CHECK(cond)                                                                                                \
    do {                                                                                                           \
        if (!(cond)) {                                                                                             \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                          \
            ++g_failures;                                                                                          \
        }                                                                                                          \
    } while (0)

static bool same(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
static RECT rc(LONG x, LONG y, LONG w, LONG h) { return {x, y, x + w, y + h}; }
static LONG width(const RECT& r) { return r.right - r.left; }
static LONG height(const RECT& r) { return r.bottom - r.top; }

static const RECT kWork{0, 0, 1920, 1040};
static const RECT kLeftWork{-2560, -200, 0, 1240};

static void testModes() {
    std::printf("modes\n");
    for (mini::Mode m : mini::kModes) {
        const auto back = mini::parseMode(mini::modeId(m));
        CHECK(back && *back == m);
    }
    CHECK(!mini::parseMode("").has_value());
    CHECK(!mini::parseMode("Wide").has_value());
    CHECK(!mini::parseMode("compact").has_value());
    CHECK(mini::nextMode(mini::Mode::Strip) == mini::Mode::Square);
    CHECK(mini::nextMode(mini::Mode::Square) == mini::Mode::Wide);
    CHECK(mini::nextMode(mini::Mode::Wide) == mini::Mode::Strip);
    CHECK(mini::sizeFor(mini::Mode::Strip, 999).w == mini::kStripSize.w);
    CHECK(mini::sizeFor(mini::Mode::Wide, 10).h == mini::kWideSize.h);
    CHECK(mini::sizeFor(mini::Mode::Square, 300).w == 300 && mini::sizeFor(mini::Mode::Square, 300).h == 300);
    CHECK(mini::sizeFor(mini::Mode::Square, 10).w == mini::kSquareMin);
    CHECK(mini::sizeFor(mini::Mode::Square, 5000).h == mini::kSquareMax);
    CHECK(mini::clampSquare(std::numeric_limits<float>::quiet_NaN()) == mini::kSquareDefault);
    CHECK(mini::kStripSize.h < mini::kSquareMin && mini::kStripSize.h < mini::kWideSize.h);
}

static void testAnchor() {
    std::printf("anchor\n");
    using mini::Align;
    const int edge = 18;
    CHECK((mini::anchorFor(rc(1920 - 12 - 380, 1040 - 12 - 56, 380, 56), kWork, edge) ==
           mini::Anchor{Align::End, Align::End}));
    CHECK((mini::anchorFor(rc(12, 12, 380, 56), kWork, edge) == mini::Anchor{Align::Start, Align::Start}));
    CHECK((mini::anchorFor(rc(0, 0, 240, 240), kWork, edge) == mini::Anchor{Align::Start, Align::Start}));
    CHECK((mini::anchorFor(rc(-30, 1040 - 200, 240, 240), kWork, edge) ==
           mini::Anchor{Align::Start, Align::End}));
    CHECK((mini::anchorFor(rc(800, 12, 380, 56), kWork, edge) == mini::Anchor{Align::Center, Align::Start}));
    CHECK((mini::anchorFor(rc(200, 200, 240, 240), kWork, edge) == mini::Anchor{Align::Start, Align::Start}));
    CHECK((mini::anchorFor(rc(1400, 700, 240, 240), kWork, edge) == mini::Anchor{Align::End, Align::End}));
    CHECK((mini::anchorFor(rc(840, 400, 240, 240), kWork, edge) == mini::Anchor{Align::Center, Align::Center}));
    CHECK((mini::anchorFor(rc(40, 400, 240, 240), kWork, edge) == mini::Anchor{Align::Start, Align::Center}));
    CHECK((mini::anchorFor(rc(-12 - 380, 1240 - 12 - 56, 380, 56), kLeftWork, edge) ==
           mini::Anchor{Align::End, Align::End}));
    CHECK((mini::anchorFor(rc(-2560 + 12, -200 + 12, 380, 56), kLeftWork, edge) ==
           mini::Anchor{Align::Start, Align::Start}));
    CHECK((mini::anchorFor(kWork, kWork, edge) == mini::Anchor{Align::Start, Align::Start}));
}

static void testResize() {
    std::printf("resize\n");
    using mini::Align;
    const RECT w = rc(1000, 500, 380, 56);
    RECT r = mini::resizeAround(w, 360, 360, {Align::End, Align::End});
    CHECK(r.right == w.right && r.bottom == w.bottom && width(r) == 360 && height(r) == 360);
    r = mini::resizeAround(w, 780, 240, {Align::Start, Align::Start});
    CHECK(r.left == w.left && r.top == w.top && width(r) == 780 && height(r) == 240);
    r = mini::resizeAround(w, 240, 240, {Align::Center, Align::Center});
    CHECK(std::abs((r.left + r.right) - (w.left + w.right)) <= 1 &&
          std::abs((r.top + r.bottom) - (w.top + w.bottom)) <= 1);
    r = mini::resizeAround(w, 780, 240, {Align::Center, Align::Start});
    CHECK(r.top == w.top && std::abs((r.left + r.right) - (w.left + w.right)) <= 1);
    for (Align h : {Align::Start, Align::Center, Align::End})
        for (Align v : {Align::Start, Align::Center, Align::End}) {
            const RECT big = mini::resizeAround(w, 780, 240, {h, v});
            const RECT back = mini::resizeAround(big, 380, 56, {h, v});
            if (h != Align::Center && v != Align::Center) CHECK(same(back, w));
            else CHECK(std::abs(back.left - w.left) <= 1 && std::abs(back.top - w.top) <= 1 && width(back) == 380);
        }
}

static void testSnap() {
    std::printf("snap\n");
    const int margin = 12, threshold = 20;
    RECT r = mini::snapToWork(rc(25, 1040 - 56 - 5, 380, 56), kWork, margin, threshold);
    CHECK(r.left == 12 && r.bottom == 1040 - 12 && width(r) == 380 && height(r) == 56);
    r = mini::snapToWork(rc(3, 300, 380, 56), kWork, margin, threshold);
    CHECK(r.left == 12 && r.top == 300);
    r = mini::snapToWork(rc(-6, 300, 380, 56), kWork, margin, threshold);
    CHECK(r.left == 12);
    r = mini::snapToWork(rc(1920 - 380 - 30, 300, 380, 56), kWork, margin, threshold);
    CHECK(r.right == 1920 - 12);
    const RECT free = rc(700, 400, 380, 56);
    CHECK(same(mini::snapToWork(free, kWork, margin, threshold), free));
    const RECT away = rc(-900, 400, 380, 56);
    CHECK(same(mini::snapToWork(away, kWork, margin, threshold), away));
    r = mini::snapToWork(rc(1920 - 240 - 2, 1040 - 240 - 25, 240, 240), kWork, margin, threshold);
    CHECK(r.right == 1920 - 12 && r.bottom == 1040 - 12);
    r = mini::snapToWork(rc(5, 300, 1910, 56), kWork, margin, threshold);
    CHECK(r.left == 12);
    r = mini::snapToWork(rc(-2560 + 4, -200 + 30, 240, 240), kLeftWork, margin, threshold);
    CHECK(r.left == -2560 + 12 && r.top == -200 + 12);
}

static void testFit() {
    std::printf("fit\n");
    RECT r = mini::fitInto(rc(1800, 1000, 380, 56), kWork);
    CHECK(r.right == 1920 && r.bottom == 1040 && width(r) == 380 && height(r) == 56);
    r = mini::fitInto(rc(-200, -40, 240, 240), kWork);
    CHECK(r.left == 0 && r.top == 0 && width(r) == 240);
    r = mini::fitInto(rc(10, 10, 4000, 2000), kWork);
    CHECK(same(r, kWork));
    const RECT in = rc(100, 100, 380, 56);
    CHECK(same(mini::fitInto(in, kWork), in));
    r = mini::defaultPlace(kWork, 380, 56, 12);
    CHECK(r.right == 1920 - 12 && r.bottom == 1040 - 12 && width(r) == 380);
    r = mini::defaultPlace(kLeftWork, 520, 160, 18);
    CHECK(r.right == -18 && r.bottom == 1240 - 18);
}

static void testSquare() {
    std::printf("square\n");
    const RECT s = rc(1000, 500, 360, 360);
    const int lo = 252, hi = 720;
    RECT r = mini::resizeSquare(s, WMSZ_BOTTOMRIGHT, {60, 20}, lo, hi);
    CHECK(r.left == 1000 && r.top == 500 && width(r) == 420 && height(r) == 420);
    r = mini::resizeSquare(s, WMSZ_BOTTOMRIGHT, {10, -50}, lo, hi);
    CHECK(width(r) == 310 && height(r) == 310 && r.left == 1000);
    r = mini::resizeSquare(s, WMSZ_TOPLEFT, {-40, -10}, lo, hi);
    CHECK(r.right == 1360 && r.bottom == 860 && width(r) == 400 && height(r) == 400);
    r = mini::resizeSquare(s, WMSZ_TOPRIGHT, {30, 0}, lo, hi);
    CHECK(r.left == 1000 && r.bottom == 860 && width(r) == 390);
    r = mini::resizeSquare(s, WMSZ_BOTTOMLEFT, {0, 25}, lo, hi);
    CHECK(r.right == 1360 && r.top == 500 && width(r) == 385);
    r = mini::resizeSquare(s, WMSZ_RIGHT, {50, 300}, lo, hi);
    CHECK(r.left == 1000 && r.top == 500 && width(r) == 410 && height(r) == 410);
    r = mini::resizeSquare(s, WMSZ_LEFT, {50, 0}, lo, hi);
    CHECK(r.right == 1360 && r.top == 500 && width(r) == 310);
    r = mini::resizeSquare(s, WMSZ_TOP, {0, -20}, lo, hi);
    CHECK(r.bottom == 860 && r.left == 1000 && width(r) == 380);
    r = mini::resizeSquare(s, WMSZ_BOTTOM, {0, 15}, lo, hi);
    CHECK(r.top == 500 && height(r) == 375);
    r = mini::resizeSquare(s, WMSZ_BOTTOMRIGHT, {-1000, -1000}, lo, hi);
    CHECK(width(r) == lo && height(r) == lo && r.left == 1000);
    r = mini::resizeSquare(s, WMSZ_TOPLEFT, {-1000, -1000}, lo, hi);
    CHECK(width(r) == hi && r.right == 1360 && r.bottom == 860);
    r = mini::resizeSquare(s, WMSZ_BOTTOMRIGHT, {500, 500}, lo, 100);
    CHECK(width(r) == lo);
    for (int e : {WMSZ_LEFT, WMSZ_RIGHT, WMSZ_TOP, WMSZ_BOTTOM, WMSZ_TOPLEFT, WMSZ_TOPRIGHT, WMSZ_BOTTOMLEFT,
                  WMSZ_BOTTOMRIGHT})
        for (POINT d : {POINT{13, -7}, POINT{-90, 44}, POINT{0, 0}, POINT{400, 400}}) {
            const RECT q = mini::resizeSquare(s, e, d, lo, hi);
            CHECK(width(q) == height(q));
        }
}

static void testLerp() {
    std::printf("lerp\n");
    const RECT a = rc(1000, 900, 380, 56), b = rc(1140, 716, 240, 240);
    CHECK(same(mini::lerpRect(a, b, 0), a));
    CHECK(same(mini::lerpRect(a, b, 1), b));
    for (float t = 0; t <= 1.0001f; t += 0.05f) {
        const RECT m = mini::lerpRect(a, b, t);
        CHECK(m.right == a.right && m.bottom == a.bottom);
        CHECK(m.left >= a.left && m.left <= b.left && m.top <= a.top && m.top >= b.top);
    }
}

static void testPlaces() {
    std::printf("places\n");
    const mini::Place p{-1900, 640, 240, 240};
    const auto v = mini::formatPlace(p);
    CHECK(v.size() == 4 && v[0] == -1900 && v[1] == 640 && v[2] == 240 && v[3] == 240);
    const auto back = mini::parsePlace(v);
    CHECK(back && back->x == -1900 && back->y == 640 && back->w == 240 && back->h == 240);
    CHECK(!mini::parsePlace({}).has_value());
    CHECK(!mini::parsePlace({1, 2, 3}).has_value());
    CHECK(!mini::parsePlace({1, 2, 0, 50}).has_value());
    CHECK(!mini::parsePlace({1, 2, 50, -4}).has_value());
    CHECK(!mini::parsePlace({1, 2, 50000, 50}).has_value());
    CHECK(!mini::parsePlace({1, 2, 3, 4, 5}).has_value());
}

int main() {
    testModes();
    testAnchor();
    testResize();
    testSnap();
    testFit();
    testSquare();
    testLerp();
    testPlaces();
    if (g_failures) {
        std::printf("%d check(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("all mini player checks passed\n");
    return 0;
}
