#include "ui/TextBox.h"

#include "ui/Clipboard.h"
#include "ui/Platform.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace ot::ui {

using gfx::Color;
using Kind = textedit::History::Kind;

namespace {

bool g_overrideCaretTiming = false;
double g_overrideBlinkMs = 0;
double g_overrideTimeoutMs = 0;

bool isHigh(wchar_t c) { return IS_HIGH_SURROGATE(c); }
bool isLow(wchar_t c) { return IS_LOW_SURROGATE(c); }

void stripTrailingHigh(std::wstring& s) {
    if (!s.empty() && isHigh(s.back())) s.pop_back();
}

std::wstring cleanPasted(std::wstring_view s, bool trim, bool keepLineBreaks) {
    if (trim) {
        while (!s.empty() && std::iswspace(s.front())) s.remove_prefix(1);
        while (!s.empty() && std::iswspace(s.back())) s.remove_suffix(1);
    }
    std::wstring clean;
    clean.reserve(s.size());
    for (const wchar_t ch : s) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            if (keepLineBreaks) {
                clean.push_back(ch);
            } else if (clean.empty() || clean.back() != L' ') {
                clean.push_back(L' ');
            }
        } else if (ch >= 32 && ch != 127) {
            clean.push_back(ch);
        }
    }
    return clean;
}

std::wstring digitsOnlyText(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s)
        if (ch >= L'0' && ch <= L'9') out.push_back(ch);
    return out;
}

} // namespace

double TextBox::caretBlinkMs() {
    if (g_overrideCaretTiming) return g_overrideBlinkMs;
    const UINT t = GetCaretBlinkTime();
    return t == INFINITE || t == 0 ? 0.0 : static_cast<double>(t);
}

double TextBox::caretTimeoutMs() {
    if (g_overrideCaretTiming) return g_overrideTimeoutMs;
    constexpr UINT kGetCaretTimeout = 0x2022;   // SPI_GETCARETTIMEOUT (Windows 10+)
    DWORD ms = 0;
    if (!SystemParametersInfoW(kGetCaretTimeout, 0, &ms, 0) || ms == 0) ms = 5000;
    return static_cast<double>(ms);
}

void TextBox::setCaretTimingForTests(double blinkMs, double timeoutMs) {
    g_overrideCaretTiming = true;
    g_overrideBlinkMs = blinkMs;
    g_overrideTimeoutMs = timeoutMs;
}

void TextBox::clearCaretTimingForTests() { g_overrideCaretTiming = false; }

TextBox::TextBox(Look look, std::wstring placeholder) : look_(look) {
    focusable = true;
    const auto style = look == Look::Search ? gfx::type::bodyL : gfx::type::bodyRegular;
    placeholder_ = gfx::Text(std::move(placeholder), style);
    shown_ = gfx::Text({}, style);
}

void TextBox::setConfig(Config config) {
    config_ = config;
    masked_ = config_.masked;
    shown_.setText(display());
    invalidate();
}

void TextBox::setText(std::wstring text, bool notify) {
    if (config_.maxLength > 0 && text.size() > config_.maxLength) {
        text.resize(config_.maxLength);
        stripTrailingHigh(text);
    }
    text_ = std::move(text);
    caret_ = anchor_ = text_.size();
    pendingHigh_ = 0;
    lastTypedSpace_ = false;
    history_.clear();
    shown_.setText(display());
    if (notify && onChange) onChange(text_);
    invalidate();
}

void TextBox::setMasked(bool on) {
    masked_ = on;
    config_.masked = on;
    shown_.setText(display());
    invalidate();
}

void TextBox::selectAll() {
    anchor_ = 0;
    caret_ = text_.size();
    history_.close();
    invalidate();
}

void TextBox::setSelection(size_t anchor, size_t caret) {
    anchor_ = textedit::snapStop(text_, anchor);
    caret_ = textedit::snapStop(text_, caret);
    history_.close();
    blinkStart_ = frame::realNow();
    invalidate();
}

Rect TextBox::textRect() const {
    const Rect r = rect();
    if (look_ == Look::Search)
        return {r.left + 20 + 18 + 12, r.top, r.right - 44, r.bottom};
    return {r.left + 14, r.top, r.right - 14, r.bottom};
}

Rect TextBox::clearRect() const {
    const Rect r = rect();
    return {r.right - 12 - 24, r.cy() - 12, r.right - 12, r.cy() + 12};
}

size_t TextBox::indexAt(float x) {
    const float lineH = shown_.style().size * shown_.style().lineHeight;
    bool trailing = false;
    const uint32_t pos = shown_.hitTest(x - textRect().left + scrollX_, lineH * 0.5f, &trailing);
    (void)trailing;   // hitTest already added the trailing character's length
    return textedit::snapStop(text_, std::min(text_.size(), static_cast<size_t>(pos)));
}

bool TextBox::onMouseDown(const MouseEvent& e) {
    if (e.button != MouseButton::Left) return false;
    if (look_ == Look::Search && !text_.empty() && clearRect().contains(e.pos)) {
        apply({}, 0, Kind::Other);   // undoable: Ctrl+Z brings the query back
        return true;
    }
    history_.close();
    caret_ = indexAt(e.pos.x);
    if (!e.shift) anchor_ = caret_;
    if (e.clicks == 2) {
        anchor_ = wordBack(caret_);
        caret_ = wordForward(caret_);
    }
    blinkStart_ = frame::realNow();
    invalidate();
    return true;
}

void TextBox::onMouseMove(const MouseEvent& e) {
    if (!pressed()) return;
    caret_ = indexAt(e.pos.x);
    blinkStart_ = frame::realNow();
    invalidate();
}

void TextBox::onFocusChanged(bool f) {
    focusA_.to(f ? 1.f : 0.f, motion::fast);
    blinkStart_ = frame::realNow();
    pendingHigh_ = 0;
    history_.close();
    if (!f) {
        anchor_ = caret_;
        lastCaretPainted_ = false;
    }
    invalidate();
    if (f && onFocus) onFocus();
    if (!f && onBlur) onBlur();   // last: it may change this box's text
}

void TextBox::changed() {
    shown_.setText(display());
    blinkStart_ = frame::realNow();
    if (onChange) onChange(text_);
    invalidate();
}

void TextBox::apply(std::wstring text, size_t caret, Kind kind, bool wordStart) {
    if (text != text_) {
        history_.record({text_, caret_, anchor_}, kind, caret, frame::realNow(), wordStart);
        text_ = std::move(text);
    }
    caret_ = anchor_ = std::min(caret, text_.size());
    changed();
}

void TextBox::restore(const textedit::EditState& s) {
    text_ = s.text;
    caret_ = std::min(s.caret, text_.size());
    anchor_ = std::min(s.anchor, text_.size());
    lastTypedSpace_ = false;
    changed();
}

std::wstring TextBox::cleanInsert(std::wstring_view s, bool paste) const {
    std::wstring clean = cleanPasted(s, paste && config_.trimPaste, config_.keepLineBreaks);
    if (config_.digitsOnly) clean = digitsOnlyText(clean);
    if (config_.maxLength > 0 && clean.size() > config_.maxLength) {
        clean.resize(config_.maxLength);
        stripTrailingHigh(clean);
    }
    return clean;
}

size_t TextBox::capClean(std::wstring& clean, size_t selectedLength) const {
    if (config_.maxLength == 0) return clean.size();
    const size_t existing = text_.size() - std::min(selectedLength, text_.size());
    if (existing >= config_.maxLength) {
        clean.clear();
        return 0;
    }
    const size_t available = config_.maxLength - existing;
    if (clean.size() > available) {
        clean.resize(available);
        stripTrailingHigh(clean);   // never end in the first half of a surrogate pair
    }
    return clean.size();
}

void TextBox::insert(const std::wstring& s, Kind kind, bool paste) {
    std::wstring clean = cleanInsert(s, paste);
    const size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    if (clean.empty()) return;  // rejected input must preserve the selection
    capClean(clean, b - a);
    if (clean.empty()) return;
    // Typing: a word after a space starts a new undo step.
    const bool space = clean.size() == 1 && std::iswspace(clean[0]);
    const bool wordStart = kind == Kind::Typing && lastTypedSpace_ && !space;
    if (kind == Kind::Typing) lastTypedSpace_ = space;
    std::wstring t = text_;
    t.replace(a, b - a, clean);
    apply(std::move(t), a + clean.size(), kind, wordStart);
}

TextBox::FieldEdit TextBox::applyFieldCharacter(std::wstring& text, wchar_t ch, const Config& config) {
    if (ch == 8 || ch == 127) {
        if (text.empty()) return {true, false};
        size_t from = 0;
        if (ch == 127) {
            from = config.masked ? 0 : textedit::wordLeft(text, text.size());
        } else {
            from = textedit::backspaceFrom(text, text.size());
        }
        text.erase(from);
        return {true, true};
    }
    if (ch < 32) return {false, false};
    if (config.digitsOnly && (ch < L'0' || ch > L'9')) return {false, false};
    if (isLow(ch)) return {true, false};   // a lone second half is dropped
    if (isHigh(ch)) {
        // Reserve room for the pair; the second half is accepted by the low-surrogate case only if it fits.
        if (config.maxLength > 0 && text.size() + 2 > config.maxLength) return {true, false};
        text.push_back(ch);
        return {true, true};
    }
    if (config.maxLength > 0 && text.size() >= config.maxLength) return {true, false};
    text.push_back(ch);
    return {true, true};
}

bool TextBox::pasteField(std::wstring& text, std::wstring_view pasted, const Config& config, bool replace) {
    std::wstring clean = cleanPasted(pasted, config.trimPaste, config.keepLineBreaks);
    if (config.digitsOnly) clean = digitsOnlyText(clean);
    if (clean.empty()) return false;
    if (config.maxLength > 0) {
        const size_t existing = replace ? 0 : text.size();
        if (existing >= config.maxLength) {
            clean.clear();
        } else if (clean.size() > config.maxLength - existing) {
            clean.resize(config.maxLength - existing);
            stripTrailingHigh(clean);
        }
    }
    if (clean.empty()) return false;
    if (replace) text.clear();
    text += clean;
    return true;
}

bool TextBox::onKeyDown(const KeyEvent& e) {
    if (onKey && onKey(e)) return true;
    const size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    // Ctrl alone: AltGr is Ctrl+Alt to Windows, and AltGr + a letter types a character (Polish ą = AltGr+A).
    const bool ctrl = e.ctrl && !e.alt;
    auto move = [&](size_t to) {
        caret_ = to;
        if (!e.shift) anchor_ = caret_;
        history_.close();
        lastTypedSpace_ = false;
        blinkStart_ = frame::realNow();
        invalidate();
    };
    switch (e.vk) {
    case VK_LEFT:
        move(ctrl ? wordBack(caret_) : hasSelection() && !e.shift ? a : textedit::prevStop(text_, caret_));
        return true;
    case VK_RIGHT:
        move(ctrl ? wordForward(caret_) : hasSelection() && !e.shift ? b : textedit::nextStop(text_, caret_));
        return true;
    case VK_HOME: move(0); return true;
    case VK_END: move(text_.size()); return true;
    case VK_DELETE: {
        if (hasSelection()) {
            std::wstring t = text_;
            t.erase(a, b - a);
            apply(std::move(t), a, Kind::Delete);
        } else if (caret_ < text_.size()) {
            const size_t to = ctrl ? wordForward(caret_) : textedit::nextStop(text_, caret_);
            std::wstring t = text_;
            t.erase(caret_, to - caret_);
            apply(std::move(t), caret_, ctrl ? Kind::Other : Kind::Delete);
        } else {
            changed();
        }
        return true;
    }
    case VK_RETURN:
        // Without a submit handler Enter goes on to the ancestors (a Dialog presses its default button).
        if (!onSubmit) return false;
        onSubmit(text_);
        return true;
    case VK_ESCAPE: {
        if (onEscape) {
            onEscape();
            return true;
        }
        // Inside an overlay (Dialog) Escape cancels the overlay rather than just leaving the field.
        const Widget* top = this;
        while (top->parent()) top = top->parent();
        auto* w = window();
        if (!w || top != w->root()) return false;
        w->setFocus(nullptr);
        return true;
    }
    default: break;
    }
    if (ctrl) {
        auto* w = window();
        switch (e.vk) {
        case 'A': selectAll(); return true;
        case 'C':
            if (hasSelection() && !masked_) clipboard::setText(w, text_.substr(a, b - a));
            return true;
        case 'X':
            if (hasSelection() && !masked_) {
                clipboard::setText(w, text_.substr(a, b - a));
                std::wstring t = text_;
                t.erase(a, b - a);
                apply(std::move(t), a, Kind::Other);
            }
            return true;
        case 'V':
            history_.close();   // a paste is a step of its own
            clipboard::readText(w, config_.maxLength, [this](std::wstring text) { insert(text, Kind::Other, true); });
            return true;
        case 'Z':
        case 'Y': {
            textedit::EditState s{text_, caret_, anchor_};
            const bool redo = e.vk == 'Y' || e.shift;
            if (redo ? history_.redo(s) : history_.undo(s)) restore(s);
            return true;   // nothing to undo: still the field's key (no global shortcut behind it)
        }
        default: break;
        }
    }
    return false;
}

bool TextBox::onChar(wchar_t ch) {
    // A character outside the BMP (an emoji from Win+.) arrives as two WM_CHARs: it is typed once both halves are here.
    if (isHigh(ch)) {
        pendingHigh_ = ch;
        return true;
    }
    if (isLow(ch)) {
        if (!pendingHigh_) return true;   // a lone second half: dropped
        const wchar_t pair[2] = {pendingHigh_, ch};
        pendingHigh_ = 0;
        insert(std::wstring(pair, 2), Kind::Typing);
        return true;
    }
    pendingHigh_ = 0;
    if (ch == 8) {   // backspace
        const size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
        if (hasSelection()) {
            std::wstring t = text_;
            t.erase(a, b - a);
            apply(std::move(t), a, Kind::Backspace);
        } else if (caret_ > 0) {
            const bool ctrl = GetKeyState(VK_CONTROL) < 0;
            const size_t from = ctrl ? wordBack(caret_) : textedit::backspaceFrom(text_, caret_);
            std::wstring t = text_;
            t.erase(from, caret_ - from);
            apply(std::move(t), from, ctrl ? Kind::Other : Kind::Backspace);
        } else {
            changed();
        }
        lastTypedSpace_ = false;
        return true;
    }
    if (ch == 127) {   // ctrl+backspace generates DEL on some layouts
        if (hasSelection()) {
            const size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
            std::wstring t = text_;
            t.erase(a, b - a);
            apply(std::move(t), a, Kind::Other);
        } else {
            const size_t from = wordBack(caret_);
            std::wstring t = text_;
            t.erase(from, caret_ - from);
            apply(std::move(t), from, Kind::Other);
        }
        lastTypedSpace_ = false;
        return true;
    }
    if (ch < 32) return false;
    if (config_.digitsOnly && (ch < L'0' || ch > L'9')) return false;
    insert(std::wstring(1, ch), Kind::Typing);
    return true;
}

bool TextBox::caretRect(Rect& out) const {
    if (!focused() || caretWin_.height() <= 0) return false;
    out = caretWin_;
    return true;
}

bool TextBox::caretBlinkOn() const {
    if (!focused()) return false;
    auto* w = window();
    if (!w || !w->isActive()) return false;
    const double now = frame::realNow();
    const double since = now - blinkStart_;
    const double blink = caretBlinkMs(), timeout = caretTimeoutMs();
    if (since < 0) return true;
    if (blink <= 0 || since >= timeout) return true;
    const double t = std::fmod(since, blink * 2);
    return t < blink;
}

void TextBox::paint(Canvas& c) {
    const auto& col = colors();
    const auto& acc = accent();
    const Rect r = rect();
    const float f = focusA_, h = hover_;

    if (look_ == Look::Search) {
        c.fillPill(r, col.bgRaised);
        c.fillPill(r, acc.tint06.mulAlpha(f));
        c.strokePill(r, Color::lerp(Color::lerp(col.hairSubtle, col.hairStrong, h), acc.base, f));
        if (f > 0.01f) c.strokePill(r.inset(-2, -2), acc.focusRing.mulAlpha(f), 2.f);
        c.icon("search", {r.left + 20, r.cy() - 9, r.left + 38, r.cy() + 9},
               Color::lerp(col.fgTertiary, col.fgSecondary, f));
        if (!text_.empty()) {
            const Rect cr = clearRect();
            c.icon("close", cr.center(14, 14), col.fgSecondary);
        }
    } else {
        c.fillRounded(r, radii().field, col.bgRaised.mulAlpha(0.6f));
        const Color border = error_ ? col.error : Color::lerp(Color::lerp(col.hairDefault, col.hairStrong, h), acc.base, f);
        c.strokeRounded(r, radii().field, border);
    }

    const Rect tr = textRect();
    c.pushClip(tr);
    const float lineH = shown_.style().size * shown_.style().lineHeight;
    float caretX = 0;
    if (text_.empty()) {
        scrollX_ = 0;
    } else {
        caretX = shown_.caretX(caret_);
        // Keep the caret visible.
        if (caretX - scrollX_ > tr.width() - 2) scrollX_ = caretX - tr.width() + 2;
        if (caretX - scrollX_ < 0) scrollX_ = caretX;
    }
    const float ty = r.cy() - lineH * 0.5f;
    if (hasSelection() && !text_.empty()) {
        const size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
        for (const auto& m : shown_.rangeRects(a, b - a))
            c.fillRect({tr.left + m.left - scrollX_, ty + m.top, m.width, lineH}, acc.tint25);
    }
    if (text_.empty()) {
        c.text(placeholder_, {tr.left, r.top, tr.right, r.bottom}, col.fgTertiary, gfx::VAlign::Center);
    } else {
        c.pushTransform(tr.left - scrollX_, ty);
        c.text(shown_, {0, 0, 100000, lineH}, col.fgPrimary, gfx::VAlign::Top);
        c.popTransform();
    }
    const Rect caret{tr.left + caretX - scrollX_, ty + 1, tr.left + caretX - scrollX_ + 1.5f, ty + lineH - 1};
    caretWin_ = focused() ? toWindow(caret) : Rect{};
    lastCaretPainted_ = false;
    if (focused()) {
        // The caret blinks for Windows' caret timeout after the last input, then stays on; while the window is inactive
        // it is hidden (as Windows' own fields do) and nothing is scheduled: an idle focused field costs no frames.
        auto* w = window();
        const bool active = w && w->isActive();
        const double now = frame::realNow();
        if (active && !wasActive_) blinkStart_ = now;
        wasActive_ = active;
        if (active) {
            const double since = now - blinkStart_, blink = caretBlinkMs(), timeout = caretTimeoutMs();
            bool on = true;
            if (blink > 0 && since < timeout) {
                const double t = std::fmod(since, blink * 2);
                on = t < blink;
                w->invalidateAfter(std::min(on ? blink - t : blink * 2 - t, timeout - since));
            }
            lastCaretPainted_ = on;
            if (on) c.fillRect(caret, acc.base);
        }
    }
    c.popClip();
}

} // namespace ot::ui
