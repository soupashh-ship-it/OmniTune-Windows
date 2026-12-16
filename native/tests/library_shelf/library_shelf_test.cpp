#include "ui/LibraryView.h"
#include "ui/ShelfTrack.h"
#include "ui/Layout.h"
#include "ui/Window.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>

using namespace ot::ui;
namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

std::vector<LibraryCell> makeCells(size_t n) {
    std::vector<LibraryCell> out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        LibraryCell c;
        c.key = std::to_string(i);
        c.title = L"Mix " + std::to_wstring(i);
        c.gridSubtitle = L"Grid"; c.listSubtitle = L"List";
        c.creator = L"Creator";
        c.recent = static_cast<int64_t>(i);
        out.push_back(std::move(c));
    }
    return out;
}
void geometryAndOrder() {
    CHECK(LibraryGeometry::columns(335, 160) == 1);
    CHECK(LibraryGeometry::columns(336, 160) == 2);
    CHECK(LibraryGeometry::columns(296, 140) == 2);
    CHECK(LibraryGeometry::columns(std::numeric_limits<float>::quiet_NaN(), 160) == 1);
    CHECK(LibraryGeometry::cellWidth(500, 160) == 242);
    CHECK(LibraryGeometry::gridHeight(500, 160) == 290);
    auto cells = makeCells(4);
    cells[0].title = L"Mix 10"; cells[1].title = L"Mix 2"; cells[2].title = L"İstanbul"; cells[3].title = L"Other";
    cells[3].pinned = true;
    auto order = libraryOrder(cells, LibrarySort::Alpha, {}, L"en-US");
    CHECK(order.size() == 4 && order[0] == 3 && order[2] == 1 && order[3] == 0);
    order = libraryOrder(cells, LibrarySort::Recents);
    CHECK(order[0] == 3 && order[1] == 2 && order[2] == 1);
    order = libraryOrder(cells, LibrarySort::Alpha, L"istanbul");
    CHECK(order.size() == 1 && order[0] == 2);
    order = libraryOrder(cells, LibrarySort::Creator, L"creator");
    CHECK(order.size() == 4 && order[0] == 3);
    order = libraryOrder(cells, LibrarySort::Alpha, L"no match");
    CHECK(order.empty());
}

void libraryInput() {
    frame::begin(1000);
    Window window;
    window.setDpiScale(1.5f);
    window.setClientRect({0, 0, 900, 500});
    auto page = std::make_unique<ScrollPage>();
    page->setClientWidth(900);
    auto* view = page->body().add<LibraryView>();
    auto cells = std::make_shared<const std::vector<LibraryCell>>(makeCells(100000));
    auto order = libraryOrder(*cells, LibrarySort::Recents);
    view->setCells(cells, order);
    uint32_t opened = UINT32_MAX, played = UINT32_MAX, menu = UINT32_MAX;
    view->onOpen = [&](uint32_t i) { opened = i; };
    view->onPlay = [&](uint32_t i) { played = i; };
    view->onContext = [&](uint32_t i, Point) { menu = i; };
    window.setRoot(std::move(page)); window.runLayout();
    CHECK(view->count() == 100000 && view->columns(336) == 2);
    CHECK(view->cellAt({view->cellRect(0).right + 1, view->cellRect(0).cy()}) == -1);
    window.focusByKeyboard(view);
    CHECK(window.keyDown(VK_RIGHT));
    CHECK(view->cursorIndex() == 1);
    CHECK(window.keyDown(VK_RETURN) && opened == 99998);
    CHECK(window.keyDown(VK_RETURN, false, true) && played == 99998);
    CHECK(window.keyDown(VK_APPS) && menu == 99998);
    std::swap(order[0], order[1]);
    view->setCells(cells, order); window.runLayout();
    CHECK(view->cursorIndex() == 0);
    view->setMode(LibraryView::Mode::List); view->setCompact(true); window.runLayout();
    CHECK(view->cellRect(0).height() == 48 && view->artRect(0).width() == 36);
    CHECK(window.keyDown(VK_END));
    CHECK(view->cursorIndex() == 99999);
    CHECK(window.keyDown(VK_HOME));
    auto r = view->toWindow(view->playRect(0));
    CHECK(window.mouseDown({r.cx(), r.cy()}));
    window.mouseUp({r.cx(), r.cy()});
    CHECK(played == 99998);
    CHECK(window.mouseDown({r.cx(), r.cy()}));
    view->setCells(cells, {});
    CHECK(!window.hasPointerCapture() && window.focusedWidget() != view && !view->focusable);
}

void shelfInput() {
    frame::begin(2000);
    Window window;
    window.setClientRect({0, 0, 600, 400});
    auto page = std::make_unique<ScrollPage>();
    auto* shelf = page->body().add<ShelfTrack>();
    shelf->setCells(makeCells(20));
    uint32_t opened = UINT32_MAX, played = UINT32_MAX;
    shelf->onOpen = [&](uint32_t i) { opened = i; };
    shelf->onPlay = [&](uint32_t i) { played = i; };
    auto* tail = page->body().add<Box>();
    tail->onPreferredHeight = [](float) { return 1000.f; };
    window.setRoot(std::move(page)); window.runLayout();
    CHECK(shelf->maxScroll() > 0);
    const Rect r = shelf->toWindow(shelf->rect());
    Point p{r.cx(), r.top + 30};
    CHECK(!shelf->onWheel(1, 0, MouseEvent{}));
    CHECK(window.wheel(p, 0, 1));
    CHECK(shelf->scrollTarget() > 0);
    frame::begin(3000);
    CHECK(shelf->scrollPosition() > 0);
    CHECK(window.wheel(p, -1, 0, true));
    CHECK(shelf->scrollTarget() > 120);
    frame::begin(4000);
    (void)shelf->scrollPosition();
    window.focusByKeyboard(shelf);
    CHECK(window.keyDown(VK_END));
    CHECK(shelf->scrollTarget() > 0);
    frame::begin(5000);
    (void)shelf->scrollPosition();
    CHECK(window.keyDown(VK_RETURN) && opened == 19);
    CHECK(window.keyDown(VK_RETURN, false, true) && played == 19);
    CHECK(window.keyDown(VK_HOME));
    frame::begin(6000);
    CHECK(std::abs(shelf->scrollPosition()) < 0.5f);
    shelf->page(1);
    CHECK(shelf->scrollTarget() >= shelf->cardWidth());
    frame::begin(7000);
    (void)shelf->scrollPosition();
    window.mouseMove(p);
    Point arrow{r.right - 20, r.top + ShelfTrack::padTop + shelf->cardWidth() / 2};
    window.mouseMove(arrow);
    const float before = shelf->scrollTarget();
    CHECK(window.mouseDown(arrow));
    window.mouseUp(arrow);
    CHECK(shelf->scrollTarget() > before);
    CHECK(window.mouseDown(arrow));
    shelf->setCells({});
    CHECK(!window.hasPointerCapture() && !shelf->focusable && shelf->maxScroll() == 0);
}

class HoverProbe : public Widget {
public:
    int moves = 0;
    float preferredHeight(float) override { return 160; }
    void onMouseMove(const MouseEvent&) override { ++moves; }
};

void refreshHover() {
    frame::begin(7500);
    Window window;
    window.setClientRect({0, 0, 600, 200});
    auto page = std::make_unique<ScrollPage>();
    auto* scroll = page.get();
    auto* first = page->body().add<HoverProbe>();
    auto* second = page->body().add<HoverProbe>();
    window.setRoot(std::move(page)); window.runLayout();
    window.mouseMove({100, 100});
    CHECK(first->moves == 1 && second->moves == 0);
    scroll->scrollTo(160, false);
    window.refreshHover();
    CHECK(second->moves == 1);
}

void paintIdle() {
    frame::begin(8000);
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
        auto page = std::make_unique<ScrollPage>();
        page->setClientWidth(800);
        auto* shelf = page->body().add<ShelfTrack>();
        shelf->setCells(makeCells(10000));
        auto* view = page->body().add<LibraryView>(LibraryView::Mode::List);
        auto cells = std::make_shared<const std::vector<LibraryCell>>(makeCells(10000));
        view->setCells(cells, libraryOrder(*cells, LibrarySort::Recents));
        window.setRoot(std::move(page)); window.runLayout();
        (void)frame::consumeRequest();
        window.paint(renderer);
        CHECK(!frame::consumeRequest());
        shelf->page(1);
        frame::begin(9000);
        (void)frame::consumeRequest();
        window.paint(renderer);
        CHECK(!frame::consumeRequest());
    }
    renderer.shutdown(); ::DestroyWindow(hwnd);
}
}
int main() {
    geometryAndOrder(); libraryInput(); shelfInput(); refreshHover(); paintIdle();
    frame::begin();
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
