#include "ui/Controls.h"

#include "core/I18n.h"
#include "core/Util.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace ot::ui {

using gfx::Color;
using gfx::Point;
using gfx::Rect;
using gfx::TextAlign;
using gfx::VAlign;
namespace type = gfx::type;

namespace {
inline Rect R(float x, float y, float w, float h) { return gfx::makeRect(x, y, w, h); }
std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
} // namespace

Color toneColor(Tone t) {
    const auto& c = colors();
    switch (t) {
    case Tone::Secondary: return c.fgSecondary;
    case Tone::Tertiary: return c.fgTertiary;
    case Tone::Accent: return accent().base;
    case Tone::OnAccent: return accent().onAccent;
    case Tone::Error: return c.error;
    case Tone::Inverse: return c.fgInverse;
    default: return c.fgPrimary;
    }
}

std::wstring formatDuration(int64_t ms, bool padMinutes) {
    if (ms < 0) ms = 0;
    const int64_t total = ms / 1000;
    const int64_t h = total / 3600, m = (total / 60) % 60, s = total % 60;
    wchar_t buf[32];
    if (h > 0) swprintf(buf, 32, L"%lld:%02lld:%02lld", h, m, s);
    else if (padMinutes) swprintf(buf, 32, L"%02lld:%02lld", m, s);
    else swprintf(buf, 32, L"%lld:%02lld", m, s);
    return buf;
}

// ---------------------------------------------------------------------------------------------------
// Label

Label::Label(std::wstring text, TextStyle style, Tone tone) : text_(std::move(text), style), tone_(tone) {
    hitTestVisible = false;
}

void Label::setText(std::wstring text) {
    if (text == text_.text()) return;
    text_.setText(std::move(text));
    requestLayout();
    invalidate();
}
void Label::setText(std::string_view utf8) { setText(ot::core::toWide(utf8)); }

void Label::setStyle(const TextStyle& s) {
    text_.setStyle(s);
    requestLayout();
    invalidate();
}

void Label::setWrap(bool wrap, int maxLines) {
    opts_.wrap = wrap;
    opts_.maxLines = maxLines;
    text_.setOptions(opts_);
    requestLayout();
}

void Label::setAlign(gfx::TextAlign a) {
    opts_.align = a;
    text_.setOptions(opts_);
}

float Label::preferredHeight(float width) {
    if (!opts_.wrap) return text_.style().size * text_.style().lineHeight;
    return std::ceil(text_.measure(width).h);
}

float Label::naturalWidth() { return std::ceil(text_.measure().w); }

void Label::paint(Canvas& c) { c.text(text_, rect(), hasCustom_ ? custom_ : toneColor(tone_), valign_); }

std::wstring Label::tooltip() const { return {}; }

// ---------------------------------------------------------------------------------------------------
// Button

Button::Button(ButtonKind kind, std::wstring label, std::string icon) : kind_(kind), icon_(std::move(icon)) {
    TextStyle style = type::body;
    switch (kind) {
    case ButtonKind::Primary:
    case ButtonKind::Secondary: style = type::body.withSize(13); break;
    case ButtonKind::Ghost: style = type::body.withSize(13); break;
    case ButtonKind::Nav: style = type::body.withWeight(500); break;
    case ButtonKind::SidebarItem: style = type::secondary; break;
    case ButtonKind::Chip: style = type::caption.withWeight(600); break;
    case ButtonKind::Link: style = type::secondary; break;
    case ButtonKind::Tab: style = type::body; break;
    default: break;
    }
    label_ = gfx::Text(std::move(label), style);
    trailing_ = gfx::Text({}, type::monoLabel);
    focusable = kind != ButtonKind::Caption && kind != ButtonKind::CaptionClose;
}

void Button::setLabel(std::wstring label) {
    if (label == label_.text()) return;
    label_.setText(std::move(label));
    requestLayout();
    invalidate();
}

void Button::setIcon(std::string icon) {
    icon_ = std::move(icon);
    invalidate();
}

void Button::setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    activeA_.to(active ? 1.f : 0.f, motion::microMs(motion::normal));
    invalidate();
}

void Button::setHeart(std::string outline, std::string filled) {
    heartOutline_ = std::move(outline);
    heartFilled_ = std::move(filled);
    invalidate();
}

void Button::pulse() {
    pop_.start(active_);
    invalidate();
}

void Button::setDestructive(bool on) {
    destructive_ = on;
    invalidate();
}

void Button::setDropdown(bool on) {
    dropdown_ = on;
    requestLayout();
    invalidate();
}

void Button::setTrailing(std::wstring trailing) {
    trailing_.setText(std::move(trailing));
    invalidate();
}

float Button::naturalWidth() {
    const float text = label_.empty() ? 0 : std::ceil(label_.measure().w);
    if (dropdown_ && kind_ == ButtonKind::Secondary) return text + 8 + 14 + metrics::pillPadX * 2;
    const float icon = icon_.empty() ? 0 : (iconSize_ > 0 ? iconSize_ : 16);
    const float gap = (text > 0 && icon > 0) ? 8.f : 0.f;
    switch (kind_) {
    case ButtonKind::Primary:
    case ButtonKind::Secondary: return text + icon + gap + metrics::pillPadX * 2;
    case ButtonKind::Ghost: return text + icon + gap + 24;
    case ButtonKind::Chip: return text + 24;
    case ButtonKind::Link: return text + (icon > 0 ? icon + 4 : 0);
    case ButtonKind::Tab: return text;
    default: return rect().width();
    }
}

void Button::onMouseEnter() {
    hover_.to(1, motion::microMs(motion::fast));
    invalidate();
}
void Button::onMouseLeave() {
    hover_.to(0, motion::microMs(motion::fast));
    invalidate();
}

bool Button::onMouseDown(const MouseEvent& e) {
    if (!enabled()) return false;
    if (e.button == MouseButton::Right) {
        if (onContext) {
            onContext(e);
            return false;
        }
        return false;
    }
    if (e.button != MouseButton::Left) return false;
    press_.to(1, motion::microMs(80), Ease::Accelerate);
    return true;
}

void Button::onMouseUp(const MouseEvent& e) {
    press_.to(0, motion::microMs(160), Ease::Decelerate);
    if (hovered() && rect().contains(e.pos) && onClick) onClick();
}

bool Button::onActivate() {
    if (!enabled() || !onClick) return false;
    press_.snap(motion::micro() ? 1.f : 0.f);
    press_.to(0, motion::microMs(motion::normal), Ease::Decelerate);
    invalidate();
    const auto click = onClick;
    click();
    return true;
}

bool Button::onKeyDown(const KeyEvent& e) {
    if ((e.vk == VK_APPS || (e.vk == VK_F10 && e.shift)) && onContext && enabled()) {
        MouseEvent me;
        const Rect wr = toWindow(rect());
        me.windowPos = {wr.left + 8, wr.bottom};
        me.pos = {rect().left + 8, rect().bottom};
        me.button = MouseButton::Right;
        const auto context = onContext;
        context(me);
        return true;
    }
    if (kind_ != ButtonKind::Tab || e.ctrl || e.alt || (e.vk != VK_LEFT && e.vk != VK_RIGHT)) return false;
    Widget* row = parent();
    if (!row) return false;
    std::vector<Button*> tabs;
    for (const auto& c : row->children()) {
        auto* b = dynamic_cast<Button*>(c.get());
        if (b && b->kind_ == ButtonKind::Tab && b->visible() && b->enabled()) tabs.push_back(b);
    }
    const auto it = std::find(tabs.begin(), tabs.end(), this);
    if (it == tabs.end() || tabs.size() < 2) return false;
    const int n = static_cast<int>(tabs.size());
    const int i = static_cast<int>(it - tabs.begin());
    Button* next = tabs[(i + (e.vk == VK_RIGHT ? 1 : n - 1)) % n];
    if (auto* w = window()) w->focusByKeyboard(next);
    next->onActivate();
    return true;
}

FocusShape Button::focusShape() const {
    switch (kind_) {
    case ButtonKind::Icon:
    case ButtonKind::IconOutline: return FocusShape::Circle;
    case ButtonKind::Primary:
    case ButtonKind::Secondary:
    case ButtonKind::Ghost:
    case ButtonKind::Nav:
    case ButtonKind::SidebarItem:
    case ButtonKind::Chip: return FocusShape::Pill;
    default: return FocusShape::Rect;
    }
}

LPCWSTR Button::cursor() const { return enabled() ? IDC_HAND : IDC_ARROW; }

void Button::paint(Canvas& c) {
    const auto& col = colors();
    const auto& acc = accent();
    const Rect r = rect();
    const float h = hover_, p = press_, a = activeA_;
    const float disabled = enabled() ? 1.f : 0.38f;
    const float iconSz = iconSize_ > 0 ? iconSize_ : 16.f;

    auto drawContent = [&](Color fg, float padX, TextAlign align) {
        const float textW = label_.empty() ? 0 : std::ceil(label_.measure().w);
        const float iconW = icon_.empty() ? 0 : iconSz;
        const float gap = (textW > 0 && iconW > 0) ? 8.f : 0.f;
        const float total = textW + iconW + gap;
        float x = align == TextAlign::Center ? r.cx() - total * 0.5f : r.left + padX;
        if (iconW > 0) {
            c.icon(icon_, R(x, r.cy() - iconW * 0.5f, iconW, iconW), fg);
            x += iconW + gap;
        }
        if (textW > 0)
            c.text(label_, R(x, r.top, std::max(0.f, r.right - x - (align == TextAlign::Center ? 0 : padX)),
                             r.height()),
                   fg, VAlign::Center);
    };

    switch (kind_) {
    case ButtonKind::Primary: {
        const float s = 1 - 0.02f * p;
        c.pushScale(s, {r.cx(), r.cy()});
        Color bg = Color::lerp(acc.base, acc.hover, h);
        bg = Color::lerp(bg, acc.pressed, p);
        c.fillPill(r, bg.mulAlpha(disabled));
        drawContent(acc.onAccent.mulAlpha(disabled), metrics::pillPadX, TextAlign::Center);
        c.popTransform();
        break;
    }
    case ButtonKind::Secondary: {
        const float s = 1 - 0.02f * p;
        c.pushScale(s, {r.cx(), r.cy()});
        c.fillPill(r, Color::lerp(col.overlayHover.withAlpha(0), col.overlayHover, h));
        if (p > 0) c.fillPill(r, col.overlayPressed.mulAlpha(p));
        if (destructive_)
            c.strokePill(r, col.error.mulAlpha((0.55f + 0.45f * h) * disabled));
        else
            c.strokePill(r, Color::lerp(col.hairControl, active_ ? acc.base : col.fgSecondary.withAlpha(0.5f),
                                        std::max(h * 0.6f, a)));
        const Color fg = (destructive_ ? col.error : Color::lerp(col.fgPrimary, acc.base, a)).mulAlpha(disabled);
        if (dropdown_) {
            const float chev = 14, padX = metrics::pillPadX;
            c.icon("chevron-down", R(r.right - padX - chev, r.cy() - chev * 0.5f, chev, chev),
                   Color::lerp(col.fgSecondary, col.fgPrimary, h).mulAlpha(disabled));
            c.text(label_, R(r.left + padX, r.top, std::max(0.f, r.width() - padX * 2 - chev - 8), r.height()), fg,
                   VAlign::Center);
        } else {
            drawContent(fg, metrics::pillPadX, TextAlign::Center);
        }
        c.popTransform();
        break;
    }
    case ButtonKind::Ghost: {
        c.pushScale(1 - 0.02f * p, {r.cx(), r.cy()});
        c.fillPill(r, col.overlayHover.mulAlpha(h));
        if (p > 0) c.fillPill(r, col.overlayPressed.mulAlpha(p));
        const Color fg = destructive_ ? col.error : Color::lerp(col.fgSecondary, col.fgPrimary, h);
        drawContent(fg.mulAlpha(disabled), 12, TextAlign::Center);
        c.popTransform();
        break;
    }
    case ButtonKind::Icon:
    case ButtonKind::IconOutline: {
        const float s = 1 + 0.04f * h - 0.08f * p;
        c.pushScale(s, {r.cx(), r.cy()});
        const float d = std::min(r.width(), r.height());
        const Rect circle = r.center(d, d);
        c.fillCircle({circle.cx(), circle.cy()}, d * 0.5f, col.overlayHover.mulAlpha(h));
        if (p > 0) c.fillCircle({circle.cx(), circle.cy()}, d * 0.5f, col.overlayPressed.mulAlpha(p));
        if (kind_ == ButtonKind::IconOutline)
            c.strokeCircle({circle.cx(), circle.cy()}, d * 0.5f,
                           Color::lerp(col.hairControl, col.fgSecondary.withAlpha(0.6f), h));
        Color fg = Color::lerp(col.fgSecondary, col.fgPrimary, h);
        const float is = iconSize_ > 0 ? iconSize_ : (d >= 48 ? 18.f : 16.f);
        if (!heartOutline_.empty()) {
            pop_.draw(c.renderer(), circle.center(is, is), active_, widen(heartOutline_), widen(heartFilled_),
                      fg.mulAlpha(disabled), acc.base.mulAlpha(disabled));
        } else {
            fg = Color::lerp(fg, acc.base, a);
            c.icon(icon_, circle.center(is, is), fg.mulAlpha(disabled));
        }
        c.popTransform();
        break;
    }
    case ButtonKind::Caption:
    case ButtonKind::CaptionClose: {
        const Rect hit = r.center(40, 28);
        if (kind_ == ButtonKind::CaptionClose) {
            const Color fill = Color::lerp(acc.base, acc.pressed, p);
            const Color ink = Color::rgb(0x0F0D0B), white = Color::rgb(0xFFFFFF);
            const float lum = fill.luminance();
            const Color on = (lum + 0.05f) / (ink.luminance() + 0.05f) >=
                                     (white.luminance() + 0.05f) / (lum + 0.05f)
                                 ? ink
                                 : white;
            c.fillRounded(hit, radii().surface, fill.mulAlpha(std::max(h, p)));
            c.icon(icon_, r.center(12, 12), Color::lerp(col.fgSecondary, on, std::max(h, p)));
        } else {
            c.fillRounded(hit, radii().surface, col.captionHover.mulAlpha(h));
            if (p > 0) c.fillRounded(hit, radii().surface, col.overlayPressed.mulAlpha(p));
            c.icon(icon_, r.center(12, 12), Color::lerp(col.fgSecondary, col.fgPrimary, h));
        }
        break;
    }
    case ButtonKind::Nav: {
        c.fillPill(r, col.overlaySelected.mulAlpha(a));
        c.fillPill(r, col.overlayHover.mulAlpha(h * (1 - a)));
        if (p > 0) c.fillPill(r, col.overlayPressed.mulAlpha(p * 0.6f));
        const Color fg = Color::lerp(Color::lerp(col.fgSecondary, col.fgPrimary, h), col.fgPrimary, a);
        const Color ic = Color::lerp(fg, acc.base, a);
        const float is = metrics::navIcon;
        const float labelW = r.width() - 36 - is;
        const float show = std::clamp((labelW - 16) / 64.f, 0.f, 1.f);
        c.icon(icon_, R(r.cx() - is * 0.5f + (r.left + 12 - (r.cx() - is * 0.5f)) * (1 - show), r.cy() - is * 0.5f,
                        is, is),
               ic);
        if (show > 0.01f) {
            label_.setStyle(type::body.withWeight(active_ ? 600.f : 500.f));
            c.text(label_, R(r.left + 12 + is + 12, r.top, labelW, r.height()), fg.mulAlpha(show), VAlign::Center);
        }
        break;
    }
    case ButtonKind::SidebarItem: {
        c.fillPill(r, col.overlaySelected.mulAlpha(a));
        c.fillPill(r, col.overlayHover.mulAlpha(h * (1 - a)));
        if (p > 0) c.fillPill(r, col.overlayPressed.mulAlpha(p * 0.6f));
        const Color fg = Color::lerp(Color::lerp(col.fgSecondary, col.fgPrimary, h), col.fgPrimary, a);
        float right = r.right - 12;
        if (!trailing_.empty()) {
            const float tw = std::ceil(trailing_.measure().w);
            c.text(trailing_, R(right - tw, r.top, tw + 1, r.height()), col.fgTertiary, VAlign::Center);
            right -= tw + 10;
        }
        float x = r.left + 12;
        if (!icon_.empty()) {
            c.icon(icon_, R(x, r.cy() - 7, 14, 14), acc.base);
            x += 20;
        }
        label_.setStyle(type::secondary.withWeight(active_ ? 600.f : 400.f));
        c.text(label_, R(x, r.top, right - x, r.height()), fg, VAlign::Center);
        break;
    }
    case ButtonKind::Chip: {
        c.pushScale(1 - 0.02f * p, {r.cx(), r.cy()});
        c.fillPill(r, acc.base.mulAlpha(a));
        c.fillPill(r, col.overlayHover.mulAlpha(h * (1 - a)));
        if (p > 0) c.fillPill(r, col.overlayPressed.mulAlpha(p * (1 - a)));
        c.strokePill(r, Color::lerp(col.hairControl, col.fgSecondary.withAlpha(0.5f), h * 0.6f).mulAlpha(1 - a));
        const Color fg = Color::lerp(Color::lerp(col.fgSecondary, col.fgPrimary, h), acc.onAccent, a);
        c.text(label_, r.inset(12, 0), fg, VAlign::Center);
        c.popTransform();
        break;
    }
    case ButtonKind::Link: {
        const Color fg = Color::lerp(col.fgSecondary, col.fgPrimary, h);
        const float tw = std::ceil(label_.measure().w);
        c.text(label_, R(r.left, r.top, tw + 1, r.height()), fg, VAlign::Center);
        if (!icon_.empty()) c.icon(icon_, R(r.left + tw + 4 + 2 * h, r.cy() - 7, 14, 14), fg);
        break;
    }
    case ButtonKind::Tab: {
        const Color fg = Color::lerp(Color::lerp(col.fgSecondary, col.fgPrimary, h), col.fgPrimary, a);
        c.text(label_, R(r.left, r.top, r.width() + 1, r.height() - 2), fg, VAlign::Center);
        if (a > 0.01f) {
            const float w = r.width() * a;
            c.fillRect(R(r.cx() - w * 0.5f, r.bottom - 2, w, 2), acc.base);
        }
        break;
    }
    }
}

// ---------------------------------------------------------------------------------------------------
// PlayButton

PlayButton::PlayButton(Look look) : look_(look) { focusable = true; }

bool PlayButton::onActivate() {
    if (!enabled() || !onClick) return false;
    press_.snap(motion::micro() ? 1.f : 0.f);
    press_.to(0, motion::microMs(motion::medium), Ease::Spring);
    invalidate();
    const auto click = onClick;
    click();
    return true;
}

void PlayButton::setPlaying(bool playing) {
    if (playing_ == playing) return;
    playing_ = playing;
    morph_.to(playing ? 1.f : 0.f, motion::medium, Ease::Standard);
    invalidate();
}

void PlayButton::setLoading(bool loading) {
    if (loading_ == loading) return;
    loading_ = loading;
    invalidate();
}

bool PlayButton::onMouseDown(const MouseEvent& e) {
    if (e.button != MouseButton::Left) return false;
    press_.to(1, motion::microMs(motion::fast), Ease::Accelerate);
    return true;
}

void PlayButton::onMouseUp(const MouseEvent& e) {
    press_.to(0, motion::microMs(motion::medium), Ease::Spring);
    if (rect().contains(e.pos) && onClick) onClick();
}

void PlayButton::paintOutlineGlyph(Canvas& c, Point center, float size, Color color, float stroke) {
    struct P {
        float x, y;
    };
    static constexpr P playL[4] = {{7.5f, 5.5f}, {13.f, 8.75f}, {13.f, 15.25f}, {7.5f, 18.5f}};
    static constexpr P playR[4] = {{13.f, 8.75f}, {18.5f, 12.f}, {18.5f, 12.f}, {13.f, 15.25f}};
    static constexpr P pauseL[4] = {{6.f, 5.5f}, {10.5f, 5.5f}, {10.5f, 18.5f}, {6.f, 18.5f}};
    static constexpr P pauseR[4] = {{13.5f, 5.5f}, {18.f, 5.5f}, {18.f, 18.5f}, {13.5f, 18.5f}};
    const float m = std::clamp(morph_.value(), 0.f, 1.f);
    const float k = size / 24.f;
    auto at = [&](P a, P b) {
        return Point{center.x + (a.x + (b.x - a.x) * m - 12.f) * k, center.y + (a.y + (b.y - a.y) * m - 12.f) * k};
    };
    Point L[4], R[4];
    for (int i = 0; i < 4; ++i) {
        L[i] = at(playL[i], pauseL[i]);
        R[i] = at(playR[i], pauseR[i]);
    }
    if (m <= 0.001f) {
        const Point tri[3] = {L[0], R[1], L[3]};
        c.polyline(tri, 3, color, stroke, true);
        return;
    }
    if (m >= 0.999f) {
        c.polyline(L, 4, color, stroke, true);
        c.polyline(R, 4, color, stroke, true);
        return;
    }
    const float t = std::clamp(m / 0.4f, 0.f, 1.f);
    const float a = t * t * (3 - 2 * t);
    const Point leftOuter[4] = {L[1], L[0], L[3], L[2]};
    c.polyline(leftOuter, 4, color, stroke);
    c.polyline(R, 4, color, stroke);
    c.line(L[1], L[2], color.mulAlpha(a), stroke);
    c.line(R[3], R[0], color.mulAlpha(a), stroke);
    c.line(L[1], R[0], color.mulAlpha(1 - a), stroke);
    c.line(L[2], R[3], color.mulAlpha(1 - a), stroke);
}

void PlayButton::paint(Canvas& c) {
    const Rect r = rect();
    const float d = std::min(r.width(), r.height());
    const float s = 1 + 0.04f * hover_ - 0.08f * press_;
    const auto& acc = accent();
    const auto& col = colors();
    const float alpha = enabled() ? 1.f : 0.38f;
    if (look_ == Look::Outline) {
        const Point center{r.cx(), r.cy()};
        const float h = hover_;
        constexpr float ring = 1.25f;
        c.pushScale(s, center);
        c.fillCircle(center, d * 0.5f, acc.tint12.mulAlpha(h * alpha));
        const Color fg = Color::lerp(col.fgPrimary, acc.base, h).mulAlpha(alpha);
        const float glyph = std::round(d * 0.5f);
        const float stroke = d >= 44 ? 1.6f : 1.5f;
        if (loading_) {
            const bool animate = motion::micro();
            const float t = animate ? static_cast<float>(std::fmod(frame::now(), 1100.0) / 1100.0) : 0.f;
            c.strokeCircle(center, d * 0.5f, col.hairControl.mulAlpha(alpha), ring);
            c.arc(center, d * 0.5f - ring * 0.5f, t * 360.f, 100.f, acc.base.mulAlpha(alpha), ring + 0.25f);
            paintOutlineGlyph(c, center, glyph, fg.mulAlpha(0.45f), stroke);
            if (animate) frame::requestNext();
        } else {
            c.strokeCircle(center, d * 0.5f, fg, ring);
            paintOutlineGlyph(c, center, glyph, fg, stroke);
        }
        c.popTransform();
        return;
    }
    const Color hovered = Color::lerp(acc.base, acc.hover, hover_);
    const Color bg = Color::lerp(hovered, acc.pressed, press_).mulAlpha(alpha);
    const Color fg = acc.onAccent;
    c.pushScale(s, {r.cx(), r.cy()});
    c.fillCircle({r.cx(), r.cy()}, d * 0.5f, bg);
    const float is = d >= 56 ? 20.f : d >= 48 ? 16.f : 14.f;
    if (loading_) {
        const bool animate = motion::micro();
        const float t = animate ? static_cast<float>(std::fmod(frame::now(), 900.0) / 900.0) : 0.f;
        c.arc({r.cx(), r.cy()}, is * 0.55f, t * 360.f, 270.f, fg, 1.75f);
        if (animate) frame::requestNext();
    } else {
        const float glyph = std::round(is * 1.15f);
        paintOutlineGlyph(c, {r.cx(), r.cy()}, glyph, fg, std::max(1.f, glyph * 0.075f));
    }
    c.popTransform();
}

// ---------------------------------------------------------------------------------------------------
// Toggle

void Toggle::setOn(bool on, bool animate) {
    on_ = on;
    if (animate) knob_.to(on ? 1.f : 0.f, motion::microMs(motion::normal));
    else knob_.snap(on ? 1.f : 0.f);
    invalidate();
}

bool Toggle::onMouseDown(const MouseEvent& e) {
    if (!enabled() || e.button != MouseButton::Left) return false;
    press_.to(1, motion::microMs(80), Ease::Accelerate);
    return true;
}

void Toggle::onMouseUp(const MouseEvent& e) {
    press_.to(0, motion::microMs(160), Ease::Decelerate);
    if (!rect().contains(e.pos)) return;
    setOn(!on_);
    if (onChange) onChange(on_);
}

bool Toggle::onActivate() {
    if (!enabled()) return false;
    setOn(!on_);
    if (onChange) onChange(on_);
    return true;
}

void Toggle::paint(Canvas& c) {
    const auto& col = colors();
    const auto& acc = accent();
    const Rect track = rect().center(40, 22);
    const float k = knob_;
    const float h = enabled() ? hover_.value() : 0.f, p = press_.value();
    c.fillPill(track, Color::lerp(acc.base, acc.hover, h).mulAlpha(k));
    c.strokePill(track, Color::lerp(col.hairControl, col.fgSecondary.withAlpha(0.6f), h).mulAlpha(1 - k));
    const float stretch = 4 * p;
    const float x = track.left + 3 + (18 - stretch) * k;
    const Color knob = Color::lerp(Color::lerp(col.fgSecondary, col.fgPrimary, h), acc.onAccent, k);
    c.fillPill(R(x, track.cy() - 8, 16 + stretch, 16), knob.mulAlpha(enabled() ? 1 : 0.38f));
}

// ---------------------------------------------------------------------------------------------------
// Slider

Slider::Slider(Look look) : look_(look) { focusable = true; }

bool Slider::onKeyDown(const KeyEvent& e) {
    if (e.ctrl || e.alt || dragging_ || !enabled()) return false;
    const float step = keyStep > 0 ? keyStep : (look_ == Look::Seek || look_ == Look::Wave ? 0.02f : 0.05f);
    float v = value_;
    switch (e.vk) {
    case VK_LEFT:
    case VK_DOWN: v -= step; break;
    case VK_RIGHT:
    case VK_UP: v += step; break;
    case VK_NEXT: v -= 0.1f; break;
    case VK_PRIOR: v += 0.1f; break;
    case VK_HOME: v = 0; break;
    case VK_END: v = 1; break;
    default: return false;
    }
    value_ = std::clamp(v, 0.f, 1.f);
    if (onCommit) onCommit(value_);
    invalidate();
    return true;
}

Rect Slider::focusRect() const {
    const Rect r = rect();
    if (look_ == Look::Wave) return R(r.left + r.width() * value() - 9, r.cy() - 9, 18, 18);
    const float cy = look_ == Look::Seek ? r.top + 1 : r.cy();
    const float d = look_ == Look::Seek ? 8.f : 12.f;
    return R(r.left + r.width() * value() - d * 0.5f, cy - d * 0.5f, d, d);
}

void Slider::setValue(float v) {
    v = std::clamp(v, 0.f, 1.f);
    if (v == value_) return;
    value_ = v;
    if (!dragging_) invalidate();
}

float Slider::fractionAt(float x) const {
    const Rect r = rect();
    return r.width() > 0 ? std::clamp((x - r.left) / r.width(), 0.f, 1.f) : 0.f;
}

Widget* Slider::hitTest(Point p) {
    const Rect r = rect();
    const Rect hit{ r.left, r.top - hitPadding, r.right, r.bottom + hitPadding };
    return (visible() && hit.contains(p)) ? this : nullptr;
}

bool Slider::onMouseDown(const MouseEvent& e) {
    if (!enabled() || e.button != MouseButton::Left) return false;
    dragging_ = true;
    drag_.to(1, motion::microMs(80), Ease::Accelerate);
    dragValue_ = fractionAt(e.pos.x);
    if (onScrub) onScrub(dragValue_);
    invalidate();
    return true;
}

void Slider::onMouseMove(const MouseEvent& e) {
    hoverFrac_ = fractionAt(e.pos.x);
    if (dragging_) {
        dragValue_ = hoverFrac_;
        if (onScrub) onScrub(dragValue_);
    }
    invalidate();
}

void Slider::onMouseUp(const MouseEvent& e) {
    if (!dragging_) return;
    dragging_ = false;
    drag_.to(0, motion::microMs(160), Ease::Decelerate);
    value_ = fractionAt(e.pos.x);
    if (onCommit) onCommit(value_);
    invalidate();
}

void Slider::onPointerCancel() {
    if (!dragging_) return;
    dragging_ = false;
    drag_.snap(0);
    hoverFrac_ = 0;
    if (onCancel) onCancel();
    invalidate();
}

bool Slider::onWheel(float dy, float, const MouseEvent&) {
    if (!enabled() || dragging_ || look_ != Look::Volume || dy == 0) return false;
    value_ = std::clamp(value_ + dy * 0.05f, 0.f, 1.f);
    if (onCommit) onCommit(value_);
    invalidate();
    return true;
}

void Slider::setFlowing(bool on) {
    const float target = on ? 1.f : 0.f;
    if (flow_.target() == target) return;
    flow_.to(target, motion::lyrics, Ease::Standard);
    invalidate();
}

namespace {
bool g_flatSeek = false;
}
bool flatSeek() { return g_flatSeek; }
void setFlatSeek(bool flat) { g_flatSeek = flat; }

bool Slider::waveMoving() const {
    return look_ == Look::Wave && flow_.target() > 0.5f && !motion::reduced() && motion::systemAnimations() &&
           !g_flatSeek;
}

float wavePhase(double ms) {
    if (motion::reduced() || !motion::systemAnimations()) return 0.f;
    constexpr double period = 1900;
    return static_cast<float>(std::fmod(ms, period) / period * 2.0 * std::numbers::pi);
}

void drawWaveLine(Canvas& c, float x, float y, float w, const WaveLine& s) {
    if (w <= 0) return;
    const float x1 = x + w;
    const float xv = s.full ? x1 : x + w * std::clamp(s.value, 0.f, 1.f);
    const float restFrom = std::min(x1, xv + s.gap);
    if (!s.full && x1 - restFrom > 0.5f) {
        c.line({restFrom, y}, {x1, y}, s.rest, s.restStroke);
        const float xb = x + w * std::clamp(s.buffered, 0.f, 1.f);
        if (xb > restFrom + 0.5f) c.line({restFrom, y}, {xb, y}, s.bufferedColor, s.restStroke);
    }
    const float end = s.full ? x1 : std::max(x, xv - s.gap);
    if (end - x < 0.5f) return;
    if (s.amp < 0.05f || !std::isfinite(s.wavelength) || s.wavelength < 1.f) {
        c.line({x, y}, {end, y}, s.played, s.stroke);
        return;
    }
    const float k = 2.f * std::numbers::pi_v<float> / s.wavelength;
    const float rampIn = s.wavelength * 0.5f, rampOut = s.wavelength * 0.75f;
    const float step = s.wavelength / 16.f;
    auto smooth = [](float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t * t * (3 - 2 * t);
    };
    static std::vector<Point> pts;
    pts.clear();
    const int segments = static_cast<int>((std::clamp)(std::ceil((end - x) / step), 1.f, 8192.f));
    for (int i = 0; i <= segments; ++i) {
        const float px = x + (end - x) * (static_cast<float>(i) / segments);
        const float env = smooth((px - x) / rampIn) * smooth((end - px) / rampOut);
        pts.push_back({px, y - s.amp * env * std::sin(k * (px - x) - s.phase)});
    }
    c.polyline(pts.data(), pts.size(), s.played, s.stroke);
}

void Slider::setMarks(std::vector<float> marks) {
    std::erase_if(marks, [](float m) { return !(m > 0.f && m < 1.f); });
    if (marks == marks_) return;
    marks_ = std::move(marks);
    invalidate();
}

void Slider::paintMarks(Canvas& c, float cy, float height, Color color) {
    const Rect r = rect();
    float lastX = -1e9f;
    for (float m : marks_) {
        const float x = std::round(r.left + r.width() * m);
        if (x - lastX < 3) continue;
        lastX = x;
        c.fillRect(R(x - 0.5f, cy - height * 0.5f, 1.f, height), color);
    }
}

void Slider::paintWave(Canvas& c) {
    const auto& col = colors();
    const auto& acc = accent();
    const Rect r = rect();
    const float h = std::max({hover_.value(), drag_.value(), keyboardFocused() ? 1.f : 0.f});
    const bool on = enabled();
    const float alpha = on || live_ ? 1.f : 0.38f;
    const bool head = on && !live_;
    const float headW = 3.f + 1.f * h, headH = 12.f + 6.f * h;
    WaveLine s;
    s.value = value();
    s.buffered = buffered_;
    s.full = live_;
    s.amp = g_flatSeek ? 0.f : kWaveAmp * flow_.value();
    s.phase = wavePhase(frame::now());
    s.stroke = 1.75f;
    s.restStroke = 1.75f;
    s.gap = head ? headW * 0.5f + 3.f : 0.f;
    s.played = acc.base.mulAlpha(alpha);
    s.rest = col.hairStrong.mulAlpha(alpha);
    s.bufferedColor = col.fgTertiary.mulAlpha(0.7f * alpha);
    const float cy = r.cy();
    drawWaveLine(c, r.left, cy, r.width(), s);
    if (!marks_.empty()) paintMarks(c, cy, 8.f, col.fgTertiary.mulAlpha(alpha));
    if (head) {
        const float x = r.left + r.width() * s.value;
        c.fillPill(R(x - headW * 0.5f, cy - headH * 0.5f, headW, headH), acc.base);
    }
}

void Slider::paint(Canvas& c) {
    if (look_ == Look::Wave) return paintWave(c);
    const auto& col = colors();
    const auto& acc = accent();
    const Rect r = rect();
    const float d = drag_.value();
    const float h = std::max({hover_.value(), d, keyboardFocused() ? 1.f : 0.f});
    const float trackH = 2 + 2 * h;
    const float cy = look_ == Look::Seek ? r.top + 1 : r.cy();
    const Rect track{r.left, cy - trackH * 0.5f, r.right, cy + trackH * 0.5f};
    c.fillRect(track, col.hairDefault);
    if (look_ == Look::Seek && buffered_ > 0)
        c.fillRect(R(r.left, track.top, r.width() * std::clamp(buffered_, 0.f, 1.f), trackH), acc.tint25);
    const float v = value();
    c.fillRect(R(r.left, track.top, r.width() * v, trackH), look_ == Look::Plain ? col.fgPrimary : acc.base);
    if (!marks_.empty()) paintMarks(c, cy, trackH + 4, col.fgTertiary);
    const float handle = (look_ == Look::Seek ? 8.f : 12.f) * (0.6f + 0.4f * h) * (1 + 0.15f * d);
    const Color thumb = look_ == Look::Plain ? col.fgPrimary : acc.base;
    if (d > 0.01f)
        c.fillCircle({r.left + r.width() * v, cy}, handle * 0.5f + 5,
                     (look_ == Look::Plain ? col.overlayPressed : acc.tint12).mulAlpha(d));
    if (h > 0.01f || look_ != Look::Seek)
        c.fillCircle({r.left + r.width() * v, cy}, handle * 0.5f, thumb.mulAlpha(look_ == Look::Seek ? h : 1.f));
}

// ---------------------------------------------------------------------------------------------------
// Knob

void Knob::setValue(float v) {
    v = std::clamp(v, 0.f, 1.f);
    if (v == value_) return;
    value_ = v;
    angle_.to(v, motion::microMs(motion::normal));
    invalidate();
}

bool Knob::onMouseDown(const MouseEvent& e) {
    if (!enabled() || e.button != MouseButton::Left) return false;
    drag_.to(1, motion::microMs(motion::fast));
    dragStartValue_ = value_;
    dragStartY_ = e.windowPos.y;
    return true;
}

void Knob::onMouseMove(const MouseEvent& e) {
    if (!pressed()) return;
    const float v = std::clamp(dragStartValue_ + (dragStartY_ - e.windowPos.y) / 150.f, 0.f, 1.f);
    value_ = v;
    angle_.snap(v);
    if (onChange) onChange(v);
    invalidate();
}

bool Knob::onWheel(float dy, float, const MouseEvent&) {
    if (!enabled() || dy == 0) return false;
    setValue(value_ + dy * 0.05f);
    if (onChange) onChange(value_);
    return true;
}

bool Knob::onKeyDown(const KeyEvent& e) {
    if (e.ctrl || e.alt || !enabled()) return false;
    float v = value_;
    switch (e.vk) {
    case VK_UP:
    case VK_RIGHT: v += 0.05f; break;
    case VK_DOWN:
    case VK_LEFT: v -= 0.05f; break;
    case VK_PRIOR: v += 0.1f; break;
    case VK_NEXT: v -= 0.1f; break;
    case VK_HOME: v = 0; break;
    case VK_END: v = 1; break;
    default: return false;
    }
    setValue(v);
    if (onChange) onChange(value_);
    return true;
}

bool Knob::onActivate() {
    if (!enabled()) return false;
    if (value_ > 0.001f) {
        unmuted_ = value_;
        setValue(0);
    } else {
        setValue(unmuted_ > 0.001f ? unmuted_ : 0.5f);
    }
    if (onChange) onChange(value_);
    return true;
}

std::wstring Knob::tooltip() const {
    return ot::core::toWide(ot::core::I18n::get().tr("Ses ")) + std::to_wstring(std::lround(value_ * 100));
}

void Knob::paint(Canvas& c) {
    const auto& col = colors();
    const auto& acc = accent();
    const Rect r = rect().center(36, 36);
    const Point center{r.cx(), r.cy()};
    c.strokeCircle(center, 18, Color::lerp(Color::lerp(col.hairControl, col.fgSecondary, hover_), col.fgPrimary, drag_));
    const float v = angle_;
    const float deg = -135.f + 270.f * v;
    if (v > 0.001f) c.arc(center, 15.5f, -135.f, 270.f * v, acc.tint25, 1.5f);
    const float rad = (deg - 90.f) * std::numbers::pi_v<float> / 180.f;
    const Point a{center.x + std::cos(rad) * 3.f, center.y + std::sin(rad) * 3.f};
    const Point b{center.x + std::cos(rad) * 13.f, center.y + std::sin(rad) * 13.f};
    c.line(a, b, value_ <= 0.001f ? col.fgTertiary : acc.base, 2.f);
}

// ---------------------------------------------------------------------------------------------------

void Spinner::paint(Canvas& c) {
    const Rect r = rect().center(size_, size_);
    const bool animate = motion::micro();
    const float t = animate ? static_cast<float>(std::fmod(frame::now(), 900.0) / 900.0) : 0.f;
    c.arc({r.cx(), r.cy()}, (std::max)(0.f, size_ * 0.5f - 1), t * 360.f, 270.f, accent().base, 1.75f);
    if (animate) frame::requestNext();
}

void Hairline::paint(Canvas& c) { c.hline(rect().left, rect().right, rect().top, colors().hairDefault); }

} // namespace ot::ui
