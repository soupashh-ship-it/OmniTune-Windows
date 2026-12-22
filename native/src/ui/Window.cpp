#include "ui/Window.h"

#include "ui/Acrylic.h"
#include "ui/Layout.h"
#include "ui/Tokens.h"

#include <imm.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <typeinfo>

#pragma comment(lib, "imm32.lib")

namespace ot::ui {

namespace {

constexpr double kTooltipDelay = 400;
constexpr double kTooltipReshowWindow = 300, kTooltipReshow = 60, kTooltipIn = 120, kTooltipOut = 90;

bool shown(const Widget* w) {
    for (; w; w = w->parent())
        if (!w->visible()) return false;
    return true;
}

Point contentOrigin(const Widget* p) {
    const gfx::Rect r = p->toWindow(p->rect());
    const Point o = p->contentOffset();
    return {r.left + o.x, r.top + o.y};
}

void collectStops(Widget* node, bool eligible, const Widget* anchor, std::vector<Widget*>& stops, int& anchorPos) {
    eligible = eligible && node->visible() && node->enabled();
    const bool empty = node->rect().width() <= 0 || node->rect().height() <= 0;
    if (node == anchor) anchorPos = static_cast<int>(stops.size());
    if (eligible && node->focusable && !empty) stops.push_back(node);
    if (empty && node->clipsChildren) eligible = false;
    for (const auto& c : node->children()) collectStops(c.get(), eligible, anchor, stops, anchorPos);
}

std::function<std::wstring(std::string_view)>& tooltipHintResolver() {
    static std::function<std::wstring(std::string_view)> resolver;
    return resolver;
}

} // namespace

void addDirtyArea(std::vector<gfx::Rect>& areas, const gfx::Rect& r) {
    if (r.empty()) return;
    const auto size = [](const gfx::Rect& a) { return a.width() * a.height(); };
    const auto unite = [](const gfx::Rect& a, const gfx::Rect& b) {
        const float l = std::min(a.left, b.left), t = std::min(a.top, b.top);
        return gfx::Rect{l, t, std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
    };
    gfx::Rect cur = r;
    for (bool joined = true; joined;) {
        joined = false;
        for (size_t i = 0; i < areas.size(); ++i) {
            const gfx::Rect& a = areas[i];
            if (a.left > cur.right || cur.left > a.right || a.top > cur.bottom || cur.top > a.bottom) continue;
            const gfx::Rect u = unite(a, cur);
            if (size(u) > 1.6f * (size(a) + size(cur))) continue;
            cur = u;
            areas.erase(areas.begin() + static_cast<std::ptrdiff_t>(i));
            joined = true;
            break;
        }
    }
    areas.push_back(cur);
    if (areas.size() > kMaxDirtyAreas) {
        gfx::Rect all = areas.front();
        for (const gfx::Rect& a : areas) all = unite(all, a);
        areas.assign(1, all);
    }
}

Window::~Window() {
    _lifetimeToken.reset();
    if (_root) _root->window_ = nullptr;
    _root.reset();
    for (auto& o : _overlays) o.widget->window_ = nullptr;
    _overlays.clear();
    _exiting.clear();
    _graveyard.clear();
}

void Window::setRoot(std::unique_ptr<Widget> root) {
    if (_root) {
        forget(_root.get());
        _root->window_ = nullptr;
    }
    _root = std::move(root);
    if (_root) {
        _root->window_ = this;
        _root->requestLayout();
    }
    scheduleLayout();
}

bool Window::containsWidget(const Widget* root, const Widget* w) {
    if (!root || !w) return false;
    for (const Widget* p = w; p; p = p->parent_)
        if (p == root) return true;
    return false;
}

Widget* Window::pushOverlay(std::unique_ptr<Widget> overlay, bool modal) {
    overlay->window_ = this;
    auto* layer = dynamic_cast<OverlayLayer*>(overlay.get());
    _overlays.push_back({std::move(overlay), modal, layer});
    auto* raw = _overlays.back().widget.get();
    raw->setRect(clientArea());
    if (modal) {
        cancelPointerCapture();
        _savedFocus.push_back({raw, _focus});
        _pendingOverlayFocus = raw;
        if (_focus) setFocus(nullptr);
        scheduleLayout();
        _tipWidget = nullptr;
    }
    updateHover(nullptr);
    invalidateFrom(nullptr, nullptr);
    return raw;
}

void Window::removeOverlay(Widget* overlay) {
    auto it = std::find_if(_overlays.begin(), _overlays.end(), [&](const OverlayEntry& e) { return e.widget.get() == overlay; });
    if (it == _overlays.end()) return;
    Widget* previous = nullptr;
    bool restore = false;
    if (auto s = std::find_if(_savedFocus.begin(), _savedFocus.end(), [&](const SavedFocus& f) { return f.overlay == overlay; });
        s != _savedFocus.end()) {
        previous = s->previous;
        restore = true;
        _savedFocus.erase(s);
    }
    forget(overlay);
    auto owned = std::move(it->widget);
    OverlayLayer* layer = it->layer;
    _overlays.erase(it);
    owned->window_ = nullptr;
    if (layer && layer->exiting()) _exiting.push_back(std::move(owned));
    else deferDelete(std::move(owned));
    if (restore && !_focus && previous) setFocus(previous);
    invalidateFrom(nullptr, nullptr);
}

bool Window::hasModal() const {
    return std::any_of(_overlays.begin(), _overlays.end(), [](const OverlayEntry& e) { return e.modal; });
}

bool Window::hasPaintableOverlays() const {
    for (const auto& o : _overlays) {
        if (!o.layer || o.layer->paintable()) return true;
    }
    return !_exiting.empty() || _tip.shown;
}

void Window::setClientRect(const gfx::Rect& r) {
    if (r.left == _client.left && r.top == _client.top && r.right == _client.right && r.bottom == _client.bottom) return;
    _client = r;
    noteChange(r);
    if (_root) _root->requestLayout();
    scheduleLayout();
}

void Window::noteChange(const gfx::Rect& r) {
    ++_contentGen;
    if (!_changes.empty()) {
        const gfx::Rect& last = _changes.back().r;
        if (last.left == r.left && last.top == r.top && last.right == r.right && last.bottom == r.bottom) {
            _changes.back().gen = _contentGen;
            return;
        }
    }
    _changes.push_back({_contentGen, r});
    constexpr size_t kKeep = 64;
    if (_changes.size() > kKeep) {
        _droppedGen = _changes.front().gen;
        _changes.erase(_changes.begin());
    }
}

uint64_t Window::lastChangeIn(uint64_t since, const gfx::Rect& area) const {
    if (since < _droppedGen) return _contentGen;
    for (auto it = _changes.rbegin(); it != _changes.rend() && it->gen > since; ++it)
        if (it->r.intersects(area)) return it->gen;
    return 0;
}

void Window::forget(Widget* w) {
    auto contains = [&](const Widget* node) {
        if (!node) return false;
        for (const Widget* p = node; p; p = p->parent_)
            if (p == w) return true;
        return false;
    };
    if (contains(_hover)) _hover = nullptr;
    if (contains(_capture)) _capture = nullptr;
    if (contains(_focus)) {
        if (_focusVisible && w->parent_ && _focus) {
            const Point o = contentOrigin(w->parent_);
            const gfx::Rect fr = _focus->toWindow(_focus->focusRect());
            _lost = {w->parent_, &typeid(*_focus),
                     {fr.left - o.x, fr.top - o.y, fr.width(), fr.height()}, frame::realNow() + 1000};
        }
        _focus = nullptr;
        _navStart = w->parent_;
    }
    if (contains(_navStart)) _navStart = w->parent_;
    if (contains(_lost.parent)) _lost = {};
    for (auto& s : _savedFocus)
        if (contains(s.previous)) s.previous = nullptr;
    std::erase_if(_savedFocus, [&](const SavedFocus& s) { return s.overlay == w; });
    if (contains(_pendingOverlayFocus)) _pendingOverlayFocus = nullptr;
    if (contains(_tipWidget)) {
        _tipWidget = nullptr;
    }
}

void Window::widgetHidden(Widget* w) {
    for (const Widget* p = _capture; p; p = p->parent_) {
        if (p == w) {
            cancelPointerCapture();
            break;
        }
    }
    for (const Widget* p = _tipWidget; p; p = p->parent_) {
        if (p == w) {
            _tipWidget = nullptr;
            break;
        }
    }
    for (const Widget* p = _focus; p; p = p->parent_) {
        if (p == w) {
            Widget* was = _focus;
            setFocus(nullptr);
            _navStart = was;
            return;
        }
    }
}

void Window::deferDelete(std::unique_ptr<Widget> w) {
    if (w) _graveyard.push_back(std::move(w));
}

void Window::scheduleLayout() { _layoutDirty = true; }

void Window::invalidateFrom(const Widget* source, const Widget* top) {
    ++_invalidateCount;
    if (onInvalidate) onInvalidate();
    if (!source || !top || top != _root.get()) return;
    constexpr float kSpill = 24;
    noteChange(source->toWindow(source->rect()).inset(-kSpill));
}

void Window::invalidateAfter(double ms) {
    ++_invalidateAfterCalls;
    if (onInvalidateAfter) onInvalidateAfter(ms);
}

void Window::refreshHover() {
    if (_pointerPos && !_capture) mouseMove(*_pointerPos);
}

void Window::restartRing() { _ringAlpha.snap(1); }

void Window::setFocus(Widget* w) {
    if (w && w->window() != this) return;
    if (w == _focus) return;
    if (Widget* scope = focusScope(); w && scope != _root.get() && !inScope(w)) {
        for (auto it = _savedFocus.rbegin(); it != _savedFocus.rend(); ++it) {
            if (it->overlay == scope) {
                it->previous = w;
                break;
            }
        }
        return;
    }
    Widget* old = _focus;
    _focus = w;
    if (w) {
        _navStart = w;
        _lost = {};
    }
    if (old) old->onFocusChanged(false);
    if (w) w->onFocusChanged(true);
    if (w && _focusVisible) restartRing();
    invalidateFrom(nullptr, nullptr);
}

Widget* Window::focusScope() const {
    for (auto it = _overlays.rbegin(); it != _overlays.rend(); ++it)
        if (it->modal) return it->widget.get();
    return _root.get();
}

bool Window::inScope(const Widget* w) const {
    if (!w) return false;
    while (w->parent_) w = w->parent_;
    return w == focusScope();
}

bool Window::moveFocus(bool forward) {
    Widget* scope = focusScope();
    if (!scope) return false;
    for (Widget* w = inScope(_focus) ? _focus->parent() : nullptr; w; w = w->parent()) {
        if (w->advanceVirtualFocus(_focus, forward)) return true;
        if (w == scope) break;
    }
    const Widget* anchor = inScope(_focus) ? _focus : inScope(_navStart) ? _navStart : nullptr;
    std::vector<Widget*> stops;
    int anchorPos = -1;
    collectStops(scope, true, anchor, stops, anchorPos);
    if (stops.empty()) return false;
    const int n = static_cast<int>(stops.size());
    int next = forward ? 0 : n - 1;
    if (anchorPos >= 0) {
        const bool anchorIsStop = anchorPos < n && stops[anchorPos] == anchor;
        next = forward ? (anchorIsStop ? anchorPos + 1 : anchorPos) : anchorPos - 1;
        next = (next % n + n) % n;
    }
    focusByKeyboard(stops[next]);
    return true;
}

void Window::focusByKeyboard(Widget* w) {
    if (!w) return;
    const bool wasVisible = _focusVisible;
    _focusVisible = true;
    if (w != _focus) setFocus(w);
    else if (!wasVisible) restartRing();
    if (w != _focus) return;
    _tipWidget = nullptr;
    if (!w->tooltip().empty()) {
        _tipWidget = w;
        _tipHoverStart = frame::realNow();
        invalidateAfter(kTooltipDelay + 10);
    }
    w->scrollIntoView();
    invalidateFrom(nullptr, nullptr);
}

void Window::applyPendingOverlayFocus() {
    Widget* overlay = _pendingOverlayFocus;
    if (!overlay) return;
    _pendingOverlayFocus = nullptr;
    if (overlay != focusScope() || inScope(_focus)) return;
    std::vector<Widget*> stops;
    int unused = -1;
    collectStops(overlay, true, nullptr, stops, unused);
    if (stops.empty()) return;
    Widget* first = stops.front();
    if (auto* layer = dynamic_cast<OverlayLayer*>(overlay)) first = layer->initialFocus(first);
    if (!first) first = stops.front();
    setFocus(first);
    if (_focusVisible) first->scrollIntoView();
}

void Window::applyFocusRestore() {
    if (!_lost.parent) return;
    if (_focus || !_focusVisible || frame::realNow() > _lost.until || !inScope(_lost.parent)) {
        _lost = {};
        return;
    }
    std::vector<Widget*> stops;
    int unused = -1;
    collectStops(_lost.parent, true, nullptr, stops, unused);
    const Point o = contentOrigin(_lost.parent);
    for (Widget* s : stops) {
        if (typeid(*s) != *_lost.type) continue;
        const gfx::Rect r = s->toWindow(s->focusRect());
        const gfx::Rect& l = _lost.rect;
        if (std::abs(r.left - o.x - l.left) < 1.5f && std::abs(r.top - o.y - l.top) < 1.5f &&
            std::abs(r.width() - l.width()) < 1.5f && std::abs(r.height() - l.height()) < 1.5f) {
            _lost = {};
            setFocus(s);
            _ringAlpha.snap(1);
            return;
        }
    }
}

void Window::flushDeferred() {
    _graveyard.clear();
}

void Window::runLayout() {
    if (!_layoutDirty) return;
    _layoutDirty = false;
    const gfx::Rect r = clientArea();
    if (_root && _root->layoutPending_) {
        noteChange(r);
        _root->setRect(r);
    }
    for (auto& o : _overlays) {
        if (o.widget->layoutPending_ || o.widget->rect().width() != r.width() || o.widget->rect().height() != r.height())
            o.widget->setRect(r);
    }
    applyPendingOverlayFocus();
    applyFocusRestore();
}

void Window::updateHover(Widget* hit) {
    Widget* rawHit = hit;
    if (hit && !hit->enabled()) hit = nullptr;
    // A tooltip target is resolved from the raw hit chain, so disabled items show theirs too.
    Widget* tipTarget = nullptr;
    for (Widget* w = rawHit; w; w = w->parent_) {
        if (!w->tooltip().empty()) {
            tipTarget = w;
            break;
        }
    }
    if (tipTarget != _tipWidget) {
        _tipWidget = tipTarget;
        if (tipTarget) {
            _tipHoverStart = frame::realNow();
            if (_tipHoverStart - _tip.lastVisible < kTooltipReshowWindow)
                _tipHoverStart -= kTooltipDelay - kTooltipReshow;
            invalidateAfter(_tipHoverStart + kTooltipDelay + 10 - frame::realNow());
        }
    }
    if (hit != _hover) {
        std::vector<Widget*> oldChain, newChain;
        for (Widget* w = _hover; w; w = w->parent_) oldChain.push_back(w);
        for (Widget* w = hit; w; w = w->parent_) newChain.push_back(w);
        for (Widget* w : oldChain) {
            if (std::find(newChain.begin(), newChain.end(), w) == newChain.end()) {
                w->hovered_ = false;
                w->onMouseLeave();
            }
        }
        for (auto it = newChain.rbegin(); it != newChain.rend(); ++it) {
            if (!(*it)->hovered_) {
                (*it)->hovered_ = true;
                (*it)->onMouseEnter();
            }
        }
        _hover = hit;
        invalidateFrom(nullptr, nullptr);
    }
}

void Window::simulatePointer(Point pos) {
    mouseMove(pos);
}

void Window::simulateHover(Point pos) { simulatePointer(pos); }

bool Window::mouseDown(Point pos, MouseButton button, int clicks, bool ctrl, bool shift, bool alt) {
    _pointerPos = pos;
    updateHover(hitTest(pos));
    _focusVisible = false;
    Widget* hit = hitTest(pos);
    if (!hit) return false;
    bool handled = false;
    for (Widget* w = hit; w && !handled; w = w->parent()) {
        if (!w->enabled()) continue;
        MouseEvent e;
        e.windowPos = pos;
        e.pos = w->fromWindow(pos);
        e.button = button;
        e.clicks = clicks;
        e.ctrl = ctrl;
        e.shift = shift;
        e.alt = alt;
        if (w->onMouseDown(e)) {
            handled = true;
            if (w->window() != this) break;   // the handler closed its own overlay
            _capture = w;
            _captureButton = button;
            w->pressed_ = true;
            if (w->focusable && w->window() == this) setFocus(w);
        }
    }
    // A click clears the keyboard-focus ring.
    invalidateFrom(nullptr, nullptr);
    return handled;
}

void Window::mouseUp(Point pos, MouseButton button) {
    _pointerPos = pos;
    Widget* w = _capture;
    if (w && button == _captureButton) {
        _capture = nullptr;
        w->pressed_ = false;
        MouseEvent e;
        e.windowPos = pos;
        e.pos = w->fromWindow(pos);
        e.button = button;
        w->onMouseUp(e);
    }
    updateHover(hitTest(pos));
    invalidateFrom(nullptr, nullptr);
}

void Window::cancelPointerCapture() {
    Widget* captured = _capture;
    if (!captured) return;
    _capture = nullptr;
    captured->pressed_ = false;
    captured->onPointerCancel();
    invalidateFrom(nullptr, nullptr);
}

void Window::mouseMove(Point pos) {
    _pointerPos = pos;
    Widget* hit = hitTest(pos);
    updateHover(hit);
    std::vector<Widget*> delivered;
    auto dispatchMove = [&](Widget* start) {
        for (Widget* w = start; w; w = w->parent()) {
            if (std::find(delivered.begin(), delivered.end(), w) != delivered.end()) continue;
            delivered.push_back(w);
            MouseEvent e;
            e.windowPos = pos;
            e.pos = w->fromWindow(pos);
            w->onMouseMove(e);
        }
    };
    dispatchMove(_capture);
    dispatchMove(_hover);
    invalidateFrom(nullptr, nullptr);
}

bool Window::wheel(Point pos, float dy, float dx, bool shift) {
    _pointerPos = pos;
    Widget* hit = hitTest(pos);
    for (Widget* w = hit; w; w = w->parent()) {
        if (!w->enabled()) continue;
        MouseEvent e;
        e.windowPos = pos;
        e.pos = w->fromWindow(pos);
        e.shift = shift;
        if (w->onWheel(dy, dx, e)) {
            invalidateFrom(nullptr, nullptr);
            return true;
        }
    }
    return false;
}

void Window::paintLayers(Canvas& c) {
    size_t first = 0;
    for (size_t i = _overlays.size(); i-- > 0;)
        if (_overlays[i].layer && _overlays[i].layer->coversWindow()) {
            first = i + 1;
            break;
        }
    if (first == 0 && _root) _root->paint(c);
    for (size_t i = first > 0 ? first - 1 : 0; i < _overlays.size(); ++i) {
        if (_overlays[i].layer) _overlays[i].layer->prepareBackdrop(c, *this);
        _overlays[i].widget->paint(c);
    }
    for (auto& w : _exiting) w->paint(c);
    if (!_exiting.empty()) frame::requestNext();
}

void Window::paintFocusRing(Canvas& c) {
    const auto command = focusRingCommand();
    if (!command) return;
    c.pushClip(command->clipRect);
    switch (command->shape) {
    case FocusShape::Circle: {
        c.strokeCircle(command->center, command->circleRadius, command->color, command->strokeWidth);
        break;
    }
    case FocusShape::Pill:
        c.strokePill(command->strokeRect, command->color, command->strokeWidth);
        break;
    case FocusShape::Rect:
        c.strokeRounded(command->strokeRect, command->cornerRadius, command->color, command->strokeWidth);
        break;
    case FocusShape::None: break;
    }
    c.popClip();
}

std::optional<FocusRingCommand> Window::focusRingCommand() const {
    Widget* f = _focus;
    if (!f || !_focusVisible || !inScope(f)) return std::nullopt;
    const FocusShape shape = f->focusShape();
    if (shape == FocusShape::None) return std::nullopt;
    for (const Widget* w = f; w; w = w->parent())
        if (!w->visible() || !w->enabled()) return std::nullopt;
    const gfx::Rect fr = f->toWindow(f->focusRect());
    if (fr.empty()) return std::nullopt;
    gfx::Rect clip = clientArea();
    for (const Widget* p = f->parent(); p; p = p->parent())
        if (p->clipsChildren) clip = clip.intersect(p->toWindow(p->rect()));
    if (!fr.intersects(clip)) return std::nullopt;
    constexpr float kOffset = shape::focusOffsetPx;
    constexpr float kWidth = shape::focusStrokePx;
    constexpr float centerOffset = kOffset + kWidth * 0.5f;
    constexpr float outerOffset = kOffset + kWidth;
    FocusRingCommand command;
    command.shape = shape;
    command.widgetRect = fr;
    command.strokeRect = fr.inset(-outerOffset);
    command.center = {fr.cx(), fr.cy()};
    command.color = accent().focusRing.mulAlpha(_ringAlpha.value());
    command.strokeWidth = kWidth;
    command.gap = kOffset;
    const float rr = radii().surface;
    command.cornerRadius = rr > 2 ? rr + outerOffset : rr;
    command.circleRadius = std::min(fr.width(), fr.height()) * 0.5f + centerOffset;
    gfx::Rect strokeBounds = command.strokeRect.inset(-kWidth * 0.5f);
    if (shape == FocusShape::Circle) {
        strokeBounds = {command.center.x - command.circleRadius - kWidth * 0.5f,
                        command.center.y - command.circleRadius - kWidth * 0.5f,
                        command.center.x + command.circleRadius + kWidth * 0.5f,
                        command.center.y + command.circleRadius + kWidth * 0.5f};
    }
    command.clipRect = strokeBounds.intersect(clip);
    if (command.clipRect.empty()) return std::nullopt;
    return command;
}

namespace {
// Suppress dotted internal selector IDs (used by tests/automation) from user-facing hover tooltips.
bool isInternalTooltipId(std::wstring_view text) {
    if (text.empty()) return false;
    bool hasDot = false;
    for (wchar_t ch : text) {
        if (ch == L'.') { hasDot = true; continue; }
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'_') continue;
        return false;
    }
    return hasDot;
}
} // namespace

void Window::paintTooltip(Canvas& c) {
    const double now = frame::realNow();
    std::wstring text;
    float in = 1;
    if (_tipWidget && !_capture && now - _tipHoverStart >= kTooltipDelay) {
        const std::wstring& raw = _tipWidget->tooltip();
        if (!isInternalTooltipId(raw)) text = raw;
        const double d = overlay::duration(kTooltipIn);
        in = d > 0 ? std::min(1.f, static_cast<float>((now - _tipHoverStart - kTooltipDelay) / d)) : 1.f;
    }
    if (!text.empty()) {
        if (_tip.shown && _tip.outStart < 0 && text != _tip.text) in = 1.f;
        _tip.shown = true;
        _tip.text = std::move(text);
        _tip.anchor = _tipWidget->toWindow(_tipWidget->rect());
        _tip.alpha = in;
        _tip.outStart = -1;
        _tip.lastVisible = now;
    } else if (_tip.shown) {
        if (_tip.outStart < 0) {
            _tip.outStart = now;
            _tip.outFrom = _tip.alpha;
        }
        const double d = overlay::duration(kTooltipOut);
        const float k = d > 0 ? static_cast<float>((now - _tip.outStart) / d) : 1.f;
        if (k >= 1.f) {
            _tip.shown = false;
            if (_tipMaterial) _tipMaterial->release();
            return;
        }
        _tip.alpha = _tip.outFrom * (1 - k);
        _tip.lastVisible = now;
    } else {
        return;
    }
    if (_tip.alpha < 1.f || _tip.outStart >= 0) frame::requestNext();
    const auto& col = colors();
    std::wstring_view label = _tip.text, hint;
    std::wstring resolved;
    if (const size_t tab = _tip.text.find(L'\t'); tab != std::wstring::npos) {
        label = std::wstring_view(_tip.text).substr(0, tab);
        hint = std::wstring_view(_tip.text).substr(tab + 1);
        if (!hint.empty() && hint.front() == L'@') {
            const std::wstring_view id = hint.substr(1);
            std::string key;
            for (const wchar_t ch : id) key += static_cast<char>(ch);
            resolved = tooltipHintResolver() ? tooltipHintResolver()(key) : std::wstring();
            hint = resolved;
        }
    }
    gfx::Text labelText(std::wstring(label), gfx::type::caption);
    const gfx::Size m = labelText.measure(320);
    gfx::Text hintText;
    gfx::Size hm{};
    constexpr float kHintGap = 12;
    const bool hasHint = !hint.empty();
    if (hasHint) {
        hintText = gfx::Text(std::wstring(hint), gfx::type::monoMeta);
        hm = hintText.measure(160);
    }
    const float w = std::ceil(m.w) + (hasHint ? kHintGap + std::ceil(hm.w) : 0.f) + 20, h = 28;
    const float x = std::clamp(_tip.anchor.cx() - w * 0.5f, 8.f, std::max(8.f, _client.width() - w - 8));
    float y = _tip.anchor.bottom + 8;
    if (y + h > _client.height() - 8) y = _tip.anchor.top - 8 - h;
    const gfx::Rect box{std::round(x), std::round(y), std::round(x) + w, std::round(y) + h};
    _tip.box = box;
    if (!_tipMaterial) _tipMaterial = std::make_unique<Acrylic>();
    _tipMaterial->capture(c, *this, box, overlay::surfaceColor(overlay::Elevation::Tooltip));
    const float e = ease(Ease::Standard, _tip.alpha);
    const float rise = _tip.outStart < 0 ? (1 - e) * 4 : 0;
    c.pushOpacity(box.inset(-16), e);
    c.pushTransform(0, rise);
    paintOverlaySurface(c, box, overlay::Elevation::Tooltip, _tipMaterial.get());
    const float textH = m.h;
    c.text(labelText, {box.left + 10, box.top, box.right - 10, box.bottom}, col.fgPrimary, gfx::VAlign::Center);
    (void)textH;
    if (hasHint)
        c.text(hintText, {box.left + 10 + std::ceil(m.w) + kHintGap, box.top,
                          box.left + 10 + std::ceil(m.w) + kHintGap + std::ceil(hm.w) + 1, box.bottom},
               col.fgTertiary, gfx::VAlign::Center);
    c.popTransform();
    c.popLayer();
}

void Window::paint(gfx::Renderer& renderer) {
    flushDeferred();
    runLayout();
    Canvas canvas(renderer);
    paintLayers(canvas);
    paintFocusRing(canvas);
    paintTooltip(canvas);
    // Exiting overlays delete once their close animation finished.
    std::erase_if(_exiting, [](const std::unique_ptr<Widget>& w) {
        auto* layer = dynamic_cast<OverlayLayer*>(w.get());
        return !layer || !layer->exiting();
    });
}

Widget* Window::hitTest(Point pos) {
    runLayout();
    for (auto it = _overlays.rbegin(); it != _overlays.rend(); ++it) {
        if (Widget* hit = it->widget->hitTest(pos)) return hit;
        if (it->modal) return nullptr;
    }
    return _root ? _root->hitTest(pos) : nullptr;
}

bool Window::dispatchKey(const KeyEvent& e) {
    if (e.vk == VK_TAB && !e.ctrl && !e.alt) {
        if (!moveFocus(!e.shift)) {
            if (Widget* scope = focusScope(); scope && scope != _root.get()) scope->onKeyDown(e);
        }
        return true;
    }
    const bool activation = (e.vk == VK_RETURN || e.vk == VK_SPACE) && !e.ctrl && !e.alt;
    const bool navigation = e.vk == VK_LEFT || e.vk == VK_RIGHT || e.vk == VK_UP || e.vk == VK_DOWN ||
                            e.vk == VK_HOME || e.vk == VK_END || e.vk == VK_PRIOR || e.vk == VK_NEXT;
    Widget* f = inScope(_focus) && shown(_focus) ? _focus : nullptr;
    if (f && f->activatable() && !_focusVisible) f = nullptr;
    bool handled = false;
    const Widget* chainTop = nullptr;
    for (Widget* w = f; w && !handled; w = w->parent()) {
        handled = w->onKeyDown(e);
        if (!handled && w == f && activation && _focusVisible)
            handled = e.repeat ? f->activatable() : f->onActivate();
        if (handled && w == f && navigation) {
            if (!_focusVisible) {
                _focusVisible = true;
                restartRing();
            }
            if (_focus) _focus->scrollIntoView();
        }
        chainTop = w;
    }
    if (handled && activation) _tipWidget = nullptr;
    if (!handled) {
        Widget* scope = focusScope();
        if (scope && scope != chainTop) handled = scope->onKeyDown(e);
    }
    if (!handled && onKey) handled = onKey(e);
    if (!handled) handled = scrollByKey(e);
    return handled;
}

bool Window::scrollByKey(const KeyEvent& e) {
    if (e.ctrl || e.alt || e.shift) return false;
    if (e.vk != VK_PRIOR && e.vk != VK_NEXT && e.vk != VK_HOME && e.vk != VK_END && e.vk != VK_UP && e.vk != VK_DOWN)
        return false;
    for (Widget* start : {inScope(_navStart) ? _navStart : nullptr, inScope(_hover) ? _hover : nullptr}) {
        for (Widget* w = start; w; w = w->parent())
            if (auto* sv = dynamic_cast<ScrollView*>(w); sv && sv->visible() && sv->onKeyDown(e)) return true;
    }
    if (focusScope() != _root.get() || !_root) return false;
    ScrollView* best = nullptr;
    float bestArea = 0;
    std::function<void(Widget*)> walk = [&](Widget* w) {
        if (!w->visible()) return;
        auto* sv = dynamic_cast<ScrollView*>(w);
        if (const float area = sv ? sv->rect().width() * sv->rect().height() : 0; sv && sv->maxScroll() > 0 && area > bestArea) {
            best = sv;
            bestArea = area;
        }
        for (auto& c : w->children_) walk(c.get());
    };
    walk(_root.get());
    return best && best->onKeyDown(e);
}

bool Window::keyDown(UINT vk, bool ctrl, bool shift, bool alt, bool repeat) {
    KeyEvent e;
    e.vk = vk;
    e.ctrl = ctrl;
    e.shift = shift;
    e.alt = alt;
    e.repeat = repeat;
    const bool handled = dispatchKey(e);
    invalidateFrom(nullptr, nullptr);
    return handled;
}

bool Window::charInput(wchar_t ch) {
    Widget* f = inScope(_focus) && shown(_focus) ? _focus : nullptr;
    bool handled = f && f->onChar(ch);
    if (!handled) {
        if (Widget* scope = focusScope(); scope && scope != f && shown(scope)) handled = scope->onChar(ch);
    }
    if (handled) invalidateFrom(nullptr, nullptr);
    return handled;
}

bool Window::dispatchNativeKeyboardMessage(UINT message, WPARAM wParam, LPARAM lParam, bool ctrl, bool shift,
                                          bool alt, const std::function<bool(const KeyEvent&)>& preDispatch) {
    if (message == WM_CHAR) return charInput(static_cast<wchar_t>(wParam));
    if (message == WM_KEYUP || message == WM_SYSKEYUP || message == WM_DEADCHAR || message == WM_SYSCHAR) return false;
    if (message != WM_KEYDOWN && message != WM_SYSKEYDOWN) return false;
    const bool repeat = (static_cast<uint64_t>(lParam) & (uint64_t{1} << 30)) != 0;
    const KeyEvent event{static_cast<UINT>(wParam), ctrl, shift, alt || message == WM_SYSKEYDOWN, repeat};
    if (preDispatch && preDispatch(event)) return true;
    return keyDown(event.vk, event.ctrl, event.shift, event.alt, event.repeat);
}

void Window::showTooltipFor(Widget* w) {
    _tipWidget = w;
    _tipHoverStart = frame::realNow() - kTooltipDelay;
    invalidateFrom(nullptr, nullptr);
}

void Window::setTooltipHintResolver(std::function<std::wstring(std::string_view id)> resolver) {
    tooltipHintResolver() = std::move(resolver);
}

void Window::placeImeWindows() {
    if (!_hwnd || !_focus) return;
    gfx::Rect r;
    if (!_focus->caretRect(r)) return;
    HIMC imc = ImmGetContext(_hwnd);
    if (!imc) return;
    const float s = _dpiScale > 0.0f ? _dpiScale : 1.0f;
    const LONG x = std::lround(r.left * s), top = std::lround(r.top * s), bottom = std::lround(r.bottom * s);
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = {x, top};
    ImmSetCompositionWindow(imc, &cf);
    CANDIDATEFORM cand{};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_EXCLUDE;
    cand.ptCurrentPos = {x, bottom};
    cand.rcArea = {x, top, x + 1, bottom};
    ImmSetCandidateWindow(imc, &cand);
    LOGFONTW lf{};
    lf.lfHeight = -std::max(8L, std::lround(r.height() * s * 0.72f));
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    ImmSetCompositionFontW(imc, &lf);
    ImmReleaseContext(_hwnd, imc);
}

} // namespace ot::ui
