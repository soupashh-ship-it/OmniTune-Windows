#include "ui/HomeSearchPage.h"

#include "ui/Controls.h"
#include "ui/Layout.h"
#include "ui/ShelfTrack.h"
#include "ui/Tokens.h"
#include "ui/TrackTable.h"
#include "ui/Window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace ot::ui::detail {
namespace {
Rect box(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }

void heading(Column& body, std::wstring title, std::wstring sub = {},
             std::wstring actionLabel = {}, std::function<void()> action = {}) {
    auto* row = body.add<Box>();
    row->onPreferredHeight = [](float) { return 44.f; };
    auto* label = row->add<Label>(std::move(title), gfx::type::title);
    Label* meta = sub.empty() ? nullptr : row->add<Label>(std::move(sub), gfx::type::monoLabel, Tone::Tertiary);
    Button* button = nullptr;
    if (action && !actionLabel.empty()) {
        button = row->add<Button>(ButtonKind::Link, std::move(actionLabel));
        button->onClick = std::move(action);
    }
    row->onLayout = [label, meta, button](Box& b) {
        const float w = b.rect().width();
        const float bw = button ? (std::min)(button->naturalWidth(), w * .4f) : 0;
        const float tw = (std::min)(label->naturalWidth() + 2, (std::max)(0.f, w - bw));
        label->setRect(box(0, 0, tw, 36));
        if (meta) {
            const bool fits = tw + 16 + meta->naturalWidth() + bw < w;
            meta->setLayoutVisible(fits);
            if (fits) meta->setRect(box(tw + 12, 0, meta->naturalWidth(), 36));
        }
        if (button) button->setRect(box(w - bw, 0, bw, 36));
    };
    row->onPaint = [](Box& b, Canvas& c) {
        const Rect r = b.rect();
        c.hline(r.left, r.right, r.top + 42, colors().hairSubtle);
    };
}

class QuickTile final : public Button {
public:
    explicit QuickTile(const LibraryCell& cell) : Button(ButtonKind::Secondary, cell.title, cell.icon), cell_(cell) {}
    void paint(Canvas& c) override {
        const Rect r = rect();
        const auto& col = colors();
        c.fillRounded(r, 8, pressed() ? col.overlayPressed : hovered() ? col.overlayHover : col.bgRaised);
        const float a = (std::min)(40.f, r.height() - 12);
        const Rect art = box(r.left + 6, r.cy() - a / 2, a, a);
        if (cell_.cover.empty() || !c.renderer().drawCachedCover(cell_.cover, art, 1, 6)) {
            c.fillRounded(art, 6, cell_.icon == "heart-filled" ? accent().tint25 : col.bgOverlay);
            c.icon(cell_.icon, box(art.cx() - 10, art.cy() - 10, 20, 20),
                   cell_.icon == "heart-filled" ? accent().base : col.fgSecondary);
        }
        c.text(cell_.title, gfx::type::body, box(art.right + 12, r.top, (std::max)(0.f, r.right - art.right - 20), r.height()),
               col.fgPrimary, gfx::VAlign::Center);
    }
private:
    LibraryCell cell_;
};

void tiles(Column& body, std::vector<PageAction> items, bool quick) {
    if (items.empty()) return;
    const bool recent = !quick && !items.empty() && static_cast<bool>(items.front().play);
    auto* grid = body.add<Box>();
    for (auto& item : items) {
        auto* tile = grid->add<Box>();
        Button* open = quick ? static_cast<Button*>(tile->add<QuickTile>(item.cell))
                             : tile->add<Button>(ButtonKind::Secondary, item.cell.title, item.cell.icon);
        open->onClick = std::move(item.open);
        Button* remove = nullptr;
        if (item.play) {
            remove = tile->add<Button>(ButtonKind::Icon, L"", "close");
            remove->setTooltip(L"Remove recent search");
            remove->onClick = std::move(item.play);
        }
        tile->onLayout = [open, remove](Box& b) {
            const float w = b.rect().width(), h = b.rect().height(), rw = remove ? 36.f : 0.f;
            open->setRect(box(0, 0, (std::max)(0.f, w - rw), h));
            if (remove) remove->setRect(box(w - rw, 0, rw, h));
        };
    }
    const size_t count = items.size();
    auto columns = [quick, recent](float w) {
        if (quick) return HomeSearchGeometry::quickColumns(w);
        if (recent) return w >= 1080 ? 4 : w >= 720 ? 3 : w >= 420 ? 2 : 1;
        return Grid(180, 12, {}).columnsFor(w);
    };
    auto height = [quick, recent](float w) { return quick ? (w < 600 ? 48.f : 56.f) : recent ? 64.f : 104.f; };
    grid->onPreferredHeight = [count, columns, height](float w) {
        const int n = columns(w);
        return static_cast<float>((count + n - 1) / n) * height(w) +
               static_cast<float>((count + n - 1) / n - 1) * HomeSearchGeometry::quickGap;
    };
    grid->onLayout = [columns, height](Box& b) {
        const float w = b.rect().width(), h = height(w), gap = HomeSearchGeometry::quickGap;
        const int n = columns(w);
        const float cw = (std::max)(0.f, (w - gap * (n - 1)) / n);
        size_t i = 0;
        for (const auto& ch : b.children()) {
            ch->setRect(box((i % n) * (cw + gap), (i / n) * (h + gap), cw, h));
            ++i;
        }
    };
}

void hero(Column& body, const HomeSearchSection& sec, const std::wstring& greetingText) {
    auto* greeting = body.add<Box>();
    greeting->onPreferredHeight = [](float w) { return HomeSearchGeometry::greetingSize(w) + 12; };
    greeting->onPaint = [greetingText](Box& b, Canvas& c) {
        c.text(greetingText, gfx::type::title.withSize(HomeSearchGeometry::greetingSize(b.rect().width())),
               b.rect(), colors().fgPrimary, gfx::VAlign::Center);
    };
    auto* card = body.add<Box>();
    const auto cover = sec.items.front().cell.cover;
    const auto title = sec.title, subtitle = sec.subtitle;
    card->onPreferredHeight = [](float w) { return HomeSearchGeometry::heroHeight(w); };
    card->onPaint = [cover, title, subtitle](Box& b, Canvas& c) {
        const Rect r = b.rect();
        const float pad = r.width() >= 720 ? 24.f : 20.f;
        const float artSize = (std::min)(r.height() - 2 * pad, (std::max)(40.f, r.width() * .24f));
        const Rect art = box(r.left + pad, r.cy() - artSize / 2, artSize, artSize);
        c.fillRounded(r, 12, colors().bgRaised);
        c.strokeRounded(r, 12, colors().hairDefault);
        if (cover.empty() || !c.renderer().drawCachedCover(cover, art, 1, 8)) {
            c.fillRounded(art, 8, accent().tint25);
            c.icon("album", box(art.cx() - 20, art.cy() - 20, 40, 40), accent().base);
        }
        const float x = art.right + 16, w = (std::max)(0.f, r.right - 60 - x);
        c.text(subtitle, gfx::type::caption, box(x, r.cy() - 36, w, 20), colors().fgSecondary);
        c.text(title, gfx::type::title, box(x, r.cy() - 12, w, 34), colors().fgPrimary);
    };
    auto* play = card->add<PlayButton>();
    play->onClick = sec.items.front().open;
    card->onLayout = [play](Box& b) {
        const Rect r = b.rect();
        play->setRect(box(r.width() - 52, r.height() / 2 - 20, 40, 40));
    };
}

void shelf(Column& body, const HomeSearchSection& sec) {
    heading(body, sec.title, sec.subtitle, sec.actionLabel, sec.action);
    auto* row = body.add<ShelfTrack>();
    std::vector<LibraryCell> cells;
    std::vector<PageAction> actions = sec.items;
    for (size_t i = 0; i < actions.size(); ++i) {
        if (actions[i].cell.key.empty()) actions[i].cell.key = std::to_string(i);
        cells.push_back(actions[i].cell);
    }
    row->setCells(std::move(cells));
    row->onOpen = [actions, row](uint32_t i) {
        if (i >= actions.size()) return;
        const auto action = actions[i];
        if (action.openAt) {
            const Rect r = row->cardRect(i);
            action.openAt(row->toWindow(box(r.left, r.top, r.width(), r.width())));
        } else if (action.open) action.open();
    };
    row->onPlay = [actions](uint32_t i) { if (i < actions.size() && actions[i].play) actions[i].play(); };
}

void tracks(Column& body, const std::vector<PageAction>& items, bool header) {
    TrackTable::Options opt;
    opt.showHeader = header;
    opt.shiftEnterQueues = true;
    opt.showLike = opt.showMenu = false;
    opt.singleClickPlay = true;
    opt.columns = 0;
    auto* table = body.add<TrackTable>(opt);
    std::vector<TrackTableRow> rows;
    for (size_t i = 0; i < items.size(); ++i) {
        TrackTableRow row;
        row.id = std::to_string(i);
        row.title = items[i].cell.title;
        row.artist = items[i].artist.empty() ? items[i].cell.gridSubtitle : items[i].artist;
        row.album = items[i].album;
        row.cover = items[i].cell.cover;
        row.durationMs = items[i].durationMs;
        row.provider = items[i].provider;
        row.subtitleHighlights = items[i].highlights;
        rows.push_back(std::move(row));
    }
    table->setRows(std::move(rows));
    if (!items.empty()) table->selectRows({0});
    table->onAction = [items](TrackAction action, const std::vector<TrackTableRow>& rows) {
        if (rows.empty()) return;
        const size_t i = static_cast<size_t>(std::strtoull(rows.front().id.c_str(), nullptr, 10));
        if (i >= items.size()) return;
        const auto fn = action == TrackAction::Queue ? items[i].play : items[i].open;
        if (fn) fn();
    };
}
}

std::vector<Rect> searchFilterRects(float width) {
    constexpr std::array<float, 8> widths{54, 66, 68, 68, 88, 66, 76, 136};
    std::vector<Rect> result;
    float x = 0, y = 0;
    for (float w : widths) {
        w = (std::min)((std::max)(0.f, width), w);
        if (x > 0 && x + w > width) { x = 0; y += 40; }
        result.push_back(box(x, y, w, 32));
        x += w + 8;
    }
    return result;
}

float searchHeaderHeight(float width) {
    const auto rects = searchFilterRects(width);
    return HomeSearchGeometry::searchTop + HomeSearchGeometry::searchHeight + 16 + rects.back().bottom + 12;
}

void populateHomeSearchPage(Column& body, HomeSearchModel model, bool home) {
    using Kind = HomeSearchSection::Kind;
    for (const auto& sec : model.sections) {
        switch (sec.kind) {
        case Kind::Hero: if (!sec.items.empty()) hero(body, sec, model.greeting); break;
        case Kind::Tiles:
            if (!sec.title.empty()) heading(body, sec.title, sec.subtitle, sec.actionLabel, sec.action);
            tiles(body, sec.items, home);
            break;
        case Kind::Shelf: shelf(body, sec); break;
        case Kind::Results:
        case Kind::Tracks:
            heading(body, sec.title);
            tracks(body, sec.items, true);
            break;
        case Kind::Top: {
            if (sec.items.empty()) break;
            auto* row = body.add<Box>();
            auto* left = row->add<Column>(12.f);
            heading(*left, sec.title);
            auto* card = left->add<Box>();
            card->onPreferredHeight = [](float) { return 212.f; };
            const auto top = sec.items.front();
            card->onPaint = [top](Box& b, Canvas& c) {
                const Rect r = b.rect();
                c.fillRounded(r, 10, colors().bgRaised);
                const Rect art = box(r.left + 16, r.top + 16, 96, 96);
                if (top.cell.cover.empty() || !c.renderer().drawCachedCover(top.cell.cover, art, 1, 8)) {
                    c.fillRounded(art, 8, accent().tint25);
                    c.icon("album", box(art.cx() - 16, art.cy() - 16, 32, 32), accent().base);
                }
                c.text(top.cell.title, gfx::type::title, box(r.left + 16, r.top + 126, r.width() - 72, 28), colors().fgPrimary);
                c.text(top.cell.gridSubtitle, gfx::type::caption, box(r.left + 16, r.top + 158, r.width() - 72, 24), colors().fgSecondary);
            };
            auto* open = card->add<PlayButton>();
            open->onClick = [top, card] {
                if (top.openAt) {
                    const Rect r = card->rect();
                    top.openAt(card->toWindow(box(r.left + 16, r.top + 16, 96, 96)));
                } else if (top.open) top.open();
            };
            card->onLayout = [open](Box& b) { open->setRect(box(b.rect().width() - 52, 152, 36, 36)); };
            Column* right = nullptr;
            if (sec.items.size() > 1) {
                right = row->add<Column>(8.f);
                heading(*right, L"Songs", {}, sec.actionLabel, sec.action);
                tracks(*right, {sec.items.begin() + 1, sec.items.end()}, false);
            }
            auto place = [left, right](float w, bool apply) {
                const bool wide = w >= 760 && right;
                const float lw = wide ? (std::clamp)(w * .4f, 300.f, 460.f) : (std::min)(w, 520.f);
                const float lh = left->preferredHeight(lw);
                const float rx = wide ? lw + 24 : 0, ry = wide ? 0 : lh + 24;
                const float rw = wide ? w - rx : w;
                const float rh = right ? right->preferredHeight(rw) : 0;
                if (apply) {
                    left->setRect(box(0, 0, lw, lh));
                    if (right) right->setRect(box(rx, ry, rw, rh));
                }
                return wide ? (std::max)(lh, rh) : right ? ry + rh : lh;
            };
            row->onPreferredHeight = [place](float w) { return place(w, false); };
            row->onLayout = [place](Box& b) { place(b.rect().width(), true); };
            break;
        }
        case Kind::Loading: {
            heading(body, sec.title, sec.subtitle);
            auto* skeleton = body.add<Box>();
            skeleton->onPreferredHeight = [](float) { return 4 * 56.f; };
            skeleton->onPaint = [](Box& b, Canvas& c) {
                if (motion::micro() && b.window()) b.window()->invalidateAfter(ot::ui::skeleton::kFrameMs);
                const Rect r = b.rect();
                for (int i = 0; i < 4; ++i) {
                    const float y = r.top + i * 56.f;
                    c.renderer().drawSkeleton(box(r.left, y + 8, 40, 40), 6,
                        motion::micro() ? frame::now() : -1, currentTheme().skeletonBase, currentTheme().skeletonShine);
                    c.renderer().drawSkeleton(box(r.left + 52, y + 12, (std::min)(140.f, (std::max)(0.f, r.width() - 60)), 10), 3,
                        motion::micro() ? frame::now() : -1, currentTheme().skeletonBase, currentTheme().skeletonShine);
                }
            };
            break;
        }
        case Kind::Message:
            heading(body, sec.title, sec.subtitle, sec.actionLabel, sec.action);
            if (!sec.items.empty()) tiles(body, sec.items, false);
            break;
        }
    }
}

} // namespace ot::ui::detail
