#include "ui/CollapsingHeader.h"
#include "ui/ArtistBannerScrim.h"

#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace ot::ui {
namespace {
Rect moved(Rect r, float x, float y) {
    return {r.left + x, r.top + y, r.right + x, r.bottom + y};
}
Rect box(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }
float unit(float x) { return (std::clamp)(x, 0.f, 1.f); }
}

DetailHeader::DetailHeader()
    : titleText_({}, gfx::type::displayXL), compactTitle_({}, gfx::type::displayXL),
      label_({}, gfx::type::monoLabel), description_({}, gfx::type::secondary), metadata_({}, gfx::type::body) {
    gfx::TextOptions wrap;
    wrap.wrap = true;
    wrap.maxLines = 2;
    titleText_.setOptions(wrap);
    description_.setOptions(wrap);
    hitTestVisible = true;
}

void DetailHeader::setData(DetailHeaderData data) {
    data_ = std::move(data);
    titleText_.setText(data_.title);
    compactTitle_.setText(data_.title);
    label_.setText(data_.label);
    description_.setText(data_.description);
    metadata_.setText(data_.metadata);
    clearChildren();
    actions_.clear();
    for (const auto& action : data_.actions) {
        auto* b = add<Button>(action.primary ? ButtonKind::Primary : ButtonKind::Secondary,
                              data_.stacked && !action.icon.empty() ? std::wstring{} : action.label, action.icon);
        b->setTooltip(action.label);
        b->setEnabled(action.enabled);
        b->setVisible(!compactActions_);
        b->onClick = action.invoke;
        actions_.push_back(b);
    }
    requestLayout();
    invalidate();
}

void DetailHeader::setStacked(bool stacked) {
    if (data_.stacked == stacked) return;
    data_.stacked = stacked;
    for (size_t i = 0; i < actions_.size(); ++i) {
        const auto& a = data_.actions[i];
        actions_[i]->setLabel(stacked && !a.icon.empty() ? std::wstring{} : a.label);
    }
    requestLayout();
    invalidate();
}

Button* DetailHeader::actionButton(size_t index) const {
    return index < actions_.size() ? actions_[index] : nullptr;
}

void DetailHeader::setCompactActions(bool compact) {
    if (compactActions_ == compact) return;
    compactActions_ = compact;
    for (auto* b : actions_) b->setVisible(!compact);
}

void DetailHeader::setContentOpacity(float opacity) {
    opacity = unit(opacity);
    if (opacity_ == opacity) return;
    opacity_ = opacity;
}

void DetailHeader::measure(float width) {
    width = (std::max)(0.f, width);
    const bool stacked = data_.stacked;
    const float headerCover = data_.standalone ? (width < 850 ? 160.f : 200.f) : DetailHeader::coverSize;
    const float tx = stacked ? 0.f : headerCover + 32.f;
    const float tw = (std::max)(0.f, width - tx);
    const float sizes[] = {88, 72, 56, 44, 36};
    float th = 0;
    for (float size : sizes) {
        if (stacked && size > 44) continue;
        if (data_.standalone && size > 56) continue;
        titleText_.setStyle(gfx::type::displayXL.withSize(size));
        th = titleText_.measure((std::max)(1.f, tw)).h;
        if (size > 56 ? th <= size * 1.05f : th <= size * 2.1f) break;
    }
    compactTitle_.setStyle(titleText_.style());
    titleInkWidth_ = titleText_.measure((std::max)(1.f, tw)).w;
    const float dh = description_.empty() ? 0.f : std::ceil(description_.measure((std::max)(1.f, (std::min)(tw, 640.f))).h);
    const float ty = stacked ? headerCover + 26 + 24 : (std::max)(26.f, headerCover - th - 30 - (dh > 0 ? dh + 6 : 0));
    if (data_.cinematic && !stacked) {
        constexpr float hero = 300.f, avatar = 104.f, inset = 24.f;
        titleText_.setStyle(gfx::type::displayXL.withSize(56));
        compactTitle_.setStyle(titleText_.style());
        const float hx = inset + avatar + 20;
        const float hw = (std::max)(1.f, width - hx - inset);
        const float hh = (std::min)(112.f, titleText_.measure(hw).h);
        cover_ = box(inset, hero - avatar - inset, avatar, avatar);
        title_ = box(hx, hero - inset - hh, hw, hh);
        contentTop_ = title_.top - 22;
        labelRect_ = box(hx, contentTop_, hw, 16);
        descriptionRect_ = {};
        metadataRect_ = box(inset, hero + 12, width - inset * 2, 22);
        rowY_ = hero + 44;
        float x = 0, y = rowY_;
        for (size_t i = 0; i < actions_.size(); ++i) {
            const float w = (std::max)(40.f, actions_[i]->naturalWidth());
            if (x > 0 && x + w > width) { x = 0; y += 48; }
            actions_[i]->setRect(box(x, y, (std::min)(w, width), 40));
            x += w + 12;
        }
        height_ = y + 60;
        return;
    }
    cover_ = box(stacked ? (width - headerCover) * 0.5f : 0.f, 0, headerCover, headerCover);
    title_ = box(tx - titleSize() * 0.04f, ty, tw, th);
    contentTop_ = ty - 26;
    labelRect_ = box(tx, contentTop_, tw, 16);
    descriptionRect_ = box(tx, title_.bottom + 10, (std::min)(tw, 640.f), dh);
    const float my = title_.bottom + 10 + (dh > 0 ? dh + 6 : 0);
    metadataRect_ = box(tx, my, tw, 22);
    rowY_ = stacked ? my + 42 : headerCover + 28;
    float x = 0, y = rowY_;
    for (size_t i = 0; i < actions_.size(); ++i) {
        auto* b = actions_[i];
        const auto& a = data_.actions[i];
        const float w = stacked && !a.icon.empty() ? 40.f : (std::max)(40.f, b->naturalWidth());
        if (x > 0 && x + w > width) { x = 0; y += 48; }
        b->setRect(box(x, y, (std::min)(w, width), 40));
        x += w + 12;
    }
    height_ = actions_.empty() ? (std::max)(headerCover, metadataRect_.bottom) : y + 64;
}

float DetailHeader::preferredHeight(float width) {
    measure(width);
    return height_;
}

void DetailHeader::layout() { measure(rect().width()); }

void DetailHeader::paintCover(Canvas& c, const Rect& bounds) const {
    if (bounds.width() <= 0 || bounds.height() <= 0) return;
    if (!data_.cover.empty() && c.renderer().drawCachedCover(data_.cover, bounds, 1.f, radii().art)) return;
    if (data_.label == L"LIKED SONGS") {
        c.fillRounded(bounds, radii().art, colors().bgSunken);
        c.renderer().fillLinearGradient(bounds, {bounds.left, bounds.top}, {bounds.right, bounds.bottom},
            std::array<std::pair<float, gfx::Color>, 2>{{{0.f, accent().base}, {1.f, colors().bgSunken}}}.data(), 2);
        const float d = bounds.width() * .48f;
        c.icon("heart-filled", box(bounds.cx() - d / 2, bounds.cy() - d / 2, d, d), accent().onAccent);
        return;
    }
    c.fillRounded(bounds, radii().art, accent().base);
    c.text(L"\u266B", gfx::type::title, bounds, accent().onAccent, gfx::VAlign::Center, gfx::TextAlign::Center);
}

void DetailHeader::paint(Canvas& c) {
    if (opacity_ <= 0.001f) return;
    const Rect r = rect();
    const float x = r.left, y = r.top;
    c.pushOpacity(r, opacity_);
    if (data_.cinematic && !data_.stacked) {
        const Rect hero = box(x, y, r.width(), 300);
        c.fillRect(hero, colors().bgBase);
        const auto& banner = data_.banner.empty() ? data_.cover : data_.banner;
        if (!banner.empty()) c.renderer().drawCachedCover(banner, hero);
        const auto base = gfx::Color::rgb(artistBanner::baseRgb);
        const float split = y + artistBanner::textStart;
        c.renderer().fillVerticalGradient({hero.left, hero.top, hero.right, split},
            base.withAlpha(artistBanner::topAlpha), base.withAlpha(artistBanner::textAlpha));
        c.renderer().fillVerticalGradient({hero.left, split, hero.right, hero.bottom},
            base.withAlpha(artistBanner::textAlpha), base);
    }
    if (data_.standalone) {
        paintCover(c, moved(cover_, x, y));
        c.text(titleText_, moved(title_, x, y), colors().fgPrimary);
    }
    c.text(label_, moved(labelRect_, x, y), data_.cinematic && !data_.stacked
        ? gfx::Color::rgb(artistBanner::secondaryRgb) : colors().fgSecondary);
    c.text(description_, moved(descriptionRect_, x, y), colors().fgSecondary);
    c.text(metadata_, moved(metadataRect_, x, y), colors().fgPrimary);
    paintChildren(c);
    c.popLayer();
}

class CollapsingHeader::Bar final : public Widget {
public:
    explicit Bar(CollapsingHeader& owner) : owner_(owner) {}
    void rebuild(const std::vector<HeaderAction>& actions) {
        clearChildren();
        buttons.clear();
        for (const auto& a : actions) {
            auto* b = add<Button>(a.icon.empty() ? ButtonKind::Secondary : ButtonKind::IconOutline, a.label, a.icon);
            b->setTooltip(a.label);
            b->setEnabled(a.enabled);
            b->onClick = a.invoke;
            b->setVisible(false);
            buttons.push_back(b);
        }
    }
    void paint(Canvas& c) override {
        owner_.paintBar(c);
        if (owner_.frame_.buttons > 0.001f) {
            c.pushOpacity(rect(), owner_.frame_.buttons);
            c.pushTransform(rect().left, rect().top);
            for (auto* b : buttons) if (b->rect().width() > 0) b->paint(c);
            c.popTransform();
            c.popLayer();
        }
    }
    Widget* hitTest(Point p) override {
        if (!visible() || !rect().contains(p)) return nullptr;
        const Point local{p.x - rect().left, p.y - rect().top};
        for (auto it = buttons.rbegin(); it != buttons.rend(); ++it)
            if (auto* hit = (*it)->hitTest(local)) return hit;
        const float covered = owner_.frame_.docked ? owner_.frame_.barBottom : (std::max)(0.f, owner_.frame_.maskTop);
        if (local.y < covered || owner_.titleHit_.contains(local) || owner_.coverHit_.contains(local)) return this;
        return nullptr;
    }
    bool onWheel(float dy, float dx, const MouseEvent& e) override { return owner_.onWheel(dy, dx, e); }
    bool onMouseDown(const MouseEvent& e) override { return owner_.barMouseDown(e); }
    void onMouseUp(const MouseEvent& e) override { owner_.barMouseUp(e); }
    void onPointerCancel() override { owner_.editTarget_ = 0; owner_.dockPressed_ = false; }
    Rect focusRect() const override {
        return owner_.titleHit_.width() > 0 ? owner_.titleHit_ : owner_.coverHit_;
    }
    bool activatable() const override { return focusable; }
    bool onActivate() override {
        if (!owner_.header_->data().editable) return false;
        const auto edit = owner_.header_->data().onEdit;
        if (!edit) return false;
        edit();
        return true;
    }
    std::vector<Button*> buttons;
private:
    CollapsingHeader& owner_;
};

CollapsingHeader::CollapsingHeader() {
    page_ = add<ScrollPage>(28.f);
    header_ = page_->body().add<DetailHeader>();
    bar_ = add<Bar>(*this);
    bar_->hitTestVisible = true;
    hitTestVisible = false;
    clipsChildren = true;
}

void CollapsingHeader::setData(DetailHeaderData data) {
    tint_.setSource(data.cover, data.tint);
    header_->setData(data);
    bar_->rebuild(data.actions);
    bar_->focusable = data.editable && static_cast<bool>(data.onEdit);
    if (!bar_->focusable && bar_->focused()) window()->setFocus(nullptr);
    requestLayout();
    invalidate();
}

void CollapsingHeader::setClientWidth(float width) {
    width = std::isfinite(width) ? (std::max)(0.f, width) : 0.f;
    clientWidth_ = width;
    page_->setClientWidth(width);
    header_->setStacked(width > 0 && width < 600);
    requestLayout();
}

void CollapsingHeader::setColumnHeaderHeight(float height) {
    columnHeight_ = (std::max)(0.f, height);
    invalidate();
}

Button* CollapsingHeader::compactAction(size_t index) const {
    return index < bar_->buttons.size() ? bar_->buttons[index] : nullptr;
}

void CollapsingHeader::layout() {
    const Rect r = box(0, 0, rect().width(), rect().height());
    header_->setStacked((clientWidth_ > 0 ? clientWidth_ : rect().width()) < 600);
    page_->setRect(r);
    bar_->setRect(r);
    update();
}

void CollapsingHeader::update() {
    const float s = page_->scrollY();
    const Rect origin = toWindow(rect());
    Rect hr = header_->toWindow(header_->rect());
    hr = moved(hr, -origin.left, -origin.top + s);
    const Rect cover = moved(header_->coverSlot(), hr.left, hr.top);
    const Rect title = moved(header_->titleBox(), hr.left, hr.top);
    spec_ = {};
    spec_.width = rect().width();
    spec_.left = hr.left;
    spec_.cover = cover;
    spec_.title = title;
    spec_.titleScale = (std::min)(1.f, gfx::type::title.size / (std::max)(1.f, header_->titleSize()));
    spec_.contentTop = hr.top + header_->contentTop();
    spec_.dockY = hr.bottom + 28;
    const auto& siblings = page_->body().children();
    bool found = false;
    for (const auto& child : siblings) {
        if (found && child->visible()) {
            const Rect next = child->toWindow(child->rect());
            spec_.dockY = next.top - origin.top + s;
            break;
        }
        if (child.get() == header_) found = true;
    }
    spec_.columnHeaderH = columnHeight_;
    frame_ = app::collapse::compute(spec_, s);
    page_->topInset = frame_.inset;
    const bool compact = frame_.buttons > 0.5f;
    int focused = -1;
    bool fromCompact = false;
    Window* win = window();
    if (win) {
        for (size_t i = 0; i < bar_->buttons.size(); ++i) {
            if (win->focusedWidget() == header_->actionButton(i)) focused = static_cast<int>(i);
            if (win->focusedWidget() == bar_->buttons[i]) { focused = static_cast<int>(i); fromCompact = true; }
        }
    }
    const bool keyboard = win && win->focusVisible();
    header_->setCompactActions(compact);
    header_->setContentOpacity(unit((hr.bottom - s - frame_.maskTop) / 40.f));
    float right = hr.right;
    const float minActionX = hr.left + app::collapse::kBarCover + app::collapse::kBarTitleGap + 48;
    size_t count = 0;
    for (size_t i = 0; i < bar_->buttons.size(); ++i) {
        if (!header_->data().actions[i].compact) continue;
        auto* b = bar_->buttons[i];
        const float width = header_->data().actions[i].icon.empty()
            ? (std::clamp)(b->naturalWidth(), 40.f, 120.f) : 40.f;
        if (right - width < minActionX) break;
        right -= width;
        b->setRect(box(right, app::collapse::kBarCoverY, width, 40));
        right -= 12;
        ++count;
    }
    for (size_t i = 0, shown = 0; i < bar_->buttons.size(); ++i) {
        auto* b = bar_->buttons[i];
        const bool fits = header_->data().actions[i].compact && shown < count;
        if (fits) ++shown;
        else b->setRect({});
        b->setVisible(compact && fits);
    }
    const bool compactLost = fromCompact && focused >= 0 && !compactAction(static_cast<size_t>(focused))->visible();
    if (win && focused >= 0 && (fromCompact != compact || compactLost)) {
        Widget* target = compact ? static_cast<Widget*>(compactAction(static_cast<size_t>(focused)))
                                 : static_cast<Widget*>(header_->actionButton(static_cast<size_t>(focused)));
        if (target && target->visible() && target->enabled()) {
            if (keyboard) win->focusByKeyboard(target);
            else win->setFocus(target);
        } else if (compact) {
            Widget* fallback = bar_->focusable ? static_cast<Widget*>(bar_) : nullptr;
            if (!fallback) {
                for (auto* b : bar_->buttons) {
                    if (b->visible() && b->enabled()) { fallback = b; break; }
                }
            }
            if (fallback) {
                if (keyboard) win->focusByKeyboard(fallback);
                else win->setFocus(fallback);
            }
        }
    }
    coverHit_ = frame_.cover;
    const float titleRight = count == 0 || !compact ? hr.right : right + 12;
    const float w = (std::max)(0.f, (std::min)(header_->titleInkWidth() * frame_.titleScale,
                                             titleRight - frame_.titleAnchor.x));
    const float h = frame_.titleMix > 0.5f ? gfx::type::title.size * gfx::type::title.lineHeight
                                           : spec_.title.height() * frame_.titleScale;
    titleHit_ = header_->data().title.empty() ? Rect{} :
        box(frame_.titleAnchor.x, frame_.titleAnchor.y - h * 0.5f, w, h);
}

void CollapsingHeader::paint(Canvas& c) {
    update();
    tint_.paintTint(c.renderer(), rect(), frame_, 1.f, currentTheme());
    paintChildren(c);
}

void CollapsingHeader::paintBar(Canvas& c) {
    const Rect page = rect();
    if (frame_.docked) {
        const Rect bar = box(page.left, page.top, page.width(), frame_.barBottom);
        c.fillRect(bar, colors().bgBase);
        c.pushClip(bar);
        tint_.paintTint(c.renderer(), bar, frame_, 1.f, currentTheme());
        c.popClip();
        if (columnHeight_ > 0 && dockPaint_) dockPaint_(c, box(0, app::collapse::kBarH, page.width(), columnHeight_));
        if (frame_.hairline > 0.001f)
            c.hline(page.left, page.right, page.top + frame_.barBottom - 1, colors().hairDefault.mulAlpha(frame_.hairline));
    }
    const float shadow = 1 - frame_.coverProgress;
    if (shadow > 0.01f) c.shadow(frame_.cover, 4, 18 * shadow, 4 * shadow, colors().shadowCard.mulAlpha(shadow));
    header_->paintCover(c, frame_.cover);
    if (header_->data().title.empty()) return;
    const auto a = frame_.titleAnchor;
    const float k = frame_.titleScale;
    float right = spec_.title.right;
    if (frame_.buttons > 0.5f) {
        for (auto* b : bar_->buttons)
            if (b->rect().width() > 0) right = (std::min)(right, b->rect().left - 16);
    }
    const float w = (std::max)(0.f, (std::min)(spec_.title.width(), (right - a.x) / (std::max)(0.01f, k)));
    if (w <= 0) return;
    const Rect title = box(a.x, a.y - spec_.title.height() * 0.5f, w, spec_.title.height());
    c.pushScale(k, a);
    const float mix = frame_.titleMix;
    const auto titleColor = header_->cinematic() ? gfx::Color::rgb(artistBanner::textRgb) : colors().fgPrimary;
    if (mix < 0.999f) c.text(header_->titleText(), title, titleColor.mulAlpha(1 - mix));
    if (mix > 0.001f) c.text(header_->compactTitle(), title, colors().fgPrimary.mulAlpha(mix), gfx::VAlign::Center);
    c.popTransform();
}

Widget* CollapsingHeader::hitTest(Point p) {
    if (!visible() || !rect().contains(p)) return nullptr;
    update();
    return Widget::hitTest(p);
}

bool CollapsingHeader::onWheel(float dy, float dx, const MouseEvent& e) { return page_->onWheel(dy, dx, e); }

bool CollapsingHeader::barMouseDown(const MouseEvent& e) {
    dockPressed_ = frame_.docked && columnHeight_ > 0 && dockPress_ &&
        e.pos.y >= app::collapse::kBarH && e.pos.y < frame_.barBottom;
    if (dockPressed_) return true;
    if (e.button != MouseButton::Left || !header_->data().editable || !header_->data().onEdit) return false;
    editTarget_ = titleHit_.contains(e.pos) ? 1 : coverHit_.contains(e.pos) ? 2 : 0;
    return editTarget_ != 0;
}

void CollapsingHeader::barMouseUp(const MouseEvent& e) {
    if (dockPressed_) {
        dockPressed_ = false;
        if (frame_.docked && e.pos.y >= app::collapse::kBarH && e.pos.y < frame_.barBottom) {
            const auto press = dockPress_;
            if (press) press(e);
        }
        return;
    }
    const bool invoke = (editTarget_ == 1 && titleHit_.contains(e.pos)) ||
                        (editTarget_ == 2 && coverHit_.contains(e.pos));
    editTarget_ = 0;
    if (invoke) {
        const auto edit = header_->data().onEdit;
        if (edit) edit();
    }
}


} // namespace ot::ui
