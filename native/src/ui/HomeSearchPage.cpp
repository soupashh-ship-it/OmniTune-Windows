#include "ui/HomeSearchPage.h"

#include "core/I18n.h"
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
        const float bw = button ? (std::min)(button->naturalWidth() + 4.f, w * .35f) : 0;
        const float tw = (std::min)(label->naturalWidth() + 6.f, (std::max)(0.f, w - bw));
        label->setRect(box(0, 0, tw, 36));
        if (meta) {
            const float mw = meta->naturalWidth() + 6.f;
            const bool fits = tw + 16 + mw + bw < w;
            meta->setLayoutVisible(fits);
            if (fits) meta->setRect(box(tw + 12, 5, mw, 30));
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
    QuickTile(const LibraryCell& cell, bool hasRemove)
        : Button(ButtonKind::Secondary, cell.title, cell.icon), cell_(cell), hasRemove_(hasRemove) {}
    void paint(Canvas& c) override {
        const Rect r = rect();
        const auto& col = colors();
        c.fillRounded(r, radii().surface, col.bgRaised);
        if (hovered()) c.fillRounded(r, radii().surface, col.overlayHover);
        if (pressed()) c.fillRounded(r, radii().surface, col.overlayPressed);
        c.strokeRounded(r, radii().surface, col.hairDefault);
        const float a = (std::min)(44.f, r.height() - 10);
        const Rect art = box(r.left + 6, r.cy() - a / 2, a, a);
        if (cell_.icon == "heart-filled" && cell_.cover.empty()) {
            c.fillRounded(art, radii().art, accent().base);
            c.icon(cell_.icon, box(art.cx() - 10, art.cy() - 10, 20, 20), accent().onAccent);
        } else if (cell_.cover.empty() || !c.renderer().drawCachedCover(cell_.cover, art, 1, radii().art)) {
            c.fillRounded(art, radii().art, cell_.icon == "heart-filled" ? accent().base : col.bgOverlay);
            c.icon(cell_.icon, box(art.cx() - 10, art.cy() - 10, 20, 20),
                   cell_.icon == "heart-filled" ? accent().onAccent : col.fgSecondary);
            if (cell_.icon != "heart-filled") c.strokeRounded(art, radii().art, col.hairSubtle);
        }
        const float rightPad = hasRemove_ ? 40.f : 16.f;
        const float playReserve = (hovered() && cell_.playable) ? 36.f : 0.f;
        c.text(cell_.title, gfx::type::body,
               box(art.right + 12, r.top, (std::max)(0.f, r.right - art.right - 12 - rightPad - playReserve), r.height()),
               col.fgPrimary, gfx::VAlign::Center);
        if (hovered() && cell_.playable) {
            const float px = hasRemove_ ? (r.right - 68.f) : (r.right - 38.f);
            const Rect p = box(px, r.cy() - 14, 28, 28);
            c.fillCircle({p.cx(), p.cy()}, 14, accent().base);
            c.icon("play", box(p.cx() - 6, p.cy() - 6, 12, 12), accent().onAccent);
        }
    }
private:
    LibraryCell cell_;
    bool hasRemove_ = false;
};

class MoodCard final : public Button {
public:
    MoodCard(const PageAction& action, size_t index)
        : Button(ButtonKind::Secondary, action.cell.title), action_(action), index_(index) {}
    void paint(Canvas& c) override {
        const Rect r = rect();
        const auto& col = colors();
        const uint32_t fallbackTints[6] = {0x2E3F42, 0x3D352B, 0x453528, 0x382F3D, 0x293242, 0x3A3229};
        const uint32_t rgb = action_.tintRgb ? action_.tintRgb : fallbackTints[index_ % 6];
        const float rad = radii().surface;
        const gfx::Color baseTint = gfx::Color::lerp(col.bgRaised, gfx::Color::rgb(rgb), 0.28f);
        const gfx::Color endTint = gfx::Color::lerp(col.bgRaised, gfx::Color::rgb(rgb), 0.08f);
        c.renderer().fillHorizontalGradient(r, baseTint, endTint, rad);
        if (hovered()) c.fillRounded(r, rad, col.overlayHover);
        if (pressed()) c.fillRounded(r, rad, col.overlayPressed);
        c.strokeRounded(r, rad, hovered() ? col.hairStrong : col.hairDefault);
        // Subtle ShadeTube-style corner arc geometry (clipped inside card).
        c.pushClip(r);
        const float radius = (std::max)(44.f, r.height() * 0.72f);
        c.strokeCircle({r.right - 8.f, r.bottom + 8.f}, radius, accent().base.withAlpha(hovered() ? 0.36f : 0.22f));
        c.popClip();
        wchar_t num[8]{};
        std::swprintf(num, 8, L"%02zu", index_ + 1);
        c.text(num, gfx::type::monoLabel, box(r.left + 14, r.top + 12, r.width() - 28, 16), col.fgTertiary);
        c.text(action_.cell.title, gfx::type::body.withSize(15),
               box(r.left + 14, r.bottom - 34, r.width() - 28, 22), col.fgPrimary, gfx::VAlign::Center);
    }
private:
    PageAction action_;
    size_t index_ = 0;
};

void tiles(Column& body, std::vector<PageAction> items, bool quick) {
    if (items.empty()) return;
    const bool recent = !quick && !items.empty() && static_cast<bool>(items.front().play);
    const bool moodGrid = !quick && !recent;
    auto* grid = body.add<Box>();
    for (size_t i = 0; i < items.size(); ++i) {
        auto& item = items[i];
        auto* tile = grid->add<Box>();
        Button* open = quick ? static_cast<Button*>(tile->add<QuickTile>(item.cell, static_cast<bool>(item.play)))
                             : moodGrid ? static_cast<Button*>(tile->add<MoodCard>(item, i))
                             : tile->add<Button>(ButtonKind::Secondary, item.cell.title, item.cell.icon);
        open->onClick = std::move(item.open);
        Button* remove = nullptr;
        if (item.play) {
            remove = tile->add<Button>(ButtonKind::Icon, L"", "close");
            remove->setTooltip(quick ? ot::core::trW(L"Remove from Home") : ot::core::trW(L"Remove recent search"));
            remove->onClick = std::move(item.play);
        }
        tile->onLayout = [open, remove, quick](Box& b) {
            const float w = b.rect().width(), h = b.rect().height();
            if (quick) {
                open->setRect(box(0, 0, w, h));
                if (remove) {
                    const float rs = 26.f;
                    remove->setRect(box((std::max)(0.f, w - rs - 8.f), (h - rs) * 0.5f, rs, rs));
                }
            } else {
                const float rw = remove ? 36.f : 0.f;
                open->setRect(box(0, 0, (std::max)(0.f, w - rw), h));
                if (remove) remove->setRect(box(w - rw, 0, rw, h));
            }
        };
    }
    const size_t count = items.size();
    auto columns = [quick, recent](float w) {
        if (quick) return HomeSearchGeometry::quickColumns(w);
        if (recent) return w >= 1080 ? 4 : w >= 720 ? 3 : w >= 420 ? 2 : 1;
        return Grid(180, 12, {}).columnsFor(w);
    };
    auto height = [quick, recent](float w) { return quick ? (w < 600 ? 48.f : 56.f) : recent ? 44.f : 96.f; };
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
    const auto greetingText = model.greeting, promptText = model.prompt, telemetryDate = model.telemetryDate;
    const auto librarySummary = model.librarySummary;
    auto fitsOneLine = [greetingText, promptText, telemetryDate, librarySummary](float w) {
        const float fs = HomeSearchGeometry::greetingSize(w);
        gfx::Text g(greetingText, gfx::type::displayM.withSize(fs));
        gfx::Text p(promptText, gfx::type::displayM.withSize(fs).withWeight(300));
        gfx::Text d(telemetryDate, gfx::type::monoLabel);
        gfx::Text s(librarySummary, gfx::type::monoLabel);
        const float metaW = w >= 900.f ? (std::max)(d.measure().w, s.measure().w) + 40.f : 0.f;
        return g.measure().w + fs * 0.24f + p.measure().w <= w - metaW;
    };
    greeting->onPreferredHeight = [fitsOneLine](float w) {
        const float fs = HomeSearchGeometry::greetingSize(w);
        const bool one = fitsOneLine(w);
        const float lines = one ? 1.f : 2.f;
        const float metaBelow = w >= 900.f ? 0.f : 44.f;
        return std::ceil(lines * fs * 1.02f + 10.f + metaBelow);
    };
    greeting->onPaint = [greetingText, promptText, telemetryDate, librarySummary, fitsOneLine](Box& b, Canvas& c) {
        const Rect r = b.rect();
        const float w = r.width();
        const float fs = HomeSearchGeometry::greetingSize(w);
        const bool telemetry = w >= 900.f;
        const bool one = fitsOneLine(w);
        const float lh = std::ceil(fs * 1.02f);
        gfx::Text g(greetingText, gfx::type::displayM.withSize(fs));
        gfx::Text p(promptText, gfx::type::displayM.withSize(fs).withWeight(300));
        const float w1 = std::ceil(g.measure().w);
        const float greetGap = std::round(fs * 0.24f);
        c.text(g, box(r.left - 2.f, r.top, (std::min)(w, w1 + 6.f), lh + 12.f), colors().fgPrimary, gfx::VAlign::Center);
        if (one) {
            c.text(p, box(r.left - 2.f + w1 + greetGap, r.top, (std::max)(0.f, w - w1 - greetGap), lh + 12.f),
                   colors().fgPrimary, gfx::VAlign::Center);
        } else {
            c.text(p, box(r.left - 2.f, r.top + lh, w, lh + 12.f), colors().fgPrimary, gfx::VAlign::Center);
        }
        const float bottom = r.top + (one ? lh : 2.f * lh);
        if (telemetry) {
            c.text(telemetryDate, gfx::type::monoLabel, box(r.right - 300.f, bottom - 34.f, 300.f, 16.f),
                   colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Right);
            c.text(librarySummary, gfx::type::monoLabel, box(r.right - 300.f, bottom - 16.f, 300.f, 16.f),
                   colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Right);
        } else {
            const std::wstring compactMeta = (!telemetryDate.empty() && !librarySummary.empty())
                ? (telemetryDate + L"  \u00b7  " + librarySummary)
                : (telemetryDate + librarySummary);
            c.text(compactMeta, gfx::type::monoLabel, box(r.left, bottom + 8.f, w, 16.f),
                   colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Left);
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
        const float rad = radii().surface;
        const float artRad = radii().art;
        c.fillRounded(r, rad, colors().bgRaised);
        if (const auto hue = gfx::CoverImageCache::get().accentOf(cover)) {
            const auto wash = gfx::Color::lerp(colors().bgRaised, *hue, 0.16f);
            c.renderer().fillHorizontalGradient(r, wash, colors().bgRaised, rad);
        }
        c.strokeRounded(r, rad, colors().hairDefault);
        if (cover.empty() || !c.renderer().drawCachedCover(cover, art, 1, artRad)) {
            c.fillRounded(art, artRad, colors().bgOverlay);
            c.strokeRounded(art, artRad, colors().hairSubtle);
            const float g = (std::min)(44.f, art.width() * 0.32f);
            c.icon("music-note", box(art.cx() - g * 0.5f, art.cy() - g * 0.5f, g, g), colors().fgTertiary);
        }
        const float x = art.right + 28, w = (std::max)(0.f, r.right - 108 - x);
        const float textTop = r.cy() - 48.f;
        c.text(eyebrow, gfx::type::monoLabel, box(x, textTop, w, 18), colors().fgTertiary);
        c.text(title, gfx::type::displayS.withSize(28), box(x, textTop + 26, w, 40), colors().fgPrimary);
        c.text(subtitle, gfx::type::bodyRegular, box(x, textTop + 70, w, 24), colors().fgSecondary);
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
    row->onContext = [actions](uint32_t i, ot::gfx::Point p) {
        if (i < actions.size() && actions[i].context) actions[i].context(p);
    };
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
    constexpr std::array<float, 9> widths{56, 64, 70, 68, 86, 64, 80, 92, 58};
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
                const float rad = radii().surface;
                const float artRad = radii().art;
                c.fillRounded(r, rad, colors().bgRaised);
                if (const auto hue = gfx::CoverImageCache::get().accentOf(top.cell.cover)) {
                    const auto wash = gfx::Color::lerp(colors().bgRaised, *hue, 0.14f);
                    c.renderer().fillHorizontalGradient(r, wash, colors().bgRaised, rad);
                }
                c.strokeRounded(r, rad, colors().hairDefault);
                const Rect art = box(r.left + 20, r.top + 20, 100, 100);
                if (top.cell.cover.empty() || !c.renderer().drawCachedCover(top.cell.cover, art, 1, artRad)) {
                    c.fillRounded(art, artRad, colors().bgOverlay);
                    c.icon("album", box(art.cx() - 16, art.cy() - 16, 32, 32), colors().fgTertiary);
                }
                c.text(top.cell.title, gfx::type::displayS.withSize(26),
                       box(r.left + 20, r.top + 130, (std::max)(0.f, r.width() - 88), 36), colors().fgPrimary);
                c.text(top.cell.gridSubtitle, gfx::type::caption,
                       box(r.left + 20, r.top + 170, (std::max)(0.f, r.width() - 88), 22), colors().fgSecondary);
            };
            auto* open = card->add<PlayButton>();
            open->onClick = [top, card] {
                if (top.openAt) {
                    const Rect r = card->rect();
                    top.openAt(card->toWindow(box(r.left + 16, r.top + 16, 96, 96)));
                } else if (top.open) top.open();
            };
            card->onLayout = [open](Box& b) { open->setRect(box(b.rect().width() - 56, 152, 40, 40)); };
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
                    c.renderer().drawSkeleton(box(r.left, y + 8, 40, 40), radii().art,
                        motion::micro() ? frame::now() : -1, currentTheme().skeletonBase, currentTheme().skeletonShine);
                    c.renderer().drawSkeleton(box(r.left + 52, y + 12, (std::min)(140.f, (std::max)(0.f, r.width() - 60)), 10), radii().badge,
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
