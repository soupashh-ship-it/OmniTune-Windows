#include "ui/LibraryView.h"

#include "core/Util.h"
#include "core/Fuzzy.h"
#include "core/Wave3BHelpers.h"
#include "ui/Layout.h"
#include "ui/Popups.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <cmath>
#include <climits>
#include <unordered_set>

namespace ot::ui {
namespace {
Rect box(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }
float finiteWidth(float w) { return std::isfinite(w) ? (std::clamp)(w, 0.f, 1000000.f) : 0.f; }
std::wstring fold(std::wstring_view s) { return core::toWide(core::foldForSearch(core::toUtf8(s))); }

std::string collation(std::wstring_view s, std::wstring_view locale) {
    if (s.empty() || s.size() > 100000) return {};
    const std::wstring loc(locale);
    const wchar_t* name = loc.empty() ? LOCALE_NAME_USER_DEFAULT : loc.c_str();
    for (DWORD flags : {DWORD{LCMAP_SORTKEY | LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS},
                        DWORD{LCMAP_SORTKEY | LINGUISTIC_IGNORECASE}}) {
        const int n = ::LCMapStringEx(name, flags, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr, 0);
        if (n <= 0) continue;
        std::string key(static_cast<size_t>(n), '\0');
        if (::LCMapStringEx(name, flags, s.data(), static_cast<int>(s.size()),
                            reinterpret_cast<LPWSTR>(key.data()), n, nullptr, nullptr, 0)) return key;
    }
    return core::toUtf8(fold(s));
}

int score(std::wstring_view q, std::wstring_view name, std::wstring_view all) {
    const int primary = core::fuzzyScore(q, name);
    const int secondary = all.empty() ? -1 : core::fuzzyScore(q, all);
    const int best = (std::max)(primary, secondary < 0 ? -1 : secondary - 150);
    return best >= (q.size() <= 2 ? 700 : 200) ? best : -1;
}
}

std::vector<uint32_t> libraryOrder(const std::vector<LibraryCell>& cells, LibrarySort sort,
                                   std::wstring_view filter, std::wstring_view locale) {
    if (cells.size() > static_cast<size_t>(INT_MAX) || filter.size() > 4096) return {};
    const auto parsed = core::parseLibraryFilterQuery(filter);
    const std::wstring q = fold(parsed.freeText);
    const bool alpha = sort == LibrarySort::Alpha || sort == LibrarySort::Creator;
    struct Key { uint32_t index; int score; std::string folder, name, creator; };
    std::vector<Key> keys;
    keys.reserve(cells.size());
    for (size_t i = 0; i < cells.size(); ++i) {
        const auto& c = cells[i];
        if (!parsed.genreTags.empty()) {
            const std::wstring genreSource = c.genre.empty() ? (c.meta + L" " + c.gridSubtitle + L" " + c.title) : c.genre;
            if (!core::matchesGenreTags(parsed.genreTags, genreSource)) continue;
        }
        int rank = 0;
        if (!q.empty()) {
            const auto name = fold(c.title), creator = fold(c.creator);
            rank = score(q, name, creator.empty() ? name : name + L" " + creator);
            if (rank < 0) continue;
        }
        keys.push_back({static_cast<uint32_t>(i), rank, c.folderName.empty() ? std::string{} : collation(c.folderName, locale),
                        alpha ? collation(c.title, locale) : std::string{},
                        sort == LibrarySort::Creator ? collation(c.creator, locale) : std::string{}});
    }
    std::stable_sort(keys.begin(), keys.end(), [&](const Key& a, const Key& b) {
        const auto& x = cells[a.index]; const auto& y = cells[b.index];
        if (!q.empty() && a.score != b.score) return a.score > b.score;
        if (x.pinned != y.pinned) return x.pinned;
        if (x.pinned && y.pinned) return false;
        if (a.folder.empty() != b.folder.empty()) return !a.folder.empty();
        if (a.folder != b.folder) return a.folder < b.folder;
        if (sort == LibrarySort::Recents || sort == LibrarySort::Added) {
            const auto tx = sort == LibrarySort::Recents ? x.recent : x.added;
            const auto ty = sort == LibrarySort::Recents ? y.recent : y.added;
            return (tx > 0 ? tx : 0) > (ty > 0 ? ty : 0);
        }
        if (sort == LibrarySort::Creator) {
            if (a.creator.empty() != b.creator.empty()) return !a.creator.empty();
            if (a.creator != b.creator) return a.creator < b.creator;
            if (x.released.empty() != y.released.empty()) return !x.released.empty();
            if (x.released != y.released) return x.released < y.released;
        }
        return a.name < b.name;
    });
    std::vector<uint32_t> out;
    out.reserve(keys.size());
    for (const auto& k : keys) out.push_back(k.index);
    return out;
}

int LibraryGeometry::columns(float width, float minimum) {
    const double w = finiteWidth(width), m = std::isfinite(minimum) ? (std::max)(1.f, minimum) : minCell;
    return static_cast<int>((std::clamp)((w + gap) / (m + gap), 1.0, 100000.0));
}
float LibraryGeometry::cellWidth(float width, float minimum) {
    const int n = columns(width, minimum);
    return (std::max)(0.f, (finiteWidth(width) - gap * (n - 1)) / n);
}
float LibraryGeometry::gridHeight(float width, float minimum) { return cellWidth(width, minimum) + captionHeight; }

void LibraryCardPainter::paint(Canvas& c, uint32_t index, const LibraryCell& cell, Rect r, bool list,
                               bool compact, float hover, bool current, bool playing) {
    const auto& col = colors(); const auto& acc = accent();
    const float artSize = compact ? LibraryGeometry::compactArt : LibraryGeometry::art;
    const Rect art = list ? box(r.left + 8, r.cy() - artSize / 2, artSize, artSize)
                          : box(r.left, r.top, r.width(), r.width());
    if (list && hover > 0) c.fillRounded(r, radii().surface, col.overlayHover.mulAlpha(hover));
    if (cell.context == "create-blend") {
        c.fillRounded(art, radii().art, col.bgOverlay);
        c.renderer().fillHorizontalGradient(art, Color::lerp(col.bgOverlay, acc.base, 0.08f), col.bgRaised,
                                            radii().art);
        const Rect frame = art.inset(5);
        for (float x = frame.left + 6; x < frame.right - 2; x += 12) {
            c.line({x, frame.top}, {std::min(x + 6, frame.right), frame.top}, col.hairStrong);
            c.line({x, frame.bottom}, {std::min(x + 6, frame.right), frame.bottom}, col.hairStrong);
        }
        for (float y = frame.top + 6; y < frame.bottom - 2; y += 12) {
            c.line({frame.left, y}, {frame.left, std::min(y + 6, frame.bottom)}, col.hairStrong);
            c.line({frame.right, y}, {frame.right, std::min(y + 6, frame.bottom)}, col.hairStrong);
        }
        c.strokeCircle({art.cx(), art.cy()}, 22, acc.base.withAlpha(0.24f));
        c.icon("plus", box(art.cx() - 11, art.cy() - 11, 22, 22), acc.base);
    } else if (cell.likedTile && cell.cover.empty()) {
        c.fillRounded(art, cell.circle ? art.width() / 2 : radii().art, acc.base);
        const float s = (std::max)(12.f, art.width() * 0.3f);
        c.icon("heart-filled", box(art.cx() - s / 2, art.cy() - s / 2, s, s), acc.onAccent);
    } else if (cell.cover.empty() || !c.renderer().drawCachedCover(cell.cover, art, 1, cell.circle ? art.width() / 2 : radii().art)) {
        c.fillRounded(art, cell.circle ? art.width() / 2 : radii().art, col.bgRaised);
        const float s = (std::min)(24.f, art.width() * 0.4f);
        c.icon(cell.icon.empty() ? "playlist" : cell.icon, box(art.cx() - s / 2, art.cy() - s / 2, s, s), col.fgSecondary);
    }
    if (!list && !cell.badge.empty() && !cell.circle) {
        gfx::Text badgeText(cell.badge, gfx::type::monoBadge);
        const float bw = (std::min)(art.width() - 16.f, badgeText.measure().w + 14.f);
        const Rect br = box(art.left + 8.f, art.top + 8.f, bw, 20.f);
        c.fillRounded(br, radii().badge, acc.base);
        c.text(badgeText, box(br.left + 7.f, br.top, bw - 14.f, br.height()), acc.onAccent, gfx::VAlign::Center);
    }
    if (!list && hover > 0 && !cell.circle && cell.playable) {
        const Rect p = box(art.right - 60, art.bottom - 60, 48, 48);
        c.fillCircle({p.cx(), p.cy()}, 24, acc.base.mulAlpha(hover));
        c.icon(current && playing ? "pause" : "play", box(p.cx() - 8, p.cy() - 8, 16, 16), acc.onAccent.mulAlpha(hover));
    } else if (list && hover > 0 && cell.playable) {
        c.fillCircle({art.cx(), art.cy()}, 16, acc.base.mulAlpha(hover));
        c.icon(current && playing ? "pause" : "play", box(art.cx() - 7, art.cy() - 7, 14, 14), acc.onAccent.mulAlpha(hover));
    }
    auto it = texts_.find(index);
    if (it == texts_.end()) {
        if (texts_.size() >= 240) texts_.clear();
        gfx::TextOptions center;
        center.align = gfx::TextAlign::Center;
        const auto titleStyle = list || cell.circle ? gfx::type::body : gfx::type::body.withSize(13);
        Texts t{gfx::Text(cell.title, titleStyle),
                gfx::Text(list ? cell.listSubtitle : cell.gridSubtitle, gfx::type::caption),
                gfx::Text(cell.meta, gfx::type::monoLabel)};
        if (!list && cell.circle) { t.title.setOptions(center); t.sub.setOptions(center); }
        it = texts_.emplace(index, std::move(t)).first;
    }
    auto& t = it->second;
    if (!list && hover > 0) {
        if (cell.circle) c.strokeCircle({art.cx(), art.cy()}, art.width() / 2 - 0.5f, col.hairStrong.mulAlpha(hover));
        else c.strokeRounded(art, radii().art, col.hairStrong.mulAlpha(hover));
    }
    if (list) {
        if (current) {
            c.fillRounded(r, radii().surface, acc.tint06);
            c.fillRounded(box(r.left, r.top + 9, 2, r.height() - 18), 1, acc.base);
        }
        const float x = art.right + 14;
        float right = r.right - 12;
        if (!cell.meta.empty()) {
            const float mw = (std::min)(t.meta.measure().w + 1, (std::max)(0.f, (right - x) * 0.35f));
            c.text(t.meta, box(right - mw, r.top, mw, r.height()), col.fgTertiary, gfx::VAlign::Center);
            right -= mw + 20;
        }
        c.text(t.title, box(x, r.cy() - 19, (std::max)(0.f, right - x), 20), current ? acc.base : col.fgPrimary, gfx::VAlign::Center);
        float sx = x;
        if (cell.pinned) { c.icon("pin", box(sx, r.cy() + 4, 12, 12), acc.base); sx += 16; }
        if (cell.downloaded) { c.icon("download", box(sx, r.cy() + 4, 12, 12), col.fgSecondary); sx += 16; }
        c.text(t.sub, box(sx, r.cy() + 1, (std::max)(0.f, right - sx), 18), col.fgSecondary, gfx::VAlign::Center);
        c.hline(x, r.right, r.bottom - 1, col.hairSubtle);
    } else {
        if (current) {
            if (cell.circle) c.strokeCircle({art.cx(), art.cy()}, art.width() / 2 - 0.5f, acc.base);
            else c.strokeRounded(art, radii().art, acc.base);
        }
        c.text(t.title, box(r.left, art.bottom + 10, r.width(), 18), current ? acc.base : col.fgPrimary, gfx::VAlign::Center);
        float x = r.left;
        if (!cell.circle && cell.pinned) { c.icon("pin", box(x, art.bottom + 32, 12, 12), acc.base); x += 16; }
        if (!cell.circle && cell.downloaded) { c.icon("download", box(x, art.bottom + 32, 12, 12), col.fgSecondary); x += 16; }
        c.text(t.sub, box(x, art.bottom + 30, (std::max)(0.f, r.right - x), 16), col.fgSecondary, gfx::VAlign::Center);
    }
}

LibraryView::LibraryView(Mode mode) : mode_(mode) { focusable = false; }
void LibraryView::setCells(std::shared_ptr<const std::vector<LibraryCell>> cells, std::vector<uint32_t> order) {
    std::string key;
    if (cursor_ >= 0 && static_cast<size_t>(cursor_) < order_.size()) key = cell(cursor_).key;
    if (pressed() && window()) window()->cancelPointerCapture();
    cells_ = std::move(cells);
    order_.clear();
    if (cells_) {
        std::unordered_set<uint32_t> seen;
        for (uint32_t i : order) if (i < cells_->size() && seen.insert(i).second) order_.push_back(i);
    }
    cursor_ = 0;
    if (!key.empty())
        for (size_t i = 0; i < order_.size(); ++i) if (cell(i).key == key) { cursor_ = static_cast<int>(i); break; }
    hot_ = pressed_ = -1;
    hover_.snap(0);
    painter_.clear();
    if (order_.empty() && focused()) window()->setFocus(nullptr);
    focusable = !order_.empty();
    requestLayout(); invalidate();
}
void LibraryView::setMode(Mode mode) {
    if (mode_ == mode) return;
    if (pressed() && window()) window()->cancelPointerCapture();
    mode_ = mode; hot_ = pressed_ = -1; hover_.snap(0); painter_.clear(); requestLayout(); invalidate();
}
void LibraryView::setCompact(bool compact) {
    if (compact_ == compact) return;
    if (pressed() && window()) window()->cancelPointerCapture();
    compact_ = compact; painter_.clear(); requestLayout(); invalidate();
}
void LibraryView::setCurrent(std::string context, bool playing) {
    if (current_ == context && playing_ == playing) return;
    current_ = std::move(context); playing_ = playing; invalidate();
}
int LibraryView::columns(float width) const { return mode_ == Mode::List ? 1 : LibraryGeometry::columns(width, minimum()); }
float LibraryView::preferredHeight(float width) {
    if (order_.empty()) return 0;
    if (mode_ == Mode::List) return static_cast<float>(order_.size()) * (compact_ ? LibraryGeometry::compactRowHeight : LibraryGeometry::rowHeight);
    const int cols = columns(width);
    const size_t rows = (order_.size() + cols - 1) / cols;
    return rows * LibraryGeometry::gridHeight(width, minimum()) + (rows - 1) * LibraryGeometry::gap;
}
Rect LibraryView::cellRect(size_t i) const {
    const Rect r = rect();
    if (mode_ == Mode::List) {
        const float h = compact_ ? LibraryGeometry::compactRowHeight : LibraryGeometry::rowHeight;
        return box(r.left, r.top + static_cast<float>(i) * h, r.width(), h);
    }
    const int cols = columns(r.width());
    const float w = LibraryGeometry::cellWidth(r.width(), minimum()), h = w + LibraryGeometry::captionHeight;
    return box(r.left + static_cast<float>(i % cols) * (w + LibraryGeometry::gap),
               r.top + static_cast<float>(i / cols) * (h + LibraryGeometry::gap), w, h);
}
Rect LibraryView::artRect(size_t i) const {
    const Rect r = cellRect(i);
    if (mode_ == Mode::Grid) return box(r.left, r.top, r.width(), r.width());
    const float s = compact_ ? LibraryGeometry::compactArt : LibraryGeometry::art;
    return box(r.left + 8, r.cy() - s / 2, s, s);
}
Rect LibraryView::playRect(size_t i) const {
    const Rect a = artRect(i);
    if (mode_ == Mode::List) return box(a.cx() - 16, a.cy() - 16, 32, 32);
    return box(a.right - 60, a.bottom - 60, 48, 48);
}
int LibraryView::cellAt(Point p) const {
    const Rect r = rect();
    if (order_.empty() || !r.contains(p)) return -1;
    if (mode_ == Mode::List) {
        const int i = static_cast<int>((p.y - r.top) / (compact_ ? LibraryGeometry::compactRowHeight : LibraryGeometry::rowHeight));
        return i < static_cast<int>(order_.size()) ? i : -1;
    }
    const int cols = columns(r.width());
    const float w = LibraryGeometry::cellWidth(r.width(), minimum()), h = w + LibraryGeometry::captionHeight;
    const float x = p.x - r.left, y = p.y - r.top, px = w + LibraryGeometry::gap, py = h + LibraryGeometry::gap;
    const int col = static_cast<int>(x / px), row = static_cast<int>(y / py);
    if (col >= cols || x - col * px >= w || y - row * py >= h) return -1;
    const size_t i = static_cast<size_t>(row) * cols + col;
    return i < order_.size() ? static_cast<int>(i) : -1;
}
bool LibraryView::playHit(int i, Point p) const {
    return i >= 0 && static_cast<size_t>(i) < count() && cell(i).playable &&
           !(mode_ == Mode::Grid && cell(i).circle) && playRect(i).contains(p);
}
void LibraryView::paint(Canvas& c) {
    if (order_.empty()) return;
    const Rect clip = c.clip(), r = rect();
    const int cols = columns(r.width());
    const float pitch = mode_ == Mode::List ? (compact_ ? LibraryGeometry::compactRowHeight : LibraryGeometry::rowHeight)
                                            : LibraryGeometry::gridHeight(r.width(), minimum()) + LibraryGeometry::gap;
    if (pitch <= 0 || clip.bottom <= r.top || clip.top >= r.bottom) return;
    const size_t first = static_cast<size_t>((std::max)(0.f, std::floor((clip.top - r.top) / pitch))) * cols;
    const size_t end = (std::min)(count(), (static_cast<size_t>((std::max)(0.f, std::ceil((clip.bottom - r.top) / pitch))) + 1) * cols);
    const float h = hover_.value();
    for (size_t i = first; i < end; ++i) {
        const auto& item = cell(i);
        const float hot = static_cast<int>(i) == hot_ ? h :
            keyboardFocused() && static_cast<int>(i) == cursor_ ? 1.f : 0.f;
        painter_.paint(c, order_[i], item, cellRect(i), mode_ == Mode::List, compact_, hot,
                       !current_.empty() && item.context == current_, playing_);
    }
}
void LibraryView::activate(int i, bool play) {
    if (i < 0 || static_cast<size_t>(i) >= count()) return;
    const uint32_t index = order_[i];
    const auto fn = play && cell(i).playable && onPlay ? onPlay : onOpen;
    if (fn) fn(index);
}
void LibraryView::context(int i, Point pos) {
    if (i < 0 || static_cast<size_t>(i) >= count()) return;
    const uint32_t index = order_[i];
    const auto fn = onContext;
    if (fn) {
        fn(index, pos);
        return;
    }
    if (!window()) return;
    std::vector<MenuItem> items;
    if (cell(i).playable && onPlay) {
        const auto play = onPlay;
        items.push_back({L"Play", "play", L"", [play, index] { play(index); }});
    }
    if (onOpen) {
        const auto open = onOpen;
        items.push_back({L"Open", "open", L"", [open, index] { open(index); }});
    }
    if (!items.empty()) Menu::open(window(), pos, std::move(items));
}
bool LibraryView::onMouseDown(const MouseEvent& e) {
    const int i = cellAt(e.pos);
    if (i < 0 || (e.button != MouseButton::Left && e.button != MouseButton::Right)) return false;
    pressed_ = i; pressedPlay_ = playHit(i, e.pos); pressedAtMs_ = core::nowUnixMs(); return true;
}
void LibraryView::onMouseUp(const MouseEvent& e) {
    const int i = pressed_; const bool play = pressedPlay_; const int64_t downAt = pressedAtMs_;
    onPointerCancel();
    if (i < 0 || cellAt(e.pos) != i) return;
    cursor_ = i;
    if (e.button == MouseButton::Right) {
        context(i, e.windowPos);
    } else if (onHoldPreview && cell(i).playable && core::PreviewState::isHoldTriggered(downAt, core::nowUnixMs())) {
        onHoldPreview(order_[static_cast<size_t>(i)]);
    } else {
        activate(i, play && playHit(i, e.pos));
    }
}
void LibraryView::onPointerCancel() { pressed_ = -1; pressedPlay_ = false; invalidate(); }
void LibraryView::onMouseMove(const MouseEvent& e) {
    const int i = cellAt(e.pos);
    if (i == hot_) return;
    hot_ = i; hover_.snap(0); if (i >= 0) hover_.to(1, motion::fast); invalidate();
}
void LibraryView::onMouseLeave() { if (hot_ >= 0) { hot_ = -1; hover_.snap(0); invalidate(); } }
Rect LibraryView::focusRect() const {
    if (order_.empty()) return rect();
    return mode_ == Mode::Grid && cell(cursor_).circle ? artRect(cursor_) : cellRect(cursor_);
}
FocusShape LibraryView::focusShape() const {
    return !order_.empty() && mode_ == Mode::Grid && cell(cursor_).circle ? FocusShape::Circle : FocusShape::Rect;
}
bool LibraryView::onKeyDown(const KeyEvent& e) {
    if (order_.empty() || e.alt || e.ctrl) return false;
    const int n = static_cast<int>(count()), cols = columns(rect().width());
    int next = (std::clamp)(cursor_, 0, n - 1), page = 10;
    for (Widget* p = parent(); p; p = p->parent()) {
        if (auto* sv = dynamic_cast<class ScrollView*>(p)) {
            const float pitch = mode_ == Mode::List ? (compact_ ? LibraryGeometry::compactRowHeight : LibraryGeometry::rowHeight)
                                                    : LibraryGeometry::gridHeight(rect().width(), minimum()) + LibraryGeometry::gap;
            page = (std::max)(1, static_cast<int>(sv->rect().height() / (std::max)(1.f, pitch)) - 1);
            break;
        }
    }
    switch (e.vk) {
    case VK_LEFT: if (mode_ == Mode::List) return false; next = (std::max)(0, next - 1); break;
    case VK_RIGHT: if (mode_ == Mode::List) return false; next = (std::min)(n - 1, next + 1); break;
    case VK_UP: if (next >= cols) next -= cols; break;
    case VK_DOWN: if (next + cols < n) next += cols; else if (next / cols < (n - 1) / cols) next = n - 1; break;
    case VK_PRIOR: next = (std::max)(next % cols, next - cols * page); break;
    case VK_NEXT: next = (std::min)(n - 1, next + cols * page); break;
    case VK_HOME: next = 0; break;
    case VK_END: next = n - 1; break;
    case VK_RETURN: activate(next, e.shift); return true;
    case VK_APPS: case VK_F10:
        if (e.vk == VK_F10 && !e.shift) return false;
        { const Rect r = toWindow(mode_ == Mode::Grid ? artRect(next) : cellRect(next));
          context(next, {r.left + 12, r.bottom - 12}); }
        return true;
    default: return false;
    }
    cursor_ = next; invalidate(); return true;
}

} // namespace ot::ui
