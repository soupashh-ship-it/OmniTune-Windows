#include "ui/TrackTable.h"
#include "ui/Layout.h"
#include "ui/Window.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace ot::ui;
using Sort = ot::core::TrackSortKey;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

std::vector<TrackTableRow> makeRows(size_t count) {
    std::vector<TrackTableRow> rows;
    rows.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        TrackTableRow r;
        r.id = std::to_string(i);
        r.title = L"Title " + std::to_wstring(i);
        r.artist = L"Artist";
        r.album = L"Album";
        r.bpm = 80.0 + static_cast<double>(i % 100);
        r.durationMs = 180000;
        r.plays = i ? 1 : 0;
        rows.push_back(std::move(r));
    }
    return rows;
}

void geometry() {
    using M = TrackTableModel;
    auto r = M::visibleRange(36, 56, 100000, 36, 148);
    CHECK(r.first == 0 && r.end == 2);
    r = M::visibleRange(36, 56, 100000, 92, 149);
    CHECK(r.first == 1 && r.end == 3);
    r = M::visibleRange(36, 56, 100000, -10, 36);
    CHECK(r.first == 0 && r.end == 0);
    r = M::visibleRange(36, 56, 3, 1000, 1200);
    CHECK(r.first == 3 && r.end == 3);
    r = M::visibleRange(36, 0, 3, 0, 100);
    CHECK(r.first == 0 && r.end == 0);
    r = M::visibleRange(36, 56, 3, 0, std::numeric_limits<float>::infinity());
    CHECK(r.first == 0 && r.end == 0);
}

void model() {
    TrackTableModel m;
    m.setRows(makeRows(100000));
    CHECK(m.size() == 100000 && m.hasPlays() && m.canReorder());
    m.select(42);
    m.select(45, true);
    CHECK(m.selectionCount() == 4 && m.selected(43));
    m.setSort(Sort::Bpm, true);
    CHECK(m.selectionCount() == 4 && m.row(m.cursor())->id == "45" && !m.canReorder());
    m.setSort(Sort::None, false);
    CHECK(m.cursor() == 45 && m.selected(42));
    m.setFilter(L"Title 44");
    CHECK(m.selectionCount() == 1 && m.selectedRows()[0].id == "44" && !m.canReorder());
    m.setFilter(L"");
    m.setBpmRange(90, 100);
    CHECK(m.size() == 11000 && !m.canReorder());
    m.setBpmRange(0, 0);
    CHECK(m.canReorder());
    auto extra = makeRows(1);
    extra[0].id = "new";
    m.append(std::move(extra));
    CHECK(m.size() == 100001 && m.row(100000)->id == "new");

    std::vector<TrackTableRow> duplicates(4);
    duplicates[0].id = duplicates[1].id = "same";
    duplicates[0].key = "occurrence-a";
    duplicates[1].key = "occurrence-b";
    duplicates[0].musicalKey = L"10A";
    duplicates[1].musicalKey = L"2B";
    duplicates[2].musicalKey = L"2A";
    duplicates[3].recommended = true;
    m.setRows(duplicates);
    CHECK(!m.canReorder());
    m.select(1);
    m.setSort(Sort::Key, false);
    CHECK(m.row(0)->musicalKey == L"2A" && m.row(1)->musicalKey == L"2B");
    CHECK(m.row(2)->musicalKey == L"10A" && m.selectedRows()[0].key == "occurrence-b");
    m.setSort(Sort::Key, true);
    CHECK(m.row(0)->musicalKey == L"10A" && m.row(3)->musicalKey.empty());
    m.clearSelection();
    CHECK(m.selectionCount() == 0 && m.cursor() == -1);
    m.setRows({});
    CHECK(m.size() == 0 && !m.hasPlays());
}

void input() {
    frame::begin(1000);
    Window window;
    window.setDpiScale(1.5f);
    window.setClientRect({0, 0, 900, 400});
    auto page = std::make_unique<ScrollPage>();
    page->setClientWidth(900);
    auto* table = page->body().add<TrackTable>();
    table->setRows(makeRows(2000));
    int calls = 0, sorts = 0, menus = 0, reorders = 0;
    TrackAction last = TrackAction::Play;
    std::vector<TrackTableRow> picked;
    std::vector<std::string> selectedIds;
    table->onAction = [&](TrackAction a, const auto& rows) { ++calls; last = a; picked = rows; };
    table->onSelectionChanged = [&](const auto& rows) {
        selectedIds.clear();
        for (const auto& row : rows) selectedIds.push_back(row.id);
    };
    table->onSortChanged = [&](Sort, bool) { ++sorts; };
    table->onColumnMenu = [&](Point) { ++menus; };
    table->setReorderable(true);
    table->onReorder = [&](auto, size_t) { ++reorders; };
    window.setRoot(std::move(page));
    window.runLayout();
    CHECK(table->rowMetrics().height == 56);
    auto at = [&](size_t i, float x) {
        const Rect r = table->rowRect(i);
        const auto p = table->toWindow(r);
        return Point{x, p.cy()};
    };
    const auto initialCol = table->columnLayout();
    auto p = at(0, initialCol.title + 15);
    CHECK(window.mouseDown(p));
    CHECK(selectedIds.empty());
    window.mouseUp(p);
    CHECK(selectedIds.size() == 1 && selectedIds.front() == "0");
    window.focusByKeyboard(table);
    CHECK(window.focusedWidget() == table);
    CHECK(window.keyDown(VK_HOME));
    CHECK(window.keyDown(VK_DOWN, false, true));
    CHECK(table->model().selectionCount() == 2);
    CHECK(selectedIds.size() == 2 && selectedIds.front() == "0" && selectedIds.back() == "1");
    CHECK(window.keyDown(VK_RETURN, true));
    CHECK(calls == 1 && last == TrackAction::Queue && picked.size() == 2);
    CHECK(window.keyDown(VK_ESCAPE));
    CHECK(table->model().selectionCount() == 1);
    CHECK(selectedIds.size() == 1);
    CHECK(window.keyDown('A', true));
    CHECK(table->model().selectionCount() == 2000);
    CHECK(selectedIds.size() == 2000);
    CHECK(window.keyDown(VK_ESCAPE));
    CHECK(window.keyDown(VK_HOME));
    auto col = table->columnLayout();
    CHECK(col.queueW > 0);
    p = at(0, col.queue + 14);
    CHECK(window.mouseDown(p));
    window.mouseUp(p);
    CHECK(last == TrackAction::Queue && picked.size() == 1);
    p = at(1, col.title + 15);
    CHECK(window.mouseDown(p, MouseButton::Left, 2));
    window.mouseUp(p);
    CHECK(last == TrackAction::Play && picked[0].id == "1");
    CHECK(window.mouseDown(p, MouseButton::Right));
    window.mouseUp(p, MouseButton::Right);
    CHECK(last == TrackAction::Menu && picked[0].id == "1");
    CHECK(window.mouseDown(p));
    window.mouseMove({p.x, p.y + 60});
    CHECK(window.hasPointerCapture());
    window.cancelPointerCapture();
    CHECK(!window.hasPointerCapture() && reorders == 0);
    CHECK(window.mouseDown(p));
    window.mouseMove({p.x, p.y + 60});
    window.mouseUp({p.x, p.y + 60});
    CHECK(reorders == 1);
    const auto header = table->toWindow(table->rect());
    Point hp{col.title + 20, header.top + 10};
    CHECK(window.mouseDown(hp));
    window.mouseUp(hp);
    CHECK(sorts == 1 && table->model().sort() == Sort::Title);
    CHECK(window.mouseDown(hp, MouseButton::Right));
    window.mouseUp(hp, MouseButton::Right);
    CHECK(menus == 1);
    table->setCompactRows(true);
    CHECK(table->rowMetrics().height == 40);
    table->setSort(Sort::None, false);
    table->setFilter(L"Title 1");
    CHECK(!table->model().canReorder());
    table->setFilter(L"");
    p = at(0, table->columnLayout().title + 15);
    CHECK(window.mouseDown(p));
    table->setRows({});
    CHECK(!window.hasPointerCapture() && window.focusedWidget() != table && !table->focusable);
    table->setLoadingRows(6);
    window.runLayout();
    CHECK(table->preferredHeight(900) == 36 + 6 * 40 + 8);
    CHECK(!window.mouseDown({p.x, p.y}));
    table->setLoadingRows(0);
    CHECK(table->preferredHeight(900) == 0);
}

void states() {
    frame::begin(2000);
    Window window;
    window.setClientRect({0, 0, 900, 400});
    TrackTable::Options options;
    options.recommendations = true;
    options.showMenu = false; // Detail tables hide the inline menu icon.
    auto root = std::make_unique<TrackTable>(options);
    auto* table = root.get();
    auto rows = makeRows(4);
    rows[2].recommended = true;
    rows[3].playable = false;
    table->setRows(std::move(rows));
    table->setCurrentTrack("1", true);
    TrackAction last = TrackAction::Play;
    int calls = 0, menus = 0;
    std::vector<TrackTableRow> picked;
    table->onAction = [&](TrackAction a, const auto& r) { ++calls; last = a; picked = r; };
    table->onTrackMenu = [&](Point, const auto& r) { ++menus; picked = r; };
    window.setRoot(std::move(root));
    window.runLayout();
    const auto col = table->columnLayout();
    auto click = [&](size_t i, float x, MouseButton button = MouseButton::Left) {
        Point p{x, table->rowRect(i).cy()};
        CHECK(window.mouseDown(p, button));
        window.mouseUp(p, button);
    };
    click(1, col.num + 10);
    CHECK(calls == 1 && last == TrackAction::TogglePlayback);
    click(2, col.heart + 14);
    CHECK(last == TrackAction::AddRecommended);
    click(2, col.queue + 14);
    CHECK(last == TrackAction::HideRecommended);
    table->selectRows({0, 1, 2, 3, 1});
    CHECK(table->model().selectionCount() == 4 && table->model().cursor() == 0);
    CHECK(window.keyDown(VK_RETURN, true));
    CHECK(last == TrackAction::Queue && picked.size() == 3 && !picked[2].recommended);
    CHECK(window.keyDown(VK_DELETE));
    CHECK(last == TrackAction::Remove && picked.size() == 3);
    click(1, col.num + 10);
    CHECK(table->model().selectionCount() == 3);
    Point first{col.title + 15, table->rowRect(0).cy()};
    Point third{col.title + 15, table->rowRect(2).cy()};
    CHECK(window.mouseDown(first));
    window.mouseUp(first);
    CHECK(window.mouseDown(third, MouseButton::Left, 1, false, true));
    window.mouseUp(third);
    CHECK(table->model().selectionCount() == 3);
    CHECK(window.mouseDown(first, MouseButton::Left, 1, true));
    window.mouseUp(first);
    CHECK(table->model().selectionCount() == 2);
    table->selectRows({0, 1, 2});
    click(1, col.title + 15, MouseButton::Right);
    CHECK(menus == 1 && picked.size() == 3);
    click(3, col.title + 15, MouseButton::Right);
    CHECK(menus == 2 && picked.size() == 1 && picked[0].id == "3");
    table->selectRows({});
    CHECK(table->model().selectionCount() == 0);
    CHECK(table->model().displayedRows().size() == 4);
}

void paint() {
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
        auto page = std::make_unique<ScrollPage>();
        page->setClientWidth(800);
        auto* table = page->body().add<TrackTable>();
        int nearCalls = 0;
        table->onNearEnd = [&] { ++nearCalls; };
        table->setRows(makeRows(10000));
        window.setRoot(std::move(page));
        window.runLayout();
        (void)frame::consumeRequest();
        window.paint(renderer);
        CHECK(nearCalls == 0);
        CHECK(!frame::consumeRequest());
        table->setRows(makeRows(3));
        window.runLayout();
        window.paint(renderer);
        window.paint(renderer);
        CHECK(nearCalls == 1);
        table->setRows({});
        table->setLoadingRows(5);
        window.runLayout();
        window.paint(renderer);
        CHECK(nearCalls == 1);
    }
    renderer.shutdown();
    ::DestroyWindow(hwnd);
}
}

int main() {
    geometry();
    model();
    input();
    states();
    paint();
    frame::begin();
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
