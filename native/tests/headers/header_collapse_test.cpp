#include "app/CoverGradient.h"
#include "app/HeaderCollapse.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ot::app;
using ot::gfx::Color;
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
Color rgb(uint32_t v) {
    return {static_cast<float>((v >> 16) & 0xFF) / 255.0f, static_cast<float>((v >> 8) & 0xFF) / 255.0f,
            static_cast<float>(v & 0xFF) / 255.0f, 1.0f};
}

bool approx(float a, float b, float eps = 0.01f) { return std::abs(a - b) <= eps; }

struct Case {
    const char* name;
    collapse::Spec spec;
    float descTop;
    float actionTop;
};

collapse::Spec albumSpec(float titleY, float titleH, float titleSize, float contentTop, float headerH, bool columns) {
    collapse::Spec s;
    s.width = 1200;
    s.left = 48;
    s.cover = rectXYWH(48, 36, 232, 232);
    s.title = rectXYWH(48 + 264 - titleSize * 0.04f, 36 + titleY, 1200 - 96 - 264, titleH);
    s.titleScale = 22.0f / titleSize;
    s.contentTop = 36 + contentTop;
    s.dockY = 36 + headerH + 28;
    s.columnHeaderH = columns ? 28.0f : 0.0f;
    return s;
}

std::vector<Case> cases() {
    std::vector<Case> out;
    out.push_back({"album, one line", albumSpec(123, 79, 88, 97, 340, true), 36 + 123 + 79 + 10, 36 + 260});
    out.push_back(
        {"playlist, two lines + description", albumSpec(38, 101, 56, 12, 340, true), 36 + 38 + 101 + 10, 36 + 260});
    out.push_back({"podcast show", albumSpec(110, 65, 72, 84, 324, false), 36 + 110 + 65 + 10, 36 + 260});
    collapse::Spec a;
    a.width = 1200;
    a.left = 48;
    a.title = rectXYWH(48 - 96 * 0.04f, 36 + 92, 1104, 89);
    a.titleScale = 22.0f / 96;
    a.contentTop = 36 + 70;
    a.dockY = 36 + 340 + 28;
    out.push_back({"artist", a, 36 + 92 + 89 + 11, 36 + 284});
    collapse::Spec p;
    p.width = 412;
    p.left = 16;
    p.cover = rectXYWH(16 + 74, 36, 232, 232);
    p.title = rectXYWH(16 - 44 * 0.04f, 36 + 282, 380, 48);
    p.titleScale = 22.0f / 44;
    p.contentTop = 36 + 256;
    p.dockY = 36 + 282 + 48 + 10 + 42 + 56 + 24 + 28;
    p.columnHeaderH = 28;
    out.push_back({"phone, stacked", p, 36 + 282 + 48 + 10, 36 + 282 + 48 + 10 + 42});
    out.push_back({"small-scale titleMix", albumSpec(123, 30, 25.0f, 97, 340, true), 36 + 123 + 30 + 10, 36 + 260});
    return out;
}

void testSoft() {
    std::printf("soft\n");
    bool aheadOk = true, slopeOk = true, contOk = true;
    float prev = collapse::soft(400);
    for (float d = 400; d > -400; d -= 0.25f) {
        const float v = collapse::soft(d);
        if (v < d - 1e-4f) aheadOk = false;
        if (prev - v > 0.25f + 1e-4f) slopeOk = false;
        if (std::abs(prev - v) > 0.26f) contOk = false;
        prev = v;
    }
    CHECK(aheadOk);
    CHECK(slopeOk);
    CHECK(contOk);
    CHECK(approx(collapse::soft(12), 12) && approx(collapse::soft(100), 100));
    CHECK(collapse::soft(-60) < 0.05f && collapse::soft(-60) >= 0);
    CHECK(approx(collapse::smoothstep(0), 0) && approx(collapse::smoothstep(1), 1) &&
          approx(collapse::smoothstep(0.5f), 0.5f));
}

void testRest(const Case& k) {
    std::printf("rest: %s\n", k.name);
    const auto& sp = k.spec;
    const auto f = collapse::compute(sp, 0);
    if (!sp.cover.empty()) {
        CHECK(approx(f.cover.left, sp.cover.left) && approx(f.cover.top, sp.cover.top) &&
              approx(f.cover.width(), sp.cover.width()) && approx(f.cover.height(), sp.cover.height()));
        CHECK(approx(f.coverProgress, 0));
    } else {
        CHECK(approx(f.avatar, 0));
    }
    CHECK(approx(f.titleAnchor.x, sp.title.left) && approx(f.titleAnchor.y, sp.title.top + sp.title.height() * 0.5f));
    CHECK(approx(f.titleScale, 1) && approx(f.titleMix, 0));
    CHECK(f.maskBottom <= sp.contentTop + 0.01f);
    CHECK(approx(f.backdropBottom, sp.backdropH, 0.05f));
    CHECK(approx(f.buttons, 0) && !f.docked && approx(f.inset, 0));
}

struct Track {
    float maxStep = 0;
    std::string what;
    void see(const char* name, float a, float b) {
        const float d = std::abs(a - b);
        if (d > maxStep) {
            maxStep = d;
            what = name;
        }
    }
};

void testMotion(const Case& k) {
    std::printf("continuity / monotonic / overlap: %s\n", k.name);
    const auto& sp = k.spec;
    const float step = 0.25f;
    Track jump;
    bool mono = true, overlapOk = true, opacityJump = false;
    collapse::Frame prev = collapse::compute(sp, 0);
    for (float s = step; s <= 1500; s += step) {
        const auto f = collapse::compute(sp, s);
        jump.see("cover.top", f.cover.top, prev.cover.top);
        jump.see("cover.width", f.cover.width(), prev.cover.width());
        jump.see("title.x", f.titleAnchor.x, prev.titleAnchor.x);
        jump.see("title.y", f.titleAnchor.y, prev.titleAnchor.y);
        jump.see("maskTop", f.maskTop, prev.maskTop);
        jump.see("backdrop", f.backdropBottom, prev.backdropBottom);
        jump.see("inset", f.inset, prev.inset);
        if (std::abs(f.titleScale - prev.titleScale) > 0.02f || std::abs(f.titleMix - prev.titleMix) > 0.02f ||
            std::abs(f.buttons - prev.buttons) > 0.02f || std::abs(f.avatar - prev.avatar) > 0.02f ||
            std::abs(f.hairline - prev.hairline) > 0.02f)
            opacityJump = true;
        auto down = [&](float now, float before) {
            if (now > before + 1e-4f) mono = false;
        };
        down(f.cover.width(), prev.cover.width());
        down(f.cover.top, prev.cover.top);
        down(f.titleAnchor.y, prev.titleAnchor.y);
        down(f.titleScale, prev.titleScale);
        down(prev.titleMix, f.titleMix);
        down(prev.buttons, f.buttons);
        down(f.backdropBottom, prev.backdropBottom);
        if (!sp.cover.empty()) {
            const float action = k.actionTop - s;
            if (action < f.cover.bottom && f.cover.bottom > f.maskTop + 0.5f) overlapOk = false;
        }
        const float titleBottom = f.titleAnchor.y + sp.title.height() * f.titleScale * 0.5f;
        const float desc = k.descTop - s;
        if (desc < titleBottom && titleBottom > f.maskTop + 0.5f) overlapOk = false;
        prev = f;
    }
    CHECK(jump.maxStep <= step * 1.65f);
    CHECK(!opacityJump);
    CHECK(mono);
    CHECK(overlapOk);
}

void testDock(const Case& k) {
    std::printf("dock: %s\n", k.name);
    const auto& sp = k.spec;
    const float dock = sp.dockY - collapse::kBarH;
    const auto before = collapse::compute(sp, dock - 2);
    const auto at = collapse::compute(sp, dock);
    const auto after = collapse::compute(sp, dock + 300);
    CHECK(!before.docked && at.docked && after.docked);
    CHECK(approx(at.dockOffset, dock));
    if (!sp.cover.empty()) {
        CHECK(approx(at.cover.top, collapse::kBarCoverY, 0.5f) && approx(at.cover.width(), collapse::kBarCover, 0.5f));
        CHECK(approx(at.titleAnchor.x, sp.left + collapse::kBarCover + collapse::kBarTitleGap, 0.5f));
    } else {
        CHECK(approx(at.avatar, 1));
        CHECK(approx(at.titleAnchor.x, sp.left + collapse::kBarCover + collapse::kBarTitleGap, 0.01f));
    }
    CHECK(approx(at.titleAnchor.y, collapse::kBarH * 0.5f, 0.5f));
    CHECK(approx(at.titleMix, 1) && approx(at.titleScale, sp.titleScale, 0.001f));
    CHECK(approx(at.buttons, 1));
    CHECK(approx(at.barBottom, collapse::kBarH + sp.columnHeaderH) && approx(at.inset, at.barBottom));
    CHECK(at.maskTop >= collapse::kBarCoverY + collapse::kBarCover);
    CHECK(approx(after.cover.top, at.cover.top, 0.5f) && approx(after.titleAnchor.y, collapse::kBarH * 0.5f, 0.01f));
    if (sp.columnHeaderH > 0) CHECK(approx(after.hairline, 0));
    else CHECK(approx(at.hairline, 0) && approx(after.hairline, 1));
    const auto again = collapse::compute(sp, 150);
    const auto back = collapse::compute(sp, 150);
    CHECK(approx(again.cover.top, back.cover.top, 0) && approx(again.titleAnchor.y, back.titleAnchor.y, 0));
}

void testWash() {
    std::printf("wash\n");
    struct ThemeCase {
        const char* name;
        collapse::Ink ink;
        float strength;
    };
    const ThemeCase themes[] = {
        {"dark", {rgb(0x0F0D0B), rgb(0xF3EDE4), rgb(0xA69E93)}, 0.16f},
        {"light", {rgb(0xF4EFE6), rgb(0x14110E), rgb(0x5E574F)}, 0.14f},
    };
    const Color sources[] = {rgb(0xDDFF47), rgb(0xFFFFFF), rgb(0x000000), rgb(0xE0303A),
                             rgb(0x2050FF), rgb(0x30C080), rgb(0x6A3D9A), rgb(0xFFD0E0)};
    for (const auto& t : themes) {
        bool ok = true;
        for (const auto& src : sources) {
            const Color w = collapse::wash(src, t.ink, t.strength);
            const Color bg = collapse::over(t.ink.bg, w);
            const float p = collapse::contrast(t.ink.primary, bg), s = collapse::contrast(t.ink.secondary, bg);
            const float needS = std::min(4.5f, collapse::contrast(t.ink.secondary, t.ink.bg) * 0.94f);
            if (p < std::min(7.0f, collapse::contrast(t.ink.primary, t.ink.bg) * 0.94f) - 1e-3f || s < needS - 1e-3f)
                ok = false;
            if (w.a > t.strength + 1e-4f) ok = false;
        }
        CHECK(ok);
    }
    CHECK(approx(collapse::wash(rgb(0xE0303A), themes[0].ink, 0.16f).a, 0.16f, 0.001f));
    CHECK(approx(collapse::wash(rgb(0x2050FF), themes[1].ink, 0.14f).a, 0.14f, 0.001f));
    CHECK(approx(collapse::contrast(rgb(0xFFFFFF), rgb(0x000000)), 21.0f, 0.01f));
}

void testCoverGradientSafety() {
    std::printf("cover gradient\n");
    const uint8_t px[16] = {10, 40, 220, 255, 10, 40, 220, 255, 10, 40, 220, 255, 10, 40, 220, 255};
    const auto fallback = cover::extractPalette(px, 2, 2, 4); // invalid stride < w*4 must return safe padded palette
    CHECK(fallback.count == 1);
    const auto pal = cover::extractPalette(px, 2, 2, 8);
    CHECK(pal.count >= 1);
    const auto band = cover::textBand(rgb(0xF3EDE4), rgb(0xA69E93), rgb(0x0F0D0B));
    const auto fitted = cover::fit(pal, band, rgb(0x0F0D0B));
    std::vector<uint32_t> out(64 * 32, 0);
    cover::renderField(out.data(), 64, 32, fitted, 0.25);
    bool nonZero = false;
    for (uint32_t texel : out) {
        if (texel != 0) nonZero = true;
    }
    CHECK(nonZero);
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    testSoft();
    for (const auto& k : cases()) {
        testRest(k);
        testMotion(k);
        testDock(k);
    }
    testCoverGradientSafety();
    {
        auto a = albumSpec(123, 79, 88, 97, 340, true);
        auto b = a;
        const auto fa = collapse::compute(a, 200), fb = collapse::compute(b, 200);
        CHECK(approx(fa.cover.width(), fb.cover.width(), 0) && approx(fa.titleAnchor.y, fb.titleAnchor.y, 0));
    }
    testWash();
    std::printf(g_failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
