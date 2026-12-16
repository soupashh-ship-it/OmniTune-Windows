// Stage 3 port of ShadeTube's popups_test, on a hidden Renderer and the virtual frame clock (zero sleeps).
// Covers menus (keys, submenus, type-ahead, filter, long menu, exit), acrylic + opaque fallback, toasts and dialogs.
#include "gfx/Device.h"
#include "gfx/Renderer.h"
#include "gfx/Theme.h"
#include "ui/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Micro.h"
#include "ui/Popups.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ot;
using namespace ot::ui;

namespace {

int g_failures = 0;
double g_clock = 1000;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (cond) {                                                                       \
            std::printf("  ok    %s\n", #cond);                                           \
        } else {                                                                          \
            std::printf("  FAIL  %s  (line %d)\n", #cond, __LINE__);                      \
            ++g_failures;                                                                 \
        }                                                                                 \
    } while (0)

class Backdrop : public Widget {
public:
    Backdrop() { ticker = add<Widget>(); }
    void layout() override { ticker->setRect({rect().width() - 60, rect().height() - 60, rect().width() - 20, rect().height() - 20}); }
    Widget* ticker = nullptr;
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.fillRect({r.left, r.top, r.cx(), r.bottom}, Color::rgb(0xE03020));
        c.fillRect({r.cx(), r.top, r.right, r.bottom}, Color::rgb(0x2040E0));
    }
};

void frameStep(Window& w, gfx::Renderer& r, double advanceMs = 16) {
    g_clock += advanceMs;
    frame::begin(g_clock);
    r.beginFrame();
    w.paint(r);
    r.endFrame(false);
}

void frames(Window& w, gfx::Renderer& r, int n) {
    for (int i = 0; i < n; ++i) frameStep(w, r);
}

void waitFrames(Window& w, gfx::Renderer& r, double ms) {
    const double until = g_clock + ms;
    while (g_clock < until) frameStep(w, r, std::min(16.0, until - g_clock));
}

void key(Window& w, UINT vk) { w.keyDown(vk); }

void click(Window& w, Point p) {
    w.simulatePointer(p);
    w.mouseDown(p);
    w.mouseUp(p);
}

Point center(const Rect& r) { return {r.cx(), r.cy()}; }

std::string g_ran;

std::vector<MenuItem> sampleItems() {
    std::vector<MenuItem> items;
    items.push_back({L"Sonra çal", "queue", L"", [] { g_ran = "sonra"; }});
    items.push_back(MenuItem::sep());
    items.push_back(MenuItem::sep());
    MenuItem off{L"Sıraya ekle", "plus", L"", [] { g_ran = "sira"; }};
    off.enabled = false;
    off.tooltip = L"Bu parça kuyrukta";
    items.push_back(off);
    items.push_back({L"Şarkı radyosu", "info", L"Ctrl+R", [] { g_ran = "radyo"; }});
    MenuItem sub{L"Çalma listesine ekle…", "playlist", L"", {}};
    sub.submenu = [] {
        return std::vector<MenuItem>{{L"Yeni çalma listesi…", "plus", L"", [] { g_ran = "yeni"; }},
                                     {L"Gece", "playlist", L"", [] { g_ran = "gece"; }},
                                     {L"Sabah", "playlist", L"", [] { g_ran = "sabah"; }}};
    };
    items.push_back(sub);
    items.push_back({L"İndir", "check", L"", [] { g_ran = "indir"; }});
    items.push_back(MenuItem::sep());
    return items;
}

void testMenuKeys(Window& w, gfx::Renderer& r) {
    std::printf("menu\n");
    g_ran.clear();
    Menu* m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    CHECK(w.hasModal());
    CHECK(m->highlighted(0) == -1);
    CHECK(m->itemRect(0, 5).height() > 0 && m->itemRect(0, 6).height() == 0);
    key(w, VK_DOWN);
    CHECK(m->highlighted(0) == 0);
    key(w, VK_DOWN);
    CHECK(m->highlighted(0) == 3);
    key(w, VK_DOWN);
    key(w, VK_DOWN);
    CHECK(m->highlighted(0) == 5);
    key(w, VK_DOWN);
    CHECK(m->highlighted(0) == 0);
    key(w, VK_UP);
    CHECK(m->highlighted(0) == 5);
    key(w, VK_HOME);
    CHECK(m->highlighted(0) == 0);
    key(w, VK_END);
    CHECK(m->highlighted(0) == 5);
    key(w, VK_TAB);
    CHECK(m->highlighted(0) == 0);
    key(w, VK_HOME);
    key(w, VK_DOWN);
    key(w, VK_RETURN);
    CHECK(g_ran == "radyo");
    CHECK(!w.hasModal());
    waitFrames(w, r, 200);

    g_ran.clear();
    Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    key(w, VK_ESCAPE);
    CHECK(!w.hasModal());
    CHECK(g_ran.empty());
    waitFrames(w, r, 200);

    // Disabled item hover shows its tooltip.
    m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    CHECK(w.tooltipVisible() == false);
    w.simulatePointer(center(m->itemRect(0, 2)));
    waitFrames(w, r, 500);
    frames(w, r, 2);
    CHECK(w.tooltipVisible());
    CHECK(w.tooltipText() == L"Bu parça kuyrukta");
    key(w, VK_ESCAPE);
    waitFrames(w, r, 200);
}

void testSubmenu(Window& w, gfx::Renderer& r) {
    std::printf("submenu\n");
    g_ran.clear();
    Menu* m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    key(w, VK_END);
    key(w, VK_UP);
    CHECK(m->highlighted(0) == 4);
    key(w, VK_RIGHT);
    frames(w, r, 1);
    CHECK(m->depth() == 2);
    CHECK(m->highlighted(1) == 0);
    CHECK(m->highlighted(0) == 4);
    CHECK(m->panelRect(1).left >= m->panelRect(0).right || m->panelRect(1).right <= m->panelRect(0).left);
    key(w, VK_LEFT);
    CHECK(m->depth() == 1);
    CHECK(m->highlighted(0) == 4);
    key(w, VK_RETURN);
    CHECK(m->depth() == 2);
    key(w, VK_ESCAPE);
    CHECK(m->depth() == 1);
    CHECK(w.hasModal());
    key(w, VK_RIGHT);
    key(w, VK_DOWN);
    key(w, VK_RETURN);
    CHECK(g_ran == "gece");
    CHECK(!w.hasModal());
    waitFrames(w, r, 200);

    g_ran.clear();
    m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    w.simulatePointer(center(m->itemRect(0, 4)));
    frames(w, r, 1);
    CHECK(m->depth() == 1);
    waitFrames(w, r, 260);
    CHECK(m->depth() == 2);
    w.simulatePointer(center(m->itemRect(1, 2)));
    waitFrames(w, r, 350);
    CHECK(m->depth() == 2);
    CHECK(m->highlighted(1) == 2);
    CHECK(m->highlighted(0) == 4);
    w.simulatePointer(center(m->itemRect(0, 0)));
    waitFrames(w, r, 380);
    CHECK(m->depth() == 1);
    CHECK(m->highlighted(0) == 0);
    click(w, center(m->itemRect(0, 5)));
    CHECK(g_ran == "indir");
    CHECK(!w.hasModal());
    waitFrames(w, r, 200);
}

void testTypeAhead(Window& w, gfx::Renderer& r) {
    std::printf("typeahead\n");
    Menu* m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    key(w, 'S');
    CHECK(m->highlighted(0) == 0);
    key(w, 'S');
    CHECK(m->highlighted(0) == 3);
    key(w, 'S');
    CHECK(m->highlighted(0) == 0);
    waitFrames(w, r, 900);
    key(w, 'C');
    CHECK(m->highlighted(0) == 4);
    key(w, 'A');
    CHECK(m->highlighted(0) == 4);
    key(w, 'X');
    CHECK(m->highlighted(0) == 4);
    CHECK(!w.keyDown('S', true));   // Ctrl+S must not trigger type-ahead
    CHECK(w.hasModal());
    key(w, VK_ESCAPE);
    waitFrames(w, r, 200);
}

std::vector<MenuItem> longItems(int n, bool pinnedFirst) {
    std::vector<MenuItem> items;
    if (pinnedFirst) {
        items.push_back({L"Yeni çalma listesi…", "plus", L"", [] { g_ran = "yeni"; }});
        items.back().pinned = true;
        items.push_back(MenuItem::sep());
    }
    for (int i = 1; i <= n; ++i) {
        const std::wstring name = (i == 17 ? L"Gece Sürüşü " : L"Liste ") + std::to_wstring(i);
        items.push_back({name, "playlist", L"", [i] { g_ran = "liste" + std::to_string(i); }});
    }
    return items;
}

void typeText(Window& w, const std::wstring& text) {
    for (wchar_t ch : text) w.charInput(ch);
}

void testLongMenu(Window& w, gfx::Renderer& r) {
    std::printf("long menu\n");
    const Rect client = w.clientRect();
    Menu* m = Menu::open(&w, {300, 200}, longItems(60, false), false);
    frames(w, r, 2);
    Rect box = m->panelRect(0);
    CHECK(box.top >= 8 - 0.5f && box.bottom <= client.height() - 8 + 0.5f);
    CHECK(box.height() < 60 * 34);
    CHECK(m->filterBox(0) == nullptr);
    key(w, VK_END);
    waitFrames(w, r, 600);
    CHECK(m->highlighted(0) == 59);
    Rect last = m->itemRect(0, 59);
    CHECK(last.top >= box.top && last.bottom <= box.bottom + 0.5f);
    CHECK(m->scrollOffset(0) > 0);
    key(w, VK_HOME);
    waitFrames(w, r, 600);
    CHECK(m->highlighted(0) == 0 && m->scrollOffset(0) < 0.5f);
    for (int i = 0; i < 25; ++i) key(w, VK_DOWN);
    waitFrames(w, r, 600);
    const Rect lit = m->itemRect(0, m->highlighted(0));
    CHECK(m->highlighted(0) == 25 && lit.top >= box.top && lit.bottom <= box.bottom + 0.5f);
    key(w, VK_HOME);
    waitFrames(w, r, 600);
    w.wheel(center(box), -2);
    waitFrames(w, r, 600);
    CHECK(m->scrollOffset(0) > 34);
    key(w, VK_ESCAPE);
    waitFrames(w, r, 200);

    m = Menu::open(&w, {300, client.height() - 40}, sampleItems());
    frames(w, r, 2);
    CHECK(m->panelRect(0).bottom <= client.height() - 40 + 0.5f);
    key(w, VK_ESCAPE);
    waitFrames(w, r, 200);

    g_ran.clear();
    m = Menu::open(&w, {300, 60}, longItems(30, true), true);
    frames(w, r, 2);
    TextBox* filter = m->filterBox(0);
    CHECK(filter != nullptr);
    CHECK(filter && w.focusedWidget() == filter);
    const float h0 = m->panelRect(0).height();
    typeText(w, L"surus");
    frames(w, r, 1);
    CHECK(filter && filter->text() == L"surus");
    CHECK(m->listedItems(0) == 2);
    CHECK(m->highlighted(0) == 18);
    CHECK(m->panelRect(0).height() == h0);
    typeText(w, L"u 1");
    CHECK(filter && filter->text() == L"surusu 1");
    CHECK(m->listedItems(0) == 2);
    CHECK(g_ran.empty() && w.hasModal());
    key(w, VK_RETURN);
    CHECK(g_ran == "liste17");
    waitFrames(w, r, 200);

    std::vector<MenuItem> root;
    root.push_back({L"Çal", "", L"", [] {}});
    root.push_back({L"Çalma listesine ekle…", "playlist", L"", {}});
    root.back().submenu = [] { return longItems(30, true); };
    root.back().filterable = true;
    m = Menu::open(&w, {200, 60}, root);
    frames(w, r, 1);
    key(w, VK_DOWN);
    key(w, VK_DOWN);
    key(w, VK_RIGHT);
    frames(w, r, 2);
    CHECK(m->depth() == 2 && m->filterBox(1) != nullptr && w.focusedWidget() == m->filterBox(1));
    typeText(w, L"liste 2");
    frames(w, r, 1);
    CHECK(m->listedItems(1) == 12);
    key(w, VK_ESCAPE);
    frames(w, r, 2);
    CHECK(m->depth() == 1 && w.focusedWidget() == nullptr && w.hasModal());
    key(w, VK_ESCAPE);
    waitFrames(w, r, 200);
    g_ran.clear();
}

void testExitAndAcrylic(Window& w, gfx::Renderer& r) {
    std::printf("acrylic + exit\n");
    frames(w, r, 2);
    const int c0 = Acrylic::captureCount();
    Menu* m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    CHECK(Acrylic::captureCount() == c0 + 1);
    frames(w, r, 10);
    CHECK(Acrylic::captureCount() == c0 + 1);
    waitFrames(w, r, 250);
    const int c1 = Acrylic::captureCount();
    w.root()->invalidate();
    frames(w, r, 1);
    CHECK(Acrylic::captureCount() == c1);
    waitFrames(w, r, 220);
    CHECK(Acrylic::captureCount() == c1 + 1);
    frames(w, r, 5);
    CHECK(Acrylic::captureCount() == c1 + 1);
    // A repaint far from the menu never recaptures it.
    auto* ticker = static_cast<Backdrop*>(w.root())->ticker;
    for (int i = 0; i < 20; ++i) {
        ticker->invalidate();
        frameStep(w, r, 30);
    }
    CHECK(Acrylic::captureCount() == c1 + 1);

    // Exit keeps the menu painted for its animation, then deletes it and releases the material.
    m->close();
    CHECK(!w.hasModal());
    CHECK(m->exiting());
    frames(w, r, 1);
    waitFrames(w, r, 200);
    CHECK(Acrylic::liveBytes() == 0);

    motion::setReduced(true);
    m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 1);
    m->close();
    CHECK(!m->exiting());
    frames(w, r, 2);
    CHECK(Acrylic::liveBytes() == 0);
    motion::setReduced(false);

    // Opaque fallback: no capture, no bitmap while the menu is open.
    SetEnvironmentVariableW(L"SHADETUBE_ACRYLIC", L"off");
    const int co = Acrylic::captureCount();
    m = Menu::open(&w, {300, 100}, sampleItems());
    frames(w, r, 3);
    CHECK(Acrylic::captureCount() == co);
    CHECK(Acrylic::liveBytes() == 0);
    m->close();
    waitFrames(w, r, 200);
    SetEnvironmentVariableW(L"SHADETUBE_ACRYLIC", L"force");
}

void testToasts(Window& w, gfx::Renderer& r) {
    std::printf("toasts\n");
    const double t0 = g_clock;
    Toasts::show(&w, L"Bir");
    Toasts::show(&w, L"İki");
    Toasts::show(&w, L"Üç", ToastSeverity::Success);
    frames(w, r, 1);
    Toasts* host = Toasts::hostOf(&w);
    CHECK(host && host->count() == 3);
    if (!host) return;
    int acted = 0;
    Toasts::show(&w,
                 L"Dört: uzun bir bildirim metni, üç satıra kadar sarılır ve kutu yüksekliği buna göre büyür.",
                 ToastSeverity::Error, L"Geri al", [&] { ++acted; });
    frames(w, r, 1);
    CHECK(host->count() == 4);
    waitFrames(w, r, 300);
    CHECK(host->count() == 3);
    CHECK(Acrylic::liveBytes() > 0);
    // Action click on the newest toast.
    const Rect tr = host->toastRect(host->count() - 1);
    CHECK(!tr.empty());
    click(w, {tr.right - 30, tr.cy()});
    CHECK(acted == 1);
    (void)t0;
    waitFrames(w, r, 4400);
    CHECK(host->count() == 0);
    frames(w, r, 2);
    CHECK(Acrylic::liveBytes() == 0);
    // Once all toasts expire, no idle invalidateAfter wakeups should keep firing.
    const int afterIdle = w.invalidateAfterCalls();
    frames(w, r, 2);
    CHECK(w.invalidateAfterCalls() == afterIdle);
}

void testDialog(Window& w, gfx::Renderer& r) {
    std::printf("dialog\n");
    g_ran.clear();
    Dialog::confirm(&w, L"Çalma listesi silinsin mi?", L"\"Gece\" kalıcı olarak silinecek.", L"Sil", [] { g_ran = "sil"; }, true);
    frames(w, r, 2);
    CHECK(w.hasModal());
    key(w, VK_RETURN);
    CHECK(g_ran.empty());
    CHECK(!w.hasModal());
    waitFrames(w, r, 250);
    CHECK(Acrylic::liveBytes() == 0);

    Dialog::confirm(&w, L"Çalma listesi silinsin mi?", L"\"Gece\" kalıcı olarak silinecek.", L"Sil", [] { g_ran = "sil"; }, true);
    frames(w, r, 2);
    key(w, VK_TAB);
    key(w, VK_RETURN);
    CHECK(g_ran == "sil");
    CHECK(!w.hasModal());
    waitFrames(w, r, 250);

    g_ran.clear();
    Dialog::confirm(&w, L"Kaydedilsin mi?", L"", L"Kaydet", [] { g_ran = "kaydet"; });
    frames(w, r, 2);
    key(w, VK_RETURN);
    CHECK(g_ran == "kaydet");
    waitFrames(w, r, 250);

    g_ran.clear();
    const std::size_t baseOverlays = w.overlayCount();
    Dialog* d = Dialog::open(&w, L"Başlık", L"Metin");
    d->addButton(L"Tamam", ButtonKind::Primary, [] { g_ran = "tamam"; });
    frames(w, r, 2);
    CHECK(!w.keyDown(VK_RETURN, true));   // Ctrl+Enter must not accept dialog
    CHECK(g_ran.empty());
    CHECK(w.keyDown(VK_RETURN, false, false, false, true));   // key repeat swallowed cleanly
    CHECK(g_ran.empty());
    key(w, VK_ESCAPE);
    CHECK(!w.hasModal());
    CHECK(g_ran.empty());
    CHECK(d->exiting());
    CHECK(w.overlayCount() == baseOverlays);
    waitFrames(w, r, 250);
    CHECK(Acrylic::liveBytes() == 0);

    // Fresh Window without persistent Toasts overlay: hasPaintableOverlays stays true only while exiting.
    Window clean;
    clean.setClientRect(w.clientRect());
    Dialog* d2 = Dialog::open(&clean, L"Başlık", L"Metin");
    frames(clean, r, 2);
    CHECK(clean.hasPaintableOverlays());
    key(clean, VK_ESCAPE);
    CHECK(!clean.hasModal());
    CHECK(d2->exiting());
    CHECK(clean.hasPaintableOverlays());
    waitFrames(clean, r, 250);
    CHECK(!clean.hasPaintableOverlays());
    CHECK(Acrylic::liveBytes() == 0);
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetEnvironmentVariableW(L"SHADETUBE_ACRYLIC", L"force");
    motion::setReduced(false);
    motion::setSystemAnimations(true);
    setUiTheme(gfx::Theme::loadEmbedded(false));
    HWND target = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 800, 560, nullptr, nullptr,
                                    ::GetModuleHandleW(nullptr), nullptr);
    if (!target) {
        std::printf("no hidden window\n");
        return 1;
    }
    gfx::Renderer renderer;
    if (!renderer.initialize(target, 800, 560, 1.0f)) {
        std::printf("renderer initialize failed\n");
        return 1;
    }
    renderer.setInterfaceFont(L"Bricolage Grotesque");
    frame::begin(g_clock);
    {
        Window w;
        w.setClientRect({0, 0, 800, 560});
        w.setRoot(std::make_unique<Backdrop>());
        frames(w, renderer, 1);
        testMenuKeys(w, renderer);
        testSubmenu(w, renderer);
        testTypeAhead(w, renderer);
        testLongMenu(w, renderer);
        testExitAndAcrylic(w, renderer);
        testToasts(w, renderer);
        testDialog(w, renderer);
        setUiTheme(gfx::Theme::loadEmbedded(true));
        std::printf("(light theme)\n");
        testExitAndAcrylic(w, renderer);
        setUiTheme(gfx::Theme::loadEmbedded(false));
    }
    renderer.shutdown();
    ::DestroyWindow(target);
    frame::begin();
    if (SUCCEEDED(com)) CoUninitialize();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
