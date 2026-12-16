
#include "ui/Anim.h"
#include "ui/Clipboard.h"
#include "ui/Controls.h"
#include "ui/Layout.h"
#include "ui/TextBox.h"
#include "ui/Window.h"

#include <cstdio>
#include <memory>
#include <string>

using namespace ot::ui;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

void testPageAndFocus() {
    frame::begin(1000);
    Window window;
    window.setDpiScale(1.5f);
    window.setClientRect({0, 0, 599, 200});
    auto page = std::make_unique<ScrollPage>(8.f);
    auto* p = page.get();
    p->setClientWidth(599);
    auto* first = p->body().add<TextBox>();
    auto* second = p->body().add<Toggle>();
    auto* slider = p->body().add<Slider>(Slider::Look::Volume);
    second->setRect({0, 0, 100, 32});
    slider->setRect({0, 0, 100, 20});
    auto* tail = p->body().add<Box>();
    tail->onPreferredHeight = [](float) { return 400.f; };
    window.setRoot(std::move(page));
    window.runLayout();
    CHECK(first->rect().left == 16 && first->rect().top == 16);
    CHECK(first->rect().width() == 567 && first->rect().height() == 48);
    CHECK(p->maxScroll() > 0);
    CHECK(window.moveFocus(true) && window.focusedWidget() == first);
    CHECK(window.keyDown(VK_TAB) && window.focusedWidget() == second);
    CHECK(window.keyDown(VK_TAB) && window.focusedWidget() == slider);
    CHECK(window.keyDown(VK_TAB, false, true) && window.focusedWidget() == second);
    p->setClientWidth(600);
    window.setClientRect({0, 0, 600, 200});
    window.runLayout();
    CHECK(first->rect().left == 48 && first->rect().top == 36);
    CHECK(first->rect().width() == 504);
    p->scrollTo(100, false);
    CHECK(p->scrollY() == 100);
    CHECK(window.hitTest({50, 5}) != first);
    p->scrollTo(0, false);
    int cancels = 0, commits = 0;
    slider->setValue(0.4f);
    slider->onCancel = [&] { ++cancels; };
    slider->onCommit = [&](float) { ++commits; };
    const auto r = slider->toWindow(slider->rect());
    CHECK(window.mouseDown({r.cx(), r.cy()}));
    CHECK(slider->dragging() && window.hasPointerCapture());
    slider->setEnabled(false);
    CHECK(!slider->dragging() && !window.hasPointerCapture() && cancels == 1 && commits == 0);
    slider->setEnabled(true);
    CHECK(window.mouseDown({r.cx(), r.cy()}));
    auto* modal = window.pushOverlay(std::make_unique<Box>(), true);
    CHECK(!slider->dragging() && !window.hasPointerCapture() && cancels == 2);
    window.removeOverlay(modal);
    CHECK(window.mouseDown({r.cx(), r.cy()}));
    slider->setVisible(false);
    CHECK(!slider->dragging() && !window.hasPointerCapture() && cancels == 3);
    window.mouseUp({r.cx(), r.cy()});
    CHECK(commits == 0);
}

void testGridAndColumn() {
    Grid grid(100, 10, [](float w) { return w / 2; }, 1);
    auto* a = grid.add<Box>();
    auto* b = grid.add<Box>();
    auto* c = grid.add<Box>();
    grid.setRect({0, 0, 210, 100});
    CHECK(grid.columnsFor(209) == 1 && grid.columnsFor(210) == 2);
    CHECK(a->visible() && b->visible() && !c->visible());
    CHECK(grid.preferredHeight(210) == 50);
    b->setVisible(false);
    grid.layout();
    CHECK(c->visible() && c->rect().left == 110 && !b->visible());
    grid.setMaxRows(0);
    grid.setRect({0, 0, 100, 100});
    grid.layout();
    CHECK(!b->visible() && c->visible() && c->rect().top == 60);
    Column column(5, 10, 3, 4);
    auto* x = column.add<Box>();
    auto* y = column.add<Box>();
    x->onPreferredHeight = y->onPreferredHeight = [](float) { return 20.f; };
    column.setSpacingBefore(y, 12);
    column.setRect({0, 0, 100, 100});
    CHECK(x->rect().top == 3 && y->rect().top == 35);
    CHECK(column.preferredHeight(100) == 59);
    auto owned = column.release(y);
    auto* z = column.add<Box>();
    z->onPreferredHeight = [](float) { return 20.f; };
    column.layout();
    CHECK(z->rect().top == 28);
    CHECK(column.preferredHeight(0) == 52);
}

void testNestedWheel() {
    frame::begin(2000);
    Window window;
    window.setClientRect({0, 0, 400, 300});
    auto outer = std::make_unique<ScrollView>();
    auto* o = outer.get();
    auto* body = o->setContent<Box>();
    ScrollView* inner = body->add<ScrollView>();
    body->onPreferredHeight = [](float) { return 1000.f; };
    body->onLayout = [inner](Box&) { inner->setRect({0, 0, 200, 100}); };
    auto* innerBody = inner->setContent<Box>();
    innerBody->onPreferredHeight = [](float) { return 500.f; };
    window.setRoot(std::move(outer));
    window.runLayout();
    CHECK(inner->maxScroll() == 400 && o->maxScroll() == 700);
    inner->scrollTo(400, false);
    CHECK(window.wheel({30, 30}, -1));
    CHECK(inner->scrollTarget() == 400 && o->scrollTarget() > 0);
    frame::begin(3000);
    CHECK(o->scrollY() > 0);
    o->scrollTo(700, false);
    CHECK(!window.wheel({300, 30}, -1));
}

void testText() {
    frame::begin(4000);
    Window window;
    window.setClientRect({0, 0, 400, 100});
    auto box = std::make_unique<TextBox>(TextBox::Look::Field);
    auto* b = box.get();
    window.setRoot(std::move(box));
    window.runLayout();
    window.focusByKeyboard(b);
    b->setText(L"1234");
    TextBox::Config config;
    config.digitsOnly = true;
    config.maxLength = 4;
    b->setConfig(config);
    b->setSelection(1, 3);
    std::wstring clip = L"abc";
    clipboard::setBackendForTests([&](HWND) { return clip; },
        [&](HWND, std::wstring_view s) { clip = s; return true; });
    CHECK(window.keyDown('V', true));
    CHECK(b->text() == L"1234" && b->selectionAnchor() == 1 && b->caret() == 3);
    clip = L"98";
    CHECK(window.keyDown('V', true) && b->text() == L"1984");
    CHECK(window.keyDown('Z', true) && b->text() == L"1234");
    b->setMasked(true);
    b->selectAll();
    clip = L"unchanged";
    CHECK(window.keyDown('C', true) && clip == L"unchanged");
    CHECK(window.keyDown('X', true) && b->text() == L"1234");
    std::wstring field = L"123";
    CHECK(!TextBox::pasteField(field, L"abc", config) && field == L"123");
    CHECK(TextBox::pasteField(field, L"98765", config) && field == L"9876");
    clipboard::clearTestBackend();
}
}

int main() {
    testPageAndFocus();
    testGridAndColumn();
    testNestedWheel();
    testText();
    frame::begin();
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
