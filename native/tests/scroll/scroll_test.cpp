#include "ui/Anim.h"
#include "ui/ScrollPhysics.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

using namespace ot::ui;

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

constexpr double kFrame60 = 1000.0 / 60.0;

struct Sample {
    double t;
    float x, v;
};

std::vector<Sample> run(ScrollPhysics& p, double from, double to, double frameMs) {
    std::vector<Sample> out;
    for (double t = from; t < to + 1e-9; t += frameMs) {
        p.advance(t);
        out.push_back({t, p.position(), p.velocity()});
    }
    return out;
}

bool monotonic(const std::vector<Sample>& s, int dir) {
    for (size_t i = 1; i < s.size(); ++i)
        if ((s[i].x - s[i - 1].x) * dir < -1e-4f) return false;
    return true;
}

double timeTo(const std::vector<Sample>& s, float from, float to, double fraction) {
    for (const auto& x : s)
        if (std::abs(x.x - from) >= std::abs(to - from) * fraction) return x.t;
    return 1e9;
}

void testNotch() {
    std::printf("notch\n");
    ScrollPhysics p;
    p.setBounds(0, 10000, 0);
    CHECK(p.wheel(-1, 120, 0));
    CHECK(p.target() == 120.0f);
    CHECK(p.moving());
    const auto s = run(p, 0, 600, kFrame60);
    CHECK(monotonic(s, 1));
    float maxX = 0.0f;
    for (const auto& x : s) maxX = std::max(maxX, x.x);
    CHECK(maxX <= 120.0f + 1e-4f);
    const double t95 = timeTo(s, 0, 120, 0.95);
    CHECK(t95 >= 120 && t95 <= 250);
    CHECK(s[1].x > 3.0f);
    CHECK(!p.moving());
    CHECK(p.position() == 120.0f && p.velocity() == 0.0f);
    p.advance(5000);
    CHECK(!p.moving() && p.position() == 120.0f);
}

void testRetarget() {
    std::printf("retarget\n");
    ScrollPhysics p;
    p.setBounds(0, 10000, 0);
    p.wheel(-1, 120, 0);
    std::vector<Sample> s = run(p, 0, 50, kFrame60 / 4);
    p.advance(70);
    const float x0 = p.position(), v0 = p.velocity();
    p.wheel(-1, 120, 70);
    CHECK(p.position() == x0);
    CHECK(std::abs(p.velocity() - v0) < 1e-3f);
    CHECK(p.target() == 240.0f);

    auto maxSpeedChange = [](const std::vector<Sample>& v) {
        double m = 0;
        for (size_t i = 2; i < v.size(); ++i) {
            const double va = (v[i - 1].x - v[i - 2].x) / (v[i - 1].t - v[i - 2].t);
            const double vb = (v[i].x - v[i - 1].x) / (v[i].t - v[i - 1].t);
            m = std::max(m, std::abs(vb - va));
        }
        return m;
    };
    const auto after = run(p, 70 + kFrame60 / 4, 200, kFrame60 / 4);
    std::vector<Sample> all;
    for (const auto& q : s)
        if (q.t >= 30) all.push_back(q);
    all.push_back({70, x0, v0});
    all.insert(all.end(), after.begin(), after.end());
    const double maxJump = maxSpeedChange(all);
    ScrollPhysics fresh;
    fresh.setBounds(0, 10000, 0);
    fresh.wheel(-1, 120, 0);
    std::vector<Sample> from0{{0, 0, 0}};
    const auto f = run(fresh, kFrame60 / 4, 200, kFrame60 / 4);
    from0.insert(from0.end(), f.begin(), f.end());
    const double baseline = maxSpeedChange(from0);
    CHECK(maxJump <= baseline * 1.05);
    CHECK(monotonic(after, 1));
    run(p, 200, 900, kFrame60);
    CHECK(!p.moving() && p.position() == 240.0f);
}

void testAccel() {
    std::printf("accel\n");
    {
        ScrollPhysics p;
        p.setBounds(0, 100000, 0);
        for (int i = 0; i < 5; ++i) {
            p.wheel(-1, 120, i * 200.0);
            run(p, i * 200.0, i * 200.0 + 190, kFrame60);
        }
        CHECK(p.target() == 600.0f);
    }
    {
        ScrollPhysics p;
        p.setBounds(0, 100000, 0);
        const auto& tune = p.tuning();
        std::vector<float> steps;
        float last = 0;
        for (int i = 0; i < 40; ++i) {
            p.wheel(-1, 120, i * 20.0);
            steps.push_back(p.target() - last);
            last = p.target();
            run(p, i * 20.0, i * 20.0 + 19, kFrame60);
        }
        bool firstPlain = true, nonDecreasing = true, capped = true;
        for (int i = 0; i <= tune.freeNotches; ++i)
            firstPlain = firstPlain && std::abs(steps[static_cast<size_t>(i)] - 120.0f) < 1e-3f;
        for (size_t i = 1; i < steps.size(); ++i)
            nonDecreasing = nonDecreasing && steps[i] >= steps[i - 1] - 1e-3f;
        for (float st : steps)
            capped = capped && st <= 120.0f * static_cast<float>(tune.maxAccel) + 1e-3f;
        CHECK(firstPlain);
        CHECK(nonDecreasing);
        CHECK(capped);
        CHECK(p.target() > 4800.0f * 1.5f);
        CHECK(steps[10] < 120.0f * 2.2f);
        run(p, 800, 1200, kFrame60);
        const float before = p.target();
        p.wheel(-1, 120, 1200);
        CHECK(std::abs(p.target() - before - 120.0f) < 1e-3f);
    }
}

void testReverse() {
    std::printf("reverse\n");
    ScrollPhysics p;
    p.setBounds(0, 100000, 0);
    for (int i = 0; i < 12; ++i) {
        p.wheel(-1, 120, i * 20.0);
        run(p, i * 20.0, i * 20.0 + 19, kFrame60);
    }
    p.advance(240);
    const float x = p.position(), farTarget = p.target();
    CHECK(farTarget - x > 200.0f);
    p.wheel(1, 120, 240);
    CHECK(std::abs(p.target() - (x - 120.0f)) < 1e-3f);
    const auto s = run(p, 240, 340, kFrame60);
    CHECK(s.back().v < 0);
    run(p, 340, 1000, kFrame60);
    CHECK(!p.moving() && std::abs(p.position() - (x - 120.0f)) < 1e-3f);
}

void testClamp() {
    std::printf("clamp\n");
    {
        ScrollPhysics p;
        p.setBounds(0, 1000, 0);
        std::vector<Sample> all;
        for (int i = 0; i < 30; ++i) {
            p.wheel(-1, 120, i * 20.0);
            const auto s = run(p, i * 20.0, i * 20.0 + 19.9, kFrame60 / 2);
            all.insert(all.end(), s.begin(), s.end());
        }
        const auto tail = run(p, 600, 1500, kFrame60);
        all.insert(all.end(), tail.begin(), tail.end());
        float maxX = 0;
        for (const auto& s : all) maxX = std::max(maxX, s.x);
        CHECK(maxX <= 1000.0f);
        CHECK(monotonic(all, 1));
        CHECK(p.position() == 1000.0f && p.velocity() == 0.0f && !p.moving());
        CHECK(!p.wheel(-1, 120, 1600));
        CHECK(!p.moving());
    }
    {
        ScrollPhysics p;
        p.setBounds(0, 1000, 0);
        p.snap(700);
        double t = 0;
        for (int i = 0; i < 12; ++i, t += 8) p.wheel(-0.2f, 120, t);
        p.advance(t);
        p.glideTo(1000, ScrollFeel::Follow, t);
        const auto s = run(p, t, t + 800, kFrame60);
        float maxX = 0;
        bool stoppedAtEnd = false;
        for (const auto& x : s) {
            maxX = std::max(maxX, x.x);
            if (x.x == 1000.0f && x.v == 0.0f) stoppedAtEnd = true;
        }
        CHECK(maxX <= 1000.0f);
        CHECK(stoppedAtEnd);
        CHECK(!p.moving() && p.position() == 1000.0f);
    }
    {
        ScrollPhysics p;
        p.setBounds(0, 1000, 0);
        p.snap(900);
        p.setBounds(0, 500, 0);
        CHECK(p.position() == 500.0f && p.target() == 500.0f && !p.moving());
        p.setBounds(0, 1000, 0);
        p.snap(0);
        p.glideTo(1000, ScrollFeel::Glide, 0);
        p.advance(80);
        const float x = p.position();
        p.setBounds(0, x + 40, 80);
        const auto s = run(p, 80, 800, kFrame60);
        float maxX = 0;
        for (const auto& q : s) maxX = std::max(maxX, q.x);
        CHECK(maxX <= x + 40 + 1e-3f);
        CHECK(!p.moving() && std::abs(p.position() - (x + 40)) < 1e-3f);
    }
}

void testPrecision() {
    std::printf("precision\n");
    ScrollPhysics p;
    p.setBounds(0, 100000, 0);
    double t = 0;
    float sum = 0, maxLag = 0;
    double nextFrame = kFrame60;
    for (int i = 0; i < 50; ++i, t += 8) {
        const float d = 0.15f + 0.02f * static_cast<float>((i * 7) % 3 - 1);
        p.wheel(-d, 120, t);
        sum += d * 120;
        while (nextFrame <= t + 8) {
            p.advance(nextFrame);
            if (nextFrame > 100) maxLag = std::max(maxLag, p.target() - p.position());
            nextFrame += kFrame60;
        }
    }
    CHECK(p.feel() == ScrollFeel::Precision);
    CHECK(p.precisionActive(t));
    CHECK(std::abs(p.target() - sum) < 0.01f);
    const float speed = sum / static_cast<float>(t / 1000.0);
    CHECK(maxLag / speed * 1000 < kFrame60 * 1.3);
    const double stop = t;
    p.advance(stop + 60);
    CHECK(std::abs(p.target() - p.position()) < 1.0f);
    run(p, stop + 60, stop + 300, kFrame60);
    CHECK(!p.moving());
    const float before = p.target();
    p.wheel(-1, 120, stop + 300);
    CHECK(p.feel() == ScrollFeel::Precision && std::abs(p.target() - before - 120) < 1e-3f);
    run(p, stop + 300, stop + 1200, kFrame60);
    p.wheel(-1, 120, stop + 1200);
    CHECK(p.feel() == ScrollFeel::Wheel);
    ScrollPhysics h;
    h.setBounds(0, 10000, 0);
    for (int i = 0; i < 8; ++i) h.wheel(-0.125f, 120, i * 4.0);
    CHECK(h.feel() == ScrollFeel::Precision && std::abs(h.target() - 120.0f) < 1e-3f);
}

std::vector<float> script(const std::function<double(double)>& nextFrame) {
    ScrollPhysics p;
    p.setBounds(0, 5000, 0);
    struct Input {
        double at;
        std::function<void(ScrollPhysics&, double)> fn;
    };
    const std::vector<Input> inputs = {
        {0, [](ScrollPhysics& q, double t) { q.wheel(-1, 120, t); }},
        {30, [](ScrollPhysics& q, double t) { q.wheel(-1, 120, t); }},
        {60, [](ScrollPhysics& q, double t) { q.wheel(-2, 120, t); }},
        {210, [](ScrollPhysics& q, double t) { q.wheel(1, 120, t); }},
        {400, [](ScrollPhysics& q, double t) { q.glideTo(2000, ScrollFeel::Glide, t); }},
        {650, [](ScrollPhysics& q, double t) { q.wheel(-0.3f, 120, t); }},
        {658, [](ScrollPhysics& q, double t) { q.wheel(-0.3f, 120, t); }},
    };
    const std::vector<double> checks = {100, 250, 500, 700, 1500};
    std::vector<float> out;
    size_t in = 0, ck = 0;
    double t = 0;
    while (ck < checks.size()) {
        const double frame = nextFrame(t);
        while (in < inputs.size() && inputs[in].at <= frame) {
            inputs[in].fn(p, inputs[in].at);
            ++in;
        }
        while (ck < checks.size() && checks[ck] <= frame) {
            p.advance(checks[ck]);
            out.push_back(p.position());
            ++ck;
        }
        p.advance(frame);
        t = frame;
    }
    return out;
}

void testRate() {
    std::printf("rate\n");
    const auto a = script([](double t) { return t + kFrame60; });
    const auto b = script([](double t) { return t + 1000.0 / 144.0; });
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> gap(4, 40);
    const auto c = script([&](double t) { return t + gap(rng); });
    float worst = 0;
    for (size_t i = 0; i < a.size(); ++i)
        worst = std::max({worst, std::abs(a[i] - b[i]), std::abs(a[i] - c[i])});
    CHECK(a.size() == 5 && b.size() == 5 && c.size() == 5);
    CHECK(worst < 0.25f);
}

void testKeys() {
    std::printf("keys\n");
    ScrollPhysics p;
    p.setBounds(0, 10000, 0);
    std::vector<Sample> all;
    for (int i = 0; i < 10; ++i) {
        p.glideTo(p.target() + 40, ScrollFeel::Glide, i * 33.0);
        const auto s = run(p, i * 33.0, i * 33.0 + 32.9, kFrame60 / 2);
        all.insert(all.end(), s.begin(), s.end());
    }
    const auto tail = run(p, 330, 1200, kFrame60);
    all.insert(all.end(), tail.begin(), tail.end());
    CHECK(monotonic(all, 1));
    CHECK(p.position() == 400.0f && !p.moving());
}

void testFeels() {
    std::printf("feels\n");
    auto t95 = [](ScrollFeel f) {
        ScrollPhysics p;
        p.setBounds(0, 10000, 0);
        p.glideTo(1000, f, 0);
        return timeTo(run(p, 0, 2000, 1), 0, 1000, 0.95);
    };
    const double w = t95(ScrollFeel::Wheel);
    const double pr = t95(ScrollFeel::Precision);
    const double g = t95(ScrollFeel::Glide);
    const double f = t95(ScrollFeel::Follow);
    CHECK(pr < w && w < g && g < f);
    CHECK(pr <= 60);
    CHECK(g >= 150 && g <= 300);
    CHECK(f >= 350 && f <= 500);
}

void testInstant() {
    std::printf("instant\n");
    ScrollPhysics p;
    p.setBounds(0, 10000, 0);
    p.setInstant(true);
    p.wheel(-1, 120, 0);
    CHECK(p.position() == 120.0f && !p.moving());
    p.glideTo(5000, ScrollFeel::Glide, 10);
    CHECK(p.position() == 5000.0f && !p.moving());
    p.wheel(-0.1f, 120, 20);
    CHECK(std::abs(p.position() - 5012.0f) < 1e-3f && !p.moving());
}

void testFrames() {
    std::printf("frames\n");
    frame::begin(1000.0);
    (void)frame::consumeRequest();
    SmoothScroll s;
    s.setBounds(0, 10000);
    s.snap(100);
    CHECK(s.value() == 100.0f);
    CHECK(!frame::consumeRequest());
    s.glideTo(900);
    frame::begin(1000.0);
    (void)s.value();
    CHECK(s.moving());
    CHECK(frame::consumeRequest());
    frame::begin(1900.0);
    CHECK(s.value() == 900.0f);
    CHECK(!s.moving());
    CHECK(!frame::consumeRequest());
    motion::setReduced(true);
    s.glideTo(100);
    CHECK(s.value() == 100.0f && !s.moving());
    motion::setReduced(false);
    frame::begin();
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    const float step = wheel::step(120, 500);
    const float standardStep = wheel::step(120, 500, 1.0f);
    if (lines == WHEEL_PAGESCROLL) CHECK(step == 500.0f);
    else CHECK(std::abs(step - std::min(500.0f, 100.0f * static_cast<float>(lines))) < 1e-3f);
    if (lines == WHEEL_PAGESCROLL) CHECK(standardStep == 500.0f);
    else CHECK(std::abs(standardStep - std::min(500.0f, 40.0f * static_cast<float>(lines))) < 1e-3f);
}

} // namespace

int main() {
    testNotch();
    testRetarget();
    testAccel();
    testReverse();
    testClamp();
    testPrecision();
    testRate();
    testKeys();
    testFeels();
    testInstant();
    testFrames();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
