// Stage 2 port of ShadeTube's textedit_test: editing logic (ui/TextEdit) and a TextBox in a hidden ui::Window driven
// through its input dispatch (no OS window, no sleeps; the caret uses the virtual frame clock). Offline.
#include "gfx/Renderer.h"
#include "ui/Anim.h"
#include "ui/Clipboard.h"
#include "ui/TextBox.h"
#include "ui/TextEdit.h"
#include "ui/Window.h"

#include <windows.h>
#include <imm.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace ot;
using namespace ot::ui;
using gfx::Renderer;
namespace te = ot::ui::textedit;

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

std::vector<size_t> forward(std::wstring_view s) {
    std::vector<size_t> out;
    for (size_t i = 0; i < s.size();) out.push_back(i = te::nextStop(s, i));
    return out;
}
std::vector<size_t> backward(std::wstring_view s) {
    std::vector<size_t> out;
    for (size_t i = s.size(); i > 0;) out.push_back(i = te::prevStop(s, i));
    return out;
}
using V = std::vector<size_t>;

void testClusters(bool icu) {
    std::printf("\n== clusters (%s)\n", icu ? "ICU" : "built-in rules");
    te::useIcu(icu);
    CHECK(forward(L"abc") == (V{1, 2, 3}));
    CHECK(forward(L"a\U0001F600b") == (V{1, 3, 4}));
    CHECK(backward(L"a\U0001F600b") == (V{3, 1, 0}));
    CHECK(te::snapStop(L"a\U0001F600b", 2) == 1);
    CHECK(te::prevStop(L"a\U0001F600b", 2) == 1 && te::nextStop(L"a\U0001F600b", 2) == 3);
    CHECK(forward(L"e\u0301x") == (V{2, 3}));
    CHECK(forward(L"\U0001F44D\U0001F3FD!") == (V{4, 5}));
    CHECK(forward(L"\u2764\uFE0Fa") == (V{2, 3}));
    CHECK(forward(L"\U0001F468\u200D\U0001F469\u200D\U0001F467") == (V{8}));
    CHECK(forward(L"\U0001F1F9\U0001F1F7\U0001F1E9\U0001F1EA") == (V{4, 8}));
    CHECK(backward(L"\U0001F1F9\U0001F1F7\U0001F1E9\U0001F1EA") == (V{4, 0}));
    CHECK(forward(L"1\uFE0F\u20E3x") == (V{3, 4}));
    CHECK(forward(L"a\r\nb") == (V{1, 3, 4}));
    CHECK(forward(L"\u1100\u1161\u11A8\u1100") == (V{3, 4}));
    const wchar_t lone[] = {0xD83D, 0};
    CHECK(forward(lone) == (V{1}));
    CHECK(te::nextStop(L"ab", 2) == 2 && te::prevStop(L"ab", 0) == 0);
}

void testBackspace(bool icu) {
    std::printf("\n== backspace (%s)\n", icu ? "ICU" : "built-in rules");
    te::useIcu(icu);
    CHECK(te::backspaceFrom(L"a\U0001F600", 3) == 1);
    CHECK(te::backspaceFrom(L"\U0001F44D\U0001F3FD", 4) == 0);
    CHECK(te::backspaceFrom(L"\u2764\uFE0F", 2) == 0);
    CHECK(te::backspaceFrom(L"\U0001F468\u200D\U0001F469", 5) == 0);
    CHECK(te::backspaceFrom(L"xe\u0301", 3) == 2);
    CHECK(te::backspaceFrom(L"ab", 2) == 1);
}

void testWords() {
    std::printf("\n== words\n");
    const std::wstring s = L"hello  big world";
    CHECK(te::wordRight(s, 0) == 7);
    CHECK(te::wordRight(s, 7) == 11);
    CHECK(te::wordRight(s, 11) == s.size());
    CHECK(te::wordLeft(s, s.size()) == 11);
    CHECK(te::wordLeft(s, 11) == 7);
    CHECK(te::wordLeft(s, 7) == 0);
}

void testHistory() {
    std::printf("\n== history\n");
    using K = te::History::Kind;
    te::History h;
    te::EditState s;
    auto type = [&](const std::wstring& t, double at, bool wordStart = false) {
        h.record(s, K::Typing, s.caret + t.size(), at, wordStart);
        s.text.insert(s.caret, t);
        s.caret = s.anchor = s.caret + t.size();
    };
    type(L"h", 0);
    type(L"i", 100);
    type(L" ", 200);
    type(L"y", 300, true);
    type(L"o", 400);
    CHECK(h.steps() == 2);
    CHECK(h.undo(s) && s.text == L"hi " && s.caret == 3);
    CHECK(h.undo(s) && s.text.empty() && s.caret == 0);
    CHECK(!h.undo(s));
    CHECK(h.redo(s) && s.text == L"hi ");
    CHECK(h.redo(s) && s.text == L"hi yo" && s.caret == 5);
    CHECK(!h.redo(s));

    h.clear();
    s = {};
    type(L"a", 0);
    type(L"b", 100 + te::History::kGroupMs);
    CHECK(h.steps() == 2);
    h.close();
    type(L"c", 5000);
    CHECK(h.steps() == 3);
    h.record(s, K::Backspace, s.caret - 1, 5100);
    s.text.pop_back();
    s.caret = s.anchor = s.text.size();
    h.record(s, K::Backspace, s.caret - 1, 5200);
    s.text.pop_back();
    s.caret = s.anchor = s.text.size();
    CHECK(h.steps() == 4);
    CHECK(h.undo(s) && s.text == L"abc");

    h.clear();
    s = {L"hello", 4, 1};
    h.record(s, K::Typing, 2, 0);
    s = {L"hXo", 2, 2};
    CHECK(h.undo(s) && s.text == L"hello" && s.anchor == 1 && s.caret == 4);
    h.record(s, K::Other, 0, 10);
    s = {L"", 0, 0};
    CHECK(!h.canRedo());

    h.clear();
    s = {};
    for (size_t i = 0; i < te::History::kMaxSteps + 20; ++i) {
        h.record(s, K::Other, s.caret + 1, static_cast<double>(i));
        s.text += L'x';
        s.caret = s.anchor = s.text.size();
    }
    CHECK(h.steps() == te::History::kMaxSteps);
}

void testBoundedClipboardBufferDecode() {
    const wchar_t terminated[] = L"clipboard text";
    CHECK(clipboard::detail::decodeBoundedText(terminated, sizeof(terminated)) == L"clipboard text");
    CHECK(clipboard::detail::decodeBoundedText(terminated, sizeof(terminated), 4) == L"clip");

    const wchar_t unterminated[] = {L'A', L'B', L'C'};
    CHECK(clipboard::detail::decodeBoundedText(unterminated, sizeof(unterminated)).empty());
    CHECK(clipboard::detail::decodeBoundedText(unterminated, sizeof(unterminated), 2) == L"AB");
    CHECK(clipboard::detail::decodeBoundedText(unterminated, sizeof(wchar_t), 2).empty());
    CHECK(clipboard::detail::decodeBoundedText(nullptr, sizeof(wchar_t)).empty());
}

void testImmediateConfig() {
    std::printf("\n== immediate field config\n");
    TextBox::Config era;
    era.maxLength = 4;
    era.digitsOnly = true;
    std::wstring text;
    CHECK(TextBox::applyFieldCharacter(text, L'1', era).changed);
    CHECK(!TextBox::applyFieldCharacter(text, L'a', era).handled);
    CHECK(text == L"1");
    for (wchar_t c : std::wstring(L"9955")) TextBox::applyFieldCharacter(text, c, era);
    CHECK(text == L"1995");
    CHECK(TextBox::applyFieldCharacter(text, L'9', era).handled);
    CHECK(text == L"1995");
    CHECK(TextBox::pasteField(text, L"12a34", era));
    CHECK(text == L"1234");

    TextBox::Config url;
    url.maxLength = 6;
    url.trimPaste = true;
    std::wstring link;
    CHECK(TextBox::pasteField(link, L"  https://example.com  ", url));
    CHECK(link == L"https:");   // line break / cap clean; no trailing high surrogate
    std::wstring emoji;
    TextBox::Config cap;
    cap.maxLength = 1;
    CHECK(TextBox::applyFieldCharacter(emoji, 0xD83D, cap).handled);
    CHECK(emoji.empty());        // a high surrogate alone is never stored at the cap
}

// ---- a TextBox in a hidden ui::Window ---------------------------------------------------------------------------

void setKeys(std::initializer_list<int> down) {
    BYTE state[256]{};
    for (int vk : down) state[vk] = 0x80;
    SetKeyboardState(state);
}

class Host : public Widget {
public:
    TextBox* box = nullptr;
    Host() { box = add<TextBox>(TextBox::Look::Field, L""); }
    void layout() override { box->setRect(gfx::makeRect(20, 20, rect().width() - 40, 44)); }
};

void paintBox(Window& w, gfx::Renderer& r) {
    w.runLayout();
    w.paint(r);
}

void testTextBox() {
    std::printf("\n== hidden-window textbox\n");
    te::useIcu(true);
    frame::begin(0.0);
    HWND target = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 600, 200, nullptr, nullptr,
                                    ::GetModuleHandleW(nullptr), nullptr);
    CHECK(target != nullptr);
    gfx::Renderer renderer;
    CHECK(renderer.initialize(target, 600, 200, 1.0f));
    Window w;
    w.setClientRect({0, 0, 600, 200});
    auto host = std::make_unique<Host>();
    TextBox* box = host->box;
    w.setRoot(std::move(host));
    w.setFocus(box);
    paintBox(w, renderer);
    setKeys({});

    CHECK(w.charInput(L'a') && w.charInput(L'b'));
    CHECK(w.charInput(0xD83D) && w.charInput(0xDE00));   // 😀 arrives as two WM_CHARs
    CHECK(box->text() == L"ab\U0001F600" && box->caret() == 4);
    CHECK(w.keyDown(VK_LEFT));
    CHECK(box->caret() == 2);
    CHECK(w.keyDown(VK_RIGHT));
    CHECK(box->caret() == 4);
    CHECK(w.charInput(L'\b'));
    CHECK(box->text() == L"ab" && box->caret() == 2);
    CHECK(w.charInput(0xDE00));                          // lone second half: dropped
    CHECK(box->text() == L"ab");

    // Word typing, runs of Backspace, undo / redo.
    box->setText(L"");
    CHECK(!box->history().canUndo());
    for (wchar_t c : std::wstring(L"hello world")) CHECK(w.charInput(c));
    CHECK(w.keyDown('Z', true));
    CHECK(box->text() == L"hello ");
    CHECK(w.keyDown('Z', true));
    CHECK(box->text().empty());
    CHECK(w.keyDown('Y', true));
    CHECK(box->text() == L"hello ");
    CHECK(w.keyDown('Z', true, true));
    CHECK(box->text() == L"hello world" && box->caret() == 11);
    CHECK(w.charInput(L'\b') && w.charInput(L'\b'));
    CHECK(box->text() == L"hello wor");
    CHECK(w.keyDown('Z', true));
    CHECK(box->text() == L"hello world");

    // AltGr (Ctrl+Alt) + A must not select all; Ctrl alone does.
    CHECK(!w.keyDown('A', true, false, true));
    CHECK(box->caret() == 11 && box->selectionAnchor() == 11);
    CHECK(w.charInput(L'\u0105'));   // ą
    CHECK(box->text() == L"hello world\u0105");
    CHECK(w.keyDown('A', true));
    CHECK(box->selectionAnchor() == 0 && box->caret() == 12);
    CHECK(!w.keyDown('A', true, false, true));
    setKeys({});

    // Selection, clipboard cut / copy / paste with the injected backend.
    std::wstring clip;
    bool wrote = false;
    clipboard::setBackendForTests(
        [&](HWND) { return clip; },
        [&](HWND, std::wstring_view t) { clip = std::wstring(t); wrote = true; return true; });
    box->setText(L"hello world");
    box->setSelection(0, 5);
    wrote = false;
    CHECK(w.keyDown('C', true) && wrote && clip == L"hello");
    wrote = false;
    CHECK(w.keyDown('X', true) && wrote && clip == L"hello");
    CHECK(box->text() == L" world" && box->caret() == 0);
    clip = L"XY";
    CHECK(w.keyDown('V', true));
    CHECK(box->text() == L"XY world");
    CHECK(w.keyDown('Z', true));
    CHECK(box->text() == L" world");   // paste is one undo step
    CHECK(w.keyDown('Z', true));
    CHECK(box->text() == L"hello world"); // cut is one undo step

    // Password masking: dots as display, no copy / cut, one word for Ctrl+arrows and Ctrl+Backspace.
    box->setMasked(true);
    box->setText(L"pass word.x");
    CHECK(!box->history().canUndo());
    CHECK(w.keyDown(VK_END, true) || w.keyDown(VK_END));
    CHECK(w.keyDown(VK_LEFT, true) && box->caret() == 0);
    CHECK(w.keyDown(VK_RIGHT, true) && box->caret() == 11);
    wrote = false;
    CHECK(w.keyDown('A', true) && w.keyDown('C', true) && !wrote);
    CHECK(w.keyDown('X', true) && !wrote && box->text() == L"pass word.x");
    CHECK(w.keyDown(VK_END));
    setKeys({VK_CONTROL, VK_LCONTROL});
    CHECK(w.charInput(L'\b'));
    CHECK(box->text().empty());
    CHECK(w.keyDown('Z', true));
    CHECK(box->text() == L"pass word.x");
    clip = L"hello";
    CHECK(w.keyDown('V', true));   // paste still allowed into a password field
    CHECK(box->text() == L"pass word.xhello");
    box->setText(L"");
    CHECK(w.keyDown('Z', true));
    CHECK(box->text().empty());
    setKeys({});
    box->setMasked(false);
    clipboard::clearTestBackend();

    // Caret rect and IME composition/candidate placement after a frame.
    box->setText(L"hello");
    paintBox(w, renderer);
    Rect caret;
    CHECK(box->caretRect(caret));
    const Rect field = box->rect();
    CHECK(caret.height() > 0 && caret.top >= field.top && caret.bottom <= field.bottom + 0.5f);
    const HIMC ime = ImmCreateContext();
    CHECK(ime != nullptr);
    if (ime) {
        const HIMC previousIme = ImmAssociateContext(target, ime);
        w.setHwnd(target);
        w.setDpiScale(1.5f);
        w.placeImeWindows();

        COMPOSITIONFORM composition{};
        CHECK(ImmGetCompositionWindow(ime, &composition) != FALSE);
        CHECK(composition.dwStyle == CFS_POINT);
        CHECK(composition.ptCurrentPos.x == std::lround(caret.left * 1.5f));
        CHECK(composition.ptCurrentPos.y == std::lround(caret.top * 1.5f));

        CANDIDATEFORM candidate{};
        CHECK(ImmGetCandidateWindow(ime, 0, &candidate) != FALSE);
        CHECK(candidate.dwStyle == CFS_EXCLUDE);
        CHECK(candidate.ptCurrentPos.x == std::lround(caret.left * 1.5f));
        CHECK(candidate.ptCurrentPos.y == std::lround(caret.bottom * 1.5f));
        CHECK(candidate.rcArea.left == std::lround(caret.left * 1.5f));
        CHECK(candidate.rcArea.bottom == std::lround(caret.bottom * 1.5f));

        ImmAssociateContext(target, previousIme);
        ImmDestroyContext(ime);
        w.setHwnd(nullptr);
        w.setDpiScale(1.0f);
    }
    w.setFocus(nullptr);
    CHECK(!box->caretRect(caret));

    // Caret blink and timeout on the virtual clock: no sleeps.
    TextBox::setCaretTimingForTests(1000.0, 5000.0);
    CHECK(TextBox::caretBlinkMs() == 1000.0 && TextBox::caretTimeoutMs() == 5000.0);
    w.setFocus(box);
    box->setText(L"x");
    frame::begin(10000.0);
    box->setSelection(0, 0);   // restarts blinkStart_ at the virtual time
    w.setActive(true);
    const int before = w.invalidateAfterCalls();
    paintBox(w, renderer);
    CHECK(box->lastCaretPainted() && box->caretBlinkOn());
    CHECK(w.invalidateAfterCalls() > before);
    frame::begin(11000.0);
    paintBox(w, renderer);
    CHECK(!box->lastCaretPainted() && !box->caretBlinkOn());
    frame::begin(12000.0);
    paintBox(w, renderer);
    CHECK(box->lastCaretPainted());
    frame::begin(15000.0);   // 5 s after the restarted blink: timeout -> stays on, no more scheduling
    const int atTimeout = w.invalidateAfterCalls();
    paintBox(w, renderer);
    CHECK(box->lastCaretPainted());
    CHECK(w.invalidateAfterCalls() == atTimeout);
    frame::begin(90000.0);
    paintBox(w, renderer);
    CHECK(box->lastCaretPainted());
    CHECK(w.invalidateAfterCalls() == atTimeout);

    // Inactive window: caret hidden, nothing scheduled.
    w.setActive(false);
    const int inactiveCalls = w.invalidateAfterCalls();
    frame::begin(95000.0);
    paintBox(w, renderer);
    CHECK(!box->lastCaretPainted() && !box->caretBlinkOn());
    CHECK(w.invalidateAfterCalls() == inactiveCalls);
    w.setActive(true);
    paintBox(w, renderer);   // activation restarts the blink
    CHECK(box->lastCaretPainted());

    // Blink time 0: no blink, always on, no timer.
    TextBox::setCaretTimingForTests(0.0, 5000.0);
    frame::begin(100000.0);
    box->setSelection(0, 0);
    const int noBlinkCalls = w.invalidateAfterCalls();
    paintBox(w, renderer);
    CHECK(box->lastCaretPainted());
    frame::begin(107000.0);
    paintBox(w, renderer);
    CHECK(box->lastCaretPainted());
    CHECK(w.invalidateAfterCalls() == noBlinkCalls);

    TextBox::clearCaretTimingForTests();
    frame::begin();
    renderer.shutdown();
    ::DestroyWindow(target);
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    std::printf("ICU %s\n", te::icuAvailable() ? "available" : "not available (built-in rules only)");
    if (te::icuAvailable()) {
        testClusters(true);
        testBackspace(true);
    }
    testClusters(false);
    testBackspace(false);
    testWords();
    testHistory();
    testBoundedClipboardBufferDecode();
    testImmediateConfig();
    testTextBox();
    std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
