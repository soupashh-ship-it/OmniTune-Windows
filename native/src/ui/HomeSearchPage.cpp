#include "ui/HomeSearchPage.h"

#include "ui/Controls.h"
#include "ui/Layout.h"
#include "gfx/CoverImageCache.h"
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
        const float tw = (std::min)(label->naturalWidth() + 3, (std::max)(0.f, w - bw));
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
        c.fillRounded(r, 9, col.bgRaised);
        if (hovered()) c.fillRounded(r, 9, col.overlayHover);
        if (pressed()) c.fillRounded(r, 9, col.overlayPressed);
        c.strokeRounded(r, 9, col.hairDefault);
        const float a = (std::min)(40.f, r.height() - 12);
        const Rect art = box(r.left + 6, r.cy() - a / 2, a, a);
        if (cell_.cover.empty() || !c.renderer().drawCachedCover(cell_.cover, art, 1, 6)) {
            c.fillRounded(art, 6, cell_.icon == "heart-filled" ? accent().tint12 : col.bgOverlay);
            c.icon(cell_.icon, box(art.cx() - 10, art.cy() - 10, 20, 20),
                   cell_.icon == "heart-filled" ? accent().base : col.fgSecondary);
            c.strokeRounded(art, 6, cell_.icon == "heart-filled" ? accent().base.withAlpha(0.24f) : col.hairSubtle);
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

void hero(Column& body, const HomeSearchSection& sec, const HomeSearchModel& model) {
    auto* greeting = body.add<Box>();
    greeting->onPreferredHeight = [](float w) { return w >= 900.f ? 84.f : 72.f; };
    const auto greetingText = model.greeting, promptText = model.prompt, telemetryDate = model.telemetryDate;
    const auto librarySummary = model.librarySummary;
    greeting->onPaint = [greetingText, promptText, telemetryDate, librarySummary](Box& b, Canvas& c) {
        const Rect r = b.rect();
        const bool telemetry = r.width() >= 900.f;
        const float textWidth = telemetry ? r.width() - 340.f : r.width();
        c.text(greetingText, gfx::type::displayS.withSize(34), box(r.left, r.top + 2, textWidth, 39),
               colors().fgPrimary, gfx::VAlign::Center);
        c.text(promptText, gfx::type::headline.withSize(23).withItalic(),
               box(r.left, r.top + 41, textWidth, 32), colors().fgSecondary, gfx::VAlign::Center);
        if (telemetry) {
            const float left = r.right - 320.f;
            c.text(telemetryDate, gfx::type::monoLabel, box(left, r.top + 12, 320, 18),
                   colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Right);
            c.text(librarySummary, gfx::type::monoLabel, box(left, r.top + 42, 320, 18),
                   colors().fgSecondary, gfx::VAlign::Center, gfx::TextAlign::Right);
        }
    };
    auto* card = body.add<Box>();
    const auto cover = sec.items.front().cell.cover;
    const auto title = sec.title, subtitle = sec.subtitle, eyebrow = sec.eyebrow;
    card->onPreferredHeight = [](float w) { return HomeSearchGeometry::heroHeight(w); };
    card->onPaint = [cover, title, subtitle, eyebrow](Box& b, Canvas& c) {
        const Rect r = b.rect();
        const float pad = r.width() >= 720 ? 24.f : 20.f;
        const float artSize = (std::min)(r.height() - 2 * pad, (std::max)(40.f, r.width() * .24f));
        const Rect art = box(r.left + pad, r.cy() - artSize / 2, artSize, artSize);
        c.fillRounded(r, 12, colors().bgRaised);
        if (const auto hue = gfx::CoverImageCache::get().accentOf(cover)) {
            const auto wash = gfx::Color::lerp(colors().bgRaised, *hue, 0.08f);
            c.renderer().fillHorizontalGradient(r, wash, colors().bgRaised, 12);
        }
        c.strokeRounded(r, 12, colors().hairDefault);
        if (cover.empty() || !c.renderer().drawCachedCover(cover, art, 1, 8)) {
            c.fillRounded(art, 8, colors().bgOverlay);
            c.renderer().fillHorizontalGradient(art, accent().tint12, colors().bgRaised, 8);
            const Rect inset = art.inset(5);
            c.strokeRounded(inset, 5, colors().hairStrong);
            for (float x = inset.left + 12; x < inset.right - 4; x += 12) {
                c.line({x, inset.top}, {x + 4, inset.top}, accent().base.withAlpha(0.5f));
                c.line({x, inset.bottom}, {x + 4, inset.bottom}, accent().base.withAlpha(0.5f));
            }
            c.line({art.cx(), art.top + 20}, {art.cx(), art.bottom - 20}, colors().hairSubtle);
            c.text(L"OT", gfx::type::displayS.withSize(42), box(art.left, art.cy() - 25, art.width(), 54),
                   accent().base, gfx::VAlign::Center, gfx::TextAlign::Center);
            c.text(L"OMNITUNE", gfx::type::monoBadge, box(art.left, art.bottom - 28, art.width(), 14),
                   colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Center);
        }
        const float x = art.right + 28, w = (std::max)(0.f, r.right - 108 - x);
        c.text(eyebrow, gfx::type::monoLabel, box(x, r.top + 47, w, 18), accent().base);
        c.text(title, gfx::type::title.withSize(24), box(x, r.top + 76, w, 36), colors().fgPrimary);
        c.text(subtitle, gfx::type::bodyRegular, box(x, r.top + 118, w, 24), colors().fgSecondary);
    };
    auto* play = card->add<PlayButton>();
    play->onClick = sec.items.front().open;
    play->setPlaying(sec.playbackPlaying);
    card->onLayout = [play](Box& b) {
        const Rect r = b.rect();
        play->setRect(box(r.width() - 80, r.height() / 2 - 28, 56, 56));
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
    constexpr std::array<float, 8> widths{56, 64, 70, 68, 86, 64, 80, 58};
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

Rect searchAdvancedRect(float width) {
    const auto rects = searchFilterRects(width);
    if (rects.empty()) return box(0, 0, 68, 32);
    const Rect last = rects.back();
    float left = last.right + 8.0f;
    float top = last.top;
    if (left + 68.0f > width && left > 0.0f) {
        left = 0.0f;
        top += 40.0f;
    }
    return box(left, top, (std::min)(68.0f, (std::max)(0.0f, width - left)), 32.0f);
}

float searchHeaderHeight(float width) {
    const auto rects = searchFilterRects(width);
    const Rect advanced = searchAdvancedRect(width);
    const float bottom = rects.empty() ? advanced.bottom : (std::max)(rects.back().bottom, advanced.bottom);
    return HomeSearchGeometry::searchTop + HomeSearchGeometry::searchHeight + 16 + bottom + 12;
}

void populateHomeSearchPage(Column& body, HomeSearchModel model, bool home) {
    using Kind = HomeSearchSection::Kind;
    for (const auto& sec : model.sections) {
        switch (sec.kind) {
        case Kind::Hero: if (!sec.items.empty()) hero(body, sec, model); break;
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
                const bool wide = HomeSearchGeometry::wideSearchResults(w) && right;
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
