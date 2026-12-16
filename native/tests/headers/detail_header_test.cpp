#include "ui/CollapsingHeader.h"
#include "ui/Window.h"

#include <cstdio>
#include <memory>

using namespace ot::ui;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

void testHeader() {
    frame::begin(1000);
    Window window;
    window.setDpiScale(1.5f);
    window.setClientRect({0, 0, 1000, 600});
    auto root = std::make_unique<CollapsingHeader>();
    auto* header = root.get();
    int played = 0, shuffled = 0, edited = 0, dockPress = 0;
    DetailHeaderData data;
    data.label = L"ALBUM";
    data.title = L"An album with a title";
    data.description = L"Description";
    data.metadata = L"Artist · 12 tracks";
    data.editable = true;
    data.onEdit = [&] { ++edited; };
    data.actions = {
        {L"Play", "play", true, true, [&] { ++played; }},
        {L"Shuffle", "shuffle", false, true, [&] { ++shuffled; }}
    };
    header->setData(data);
    auto* tail = header->page().body().add<Box>();
    tail->onPreferredHeight = [](float) { return 1000.f; };
    header->setColumnHeaderHeight(28);
    header->setDockPress([&](const MouseEvent&) { ++dockPress; });
    window.setRoot(std::move(root));
    window.runLayout();
    CHECK(!header->header().data().stacked);
    CHECK(header->header().coverSlot().width() == 232);
    CHECK(!header->frame().docked && header->frame().s == 0);
    CHECK(!header->compactAction(0)->visible());
    CHECK(header->header().actionButton(0)->visible());
    window.focusByKeyboard(header->header().actionButton(0));
    CHECK(window.focusedWidget() == header->header().actionButton(0));

    header->page().scrollTo(600, false);
    window.hitTest({100, 30});
    CHECK(header->frame().docked && header->frame().barBottom == 92);
    CHECK(header->page().topInset == 92);
    CHECK(header->frame().cover.width() == 40);
    CHECK(header->compactAction(0)->visible() && !header->header().actionButton(0)->visible());
    CHECK(window.focusedWidget() == header->compactAction(0));
    const Rect play = header->compactAction(0)->toWindow(header->compactAction(0)->rect());
    CHECK(window.mouseDown({play.cx(), play.cy()}));
    window.mouseUp({play.cx(), play.cy()});
    CHECK(played == 1 && shuffled == 0);
    CHECK(window.mouseDown({100, 78}, MouseButton::Right));
    window.mouseUp({100, 78}, MouseButton::Right);
    CHECK(dockPress == 1);
    CHECK(window.mouseDown({65, 32}));
    window.mouseUp({65, 32});
    CHECK(edited == 1);
    auto* editTarget = window.hitTest({65, 32});
    CHECK(editTarget && editTarget->focusable);
    window.focusByKeyboard(editTarget);
    CHECK(window.keyDown(VK_RETURN) && edited == 2);
    CHECK(window.wheel({100, 32}, 1));
    CHECK(header->page().scrollTarget() < 600);
    header->page().scrollTo(0, false);
    window.hitTest({100, 30});
    CHECK(!header->frame().docked && header->header().actionButton(0)->visible());
    CHECK(!header->compactAction(0)->visible());
    const int beforeBlank = edited;
    window.mouseDown({980, 45});
    window.mouseUp({980, 45});
    CHECK(edited == beforeBlank);

    window.setClientRect({0, 0, 599, 600});
    window.runLayout();
    CHECK(header->header().data().stacked);
    CHECK(header->header().coverSlot().left >= 0);
    window.setClientRect({0, 0, 600, 600});
    window.runLayout();
    CHECK(!header->header().data().stacked);

    // Actions without a compact representation remain available in the expanded header.
    data.actions[1].compact = false;
    data.actions[1].enabled = false;
    header->setData(data);
    window.runLayout();
    header->page().scrollTo(600, false);
    window.hitTest({100, 30});
    CHECK(header->compactAction(0)->visible() && !header->compactAction(1)->visible());
    CHECK(!header->header().actionButton(1)->enabled());
}

void testNestedOrigin() {
    frame::begin(2000);
    Window window;
    window.setClientRect({0, 0, 900, 600});
    auto host = std::make_unique<Box>();
    auto* header = host->add<CollapsingHeader>();
    host->onLayout = [header](Box&) { header->setRect({40, 30, 840, 530}); };
    DetailHeaderData data;
    data.title = L"Nested";
    data.cover = L"";
    int edits = 0;
    data.editable = true;
    data.onEdit = [&] { ++edits; };
    header->setData(data);
    window.setRoot(std::move(host));
    window.runLayout();
    const auto cover = header->frame().cover;
    CHECK(window.mouseDown({40 + cover.cx(), 30 + cover.cy()}));
    window.mouseUp({40 + cover.cx(), 30 + cover.cy()});
    CHECK(edits == 1);
}
void testPaintAndIdle() {
    frame::begin(3000);
    HWND hwnd = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 800, 500,
                                  nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    CHECK(hwnd != nullptr);
    if (!hwnd) return;
    ot::gfx::Renderer renderer;
    const bool ready = renderer.initialize(hwnd, 800, 500, 1.f);
    CHECK(ready);
    if (!ready) { ::DestroyWindow(hwnd); return; }
    {
        Window window;
        window.setClientRect({0, 0, 800, 500});
        auto root = std::make_unique<CollapsingHeader>();
        auto* header = root.get();
        DetailHeaderData data;
        data.title = L"Paint test";
        data.tint = ot::gfx::Color{0.8f, 0.2f, 0.3f, 1.f};
        header->setData(data);
        auto* tail = header->page().body().add<Box>();
        tail->onPreferredHeight = [](float) { return 900.f; };
        int dockPaints = 0;
        header->setColumnHeaderHeight(28);
        header->setDockPainter([&](Canvas&, Rect r) { if (r.height() == 28) ++dockPaints; });
        window.setRoot(std::move(root));
        window.runLayout();
        header->page().scrollTo(600, false);
        (void)frame::consumeRequest();
        window.paint(renderer);
        CHECK(dockPaints == 1);
        CHECK(!frame::consumeRequest());
        data.tint = ot::gfx::Color{0.1f, 0.6f, 0.9f, 1.f};
        header->setData(data);
        window.runLayout();
        frame::begin(3300);
        (void)frame::consumeRequest();
        window.paint(renderer);
        CHECK(frame::consumeRequest());
        frame::begin(4000);
        (void)frame::consumeRequest();
        window.paint(renderer);
        CHECK(!frame::consumeRequest());
    }
    renderer.shutdown();
    ::DestroyWindow(hwnd);
}

}

int main() {
    testHeader();
    testNestedOrigin();
    testPaintAndIdle();
    frame::begin();
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
