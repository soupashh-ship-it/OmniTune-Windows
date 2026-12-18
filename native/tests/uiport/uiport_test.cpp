// uiport_test: the retained widget tree, layout containers, dirty areas and basic controls (offline, no window shown).
//   dirty    : addDirtyArea joins, chains and bounds partial-frame areas
//   tree     : adopt / release / deferred removeChild, toWindow / fromWindow, hit-test order
//   layout   : Column, Grid, Box and ScrollView geometry (contentOffset, no relayout while scrolling)
//   controls : Tone tokens, formatDuration, Label, Button, Toggle, Slider wave gating, Knob
//   window   : requestLayout() is resolved before paint / hit-test
#include "ui/Anim.h"
#include "ui/Controls.h"
#include "ui/Layout.h"
#include "ui/Micro.h"
#include "ui/Tokens.h"
#include "ui/Widget.h"
#include "ui/Acrylic.h"
#include "ui/Window.h"
#include "ui/TextBox.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace ot;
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

bool same(const Rect& a, const Rect& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
bool approx(float a, float b) { return std::abs(a - b) < 0.01f; }
bool samePoint(const Point& a, const Point& b) { return a.x == b.x && a.y == b.y; }
bool sameColor(const gfx::Color& a, const gfx::Color& b) {
    return approx(a.r, b.r) && approx(a.g, b.g) && approx(a.b, b.b) && approx(a.a, b.a);
}

class Fixed : public Widget {
public:
    explicit Fixed(float h) : h_(h) {}
    float preferredHeight(float) override { return h_; }
    void layout() override { ++layouts; }
    float h_;
    int layouts = 0;
};

class OffsetWidget : public Widget {
public:
    Point contentOffset() const override { return {3, 4}; }
};

class CountingWidget : public Widget {
public:
    void layout() override { ++layouts; }
    int layouts = 0;
};

void testDirtyAreas() {
    std::printf("\n== dirty areas\n");
    std::vector<Rect> a;
    addDirtyArea(a, {});
    CHECK(a.empty());
    addDirtyArea(a, {0, 0, 300, 6});
    addDirtyArea(a, {0, 0, 300, 6});
    CHECK(a.size() == 1);
    addDirtyArea(a, {294, 0, 300, 6});
    CHECK(a.size() == 1 && a[0].width() == 300 && a[0].height() == 6);
    addDirtyArea(a, {300, 0, 308, 8});
    CHECK(a.size() == 1 && a[0].width() == 308 && a[0].height() == 8);
    addDirtyArea(a, {302, 8, 308, 408});
    CHECK(a.size() == 2);
    addDirtyArea(a, {0, 600, 800, 680});
    CHECK(a.size() == 3);
    float sum = 0;
    for (const Rect& r : a) sum += r.width() * r.height();
    CHECK(sum < 308 * 8 + 6 * 400 + 800 * 80 + 1);

    std::vector<Rect> b;
    addDirtyArea(b, {0, 0, 10, 10});
    addDirtyArea(b, {20, 0, 30, 10});
    CHECK(b.size() == 2);
    addDirtyArea(b, {10, 0, 20, 10});
    CHECK(b.size() == 1 && b[0].left == 0 && b[0].width() == 30 && b[0].height() == 10);

    std::vector<Rect> many;
    for (int i = 0; i <= static_cast<int>(kMaxDirtyAreas); ++i) addDirtyArea(many, {i * 100.f, i * 100.f, i * 100.f + 4, i * 100.f + 4});
    CHECK(many.size() == 1 && many[0].left == 0 && many[0].right == kMaxDirtyAreas * 100.f + 4);
}

void testTree() {
    std::printf("\n== tree\n");
    Window win;
    win.setClientRect({0, 0, 300, 300});
    auto root = std::make_unique<Widget>();
    auto* r = root.get();
    auto* a = r->add<Widget>();
    a->setRect({0, 0, 100, 100});
    auto* b = r->add<Widget>();
    b->setRect(gfx::makeRect(50, 50, 150, 150));
    win.setRoot(std::move(root));
    CHECK(win.hitTest({60, 60}) == b);   // last child wins
    CHECK(win.hitTest({10, 10}) == a);
    CHECK(win.hitTest({120, 120}) == b);

    auto* off = r->add<OffsetWidget>();
    off->setRect(gfx::makeRect(10, 20, 110, 120));
    auto* c = off->add<Widget>();
    c->setRect(gfx::makeRect(5, 6, 25, 26));
    CHECK(same(c->toWindow({0, 0, 10, 10}), {13, 24, 23, 34}));
    CHECK(samePoint(c->fromWindow({13, 24}), {0, 0}));

    auto* d = r->add<Widget>();
    auto* parent = d->parent();
    win.setFocus(d);
    CHECK(win.focusedWidget() == d);
    parent->removeChild(d);
    CHECK(win.deferredCount() == 1);
    CHECK(win.focusedWidget() == nullptr);   // release() forgets the widget at once
    win.flushDeferred();
    CHECK(win.deferredCount() == 0);
    CHECK(win.focusedWidget() == nullptr);

    auto* e = r->add<Widget>();
    auto owned = r->release(e);
    CHECK(owned && owned->parent() == nullptr && owned->window() == nullptr);
    CHECK(r->children().size() == 3);
}

void testColumn() {
    std::printf("\n== column\n");
    Column col(4.f, 10.f, 5.f, 7.f);
    auto* a = col.add<Fixed>(20.f);
    auto* b = col.add<Fixed>(30.f);
    auto* c = col.add<Fixed>(40.f);
    auto* d = col.add<Fixed>(10.f);
    col.setSpacingBefore(c, 9.f);
    b->setVisible(false);
    col.setRect({0, 0, 200, 500});
    CHECK(same(a->rect(), {10, 5, 190, 25}));
    CHECK(same(c->rect(), {10, 34, 190, 74}));
    CHECK(same(d->rect(), {10, 78, 190, 88}));
    CHECK(approx(col.preferredHeight(200), 95.f));
    col.setSpacingBefore(a, 6.f);
    col.setRect({0, 0, 200, 500});
    CHECK(same(a->rect(), {10, 11, 190, 31}));
    CHECK(same(c->rect(), {10, 40, 190, 80}));
    CHECK(approx(col.preferredHeight(200), 101.f));
}

void testGrid() {
    std::printf("\n== grid\n");
    Grid grid(100.f, 10.f, [](float w) { return w * 0.5f; }, 2);
    std::vector<Fixed*> cells;
    for (int i = 0; i < 7; ++i) cells.push_back(grid.add<Fixed>(10.f));
    CHECK(grid.columnsFor(330.f) == 3);
    grid.setRect({0, 0, 330, 400});
    const float cw = (330.f - 20.f) / 3.f, ch = cw * 0.5f;
    CHECK(approx(cells[0]->rect().width(), cw) && approx(cells[0]->rect().height(), ch));
    CHECK(approx(cells[1]->rect().left, cw + 10.f));
    CHECK(approx(cells[3]->rect().top, ch + 10.f));
    CHECK(cells[6]->visible() == false);   // third row past maxRows
    CHECK(approx(grid.preferredHeight(330.f), 2 * ch + 10.f));
}

void testBox() {
    std::printf("\n== box\n");
    Box box;
    auto* child = box.add<Fixed>(10.f);
    box.onLayout = [child](Box& b) { child->setRect({0, 0, b.rect().width(), 30}); };
    box.onPreferredHeight = [](float) { return 42.f; };
    box.setRect({0, 0, 120, 80});
    CHECK(same(child->rect(), {0, 0, 120, 30}));
    CHECK(approx(box.preferredHeight(120), 42.f));
}

void testScrollView() {
    std::printf("\n== scroll view\n");
    ScrollView sv;
    sv.setRect({0, 0, 100, 100});
    auto* col = sv.setContent<Column>(0.f);
    for (int i = 0; i < 10; ++i) col->add<Fixed>(20.f);
    sv.setRect({0, 0, 100, 100});
    CHECK(approx(sv.content()->rect().height(), 200.f));
    CHECK(approx(sv.maxScroll(), 100.f));
    const Rect contentBefore = sv.content()->rect();
    sv.scrollTo(40, false);
    CHECK(approx(sv.contentOffset().y, -40.f));
    CHECK(same(sv.content()->rect(), contentBefore));   // scrolling never re-lays-out children
    CHECK(approx(sv.settledContentOffset().y, -40.f));
    CHECK(approx(sv.viewport().top, 40.f));
    sv.revealRect(gfx::makeRect(0, 200, 100, 20));
    CHECK(approx(sv.scrollTarget(), 100.f));
    CHECK(sv.hitTest({95, 50}) == &sv);   // the scrollbar strip belongs to the view
}

void testControls() {
    std::printf("\n== controls\n");
    setUiTheme(gfx::Theme{});
    CHECK(sameColor(toneColor(Tone::Secondary), colors().fgSecondary));
    CHECK(sameColor(toneColor(Tone::Tertiary), colors().fgTertiary));
    CHECK(sameColor(toneColor(Tone::Accent), accent().base));
    CHECK(sameColor(toneColor(Tone::OnAccent), accent().onAccent));
    CHECK(sameColor(toneColor(Tone::Error), colors().error));
    CHECK(sameColor(toneColor(Tone::Inverse), colors().fgInverse));
    CHECK(sameColor(toneColor(Tone::Primary), colors().fgPrimary));

    CHECK(formatDuration(0) == L"00:00");
    CHECK(formatDuration(61000) == L"01:01");
    CHECK(formatDuration(61000, false) == L"1:01");
    CHECK(formatDuration(3661000) == L"1:01:01");
    CHECK(formatDuration(-5) == L"00:00");

    Label label(L"x", gfx::type::body);
    CHECK(approx(label.preferredHeight(100), 14 * 1.3f));
    label.setWrap(true);
    CHECK(label.preferredHeight(100) > 0);

    Button primary(ButtonKind::Primary, L"Play");
    CHECK(primary.focusable && primary.focusShape() == FocusShape::Pill);
    Button icon(ButtonKind::Icon, L"", "heart");
    CHECK(icon.focusShape() == FocusShape::Circle);
    Button link(ButtonKind::Link, L"More");
    CHECK(link.focusShape() == FocusShape::Rect);
    Button caption(ButtonKind::Caption, L"", "close");
    CHECK(!caption.focusable);

    Toggle toggle;
    toggle.setOn(true, false);
    CHECK(toggle.on());
    CHECK(toggle.onActivate());
    CHECK(!toggle.on());

    Slider wave(Slider::Look::Wave);
    motion::setReduced(false);
    motion::setSystemAnimations(true);
    setFlatSeek(false);
    wave.setFlowing(true);
    CHECK(wave.waveMoving());
    motion::setSystemAnimations(false);
    CHECK(!wave.waveMoving());
    motion::setSystemAnimations(true);
    setFlatSeek(true);
    CHECK(!wave.waveMoving());
    setFlatSeek(false);
    motion::setReduced(true);
    CHECK(!wave.waveMoving());
    motion::setReduced(false);
    CHECK(wave.waveMoving());
    wave.setFlowing(false);
    CHECK(!wave.waveMoving());
    motion::refreshSystemAnimations();

    Knob knob;
    knob.setValue(0.5f);
    KeyEvent up;
    up.vk = VK_UP;
    CHECK(knob.onKeyDown(up));
    CHECK(knob.value() > 0.5f);
    CHECK(knob.onActivate());
    CHECK(approx(knob.value(), 0.f));
    CHECK(knob.onActivate());
    CHECK(knob.value() > 0.f);
}

void testWindowLayout() {
    std::printf("\n== window layout\n");
    Window win;
    win.setClientRect({0, 0, 200, 200});
    auto root = std::make_unique<CountingWidget>();
    auto* r = root.get();
    win.setRoot(std::move(root));
    CHECK(win.layoutDirty());
    win.hitTest({1, 1});
    CHECK(!win.layoutDirty());
    CHECK(r->layouts == 1);
    CHECK(same(r->rect(), {0, 0, 200, 200}));
    r->requestLayout();
    CHECK(win.layoutDirty());
    win.hitTest({1, 1});
    CHECK(r->layouts == 2);
    CHECK(!win.layoutDirty());
}

class Focusable : public Widget {
public:
    Focusable() { focusable = true; }
    bool activatable() const override { return true; }
    bool onActivate() override {
        ++activations;
        return true;
    }
    void paint(Canvas&) override {}
    int activations = 0;
};

class ShapeFocusable final : public Focusable {
public:
    explicit ShapeFocusable(FocusShape shape) : shape_(shape) {}
    FocusShape focusShape() const override { return shape_; }

private:
    FocusShape shape_;
};

class KeyboardProbe final : public Focusable {
public:
    bool onKeyDown(const KeyEvent& event) override {
        ++keyDowns;
        lastEvent = event;
        return true;
    }
    int keyDowns = 0;
    KeyEvent lastEvent{};
};

class FocusRingModal final : public Widget, public OverlayLayer {
public:
    FocusRingModal() { target = add<ShapeFocusable>(FocusShape::Pill); }
    void layout() override { target->setRect({20, 20, 80, 50}); }
    ShapeFocusable* target = nullptr;
};

class PressProbe : public Widget {
public:
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        ++downs;
        return true;
    }
    void onMouseMove(const MouseEvent&) override {
        if (pressed()) ++moves;
    }
    void onMouseUp(const MouseEvent& e) override {
        ++ups;
        activated = e.button == MouseButton::Left && rect().contains(e.pos);
    }
    void onPointerCancel() override { ++cancels; }
    int downs = 0;
    int moves = 0;
    int ups = 0;
    int cancels = 0;
    bool activated = false;
};

class WheelRoot : public Widget {
public:
    bool onWheel(float, float, const MouseEvent&) override {
        ++wheels;
        return true;
    }
    int wheels = 0;
};

class Modal : public Widget, public OverlayLayer {
public:
    Modal() {
        first = add<Focusable>();
        second = add<Focusable>();
    }
    void layout() override {
        first->setRect({20, 20, 120, 60});
        second->setRect({20, 90, 120, 130});
    }
    bool onWheel(float, float, const MouseEvent&) override {
        ++wheels;
        return true;
    }
    Widget* initialFocus(Widget*) override { return second; }
    Focusable* first = nullptr;
    Focusable* second = nullptr;
    int wheels = 0;
};

class TipWidget : public Widget {
public:
    TipWidget(std::wstring tip, bool enabled = true) {
        setTooltip(std::move(tip));
        setEnabled(enabled);
    }
    void paint(Canvas&) override {}
};

void testFocusTraversalAndModality() {
    std::printf("\n== focus traversal and modality\n");
    frame::begin(0);
    Window win;
    win.setClientRect({0, 0, 400, 300});
    auto root = std::make_unique<WheelRoot>();
    auto* wheelRoot = root.get();
    auto* a = root->add<Focusable>();
    auto* b = root->add<Focusable>();
    auto* disabled = root->add<Focusable>();
    auto* hidden = root->add<Focusable>();
    auto* deep = root->add<Widget>();
    auto* c = deep->add<Focusable>();
    a->setRect({10, 10, 110, 50});
    b->setRect({10, 60, 110, 100});
    disabled->setRect({10, 110, 110, 150});
    hidden->setRect({10, 160, 110, 200});
    disabled->setEnabled(false);
    hidden->setVisible(false);
    deep->setRect({0, 0, 400, 300});
    c->setRect({150, 10, 250, 50});
    win.setRoot(std::move(root));
    win.hitTest({1, 1});

    win.focusByKeyboard(a);
    CHECK(win.focusedWidget() == a);
    CHECK(win.focusVisible() && win.focusRingShown());
    CHECK(win.keyDown(VK_TAB));
    CHECK(win.focusedWidget() == b);
    CHECK(win.keyDown(VK_TAB));
    CHECK(win.focusedWidget() == c);   // depth-first; disabled and hidden skipped
    CHECK(win.keyDown(VK_TAB));
    CHECK(win.focusedWidget() == a);   // wraps
    CHECK(win.keyDown(VK_TAB, false, true));
    CHECK(win.focusedWidget() == c);   // Shift+Tab wraps backward
    CHECK(win.keyDown(VK_TAB, false, true));
    CHECK(win.focusedWidget() == b);

    // A mouse press hides the keyboard ring.
    win.mouseDown({5, 5});
    win.mouseUp({5, 5});
    CHECK(!win.focusVisible());
    CHECK(!win.focusRingShown());

    // Modal overlay traps focus and restores the previous target.
    win.focusByKeyboard(a);
    auto owned = std::make_unique<Modal>();
    Modal* modal = owned.get();
    win.pushOverlay(std::move(owned), true);
    CHECK(win.hasModal());
    win.hitTest({1, 1});
    CHECK(win.focusedWidget() == modal->second);
    CHECK(win.wheel({200, 200}, 1.0f));
    CHECK(modal->wheels == 1 && wheelRoot->wheels == 0);
    win.setFocus(modal->first);
    CHECK(win.focusedWidget() == modal->first);
    win.setFocus(a);   // outside the modal scope: kept as the pending restore target
    CHECK(win.focusedWidget() == modal->first);
    win.removeOverlay(modal);
    CHECK(!win.hasModal());
    CHECK(win.focusedWidget() == a);
}

void testFocusRingGeometryAndClipping() {
    std::printf("\n== focus ring geometry and clipping\n");
    Window win;
    win.setClientRect({0, 0, 200, 140});
    auto root = std::make_unique<Widget>();
    auto* clipped = root->add<Widget>();
    clipped->clipsChildren = true;
    clipped->setRect({20, 20, 150, 100});
    auto* rect = clipped->add<ShapeFocusable>(FocusShape::Rect);
    auto* pill = clipped->add<ShapeFocusable>(FocusShape::Pill);
    auto* circle = clipped->add<ShapeFocusable>(FocusShape::Circle);
    rect->setRect({0, 10, 50, 40});
    pill->setRect({60, 10, 110, 40});
    circle->setRect({115, 10, 145, 40});
    win.setRoot(std::move(root));

    win.focusByKeyboard(rect);
    auto command = win.focusRingCommand();
    CHECK(command.has_value());
    CHECK(command->shape == FocusShape::Rect);
    CHECK(approx(command->strokeWidth, 2.0f) && approx(command->gap, 2.0f));
    CHECK(same(command->widgetRect, {20, 30, 70, 60}));
    CHECK(same(command->strokeRect, {16, 26, 74, 64}));
    CHECK(approx(command->clipRect.left, 20.0f));   // stroke is clipped at the scrolling ancestor edge
    CHECK(sameColor(command->color, accent().focusRing));

    win.focusByKeyboard(pill);
    command = win.focusRingCommand();
    CHECK(command && command->shape == FocusShape::Pill);
    CHECK(command && same(command->strokeRect, {76, 26, 134, 64}));

    win.focusByKeyboard(circle);
    command = win.focusRingCommand();
    CHECK(command && command->shape == FocusShape::Circle);
    CHECK(command && approx(command->circleRadius, 18.0f));
    CHECK(command && approx(command->clipRect.right, 150.0f));

    win.mouseDown({140, 40});
    win.mouseUp({140, 40});
    CHECK(!win.focusRingCommand());   // mouse modality hides the keyboard ring

    win.focusByKeyboard(rect);
    auto modalOwned = std::make_unique<FocusRingModal>();
    FocusRingModal* modal = modalOwned.get();
    win.pushOverlay(std::move(modalOwned), true);
    win.runLayout();
    command = win.focusRingCommand();
    CHECK(win.focusedWidget() == modal->target);
    CHECK(command && command->shape == FocusShape::Pill);   // the paint pass emits this after overlay layers
}

void testNativeKeyboardMessageBridge() {
    std::printf("\n== Win32 keyboard message bridge\n");
    Window win;
    win.setClientRect({0, 0, 240, 160});
    auto root = std::make_unique<Widget>();
    auto* probe = root->add<KeyboardProbe>();
    auto* activation = root->add<Focusable>();
    probe->setRect({10, 10, 100, 50});
    activation->setRect({10, 60, 100, 100});
    win.setRoot(std::move(root));

    win.focusByKeyboard(probe);
    CHECK(!win.dispatchNativeKeyboardMessage(WM_KEYUP, 'A', 0, false, false, false));
    CHECK(!win.dispatchNativeKeyboardMessage(WM_SYSKEYUP, VK_MENU, 0, false, false, true));
    CHECK(probe->keyDowns == 0);
    CHECK(win.dispatchNativeKeyboardMessage(WM_SYSKEYDOWN, 'A', 0, true, false, false));
    CHECK(probe->keyDowns == 1 && probe->lastEvent.alt && probe->lastEvent.ctrl);

    win.focusByKeyboard(activation);
    CHECK(win.dispatchNativeKeyboardMessage(WM_KEYDOWN, VK_SPACE, 0, false, false, false));
    CHECK(activation->activations == 1);
    const LPARAM repeatBit = static_cast<LPARAM>(uint64_t{1} << 30);
    CHECK(win.dispatchNativeKeyboardMessage(WM_KEYDOWN, VK_SPACE, repeatBit, false, false, false));
    CHECK(activation->activations == 1);   // repeated key-down is swallowed without a second activation

    Window textWindow;
    auto textRoot = std::make_unique<Widget>();
    auto* textBox = textRoot->add<TextBox>(TextBox::Look::Field, L"Type a value");
    textBox->setRect({10, 10, 220, 50});
    textBox->setText(L"", false);
    textWindow.setRoot(std::move(textRoot));
    textWindow.focusByKeyboard(textBox);
    CHECK(textWindow.dispatchNativeKeyboardMessage(WM_CHAR, static_cast<WPARAM>(L'ą'), 0, true, false, true));
    CHECK(textBox->text() == L"ą");   // AltGr's Ctrl+Alt state does not block WM_CHAR text entry
}

void testPointerCaptureAndCancellation() {
    std::printf("\n== pointer capture and cancellation\n");
    Window win;
    win.setClientRect({0, 0, 300, 200});
    auto root = std::make_unique<Widget>();
    auto* press = root->add<PressProbe>();
    press->setRect({20, 20, 120, 70});
    win.setRoot(std::move(root));
    win.hitTest({1, 1});

    CHECK(win.mouseDown({40, 40}));
    CHECK(win.hasPointerCapture() && press->pressed());
    win.mouseMove({180, 120});
    CHECK(press->moves == 1);
    win.mouseUp({180, 120});
    CHECK(!win.hasPointerCapture() && !press->pressed());
    CHECK(press->ups == 1 && !press->activated);

    CHECK(win.mouseDown({40, 40}));
    win.mouseMove({60, 45});
    win.mouseUp({60, 45});
    CHECK(!win.hasPointerCapture() && press->activated);

    CHECK(win.mouseDown({40, 40}));
    press->activated = false;
    win.cancelPointerCapture();
    CHECK(!win.hasPointerCapture() && !press->pressed());
    CHECK(press->ups == 2 && press->cancels == 1 && !press->activated);
}

void testTooltips() {
    std::printf("\n== tooltips\n");
    frame::begin(0);
    Window win;
    win.setClientRect({0, 0, 400, 300});
    auto root = std::make_unique<Widget>();
    auto* tip = root->add<TipWidget>(L"Hint\t@kbd");
    auto* other = root->add<TipWidget>(L"Second");
    auto* off = root->add<TipWidget>(L"Disabled tip", false);
    tip->setRect({20, 20, 120, 60});
    other->setRect({150, 20, 250, 60});
    off->setRect({20, 100, 120, 140});
    win.setRoot(std::move(root));
    win.hitTest({1, 1});
    std::string seen;
    Window::setTooltipHintResolver([&](std::string_view id) {
        seen.assign(id);
        return std::wstring(L"Ctrl+K");
    });
    const auto paint = [&](double t) {
        frame::begin(t);
        gfx::Renderer r;
        win.paint(r);
    };
    win.simulateHover({40, 40});
    paint(0);
    CHECK(!win.tooltipVisible());
    paint(399);
    CHECK(!win.tooltipVisible());
    paint(401);
    CHECK(win.tooltipVisible());
    CHECK(win.tooltipText() == L"Hint\t@kbd");
    CHECK(seen == "kbd");
    CHECK(approx(win.tooltipBox().height(), 28.f));
    CHECK(approx(win.tooltipBox().top, 60.f + 8.f));
    paint(520);   // fade-in done
    CHECK(win.tooltipVisible());

    // Moving off starts the 90 ms fade-out.
    win.simulateHover({350, 250});
    paint(600);
    CHECK(win.tooltipVisible());
    paint(700);
    CHECK(!win.tooltipVisible());

    // Reshow within 300 ms waits 60 ms instead of 400 ms.
    win.simulateHover({40, 40});
    paint(1000);
    paint(1600);
    CHECK(win.tooltipVisible() && win.tooltipText() == L"Hint\t@kbd");
    win.simulateHover({350, 250});
    paint(1610);
    paint(1710);
    CHECK(!win.tooltipVisible());
    win.simulateHover({180, 40});
    paint(1760);
    CHECK(!win.tooltipVisible());
    paint(1780);
    CHECK(win.tooltipVisible() && win.tooltipText() == L"Second");

    // showTooltipFor expires the delay at once.
    win.simulateHover({350, 250});
    paint(2000);
    paint(2200);
    CHECK(!win.tooltipVisible());
    win.showTooltipFor(other);
    paint(2216);
    CHECK(win.tooltipVisible() && win.tooltipText() == L"Second");

    // Disabled widgets still show their tooltip on hover.
    win.simulateHover({350, 250});
    paint(3000);
    paint(3200);
    win.simulateHover({40, 120});
    paint(3216);
    paint(3650);
    paint(3900);
    CHECK(win.tooltipVisible() && win.tooltipText() == L"Disabled tip");
    Window::setTooltipHintResolver({});
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    testDirtyAreas();
    testTree();
    testColumn();
    testGrid();
    testBox();
    testScrollView();
    testControls();
    testWindowLayout();
    testFocusTraversalAndModality();
    testFocusRingGeometryAndClipping();
    testNativeKeyboardMessageBridge();
    testPointerCaptureAndCancellation();
    testTooltips();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
