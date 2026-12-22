#include "ui/Popups.h"

#include "core/I18n.h"
#include "ui/Layout.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <windows.h>

namespace ot::ui {

namespace {

constexpr float kMinW = 240, kMaxW = 420, kItemH = 34, kPadY = 6, kSepH = 13, kPadX = 12, kInset = 6,
                kIcon = 16, kIconGap = 10, kTrail = 16, kTrailGap = 8, kHintGap = 24, kEdge = 8, kSubGap = 2;
constexpr double kOpenMs = 150, kCloseMs = 100, kSubOpenMs = 140, kSubCloseMs = 90, kHoverOpenMs = 200,
                 kHoverCloseMs = 300, kTypeAheadMs = 800;
constexpr float kFilterH = 32, kFilterGap = 6;
constexpr int kMinRows = 3;

constexpr float kToastLife = 4000, kToastIn = 240, kToastOut = 180, kToastW = 360, kToastMinH = 56,
                kToastGap = 8, kToastPadX = 16;
constexpr int kMaxToasts = 3;

gfx::Rect makeRect(float l, float t, float w, float h) { return {l, t, l + w, t + h}; }
float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

std::wstring foldText(std::wstring_view s) {
    std::wstring out;
    for (wchar_t ch : s) {
        if ((ch >= 0x0300 && ch <= 0x036F)) continue;
        wchar_t f = static_cast<wchar_t>(std::towlower(ch));
        switch (f) {
        case 0x00C7:
        case 0x00E7: f = L'c'; break;
        case 0x011E:
        case 0x011F: f = L'g'; break;
        case 0x015E:
        case 0x015F: f = L's'; break;
        case 0x00D6:
        case 0x00F6: f = L'o'; break;
        case 0x00DC:
        case 0x00FC: f = L'u'; break;
        case 0x0130:
        case 0x0131: f = L'i'; break;
        default: break;
        }
        out.push_back(f);
    }
    return out;
}

std::vector<MenuItem> tidyItems(std::vector<MenuItem> in) {
    std::vector<MenuItem> out;
    for (auto& m : in) {
        if (m.separator) {
            if (out.empty() || out.back().separator) continue;
        }
        out.push_back(std::move(m));
    }
    while (!out.empty() && out.back().separator) out.pop_back();
    return out;
}

struct TipZone : Widget {
    std::function<void(const MouseEvent&)> onMove;
    std::wstring tipText;
    TipZone() {
        hitTestVisible = false;
        focusable = false;
    }
    std::wstring tooltip() const override { return tipText; }
    void onMouseMove(const MouseEvent& e) override {
        if (onMove) onMove(e);
    }
    FocusShape focusShape() const override { return FocusShape::None; }
};

} // namespace

struct Menu::Panel {
    std::vector<MenuItem> items;
    std::vector<int> rows;
    std::vector<float> rowTop;
    Panel* parent = nullptr;
    int parentItem = -1;
    int hot = -1;
    int child = -1;
    gfx::Rect box{}, view{};
    float viewTop = 0, contentH = 0;
    bool laidOut = false;
    SmoothScroll scroll;
    TextBox* filter = nullptr;
    TipZone* zone = nullptr;
    Anim open;
};

// --- Menu ---------------------------------------------------------------------------------------

Menu* Menu::open(Window* window, gfx::Point anchor, std::vector<MenuItem> items, bool filterable) {
    if (!window) return nullptr;
    auto owned = std::make_unique<Menu>(std::move(items), anchor, filterable);
    Menu* menu = static_cast<Menu*>(window->pushOverlay(std::move(owned), true));
    if (window->focusVisible()) {
        Panel& p = *menu->panels_[0];
        for (int r = 0; r < static_cast<int>(p.rows.size()); ++r)
            if (menu->usable(p, r)) {
                p.hot = r;
                break;
            }
    }
    menu->requestLayout();
    return menu;
}

Menu::Menu(std::vector<MenuItem> items, gfx::Point anchor, bool filterable) : anchor_(anchor) {
    focusable = false;
    panels_.push_back(makePanel(std::move(items), nullptr, -1, filterable));
    panels_[0]->open.to(1, overlay::duration(kOpenMs), Ease::Decelerate);
}

Menu::~Menu() = default;

std::unique_ptr<Menu::Panel> Menu::makePanel(std::vector<MenuItem> items, Panel* parent, int parentItem,
                                             bool filterable) {
    auto p = std::make_unique<Panel>();
    p->items = tidyItems(std::move(items));
    p->parent = parent;
    p->parentItem = parentItem;
    int count = 0;
    for (const auto& it : p->items)
        if (!it.separator) ++count;
    if (filterable && count >= kFilterAt) {
        p->filter = add<TextBox>(TextBox::Look::Search, L"Search");
        p->filter->setConfig({.maxLength = 64});
        Panel* raw = p.get();
        p->filter->onChange = [this, raw](const std::wstring&) {
            if (std::any_of(panels_.begin(), panels_.end(), [&](const auto& q) { return q.get() == raw; }))
                filterChanged(*raw);
        };
        p->filter->onKey = [this, raw](const KeyEvent& e) {
            if (!std::any_of(panels_.begin(), panels_.end(), [&](const auto& q) { return q.get() == raw; }))
                return false;
            if (e.vk == VK_DOWN || e.vk == VK_UP) {
                moveHot(e.vk == VK_DOWN ? 1 : -1);
                return true;
            }
            if (e.vk == VK_RETURN) {
                if (raw->hot >= 0) activate(*raw, raw->hot);
                return true;
            }
            return false;
        };
        p->filter->onSubmit = [this, raw](const std::wstring&) {
            if (std::any_of(panels_.begin(), panels_.end(), [&](const auto& q) { return q.get() == raw; }) && raw->hot >= 0)
                activate(*raw, raw->hot);
        };
    }
    p->zone = add<TipZone>();
    Panel* raw = p.get();
    p->zone->onMove = [this, raw](const MouseEvent& e) {
        if (std::any_of(panels_.begin(), panels_.end(), [&](const auto& q) { return q.get() == raw; }))
            onMouseMove(e);
    };
    buildRows(*p);
    return p;
}

void Menu::buildRows(Panel& p) {
    p.rows.clear();
    p.rowTop.clear();
    const std::wstring query = p.filter ? foldText(p.filter->text()) : std::wstring();
    float y = 0;
    const auto addRow = [&](int i) {
        p.rows.push_back(i);
        p.rowTop.push_back(y);
    };
    for (int i = 0; i < static_cast<int>(p.items.size()); ++i) {
        const MenuItem& m = p.items[i];
        if (m.separator && !query.empty()) continue;
        if (!query.empty()) {
            const std::wstring label = foldText(m.label);
            const std::wstring sc = foldText(m.shortcut);
            if (label.find(query) == std::wstring::npos && sc.find(query) == std::wstring::npos) continue;
        }
        if (m.pinned) continue;
        addRow(i);
        y += m.separator ? kSepH : kItemH;
    }
    for (int i = 0; i < static_cast<int>(p.items.size()); ++i) {
        const MenuItem& m = p.items[i];
        if (m.separator || !m.pinned) continue;
        addRow(i);
        y += kItemH;
    }
    p.contentH = y;
    if (p.hot >= static_cast<int>(p.rows.size()) || p.hot < 0) {
        p.hot = -1;
    } else {
        const MenuItem& m = p.items[p.rows[p.hot]];
        if (m.separator || !m.enabled) p.hot = -1;
    }
    if (p.filter && (!query.empty() || p.hot < 0)) {
        // The first real (non-pinned) match is lit while typing in the filter.
        if (p.hot < 0 || p.hot >= static_cast<int>(p.rows.size()) || p.items[p.rows[p.hot]].pinned) {
            int firstMatch = -1;
            for (int r = 0; r < static_cast<int>(p.rows.size()); ++r) {
                const MenuItem& m = p.items[p.rows[r]];
                if (!m.separator && !m.pinned && m.enabled) {
                    firstMatch = r;
                    break;
                }
            }
            if (firstMatch >= 0) p.hot = firstMatch;
        }
    }
}

void Menu::filterChanged(Panel& p) {
    closeSubmenusAbove(&p);
    buildRows(p);
    p.scroll.setBounds(0, 0);
    p.scroll.snap(0);
    requestLayout();
    invalidate();
}

void Menu::layout() {
    const gfx::Rect area = rect();
    const float clientW = area.width(), clientH = area.height();
    for (size_t i = 0; i < panels_.size(); ++i) {
        Panel& p = *panels_[i];
        const float header = p.filter ? kFilterH + kFilterGap : 0;
        const bool emptyFilter = p.filter && p.rows.empty();
        float contentW = p.filter ? 240.f : 0.f;
        for (int r = 0; r < static_cast<int>(p.rows.size()); ++r) {
            const MenuItem& m = p.items[p.rows[r]];
            if (m.separator) continue;
            gfx::Text t(m.label, gfx::type::body.withWeight(500));
            float rowW = kPadX * 2 + std::ceil(t.measure(600).w) + 14.f;
            if (!m.icon.empty() || m.checked) rowW += kIcon + kIconGap;
            if (!m.shortcut.empty()) {
                gfx::Text s(m.shortcut, gfx::type::monoMeta);
                rowW += std::ceil(s.measure(200).w) + kHintGap;
            }
            if (m.submenu) rowW += kTrail + kTrailGap;
            contentW = std::max(contentW, rowW);
        }
        const float w = p.parent ? clampf(contentW, 200.f, kMaxW) : clampf(contentW, kMinW, kMaxW);
        float body = p.contentH;
        if (emptyFilter) body = kItemH;
        if (p.parent) body = std::max(body, kMinRows * kItemH);
        const float maxBody = std::max(kItemH, clientH - 2 * kEdge - 2 * kPadY - header);
        const float viewH = p.filter && p.laidOut ? std::max(0.f, p.box.height() - 2 * kPadY - header)
                                                  : std::min(body, maxBody);
        const float h = 2 * kPadY + header + viewH;
        float x = anchor_.x, y = anchor_.y;
        if (p.parent) {
            const Panel& par = *p.parent;
            const float px = par.box.right + kSubGap;
            x = px + w <= clientW - kEdge ? px : par.box.left - kSubGap - w;
            y = par.viewTop;
            for (int r = 0; r < static_cast<int>(par.rows.size()); ++r) {
                if (par.rows[r] == p.parentItem) {
                    y = par.viewTop + par.rowTop[r] - par.scroll.value();
                    break;
                }
            }
        } else {
            if (x + w > clientW - kEdge) x = anchor_.x - w;
            if (y + h > clientH - kEdge) y = anchor_.y - h;
        }
        x = clampf(x, kEdge, std::max(kEdge, clientW - w - kEdge));
        y = clampf(y, kEdge, std::max(kEdge, clientH - h - kEdge));
        p.box = {std::round(x), std::round(y), std::round(x + w), std::round(y + h)};
        p.laidOut = true;
        p.viewTop = p.box.top + kPadY + header;
        p.view = {p.box.left, p.viewTop, p.box.right, p.box.bottom - kPadY};
        p.scroll.setBounds(0, std::max(0.f, p.contentH - p.view.height()));
        if (p.filter) p.filter->setRect(makeRect(p.box.left + kInset, p.box.top + kPadY, p.box.width() - 2 * kInset, kFilterH));
        if (p.zone) p.zone->setRect(p.view);
    }
}

gfx::Rect Menu::itemRectOf(const Panel& p, int i) const {
    if (i < 0 || i >= static_cast<int>(p.rows.size())) return {};
    const float y = p.viewTop + p.rowTop[i] - p.scroll.value();
    const float h = p.items[p.rows[i]].separator ? kSepH : kItemH;
    return {p.box.left, y, p.box.right, y + h};
}

gfx::Rect Menu::panelRect(int level) const {
    if (level < 0 || level >= static_cast<int>(panels_.size())) return {};
    return panels_[level]->box;
}

gfx::Rect Menu::itemRect(int level, int item) const {
    if (level < 0 || level >= static_cast<int>(panels_.size())) return {};
    const Panel& p = *panels_[level];
    for (int r = 0; r < static_cast<int>(p.rows.size()); ++r)
        if (p.rows[r] == item) return itemRectOf(p, r);
    return itemRectOf(p, item);
}

float Menu::scrollOffset(int level) const {
    if (level < 0 || level >= static_cast<int>(panels_.size())) return 0;
    return panels_[level]->scroll.value();
}

TextBox* Menu::filterBox(int level) const {
    if (level < 0 || level >= static_cast<int>(panels_.size())) return nullptr;
    return panels_[level]->filter;
}

int Menu::listedItems(int level) const {
    if (level < 0 || level >= static_cast<int>(panels_.size())) return 0;
    return static_cast<int>(panels_[level]->rows.size());
}

int Menu::highlighted(int level) const {
    if (level < 0 || level >= static_cast<int>(panels_.size())) return -1;
    const Panel& p = *panels_[level];
    if (p.hot < 0 || p.hot >= static_cast<int>(p.rows.size())) return -1;
    return p.rows[p.hot];
}

int Menu::depth() const { return static_cast<int>(panels_.size()); }

Menu::Panel* Menu::active() const {
    if (panels_.empty()) return nullptr;
    for (int i = static_cast<int>(panels_.size()) - 1; i >= 0; --i)
        if (panels_[i]->filter && panels_[i]->filter->focused()) return panels_[i].get();
    return panels_.back().get();
}

Menu::Panel* Menu::panelAt(gfx::Point pt) const {
    for (int i = static_cast<int>(panels_.size()) - 1; i >= 0; --i)
        if (panels_[i]->box.contains(pt)) return panels_[i].get();
    return nullptr;
}

int Menu::itemAt(const Panel& p, gfx::Point pos) const {
    if (!p.view.contains(pos)) return -1;
    const float y = pos.y - p.viewTop + p.scroll.value();
    for (int r = 0; r < static_cast<int>(p.rows.size()); ++r) {
        const float top = p.rowTop[r];
        const float h = p.items[p.rows[r]].separator ? kSepH : kItemH;
        if (y >= top && y < top + h) return r;
    }
    return -1;
}

bool Menu::usable(const Panel& p, int i) const {
    if (i < 0 || i >= static_cast<int>(p.rows.size())) return false;
    const MenuItem& m = p.items[p.rows[i]];
    return m.enabled && !m.separator;
}

void Menu::reveal(Panel& p, int i) {
    if (i < 0 || i >= static_cast<int>(p.rows.size())) return;
    const float top = p.rowTop[i];
    const float h = p.items[p.rows[i]].separator ? kSepH : kItemH;
    const float vis = p.view.height();
    const float cur = p.scroll.target();
    if (top < cur) p.scroll.glideTo(top, ScrollFeel::Glide);
    else if (top + h > cur + vis) p.scroll.glideTo(top + h - vis, ScrollFeel::Glide);
    requestLayout();
}

void Menu::setHot(Panel& p, int i) { p.hot = i; }

void Menu::moveHot(int dir) {
    Panel* p = active();
    if (!p) return;
    const int n = static_cast<int>(p->rows.size());
    if (n == 0) return;
    pendingOpen_ = {};
    if (p->hot >= 0 && p->child >= 0) pendingClose_ = {p, p->hot, frame::realNow() + overlay::duration(kHoverCloseMs)};
    int idx = p->hot;
    for (int k = 0; k < n; ++k) {
        if (idx < 0) idx = dir > 0 ? 0 : n - 1;
        else idx = (idx + dir + n) % n;
        if (usable(*p, idx)) break;
    }
    if (p->hot == idx) return;
    p->hot = idx;
    reveal(*p, idx);
    const MenuItem& m = p->items[p->rows[idx]];
    if (m.submenu) pendingOpen_ = {p, p->rows[idx], frame::realNow() + overlay::duration(kHoverOpenMs)};
    requestLayout();
    invalidate();
}

void Menu::closeSubmenusAbove(Panel* p) {
    int idx = -1;
    for (int i = 0; i < static_cast<int>(panels_.size()); ++i)
        if (panels_[i].get() == p) idx = i;
    if (idx < 0) return;
    for (int i = static_cast<int>(panels_.size()) - 1; i > idx; --i) {
        if (panels_[i]->filter) removeChild(panels_[i]->filter);
        if (panels_[i]->zone) removeChild(panels_[i]->zone);
    }
    if (idx + 1 < static_cast<int>(panels_.size())) panels_.erase(panels_.begin() + idx + 1, panels_.end());
    p->child = -1;
    pendingOpen_ = {};
    pendingClose_ = {};
    requestLayout();
}

void Menu::openSubmenu(Panel& p, int item, bool fromKeyboard) {
    if (item < 0 || item >= static_cast<int>(p.items.size())) return;
    const MenuItem& m = p.items[item];
    if (!m.enabled || !m.submenu) return;
    int level = -1;
    for (int i = 0; i < static_cast<int>(panels_.size()); ++i)
        if (panels_[i].get() == &p) level = i;
    if (level < 0) return;
    if (p.child >= 0 && panels_.size() > static_cast<size_t>(level + 1)) {
        Panel* c = panels_[level + 1].get();
        if (c->parentItem == item) return;
    }
    closeSubmenusAbove(&p);
    std::vector<MenuItem> sub = m.submenu();
    auto child = makePanel(std::move(sub), &p, item, m.filterable);
    Panel* cp = child.get();
    buildRows(*cp);
    if (fromKeyboard) {
        for (int r = 0; r < static_cast<int>(cp->rows.size()); ++r)
            if (usable(*cp, r)) {
                cp->hot = r;
                break;
            }
    }
    cp->open.to(1, overlay::duration(kSubOpenMs), Ease::Decelerate);
    panels_.push_back(std::move(child));
    p.child = level + 1;
    if (cp->filter) {
        if (Window* w = window()) w->setFocus(cp->filter);
    }
    requestLayout();
    invalidate();
}

void Menu::activate(Panel& p, int row) {
    if (row < 0 || row >= static_cast<int>(p.rows.size())) return;
    const int itemIndex = p.rows[row];
    MenuItem& m = p.items[itemIndex];
    if (!m.enabled || m.separator) return;
    if (m.submenu) {
        openSubmenu(p, itemIndex, true);
        return;
    }
    auto action = m.action;
    const bool keep = m.keepOpen;
    if (!keep) close();
    if (action) action();
}

bool Menu::typeAhead(const KeyEvent& e) {
    if (e.ctrl || e.alt) return false;
    Panel* p = active();
    if (!p || (p->filter && p->filter->focused())) return false;
    wchar_t ch = 0;
    if (e.vk >= 'A' && e.vk <= 'Z') ch = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(e.vk)));
    else if (e.vk >= '0' && e.vk <= '9') ch = static_cast<wchar_t>(e.vk);
    else return false;
    const double now = frame::realNow();
    if (typed_.empty() || now - typedAt_ > kTypeAheadMs) typed_.clear();
    if (typed_.size() == 1 && typed_[0] == ch) {
        // Repeating one letter cycles to the next item that starts with it.
    } else {
        typed_.push_back(ch);
    }
    typedAt_ = now;
    const int n = static_cast<int>(p->rows.size());
    if (n == 0) return true;
    const int start = p->hot < 0 ? 0 : (p->hot + 1) % n;
    for (int k = 0; k < n; ++k) {
        const int r = (start + k) % n;
        const MenuItem& m = p->items[p->rows[r]];
        if (m.separator || !m.enabled) continue;
        if (foldText(m.label).rfind(typed_, 0) == 0) {
            p->hot = r;
            reveal(*p, r);
            requestLayout();
            invalidate();
            break;
        }
    }
    return true;
}

bool Menu::onKeyDown(const KeyEvent& e) {
    if (closing_) return true;
    Panel* p = active();
    if (e.vk == VK_ESCAPE) {
        if (panels_.size() > 1) {
            Panel* par = panels_[panels_.size() - 2].get();
            const int pi = panels_.back()->parentItem;
            closeSubmenusAbove(par);
            par->hot = -1;
            for (int r = 0; r < static_cast<int>(par->rows.size()); ++r)
                if (par->rows[r] == pi) par->hot = r;
            invalidate();
        } else {
            close();
        }
        return true;
    }
    if (e.vk == VK_TAB) {
        moveHot(e.shift ? -1 : 1);
        return true;
    }
    if (e.vk == VK_LEFT && panels_.size() > 1) {
        Panel* top = panels_.back().get();
        Panel* par = top->parent;
        if (par) {
            const int pi = top->parentItem;
            closeSubmenusAbove(par);
            for (int r = 0; r < static_cast<int>(par->rows.size()); ++r)
                if (par->rows[r] == pi) par->hot = r;
            reveal(*par, par->hot);
            invalidate();
        }
        return true;
    }
    if (e.vk == VK_RIGHT) {
        if (p && p->hot >= 0) {
            const int idx = p->rows[p->hot];
            if (p->items[idx].submenu && p->items[idx].enabled) openSubmenu(*p, idx, true);
        }
        return true;
    }
    if (e.vk == VK_HOME || e.vk == VK_END) {
        if (!p || p->rows.empty()) return true;
        p->hot = -1;
        int step = e.vk == VK_HOME ? 1 : -1;
        moveHot(step);
        return true;
    }
    if (e.vk == VK_UP || e.vk == VK_DOWN) {
        moveHot(e.vk == VK_DOWN ? 1 : -1);
        return true;
    }
    if (e.vk == VK_RETURN) {
        if (p && p->hot >= 0) activate(*p, p->hot);
        return true;
    }
    if (e.vk == VK_SPACE && p && p->filter && p->filter->focused()) return false;
    return typeAhead(e);
}

bool Menu::onWheel(float dy, float, const MouseEvent&) {
    Panel* p = active();
    if (!p) return true;
    if (p->scroll.wheel(dy, kItemH * 2, p->view.height())) {
        requestLayout();
        invalidate();
    }
    return true;
}

void Menu::onMouseMove(const MouseEvent& e) {
    const gfx::Point pos = e.pos;
    Panel* p = panelAt(pos);
    if (!p) return;
    if (pendingClose_.panel && pendingClose_.panel != p && p->parent != pendingClose_.panel) pendingClose_ = {};
    if (pendingClose_.panel == p && pendingOpen_.panel == nullptr) {
        // Pointer stayed in the same panel: cancel a pending submenu close.
        if (p->child >= 0 && itemAt(*p, pos) == p->hot) pendingClose_ = {};
    }
    const int row = itemAt(*p, pos);
    if (row == p->hot) return;
    if (p->hot >= 0 && p->child >= 0) pendingClose_ = {p, p->hot, frame::realNow() + overlay::duration(kHoverCloseMs)};
    pendingOpen_ = {};
    p->hot = row;
    if (row >= 0) {
        const MenuItem& m = p->items[p->rows[row]];
        if (m.submenu && m.enabled) pendingOpen_ = {p, p->rows[row], frame::realNow() + overlay::duration(kHoverOpenMs)};
    }
    reveal(*p, row);
    requestLayout();
    invalidate();
}

void Menu::onMouseLeave() {}

bool Menu::onMouseDown(const MouseEvent& e) {
    if (closing_) return true;
    Panel* p = panelAt(e.pos);
    if (!p) {
        close();
        return true;
    }
    if (p->filter && p->filter->rect().contains(e.pos)) return true;
    const int row = itemAt(*p, e.pos);
    if (row < 0) return true;
    const MenuItem& m = p->items[p->rows[row]];
    if (m.separator || !m.enabled) return true;
    p->hot = row;
    if (m.submenu) openSubmenu(*p, p->rows[row], false);
    return true;
}

void Menu::onMouseUp(const MouseEvent& e) {
    if (closing_) return;
    Panel* p = panelAt(e.pos);
    if (!p) return;
    if (p->filter && p->filter->rect().contains(e.pos)) return;
    const int row = itemAt(*p, e.pos);
    if (row < 0) return;
    const MenuItem& m = p->items[p->rows[row]];
    if (m.separator || m.submenu || !m.enabled) return;
    activate(*p, row);
}

Widget* Menu::hitTest(gfx::Point pos) {
    for (int i = static_cast<int>(panels_.size()) - 1; i >= 0; --i) {
        Panel& p = *panels_[i];
        if (p.filter && p.filter->rect().contains(pos)) return p.filter;
        if (p.box.contains(pos)) {
            const int row = itemAt(p, pos);
            if (row >= 0) {
                const MenuItem& m = p.items[p.rows[row]];
                if (!m.separator && !m.enabled && !m.tooltip.empty() && p.zone) {
                    p.zone->tipText = m.tooltip;
                    p.zone->setRect(itemRectOf(p, row));
                    return p.zone;
                }
            }
            return this;
        }
    }
    return rect().contains(pos) ? this : nullptr;
}

bool Menu::exiting() const { return closing_ && exit_.running(); }

void Menu::replaceItems(std::vector<MenuItem> items) {
    if (panels_.empty()) return;
    closeSubmenusAbove(panels_[0].get());
    Panel& p = *panels_[0];
    p.items = tidyItems(std::move(items));
    if (p.filter) {
        p.filter->setText(L"", false);
        const int count = static_cast<int>(std::count_if(p.items.begin(), p.items.end(),
                                                         [](const MenuItem& m) { return !m.separator; }));
        if (count == 0) {
            // Keep the filter widget allocated; nothing to search.
        }
    }
    buildRows(p);
    requestLayout();
    invalidate();
}

void Menu::close() {
    if (closing_) return;
    closing_ = true;
    pendingOpen_ = {};
    pendingClose_ = {};
    exit_.snap(0);
    exit_.to(1, overlay::duration(kCloseMs), Ease::Decelerate);
    if (onClosed) {
        auto cb = std::move(onClosed);
        cb();
    }
    if (Window* w = window()) w->removeOverlay(this);
}

void Menu::runTimers() {
    if (closing_) return;
    const double now = frame::realNow();
    if (pendingOpen_.panel) {
        if (now < pendingOpen_.at) {
            if (Window* w = window()) w->invalidateAfter(pendingOpen_.at - now + 1);
        } else {
            Pending o = pendingOpen_;
            pendingOpen_ = {};
            if (o.panel->hot >= 0 && o.panel->hot < static_cast<int>(o.panel->rows.size())) {
                const int item = o.panel->rows[o.panel->hot];
                if (o.panel->items[item].submenu && o.panel->items[item].enabled)
                    openSubmenu(*o.panel, item, false);
            }
        }
    }
    if (pendingClose_.panel && !pendingOpen_.panel) {
        if (now < pendingClose_.at) {
            if (Window* w = window()) w->invalidateAfter(pendingClose_.at - now + 1);
        } else {
            Pending c = pendingClose_;
            pendingClose_ = {};
            if (c.panel->child >= 0) {
                closeSubmenusAbove(c.panel);
                invalidate();
            }
        }
    }
}

void Menu::prepareBackdrop(Canvas& c, Window& w) {
    if (panels_.empty()) {
        material_.release();
        return;
    }
    gfx::Rect area{};
    bool first = true;
    for (const auto& pp : panels_) {
        area = first ? pp->box : Rect{std::min(area.left, pp->box.left), std::min(area.top, pp->box.top),
                                      std::max(area.right, pp->box.right), std::max(area.bottom, pp->box.bottom)};
        first = false;
    }
    material_.capture(c, w, area, overlay::surfaceColor(overlay::Elevation::Menu));
}

void Menu::paint(Canvas& c) {
    runTimers();
    if (panels_.empty()) return;
    const auto& col = colors();
    const float exitA = closing_ ? 1.f - static_cast<float>(exit_.value()) : 1.f;
    if (closing_ && exitA <= 0.001f) return;
    for (size_t i = 0; i < panels_.size(); ++i) {
        Panel& p = *panels_[i];
        const float o = p.open.value();
        const float alpha = exitA * o;
        if (alpha <= 0.001f) continue;
        const gfx::Rect body = p.box;
        const float scale = 0.96f + 0.04f * ease(Ease::Decelerate, o);
        const gfx::Point origin{body.left, body.top};
        c.pushOpacity(body.inset(-24), alpha);
        c.pushScale(scale, origin);
        paintOverlaySurface(c, body, overlay::Elevation::Menu, &material_);
        if (p.filter) p.filter->paint(c);
        if (p.filter && !p.rows.empty()) {
            const float sy = p.box.top + kPadY + kFilterH + kFilterGap * 0.5f;
            c.hline(p.box.left + kInset, p.box.right - kInset, sy, col.hairDefault);
        }
        if (p.rows.empty() && p.filter) {
            c.text(ot::core::trW(L"No results"), gfx::type::secondary, makeRect(p.view.left + kPadX, p.view.top, p.view.width() - 2 * kPadX, kItemH),
                   col.fgTertiary, gfx::VAlign::Center);
        } else {
            c.pushClip(p.view);
            c.pushTransform(0, -p.scroll.value());
            for (int r = 0; r < static_cast<int>(p.rows.size()); ++r) {
                const MenuItem& m = p.items[p.rows[r]];
                const float rowY = p.viewTop + p.rowTop[r];
                if (m.separator) {
                    c.hline(p.box.left + kPadX, p.box.right - kPadX, rowY + kSepH * 0.5f, col.hairDefault);
                    continue;
                }
                const gfx::Rect row{p.box.left, rowY, p.box.right, rowY + kItemH};
                if (p.hot == r && m.enabled) c.fillRounded(row.inset(2), 8, accent().base.mulAlpha(0.14f));
                const Color fg = !m.enabled ? col.fgDisabled : m.destructive ? col.error : col.fgPrimary;
                float lx = p.box.left + kPadX;
                if (!m.icon.empty() || m.checked) {
                    const gfx::Rect ir{lx, rowY + (kItemH - kIcon) * 0.5f, lx + kIcon, rowY + (kItemH + kIcon) * 0.5f};
                    if (m.checked) c.icon("check", ir, accent().base);
                    else c.icon(m.icon, ir, m.enabled ? col.fgSecondary : col.fgDisabled);
                    lx += kIcon + kIconGap;
                }
                float rx = p.box.right - kPadX;
                if (m.submenu) {
                    const gfx::Rect cr{rx - kTrail, rowY + (kItemH - kTrail) * 0.5f, rx, rowY + (kItemH + kTrail) * 0.5f};
                    c.icon("chevron-right", cr, m.enabled ? col.fgSecondary : col.fgDisabled);
                    rx -= kTrail + kTrailGap;
                } else if (!m.shortcut.empty()) {
                    gfx::Text sc(m.shortcut, gfx::type::monoMeta);
                    const float sw = std::ceil(sc.measure(200).w);
                    c.text(sc, makeRect(rx - sw, rowY, sw, kItemH), m.enabled ? col.fgTertiary : col.fgDisabled,
                           gfx::VAlign::Center);
                    rx -= sw + kHintGap;
                }
                c.text(m.label, gfx::type::body.withWeight(500), makeRect(lx, rowY, std::max(0.f, rx - lx), kItemH),
                       fg, gfx::VAlign::Center);
            }
            c.popTransform();
            c.popClip();
        }
        c.popTransform();
        c.popLayer();
    }
    if (closing_) frame::requestNext();
    if (pendingOpen_.panel || pendingClose_.panel) frame::requestNext();
}

// --- Toasts -------------------------------------------------------------------------------------

Toasts* Toasts::hostOf(Window* w) { return w ? w->findOverlay<Toasts>() : nullptr; }

void Toasts::show(Window* window, std::wstring message, ToastSeverity kind, std::wstring actionLabel,
                  std::function<void()> action) {
    if (!window) return;
    Toasts* host = hostOf(window);
    if (!host) {
        auto owned = std::make_unique<Toasts>();
        host = owned.get();
        window->pushOverlay(std::move(owned), false);
    }
    Toast t;
    gfx::TextOptions wrap;
    wrap.wrap = true;
    wrap.maxLines = 3;
    t.text = gfx::Text(std::move(message), gfx::type::body.withWeight(500));
    t.text.setOptions(wrap);
    t.action = gfx::Text(std::move(actionLabel), gfx::type::body.withWeight(600));
    t.onAction = std::move(action);
    t.kind = kind;
    t.shownAt = frame::realNow();
    t.lift.snap(0);
    t.lift.to(1, overlay::duration(kToastIn), Ease::Decelerate);
    t.alpha = 0;
    int live = 0;
    for (const auto& q : host->toasts_)
        if (!q.dismissed) ++live;
    if (live >= kMaxToasts) {
        for (auto& q : host->toasts_) {
            if (!q.dismissed) {
                q.dismissed = true;
                q.dismissedAt = t.shownAt;
                q.lift.to(0, overlay::duration(kToastOut), Ease::Accelerate);
                break;
            }
        }
    }
    host->toasts_.push_back(std::move(t));
    host->updatedAt_ = -1;
    host->requestLayout();
    host->invalidate();
    if (Window* w = host->window()) w->invalidateAfter(kToastLife + 50);
}

Toasts::~Toasts() = default;

void Toasts::prepareBackdrop(Canvas& c, Window& w) {
    update();
    gfx::Rect area{};
    bool first = true;
    for (const auto& t : toasts_) {
        if (t.rect.empty() || t.alpha <= 0.001f) continue;
        area = first ? t.rect : Rect{std::min(area.left, t.rect.left), std::min(area.top, t.rect.top),
                                     std::max(area.right, t.rect.right), std::max(area.bottom, t.rect.bottom)};
        first = false;
    }
    if (first) material_.release();
    else material_.capture(c, w, area, overlay::surfaceColor(overlay::Elevation::Toast));
}

void Toasts::update() {
    const double now = frame::realNow();
    if (updatedAt_ == now) return;
    updatedAt_ = now;
    const gfx::Rect r = rect();
    const float w = std::min(kToastW, r.width() - 32);
    float bottom = r.bottom - bottomInset;
    bool animating = false;
    for (auto it = toasts_.rbegin(); it != toasts_.rend(); ++it) {
        Toast& t = *it;
        if (t.dismissed) {
            // Dismissal time is fixed at the life expiry, so the exit uses the toast's remaining time.
        }
        if (!t.dismissed && now - t.shownAt >= kToastLife) {
            t.dismissed = true;
            t.dismissedAt = t.shownAt + kToastLife;
            t.lift.to(0, overlay::duration(kToastOut), Ease::Accelerate);
        }
        const float actionW = t.action.empty() ? 0.f : std::ceil(t.action.measure(200).w) + 24.f;
        const float textW = std::max(40.f, w - 2 * kToastPadX - 28 - actionW);
        const gfx::Size m = t.text.measure(textW);
        t.h = std::max(kToastMinH, m.h + 26);
        const float progress = t.lift.value();
        if (t.lift.running()) animating = true;
        const float slide = (1.f - progress) * 16.f;
        const gfx::Rect box{std::round(r.left + (r.width() - w) * 0.5f), std::round(bottom - t.h + slide),
                            std::round(r.left + (r.width() + w) * 0.5f), std::round(bottom + slide)};
        t.rect = box;
        if (t.dismissed) {
            const double d = std::max(1.0, overlay::duration(kToastOut));
            t.alpha = clampf(progress, 0.f, 1.f);
            if (progress <= 0.001f && now - t.dismissedAt >= d) t.alpha = 0;
        } else {
            t.alpha = clampf(progress, 0.f, 1.f);
        }
        bottom -= t.h + kToastGap;
    }
    // Erase finished toasts.
    std::erase_if(toasts_, [&](Toast& t) {
        const double d = std::max(1.0, overlay::duration(kToastOut));
        return t.dismissed && t.lift.value() <= 0.001f && now - t.dismissedAt >= d;
    });
    if (animating || !toasts_.empty()) {
        frame::requestNext();
        if (Window* wnd = window()) wnd->invalidateAfter(animating ? 16 : 100);
    }
}

void Toasts::paint(Canvas& c) {
    update();
    if (toasts_.empty()) {
        material_.release();
        return;
    }
    const auto& col = colors();
    const double now = frame::realNow();
    for (const auto& t : toasts_) {
        if (t.rect.empty() || t.alpha <= 0.001f) continue;
        const gfx::Rect r = t.rect;
        c.pushOpacity(r.inset(-16), t.alpha);
        paintOverlaySurface(c, r, overlay::Elevation::Toast, &material_);
        const gfx::Rect ir{r.left + kToastPadX, r.top + 20, r.left + kToastPadX + 16, r.top + 36};
        std::string_view icon = "info";
        Color iconColor = accent().base;
        switch (t.kind) {
        case ToastSeverity::Success: icon = "check"; iconColor = col.success; break;
        case ToastSeverity::Warning: icon = "warning"; iconColor = col.warning; break;
        case ToastSeverity::Error: icon = "error"; iconColor = col.error; break;
        case ToastSeverity::Info: break;
        }
        c.icon(icon, ir, iconColor);
        const float actionW = t.action.empty() ? 0.f : std::ceil(t.action.measure(200).w) + 24.f;
        const float textX = ir.right + 12;
        const gfx::Rect tr{textX, r.top + 12, std::max(textX + 40, r.right - kToastPadX - actionW), r.bottom - 12};
        c.text(t.text, tr, col.fgPrimary, gfx::VAlign::Top);
        if (!t.action.empty()) {
            const float aw = std::ceil(t.action.measure(200).w);
            const gfx::Rect ar{r.right - kToastPadX - aw, r.top, r.right - kToastPadX, r.bottom};
            c.text(t.action, ar, accent().base, gfx::VAlign::Center);
        }
        if (!t.dismissed) {
            const float prog = clampf(static_cast<float>((now - t.shownAt) / kToastLife), 0.f, 1.f);
            c.pushRoundedClip(r, overlay::radius());
            c.fillRect({r.left, r.bottom - 2, r.left + r.width() * (1.f - prog), r.bottom}, accent().base);
            c.popRoundedClip();
        }
        c.popLayer();
    }
}

Widget* Toasts::hitTest(gfx::Point p) {
    update();
    for (int i = static_cast<int>(toasts_.size()) - 1; i >= 0; --i) {
        const Toast& t = toasts_[i];
        if (t.dismissed || t.rect.empty() || t.action.empty()) continue;
        if (p.x >= t.rect.right - 160 && t.rect.contains(p)) return this;
    }
    return nullptr;
}

bool Toasts::onMouseDown(const MouseEvent& e) {
    // The action button handles presses; the rest of the toast is transparent.
    for (int i = static_cast<int>(toasts_.size()) - 1; i >= 0; --i) {
        const Toast& t = toasts_[i];
        if (!t.dismissed && !t.rect.empty() && !t.action.empty() && e.pos.x >= t.rect.right - 160 && t.rect.contains(e.pos))
            return true;
    }
    return false;
}

void Toasts::onMouseUp(const MouseEvent& e) {
    update();
    const double now = frame::realNow();
    for (int i = static_cast<int>(toasts_.size()) - 1; i >= 0; --i) {
        Toast& t = toasts_[i];
        if (t.dismissed || t.rect.empty()) continue;
        if (t.rect.contains(e.pos) && !t.action.empty()) {
            auto cb = t.onAction;
            t.dismissed = true;
            t.dismissedAt = now;
            t.lift.to(0, overlay::duration(kToastOut), Ease::Accelerate);
            if (cb) cb();
            invalidate();
            return;
        }
    }
}

// --- Dialog -------------------------------------------------------------------------------------

Dialog* Dialog::open(Window* window, std::wstring title, std::wstring body, float width) {
    if (!window) return nullptr;
    auto owned = std::make_unique<Dialog>(std::move(title), std::move(body), width);
    Dialog* dialog = static_cast<Dialog*>(window->pushOverlay(std::move(owned), true));
    dialog->open_.to(1, overlay::duration(160), Ease::Decelerate);
    dialog->requestLayout();
    return dialog;
}

void Dialog::confirm(Window* window, std::wstring title, std::wstring body, std::wstring okLabel,
                     std::function<void()> onOk, bool destructive) {
    Dialog* d = open(window, std::move(title), std::move(body));
    if (!d) return;
    d->addButton(L"Cancel", ButtonKind::Ghost, [] {});
    d->addButton(std::move(okLabel), ButtonKind::Primary, std::move(onOk), true, destructive);
    if (Window* w = d->window()) w->flushDeferred();
}

Dialog::Dialog(std::wstring title, std::wstring body, float width) : width_(width) {
    title_ = add<Label>(std::move(title), gfx::type::title, Tone::Primary);
    title_->setWrap(true);
    text_ = add<Label>(std::move(body), gfx::type::secondary, Tone::Secondary);
    text_->setWrap(true);
    body_ = add<Column>(8.f);
}

Button* Dialog::addButton(std::wstring label, ButtonKind kind, std::function<void()> onClick, bool closes,
                          bool destructive) {
    Button* b = add<Button>(kind, std::move(label));
    b->focusable = true;
    if (destructive) b->setDestructive(true);
    auto cb = std::move(onClick);
    b->onClick = [this, cb = std::move(cb), closes]() {
        if (closes) close();
        if (cb) cb();
    };
    buttons_.push_back(b);
    return b;
}

Button* Dialog::addLeadingButton(std::wstring label, ButtonKind kind, std::function<void()> onClick, bool closes) {
    Button* b = addButton(std::move(label), kind, std::move(onClick), closes, false);
    buttons_.erase(std::find(buttons_.begin(), buttons_.end(), b));
    leading_.push_back(b);
    return b;
}

void Dialog::close() {
    if (closing_) return;
    closing_ = true;
    exit_.snap(0);
    exit_.to(1, overlay::duration(120), Ease::Accelerate);
    if (onClosed) {
        auto cb = std::move(onClosed);
        cb();
    }
    if (Window* w = window()) w->removeOverlay(this);
}

void Dialog::layout() {
    const gfx::Rect r = rect();
    const float pad = 28;
    const float w = std::min(width_, std::max(280.f, r.width() - 32));
    const float inner = w - 2 * pad;
    const float titleH = title_->preferredHeight(inner);
    const bool hasText = !text_->text().empty();
    const float textH = hasText ? text_->preferredHeight(inner) : 0.f;
    const float bodyH = body_ ? body_->preferredHeight(inner) : 0.f;
    const float footerH = 40;
    const float h = pad + titleH + (hasText ? 8 + textH : 0) + (bodyH > 0 ? 8 + bodyH : 0) + 20 + footerH + pad;
    panel_ = {std::round(r.cx() - w * 0.5f), std::round(r.cy() - h * 0.5f),
              std::round(r.cx() + w * 0.5f), std::round(r.cy() + h * 0.5f)};
    float y = panel_.top + pad;
    title_->setRect({panel_.left + pad, y, panel_.right - pad, y + titleH});
    y += titleH;
    text_->setVisible(hasText);
    if (hasText) {
        y += 8;
        text_->setRect({panel_.left + pad, y, panel_.right - pad, y + textH});
        y += textH;
    }
    if (body_) {
        body_->setVisible(bodyH > 0);
        if (bodyH > 0) {
            y += 8;
            body_->setRect({panel_.left + pad, y, panel_.right - pad, y + bodyH});
            y += bodyH;
        }
    }
    const float by = panel_.bottom - pad - footerH;
    float bx = panel_.right - pad;
    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
        Button* b = *it;
        const float bw = std::max(88.f, b->naturalWidth());
        bx -= bw;
        b->setRect({bx, by, bx + bw, by + footerH});
        bx -= 8;
    }
    bx = panel_.left + pad;
    for (Button* b : leading_) {
        const float bw = std::max(88.f, b->naturalWidth());
        b->setRect({bx, by, bx + bw, by + footerH});
        bx += bw + 8;
    }
}

void Dialog::prepareBackdrop(Canvas& c, Window& w) {
    if (panel_.empty()) return;
    material_.capture(c, w, panel_, overlay::surfaceColor(overlay::Elevation::Dialog));
}

Button* Dialog::defaultButton() const {
    auto usable = [](const Button* b) { return b->visible() && b->enabled() && !b->destructive(); };
    // Destructive confirm: Enter dismisses/cancels via a non-destructive button instead of confirming.
    for (Button* b : buttons_)
        if (b->destructive()) {
            for (Button* alt : buttons_)
                if (usable(alt)) return alt;
            return nullptr;
        }
    for (Button* b : buttons_)
        if (b->kind() == ButtonKind::Primary && usable(b)) return b;
    for (Button* b : buttons_)
        if (usable(b)) return b;
    return nullptr;
}

Widget* Dialog::initialFocus(Widget* first) {
    if (Button* d = defaultButton()) return d;
    return first;
}

bool Dialog::onKeyDown(const KeyEvent& e) {
    if (closing_) return true;
    if (e.vk == VK_ESCAPE) {
        close();
        return true;
    }
    if (e.vk == VK_RETURN && !e.ctrl && !e.alt) {
        if (e.repeat) return true;
        if (Button* d = defaultButton(); d && d->enabled() && d->onClick) {
            auto click = d->onClick;
            click();
            return true;
        }
    }
    return false;
}

bool Dialog::onMouseDown(const MouseEvent& e) {
    if (!panel_.contains(e.pos)) close();
    return true;
}

void Dialog::paint(Canvas& c) {
    if (closing_ && exit_.value() >= 1) return;
    const auto& col = colors();
    const float t = open_.value();
    const float x = closing_ ? exit_.value() : 0.f;
    const float scrim = (closing_ ? 1.f - x : static_cast<float>(ease(Ease::Decelerate, t)));
    const gfx::Rect all = rect();
    c.fillRect(all, col.scrim.mulAlpha(scrim));
    const float eased = closing_ ? 1.f - static_cast<float>(ease(Ease::Accelerate, x))
                                 : static_cast<float>(ease(Ease::Decelerate, t));
    const float scale = 0.95f + 0.05f * eased;
    const float dy = (1.f - eased) * 8.f;
    const float alpha = closing_ ? 1.f - x : std::min(1.f, t * 2.f);
    if (alpha > 0.001f) {
        c.pushOpacity(panel_.inset(-24), alpha);
        c.pushScale(scale, {panel_.cx(), panel_.cy()});
        c.pushTransform(0, dy);
        paintOverlaySurface(c, panel_, overlay::Elevation::Dialog, &material_);
        title_->paint(c);
        if (text_->visible()) text_->paint(c);
        if (body_ && body_->visible()) body_->paint(c);
        for (Button* b : buttons_) b->paint(c);
        for (Button* b : leading_) b->paint(c);
        c.popTransform();
        c.popTransform();
        c.popLayer();
    }
    if (closing_ || open_.running() || t < 1.f) frame::requestNext();
}

} // namespace ot::ui
