#include "ui/SettingsStudioPages.h"

#include "core/I18n.h"
#include "gfx/Corners.h"
#include "gfx/Theme.h"
#include "core/CustomTheme.h"
#include "core/SettingsHelpers.h"
#include "core/Util.h"
#include "core/Wave3CHelpers.h"
#include "audio/EqPresets.h"
#include "ui/Canvas.h"
#include "ui/Controls.h"
#include "ui/PageHost.h"
#include "ui/Tokens.h"
#include "ui/TextBox.h"
#include "ui/Window.h"
#include "remote/RemoteState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <limits>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

namespace ot::ui::detail {
namespace {

using gfx::Rect;

constexpr std::array<std::string_view, 4> kProxyModes{"system", "off", "http", "socks5"};
constexpr std::array<std::string_view, 3> kAiModes{"off", "mark", "hide"};
constexpr std::array<int, 5> kBitrates{320, 256, 192, 128, 0};
constexpr std::array<std::wstring_view, 10> kBandNames{
    L"31 Hz", L"62 Hz", L"125 Hz", L"250 Hz", L"500 Hz", L"1 kHz", L"2 kHz", L"4 kHz", L"8 kHz", L"16 kHz"};
constexpr std::array<std::wstring_view, 6> kDarkPresets{
    L"Default", L"AMOLED", L"Graphite", L"Nocturne Volt", L"Nord", L"Sepia"};
constexpr std::array<std::string_view, 6> kDarkPresetKeys{
    "dark", "amoled", "graphite", "nocturne-volt", "nord", "sepia"};
constexpr std::array<std::wstring_view, 3> kLightPresets{L"Default", L"Pastel", L"Snow"};
constexpr std::array<std::string_view, 3> kLightPresetKeys{"light", "pastel", "snow"};
constexpr std::array<std::wstring_view, 2> kFontNames{L"Bricolage Grotesque", L"JetBrains Mono"};

std::wstring dbLabel(float db) {
    const int value = static_cast<int>(std::lround(db * 2.0f)) * 5;
    return std::wstring(value > 0 ? L"+" : L"") + std::to_wstring(value / 10) +
           (std::abs(value) % 10 ? L".5 dB" : L" dB");
}

struct Hsv {
    float h = 0.0f;
    float s = 0.0f;
    float v = 0.0f;
};

Hsv toHsv(gfx::Color color) {
    const float hi = (std::max)({color.r, color.g, color.b});
    const float lo = (std::min)({color.r, color.g, color.b});
    const float delta = hi - lo;
    Hsv result;
    result.v = hi;
    result.s = hi <= 0.0f ? 0.0f : delta / hi;
    if (delta > 0.00001f) {
        if (hi == color.r) result.h = 60.0f * std::fmod((color.g - color.b) / delta, 6.0f);
        else if (hi == color.g) result.h = 60.0f * ((color.b - color.r) / delta + 2.0f);
        else result.h = 60.0f * ((color.r - color.g) / delta + 4.0f);
        if (result.h < 0.0f) result.h += 360.0f;
    }
    return result;
}

gfx::Color fromHsv(Hsv hsv) {
    hsv.h = std::fmod((std::max)(0.0f, hsv.h), 360.0f);
    hsv.s = std::clamp(hsv.s, 0.0f, 1.0f);
    hsv.v = std::clamp(hsv.v, 0.0f, 1.0f);
    const float c = hsv.v * hsv.s;
    const float x = c * (1.0f - std::abs(std::fmod(hsv.h / 60.0f, 2.0f) - 1.0f));
    const float m = hsv.v - c;
    float r = 0, g = 0, b = 0;
    if (hsv.h < 60.0f) { r = c; g = x; }
    else if (hsv.h < 120.0f) { r = x; g = c; }
    else if (hsv.h < 180.0f) { g = c; b = x; }
    else if (hsv.h < 240.0f) { g = x; b = c; }
    else if (hsv.h < 300.0f) { r = x; b = c; }
    else { r = c; b = x; }
    return {r + m, g + m, b + m, 1.0f};
}

std::string hexColor(gfx::Color color) {
    const auto channel = [](float value) { return std::clamp(static_cast<int>(std::lround(value * 255)), 0, 255); };
    char text[8]{};
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", channel(color.r), channel(color.g), channel(color.b));
    return text;
}

void applyAccent(ShellState& state, Hsv hsv) {
    state.theme.accent = fromHsv(hsv);
    state.theme.accentHover = {(std::min)(1.0f, state.theme.accent.r * 1.08f + 0.02f),
                               (std::min)(1.0f, state.theme.accent.g * 1.08f + 0.02f),
                               (std::min)(1.0f, state.theme.accent.b * 1.08f + 0.02f), 1.0f};
    state.theme.onAccent = gfx::Theme::readable(state.theme.accent);
    state.fixedAccent = hexColor(state.theme.accent);
    state.accentMode = 1;
    state.requestThemeChange = true;
}

class LabeledActionRow final : public Widget {
public:
    LabeledActionRow(std::wstring title, std::wstring detail, std::wstring action,
                     std::string tooltip, std::function<void()> activate)
        : title_(add<Label>(std::move(title), gfx::type::body, Tone::Primary)),
          detail_(add<Label>(std::move(detail), gfx::type::secondary, Tone::Secondary)),
          button_(add<Button>(ButtonKind::Secondary, std::move(action))) {
        hitTestVisible = false;
        detail_->setWrap(true, 2);
        if (!tooltip.empty()) button_->setTooltip(ot::core::toWide(tooltip));
        button_->onClick = std::move(activate);
    }
    Button* button() const { return button_; }
    Label* titleLabel() const { return title_; }
    Label* detailLabel() const { return detail_; }
    float preferredHeight(float width) override {
        const bool stacked = width < 520.0f;
        if (stacked) return 114.0f;
        const float maxBtnW = (std::min)(280.0f, width * 0.42f);
        const float rightW = std::clamp(std::ceil(button_->naturalWidth()) + 8.0f, 96.0f, maxBtnW);
        const float textW = (std::max)(80.0f, width - rightW - 36.0f);
        const float detailH = detail_->text().empty() ? 0.0f : detail_->preferredHeight(textW);
        return (std::max)(66.0f, 16.0f + 22.0f + detailH + 16.0f);
    }
    void layout() override {
        const Rect r = rect();
        const bool stacked = r.width() < 520.0f;
        if (stacked) {
            title_->setRect({0, 12, r.width(), 34});
            detail_->setRect({0, 34, r.width(), 64});
            button_->setRect({0, 68, (std::min)(r.width(), std::clamp(std::ceil(button_->naturalWidth()) + 8.0f, 120.0f, r.width())), 104});
        } else {
            const float maxBtnW = (std::min)(280.0f, r.width() * 0.42f);
            const float rightWidth = std::clamp(std::ceil(button_->naturalWidth()) + 8.0f, 96.0f, maxBtnW);
            const float textW = (std::max)(80.0f, r.width() - rightWidth - 36.0f);
            const float detailH = detail_->text().empty() ? 0.0f : detail_->preferredHeight(textW);
            const float totalTextH = 22.0f + (detailH > 0.0f ? detailH + 2.0f : 0.0f);
            const float topY = (r.height() - totalTextH) * 0.5f;
            title_->setRect({0, topY, textW, topY + 22.0f});
            detail_->setRect({0, topY + 24.0f, textW, topY + 24.0f + detailH});
            const float btnTop = (r.height() - 36.0f) * 0.5f;
            button_->setRect({r.width() - rightWidth, btnTop, r.width(), btnTop + 36.0f});
        }
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.hline(r.left, r.right, r.bottom - 1.0f, colors().hairSubtle);
        paintChildren(c);
    }

private:
    Label* title_;
    Label* detail_;
    Button* button_;
};

class ToggleRow final : public Widget {
public:
    ToggleRow(std::wstring title, std::wstring detail, std::string tooltip,
              std::function<void(bool)> change)
        : title_(add<Label>(std::move(title), gfx::type::body, Tone::Primary)),
          detail_(add<Label>(std::move(detail), gfx::type::secondary, Tone::Secondary)),
          toggle_(add<Toggle>()) {
        hitTestVisible = false;
        detail_->setWrap(true, 2);
        if (!tooltip.empty()) toggle_->setTooltip(ot::core::toWide(tooltip));
        toggle_->onChange = std::move(change);
    }
    Toggle* toggle() const { return toggle_; }
    float preferredHeight(float width) override {
        const float textW = (std::max)(80.0f, width - 76.0f);
        const float detailH = detail_->text().empty() ? 0.0f : detail_->preferredHeight(textW);
        return (std::max)(64.0f, 15.0f + 22.0f + detailH + 15.0f);
    }
    void layout() override {
        const Rect r = rect();
        const float textW = (std::max)(80.0f, r.width() - 76.0f);
        const float detailH = detail_->text().empty() ? 0.0f : detail_->preferredHeight(textW);
        const float totalTextH = 22.0f + (detailH > 0.0f ? detailH + 2.0f : 0.0f);
        const float topY = (r.height() - totalTextH) * 0.5f;
        title_->setRect({0, topY, textW, topY + 22.0f});
        detail_->setRect({0, topY + 24.0f, textW, topY + 24.0f + detailH});
        const float tTop = (r.height() - 24.0f) * 0.5f;
        toggle_->setRect({r.width() - 40.0f, tTop, r.width(), tTop + 24.0f});
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.hline(r.left, r.right, r.bottom - 1.0f, colors().hairSubtle);
        paintChildren(c);
    }

private:
    Label* title_;
    Label* detail_;
    Toggle* toggle_;
};

class TextFieldRow final : public Widget {
public:
    TextFieldRow(std::wstring title, std::wstring placeholder, TextBox::Config config,
                 std::string tooltip, std::function<void(const std::wstring&)> changed,
                 std::function<void()> submitted, std::function<void(bool)> focusChanged)
        : title_(add<Label>(std::move(title), gfx::type::secondary, Tone::Secondary)),
          field_(add<TextBox>(TextBox::Look::Field, std::move(placeholder))) {
        hitTestVisible = false;
        field_->setConfig(config);
        field_->setTooltip(ot::core::toWide(tooltip));
        field_->onChange = std::move(changed);
        field_->onSubmit = [submitted = std::move(submitted)](const std::wstring&) { if (submitted) submitted(); };
        field_->onFocus = [focusChanged] { if (focusChanged) focusChanged(true); };
        field_->onBlur = [focusChanged] { if (focusChanged) focusChanged(false); };
    }
    TextBox* field() const { return field_; }
    float preferredHeight(float) override { return 86.0f; }
    void layout() override {
        const Rect r = rect();
        title_->setRect({0, 12, r.width(), 32});
        field_->setRect({0, 36, r.width(), 76});
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.hline(r.left, r.right, r.bottom - 1.0f, colors().hairSubtle);
        paintChildren(c);
    }

private:
    Label* title_;
    TextBox* field_;
};

class SettingsSectionHeader final : public Button {
public:
    SettingsSectionHeader() : Button(ButtonKind::Ghost) {}
    void setSection(std::string icon, std::wstring title, std::wstring summary, bool open, float openAmount) {
        icon_ = std::move(icon);
        title_ = std::move(title);
        summary_ = std::move(summary);
        open_ = open;
        openAmount_ = openAmount;
        invalidate();
    }
    void setOpenProgress(bool open, float openAmount) {
        if (open_ == open && std::abs(openAmount_ - openAmount) < 0.001f) return;
        open_ = open;
        openAmount_ = openAmount;
        invalidate();
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        const auto& col = colors();
        const auto& acc = accent();
        const float o = std::clamp(openAmount_, 0.0f, 1.0f);
        if (pressed()) c.fillRect(r, col.overlayPressed);
        else if (hovered()) c.fillRect(r, col.overlayHover);

        constexpr float kPadX = 24.0f;
        constexpr float kTile = 36.0f;
        const Rect tile{r.left + kPadX, r.cy() - kTile * 0.5f, r.left + kPadX + kTile, r.cy() + kTile * 0.5f};
        c.fillRounded(tile, radii().surface, col.overlaySelected);
        if (o > 0.01f) c.fillRounded(tile, radii().surface, acc.tint12.mulAlpha(o));
        if (!icon_.empty()) {
            c.icon(icon_, tile.center(20.0f, 20.0f), gfx::Color::lerp(col.fgSecondary, acc.base, o));
        }

        const float tx = tile.right + 16.0f;
        const float tr = (std::max)(tx + 40.0f, r.right - kPadX - 32.0f);
        c.text(title_, gfx::type::sectionTitle.withSize(16.0f), {tx, r.top + 13.0f, tr, r.top + 35.0f},
               col.fgPrimary, gfx::VAlign::Center);
        if (!summary_.empty()) {
            c.text(summary_, gfx::type::secondary, {tx, r.top + 36.0f, tr, r.top + 56.0f},
                   col.fgSecondary, gfx::VAlign::Center);
        }

        const Point ch{r.right - kPadX - 8.0f, r.cy()};
        const float ang = o * std::numbers::pi_v<float>;
        const float ca = std::cos(ang), sa = std::sin(ang);
        const auto pt = [&](float dx, float dy) {
            return Point{ch.x + dx * ca - dy * sa, ch.y + dx * sa + dy * ca};
        };
        const gfx::Color chev = gfx::Color::lerp(col.fgTertiary, col.fgPrimary,
                                                 (std::max)(hovered() ? 1.0f : 0.0f, o));
        c.line(pt(-5.0f, -2.5f), pt(0.0f, 2.5f), chev, 1.75f);
        c.line(pt(0.0f, 2.5f), pt(5.0f, -2.5f), chev, 1.75f);
    }
private:
    std::string icon_;
    std::wstring title_;
    std::wstring summary_;
    bool open_ = false;
    float openAmount_ = 0.0f;
};

class SettingsCard final : public Widget {
public:
    static constexpr float kHeaderH = 72.0f;
    static constexpr float kPadX = 24.0f;
    SettingsCard(ShellState& state, std::size_t index, std::string icon, std::wstring title,
                 std::wstring summary, std::wstring keywords)
        : state_(&state), index_(index), icon_(std::move(icon)), titleText_(std::move(title)),
          summaryText_(std::move(summary)), keywords_(std::move(keywords)),
          header_(add<SettingsSectionHeader>()), body_(add<Column>(0.0f, kPadX, 0.0f, 4.0f)),
          openTarget_((state.settingsExpandedCards & (1u << index)) != 0) {
        focusable = false;
        clipsChildren = true;
        header_->setTooltip(L"settings.card." + std::to_wstring(index_));
        header_->onClick = [this] { toggle(); };
        const bool open = (state_->settingsExpandedCards & (1u << index_)) != 0;
        reveal_.snap(open ? 1.0f : 0.0f);
        body_->setVisible(open);
        header_->setSection(icon_, titleText_, summaryText_, open, open ? 1.0f : 0.0f);
    }

    Column& body() { return *body_; }
    Button* header() const { return header_; }
    bool matches(std::wstring_view query) const {
        if (query.empty()) return true;
        std::wstring haystack = titleText_ + L" " + summaryText_ + L" " + keywords_;
        std::transform(haystack.begin(), haystack.end(), haystack.begin(), [](wchar_t ch) { return std::towlower(ch); });
        std::wstring needle(query);
        std::transform(needle.begin(), needle.end(), needle.begin(), [](wchar_t ch) { return std::towlower(ch); });
        return haystack.find(needle) != std::wstring::npos;
    }
    void setMatched(bool matched) { setLayoutVisible(matched); }
    void setSearchHighlighted(bool on) {
        if (searchHighlighted_ == on) return;
        searchHighlighted_ = on;
        invalidate();
    }
    std::size_t cardIndex() const { return index_; }
    void syncExpansion(bool immediate = false) {
        if (!state_) return;
        const bool open = (state_->settingsExpandedCards & (1u << index_)) != 0;
        if (open == openTarget_) {
            if (reveal_.running()) requestLayout();
            if (!reveal_.running()) {
                setBodyInteractionBlocked(false);
                if (!open && body_->requestedVisible()) body_->setVisible(false);
            }
            header_->setOpenProgress(open, reveal_.value());
            return;
        }
        openTarget_ = open;
        if (state_->reduceMotion) reveal_.snap(open ? 1.0f : 0.0f);
        if (open) body_->setVisible(true);
        else {
            if (auto* wnd = window(); wnd && wnd->hasPointerCapture()) wnd->cancelPointerCapture();
            restoreFocusToHeader();
        }
        setBodyInteractionBlocked(true);
        if (state_->reduceMotion || immediate) {
            reveal_.snap(open ? 1.0f : 0.0f);
            setBodyInteractionBlocked(false);
            if (!open) body_->setVisible(false);
        } else {
            reveal_.to(open ? 1.0f : 0.0f, motion::normal);
        }
        header_->setOpenProgress(open, reveal_.value());
        requestLayout();
        invalidate();
    }
    float preferredHeight(float width) override {
        if (!visible()) return 0.0f;
        const float bodyHeight = body_->preferredHeight(width);
        const float openAmount = std::clamp(reveal_.value(), 0.0f, 1.0f);
        return kHeaderH + (bodyHeight > 0.0f && openAmount > 0.001f ? std::round(bodyHeight * openAmount) : 0.0f);
    }
    void layout() override {
        const Rect r = rect();
        header_->setRect({0.0f, 0.0f, r.width(), kHeaderH});
        const float bodyHeight = body_->preferredHeight(r.width());
        body_->setRect({0.0f, kHeaderH, r.width(), kHeaderH + bodyHeight});
        if (!reveal_.running() && reveal_.target() < 0.5f) {
            setBodyInteractionBlocked(false);
            body_->setVisible(false);
        }
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        const float openAmount = std::clamp(reveal_.value(), 0.0f, 1.0f);
        header_->setOpenProgress(openTarget_, openAmount);
        c.fillRounded(r, radii().surface, colors().bgRaised);
        if (openAmount > 0.01f && r.height() > kHeaderH + 1.0f) {
            c.hline(r.left + kPadX, r.right - kPadX, r.top + kHeaderH, colors().hairSubtle.mulAlpha(openAmount));
        }
        if (reveal_.running()) {
            requestLayout();
            invalidate();
        } else {
            setBodyInteractionBlocked(false);
            if (reveal_.target() < 0.5f && body_->requestedVisible()) body_->setVisible(false);
        }
        paintChildren(c);
        c.strokeRounded(r.inset(0.5f, 0.5f), radii().surface,
                        searchHighlighted_ ? accent().base : colors().hairDefault,
                        searchHighlighted_ ? 1.5f : 1.0f);
    }

private:
    void setBodyInteractionBlocked(bool blocked) {
        if (blocked == bodyInteractionBlocked_) return;
        bodyInteractionBlocked_ = blocked;
        if (blocked) {
            interactionStates_.clear();
            std::function<void(Widget*)> visit = [&](Widget* node) {
                if (!node) return;
                interactionStates_.push_back({node, node->focusable, node->hitTestVisible});
                node->focusable = false;
                node->hitTestVisible = false;
                for (const auto& child : node->children()) visit(child.get());
            };
            visit(body_);
            return;
        }
        for (const auto& state : interactionStates_) {
            if (!state.widget) continue;
            state.widget->focusable = state.focusable;
            state.widget->hitTestVisible = state.hitTestVisible;
        }
        interactionStates_.clear();
        invalidate();
    }

    bool contains(const Widget* root, const Widget* candidate) const {
        if (root == candidate) return true;
        for (const auto& child : root->children()) if (contains(child.get(), candidate)) return true;
        return false;
    }
    void restoreFocusToHeader() {
        auto* wnd = window();
        if (wnd && contains(body_, wnd->focusedWidget())) wnd->setFocus(header_);
    }
    void toggle() {
        if (!state_) return;
        const uint32_t mask = 1u << index_;
        state_->settingsExpandedCards ^= mask;
        syncExpansion();
    }

    ShellState* state_;
    std::size_t index_;
    std::string icon_;
    std::wstring titleText_, summaryText_, keywords_;
    SettingsSectionHeader* header_;
    Column* body_;
    struct InteractionState {
        Widget* widget = nullptr;
        bool focusable = false;
        bool hitTestVisible = false;
    };
    std::vector<InteractionState> interactionStates_;
    Anim reveal_;
    bool openTarget_ = false;
    bool bodyInteractionBlocked_ = false;
    bool searchHighlighted_ = false;
};

class DecibelControl final : public Widget {
public:
    DecibelControl(ShellState& state, int band, bool horizontal)
        : state_(&state), band_(band), horizontal_(horizontal) {
        focusable = true;
        setTooltip(band_ < 0 ? L"equalizer.preamp" : L"equalizer.band." + std::to_wstring(band_));
    }
    float preferredHeight(float) override { return horizontal_ ? 50.0f : 190.0f; }
    FocusShape focusShape() const override { return FocusShape::Rect; }
    bool activatable() const override { return true; }
    bool onActivate() override { setValue(0.0f); return true; }
    Rect focusRect() const override { return rect(); }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        dragging_ = true;
        dragStart_ = value();
        updateFromPoint(e.pos);
        return true;
    }
    void onMouseMove(const MouseEvent& e) override {
        if (dragging_) updateFromPoint(e.pos);
    }
    void onMouseUp(const MouseEvent& e) override {
        if (!dragging_) return;
        updateFromPoint(e.pos);
        dragging_ = false;
    }
    void onPointerCancel() override {
        if (!dragging_) return;
        dragging_ = false;
        setValue(dragStart_);
    }
    bool onWheel(float deltaY, float, const MouseEvent&) override {
        if (!enabled() || deltaY == 0.0f) return false;
        setValue(value() + deltaY * 0.5f);
        return true;
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (!enabled() || e.ctrl || e.alt) return false;
        float next = value();
        switch (e.vk) {
        case VK_LEFT: case VK_DOWN: next -= 0.5f; break;
        case VK_RIGHT: case VK_UP: next += 0.5f; break;
        case VK_PRIOR: next += 3.0f; break;
        case VK_NEXT: next -= 3.0f; break;
        case VK_HOME: next = -12.0f; break;
        case VK_END: next = 12.0f; break;
        case VK_DELETE: case VK_BACK: case '0': next = 0.0f; break;
        default: return false;
        }
        setValue(next);
        return true;
    }
    float value() const {
        return band_ < 0 ? state_->eqPreampDb : state_->eqGainsDb[static_cast<std::size_t>(band_)];
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.fillRounded(r, radii().surface, colors().bgRaised);
        c.strokeRounded(r.inset(0.5f, 0.5f), radii().surface, colors().hairDefault, 1.0f);
        const float valueNow = std::clamp(value(), -12.0f, 12.0f);
        if (horizontal_) {
            c.text(gfx::Text(dbLabel(valueNow), gfx::type::monoDuration), {r.left + 14, r.top + 4, r.left + 94, r.bottom - 4},
                   colors().fgPrimary, gfx::VAlign::Center);
            const Rect track{r.left + 100, r.cy() - 1.5f, r.right - 16, r.cy() + 1.5f};
            c.fillRect(track, colors().hairStrong, 1.5f);
            const float zero = (track.left + track.right) * 0.5f;
            const float x = track.left + ((valueNow + 12.0f) / 24.0f) * track.width();
            c.fillRect({(std::min)(zero, x), track.top, (std::max)(zero, x), track.bottom}, accent().base, 1.5f);
            c.fillCircle({x, r.cy()}, 6.0f, accent().base);
        } else {
            const Rect track{r.cx() - 1.5f, r.top + 35, r.cx() + 1.5f, r.bottom - 31};
            c.fillRect(track, colors().hairDefault, 1.5f);
            c.fillRect({r.cx() - 12, r.cy() - 0.5f, r.cx() + 12, r.cy() + 0.5f}, colors().hairStrong);
            const float y = track.bottom - ((valueNow + 12.0f) / 24.0f) * track.height();
            const float zero = r.cy();
            c.fillRect({track.left, (std::min)(zero, y), track.right, (std::max)(zero, y)}, accent().base, 1.5f);
            c.fillCircle({r.cx(), y}, 5.5f, accent().base);
            const std::size_t index = static_cast<std::size_t>(band_);
            c.text(gfx::Text(std::wstring(kBandNames[index]), gfx::type::monoMeta), {r.left + 2, r.top + 7, r.right - 2, r.top + 27},
                   colors().fgSecondary, gfx::VAlign::Center);
            c.text(gfx::Text(dbLabel(valueNow), gfx::type::monoDuration), {r.left + 2, r.bottom - 24, r.right - 2, r.bottom - 5},
                   colors().fgTertiary, gfx::VAlign::Center);
        }
        if (keyboardFocused()) c.strokeRounded(r, radii().surface, accent().base, 1.5f);
    }

private:
    void updateFromPoint(Point point) {
        const Rect r = rect();
        const float x = point.x - r.left;
        const float y = point.y - r.top;
        float next = -12.0f;
        if (horizontal_) {
            const float start = 100.0f;
            const float width = (std::max)(1.0f, r.width() - 116.0f);
            next += std::clamp((x - start) / width, 0.0f, 1.0f) * 24.0f;
        } else {
            const float top = 35.0f;
            const float height = (std::max)(1.0f, r.height() - 66.0f);
            next += (1.0f - std::clamp((y - top) / height, 0.0f, 1.0f)) * 24.0f;
        }
        setValue(next);
    }
    void setValue(float next) {
        next = std::clamp(std::round(next * 2.0f) * 0.5f, -12.0f, 12.0f);
        if (band_ < 0) {
            if (state_->eqPreampDb == next) return;
            state_->eqPreampDb = next;
        } else {
            auto& current = state_->eqGainsDb[static_cast<std::size_t>(band_)];
            if (current == next) return;
            current = next;
        }
        state_->eqPreset = "custom";
        state_->requestEqSettingsChange = true;
        invalidate();
    }

    ShellState* state_;
    int band_;
    bool horizontal_;
    bool dragging_ = false;
    float dragStart_ = 0.0f;
};

class AccentPicker final : public Widget {
public:
    explicit AccentPicker(ShellState& state) : state_(&state) {
        focusable = true;
        setTooltip(L"theme-studio.accent-picker");
    }
    float preferredHeight(float width) override { return width < 560.0f ? 206.0f : 244.0f; }
    FocusShape focusShape() const override { return FocusShape::Rect; }
    bool activatable() const override { return true; }
    bool onActivate() override { return true; }
    Rect focusRect() const override {
        const Rect sv = svRect();
        const Hsv hsv = toHsv(state_->theme.accent);
        const float x = sv.left + hsv.s * sv.width();
        const float y = sv.top + (1.0f - hsv.v) * sv.height();
        return {x - 8, y - 8, x + 8, y + 8};
    }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        const Point point{e.pos.x - rect().left, e.pos.y - rect().top};
        draggingHue_ = hueLocalRect().contains(point);
        if (!draggingHue_ && !svLocalRect().contains(point)) return false;
        startAccent_ = state_->theme.accent;
        dragging_ = true;
        update(point);
        return true;
    }
    void onMouseMove(const MouseEvent& e) override {
        if (dragging_) update({e.pos.x - rect().left, e.pos.y - rect().top});
    }
    void onMouseUp(const MouseEvent& e) override {
        if (!dragging_) return;
        update({e.pos.x - rect().left, e.pos.y - rect().top});
        dragging_ = false;
        state_->themeStudioHueDragging = false;
        state_->themeStudioSvDragging = false;
    }
    void onPointerCancel() override {
        if (!dragging_) return;
        dragging_ = false;
        state_->themeStudioHueDragging = false;
        state_->themeStudioSvDragging = false;
        applyAccent(*state_, toHsv(startAccent_));
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.ctrl || e.alt) return false;
        Hsv hsv = toHsv(state_->theme.accent);
        constexpr float step = 0.04f;
        if (e.shift && (e.vk == VK_LEFT || e.vk == VK_RIGHT)) {
            hsv.h = std::fmod(hsv.h + (e.vk == VK_RIGHT ? 6.0f : 354.0f), 360.0f);
        } else if (e.vk == VK_LEFT) hsv.s -= step;
        else if (e.vk == VK_RIGHT) hsv.s += step;
        else if (e.vk == VK_UP) hsv.v += step;
        else if (e.vk == VK_DOWN) hsv.v -= step;
        else if (e.vk == VK_HOME) hsv.s = 0.0f;
        else if (e.vk == VK_END) hsv.s = 1.0f;
        else return false;
        applyAccent(*state_, hsv);
        invalidate();
        return true;
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        const Rect sv = svRect();
        const Rect hue = hueRect();
        const Hsv hsv = toHsv(state_->theme.accent);
        const float rad = radii().surface;
        c.fillRounded(r, rad, colors().bgRaised);
        c.strokeRounded(r.inset(0.5f, 0.5f), rad, colors().hairDefault, 1.0f);
        c.fillRounded(sv, rad, fromHsv({hsv.h, 1.0f, 1.0f}));
        constexpr int strips = 28;
        for (int i = 0; i < strips; ++i) {
            const float x0 = sv.left + sv.width() * static_cast<float>(i) / strips;
            const float x1 = sv.left + sv.width() * static_cast<float>(i + 1) / strips;
            c.fillRect({x0, sv.top, x1 + 0.3f, sv.bottom}, {1, 1, 1, 1.0f - static_cast<float>(i) / strips});
            const float y0 = sv.top + sv.height() * static_cast<float>(i) / strips;
            const float y1 = sv.top + sv.height() * static_cast<float>(i + 1) / strips;
            c.fillRect({sv.left, y0, sv.right, y1 + 0.3f}, {0, 0, 0, static_cast<float>(i) / strips});
        }
        constexpr int hueStrips = 24;
        for (int i = 0; i < hueStrips; ++i) {
            const float y0 = hue.top + hue.height() * static_cast<float>(i) / hueStrips;
            const float y1 = hue.top + hue.height() * static_cast<float>(i + 1) / hueStrips;
            c.fillRect({hue.left, y0, hue.right, y1 + 0.4f}, fromHsv({360.0f * i / hueStrips, 1, 1}));
        }
        c.strokeRounded(sv, rad, colors().hairStrong, 1.0f);
        c.strokeRounded(hue, rad, colors().hairStrong, 1.0f);
        const float markerX = sv.left + hsv.s * sv.width();
        const float markerY = sv.top + (1.0f - hsv.v) * sv.height();
        c.fillCircle({markerX, markerY}, 7, {0, 0, 0, 0.88f});
        c.fillCircle({markerX, markerY}, 4.8f, {1, 1, 1, 1});
        const float hueY = hue.top + hsv.h / 360.0f * hue.height();
        c.fillRounded({hue.left - 3, hueY - 2, hue.right + 3, hueY + 2}, rad, colors().fgPrimary);
        const std::string hex = hexColor(state_->theme.accent);
        const std::wstring hexWide(hex.begin(), hex.end());
        c.text(hexWide, gfx::type::monoMeta, {r.left + 16, r.bottom - 24, r.right - 16, r.bottom - 4},
               colors().fgSecondary, gfx::VAlign::Center);
    }

private:
    Rect svRect() const {
        Rect result = svLocalRect();
        result.left += rect().left; result.right += rect().left;
        result.top += rect().top; result.bottom += rect().top;
        return result;
    }
    Rect svLocalRect() const {
        const Rect r = rect();
        const float left = 16.0f;
        const float top = 14.0f;
        const float bottomReserve = 30.0f;
        const float hueWidth = 24.0f;
        const float gap = 12.0f;
        const float right = (std::max)(left + 80.0f, r.width() - hueWidth - gap - 16.0f);
        return {left, top, right, r.height() - bottomReserve};
    }
    Rect hueRect() const {
        const Rect sv = svRect();
        return {sv.right + 12.0f, sv.top, sv.right + 36.0f, sv.bottom};
    }
    Rect hueLocalRect() const {
        const Rect sv = svLocalRect();
        return {sv.right + 12.0f, sv.top, sv.right + 36.0f, sv.bottom};
    }
    void update(Point p) {
        Hsv hsv = toHsv(state_->theme.accent);
        if (draggingHue_) {
            const Rect r = hueLocalRect();
            hsv.h = std::clamp((p.y - r.top) / (std::max)(1.0f, r.height()), 0.0f, 1.0f) * 360.0f;
            state_->themeStudioHueDragging = true;
            state_->themeStudioSvDragging = false;
        } else {
            const Rect r = svLocalRect();
            hsv.s = std::clamp((p.x - r.left) / (std::max)(1.0f, r.width()), 0.0f, 1.0f);
            hsv.v = 1.0f - std::clamp((p.y - r.top) / (std::max)(1.0f, r.height()), 0.0f, 1.0f);
            state_->themeStudioSvDragging = true;
            state_->themeStudioHueDragging = false;
        }
        applyAccent(*state_, hsv);
        invalidate();
    }

    ShellState* state_;
    gfx::Color startAccent_{};
    bool dragging_ = false;
    bool draggingHue_ = false;
};

// D9-16: Interactive Corner Roundness slider (0-16 px) wired to live DWM window corners.
class CornerRadiusSlider final : public Widget {
public:
    explicit CornerRadiusSlider(ShellState& state) : state_(&state) {
        focusable = true;
        setTooltip(L"settings.corner-radius");
    }
    float preferredHeight(float) override { return 58.0f; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        dragging_ = true;
        updateFromX(e.pos.x);
        return true;
    }
    void onMouseMove(const MouseEvent& e) override {
        if (dragging_) updateFromX(e.pos.x);
    }
    void onMouseUp(const MouseEvent& e) override {
        if (!dragging_) return;
        dragging_ = false;
        updateFromX(e.pos.x);
    }
    void onPointerCancel() override { dragging_ = false; }
    bool onKeyDown(const KeyEvent& e) override {
        if (!state_) return false;
        int next = state_->cornerRadiusPx;
        if (e.vk == VK_LEFT || e.vk == VK_DOWN) next = std::clamp(next - 1, 0, 16);
        else if (e.vk == VK_RIGHT || e.vk == VK_UP) next = std::clamp(next + 1, 0, 16);
        else return false;
        if (next != state_->cornerRadiusPx) {
            state_->cornerRadiusPx = next;
            state_->windowCornerRadiusDip = ot::gfx::corners::dwmRadius(next);
            state_->requestThemeChange = true;
            invalidate();
        }
        return true;
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        const int px = state_ ? ot::gfx::corners::clampSetting(state_->cornerRadiusPx) : 2;
        const wchar_t* dwmTag = px == 0 ? L"Sharp (DWM off)" : px <= 5 ? L"Subtle (DWM small)" : L"Rounded (DWM round)";
        wchar_t labelBuf[96]{};
        std::swprintf(labelBuf, 96, L"Corner roundness: %d px · %ls", px, dwmTag);
        c.text(gfx::Text(std::wstring(labelBuf), gfx::type::body), {r.left, r.top, r.right, r.top + 22.0f}, colors().fgPrimary);

        const Rect track{r.left + 4.0f, r.top + 36.0f, r.right - 4.0f, r.top + 39.0f};
        c.fillRect(track, colors().hairDefault, 1.5f);
        const float t = static_cast<float>(px) / 16.0f;
        const float thumbX = track.left + t * (std::max)(1.0f, track.width());
        c.fillRect({track.left, track.top, thumbX, track.bottom}, accent().base, 1.5f);
        c.fillCircle({thumbX, track.cy()}, 6.0f, accent().base);
        c.hline(r.left, r.right, r.bottom - 1.0f, colors().hairSubtle);
    }

private:
    void updateFromX(float x) {
        if (!state_) return;
        const Rect r = rect();
        const float left = r.left + 4.0f;
        const float span = (std::max)(1.0f, r.width() - 8.0f);
        const float t = std::clamp((x - left) / span, 0.0f, 1.0f);
        const int next = ot::gfx::corners::clampSetting(static_cast<int>(std::lround(t * 16.0f)));
        if (next != state_->cornerRadiusPx) {
            state_->cornerRadiusPx = next;
            state_->windowCornerRadiusDip = ot::gfx::corners::dwmRadius(next);
            state_->requestThemeChange = true;
            invalidate();
        }
    }
    ShellState* state_;
    bool dragging_ = false;
};

// D9-13: Visual mini-app preview tile for Theme Studio gallery.
class ThemePreviewTile final : public Widget {
public:
    ThemePreviewTile(std::wstring name, gfx::Color bg, gfx::Color surface, gfx::Color accent, gfx::Color text,
                     std::function<bool()> isActive, std::function<void()> onSelect, std::string tooltip)
        : name_(std::move(name)), bg_(bg), surface_(surface), accent_(accent), text_(text),
          isActive_(std::move(isActive)), onSelect_(std::move(onSelect)) {
        focusable = true;
        setTooltip(ot::core::toWide(tooltip));
    }
    float preferredHeight(float) override { return 112.0f; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        if (onSelect_) onSelect_();
        invalidate();
        return true;
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.vk == VK_RETURN || e.vk == VK_SPACE) {
            if (onSelect_) onSelect_();
            invalidate();
            return true;
        }
        return false;
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        const bool active = isActive_ && isActive_();
        const float rad = radii().surface;
        c.fillRounded(r, rad, bg_);
        const float barH = 14.0f;
        const float sw = std::round(r.width() * 0.27f);
        const float mockBottom = r.bottom - 26.0f;
        // Sidebar divider & items
        c.fillRect({r.left + sw, r.top, r.left + sw + 1.0f, mockBottom - barH}, colors().hairSubtle);
        c.fillCircle({r.left + 10.0f, r.top + 10.0f}, 3.0f, accent_);
        c.fillPill({r.left + 5.0f, r.top + 19.0f, r.left + sw - 5.0f, r.top + 29.0f}, text_.withAlpha(0.10f));
        c.fillRounded({r.left + 9.0f, r.top + 23.0f, r.left + sw * 0.65f, r.top + 25.0f}, 1.0f, text_);
        c.fillRounded({r.left + 9.0f, r.top + 34.0f, r.left + sw * 0.55f, r.top + 36.0f}, 1.0f, text_.withAlpha(0.55f));
        c.fillRounded({r.left + 9.0f, r.top + 43.0f, r.left + sw * 0.60f, r.top + 45.0f}, 1.0f, text_.withAlpha(0.55f));
        // Content title + raised surface card + accent play dot
        const float cx = r.left + sw + 9.0f;
        const float cw = (std::max)(24.0f, r.right - 9.0f - cx);
        c.fillRounded({cx, r.top + 10.0f, cx + cw * 0.48f, r.top + 13.5f}, 1.0f, text_);
        const Rect card{cx, r.top + 21.0f, cx + cw, mockBottom - barH - 9.0f};
        c.fillRounded(card, rad, surface_);
        c.strokeRounded(card.inset(0.5f, 0.5f), rad, text_.withAlpha(0.12f), 1.0f);
        c.fillRounded({card.left + 7.0f, card.top + 10.0f, card.left + card.width() * 0.46f, card.top + 12.5f}, 1.0f, text_);
        c.fillRounded({card.left + 7.0f, card.top + 18.0f, card.left + card.width() * 0.30f, card.top + 20.0f}, 1.0f, text_.withAlpha(0.55f));
        c.fillCircle({card.right - 12.0f, card.cy()}, 6.0f, accent_);
        // Mini player bar + seek line
        const float by = mockBottom - barH;
        c.hline(r.left, r.right, by, text_.withAlpha(0.08f));
        c.strokeCircle({r.cx(), by + barH * 0.5f}, 4.0f, text_, 1.0f);
        c.fillRect({r.left + 8.0f, mockBottom - 3.0f, r.right - 8.0f, mockBottom - 2.0f}, text_.withAlpha(0.18f));
        c.fillRect({r.left + 8.0f, mockBottom - 3.0f, r.left + 8.0f + (r.width() - 16.0f) * 0.42f, mockBottom - 2.0f}, accent_);
        // Footer name + active indicator
        c.fillRect({r.left, mockBottom, r.right, r.bottom}, surface_);
        c.hline(r.left, r.right, mockBottom, text_.withAlpha(0.08f));
        c.text(gfx::Text(name_, gfx::type::caption.withWeight(active ? 600.0f : 400.0f)),
               {r.left + 10.0f, mockBottom + 2.0f, r.right - 26.0f, r.bottom - 2.0f}, text_, gfx::VAlign::Center);
        if (active) {
            c.fillCircle({r.right - 13.0f, (mockBottom + r.bottom) * 0.5f}, 4.0f, accent_);
            c.strokeRounded(r.inset(1.0f, 1.0f), rad, accent_, 1.5f);
        } else {
            c.strokeRounded(r.inset(0.5f, 0.5f), rad, colors().hairDefault, 1.0f);
        }
    }

private:
    std::wstring name_;
    gfx::Color bg_, surface_, accent_, text_;
    std::function<bool()> isActive_;
    std::function<void()> onSelect_;
};

// D9-23: Inline QR matrix preview inside Phone Remote Settings card.
class InlineQrPreview final : public Widget {
public:
    explicit InlineQrPreview(ShellState& state) : state_(&state) {
        hitTestVisible = false;
        setTooltip(L"settings.remote-inline-qr");
    }
    float preferredHeight(float) override {
        return (state_ && state_->remoteEnabled && !state_->remoteQrMatrix.empty()) ? 136.0f : 0.0f;
    }
    void paint(Canvas& c) override {
        if (!state_ || !state_->remoteEnabled || state_->remoteQrMatrix.empty()) return;
        const Rect r = rect();
        const int n = state_->remoteQrMatrix.size;
        const float box = 120.0f;
        const Rect qrBg{r.left, r.top + 4.0f, r.left + box, r.top + 4.0f + box};
        c.fillRounded(qrBg, radii().surface, gfx::Color::rgb(0xFFFFFFu));
        const float pad = 8.0f;
        const float cell = (box - pad * 2.0f) / static_cast<float>((std::max)(1, n));
        const gfx::Color dark = gfx::Color::rgb(0x0F0D0Bu);
        for (int row = 0; row < n; ++row) {
            for (int col = 0; col < n; ++col) {
                if (state_->remoteQrMatrix.at(col, row)) {
                    const float x = qrBg.left + pad + col * cell;
                    const float y = qrBg.top + pad + row * cell;
                    c.fillRect({x, y, x + cell + 0.35f, y + cell + 0.35f}, dark);
                }
            }
        }
        const Rect info{qrBg.right + 14.0f, r.top + 8.0f, r.right, r.bottom - 4.0f};
        c.text(gfx::Text(L"Scan with phone camera", gfx::type::body), {info.left, info.top, info.right, info.top + 22.0f}, colors().fgPrimary);
        if (!state_->remotePairingCode.empty()) {
            c.text(gfx::Text(L"Pairing code: " + state_->remotePairingCode, gfx::type::caption), {info.left, info.top + 26.0f, info.right, info.top + 48.0f}, accent().base);
        }
        if (!state_->remoteUrl.empty()) {
            c.text(gfx::Text(state_->remoteUrl, gfx::type::caption), {info.left, info.top + 52.0f, info.right, info.top + 74.0f}, colors().fgTertiary);
        }
    }

private:
    ShellState* state_;
};

// D9-25: Inline update download progress bar.
class UpdateProgressBar final : public Widget {
public:
    explicit UpdateProgressBar(ShellState& state) : state_(&state) {
        hitTestVisible = false;
        setTooltip(L"settings.update-progress");
    }
    float preferredHeight(float) override {
        return (state_ && state_->updateDownloading) ? 28.0f : 0.0f;
    }
    void paint(Canvas& c) override {
        if (!state_ || !state_->updateDownloading) return;
        const Rect r = rect();
        const float p = std::clamp(state_->updateDownloadProgress, 0.0f, 1.0f);
        const Rect track{r.left, r.top + 12.0f, r.right - 56.0f, r.top + 15.0f};
        c.fillRect(track, colors().hairDefault, 1.5f);
        c.fillRect({track.left, track.top, track.left + track.width() * p, track.bottom}, accent().base, 1.5f);
        wchar_t pct[16]{};
        std::swprintf(pct, 16, L"%d%%", static_cast<int>(std::lround(p * 100.0f)));
        c.text(gfx::Text(std::wstring(pct), gfx::type::caption), {track.right + 8.0f, r.top + 4.0f, r.right, r.bottom}, colors().fgSecondary);
    }

private:
    ShellState* state_;
};


class EqResponsePlot final : public Widget {
public:
    explicit EqResponsePlot(ShellState& state) : state_(&state) { hitTestVisible = true; }
    float preferredHeight(float) override { return 168.0f; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        const int hit = hitBand(e.pos);
        if (hit < 0) return false;
        const int64_t nowMs = ot::core::nowUnixMs();
        if (hit == lastClickBand_ && (nowMs - lastClickMs_) <= 360) {
            state_->eqGainsDb[static_cast<std::size_t>(hit)] = 0.0f;
            state_->eqPreset = "custom";
            state_->requestEqSettingsChange = true;
            draggingBand_ = -1;
            lastClickBand_ = -1;
            invalidate();
            return true;
        }
        lastClickBand_ = hit;
        lastClickMs_ = nowMs;
        draggingBand_ = hit;
        hoverBand_ = hit;
        updateGainFromY(hit, e.pos.y);
        return true;
    }
    void onMouseMove(const MouseEvent& e) override {
        if (draggingBand_ >= 0) {
            updateGainFromY(draggingBand_, e.pos.y);
            return;
        }
        const int hit = hitBand(e.pos);
        if (hit != hoverBand_) { hoverBand_ = hit; invalidate(); }
    }
    void onMouseUp(const MouseEvent&) override {
        if (draggingBand_ >= 0) { draggingBand_ = -1; invalidate(); }
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.fillRounded(r, radii().surface, colors().bgRaised);
        c.strokeRounded(r.inset(0.5f, 0.5f), radii().surface, colors().hairDefault, 1.0f);
        const float middle = r.cy();
        c.hline(r.left + 14, r.right - 14, middle, colors().hairDefault);
        std::vector<Point> points;
        const std::vector<float>* curve = nullptr;
        if (state_->autoEqResponseDb.size() >= 2) curve = &state_->autoEqResponseDb;
        else if (state_->eqResponseDb.size() >= 2) curve = &state_->eqResponseDb;
        if (curve) {
            points.reserve(curve->size());
            for (std::size_t i = 0; i < curve->size(); ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(curve->size() - 1);
                const float gain = std::clamp((*curve)[i], -12.0f, 12.0f);
                points.push_back({r.left + 18.0f + (r.width() - 36.0f) * t,
                                  middle - gain / 12.0f * (r.height() * 0.36f)});
            }
        } else {
            points.reserve(state_->eqGainsDb.size());
            for (std::size_t i = 0; i < state_->eqGainsDb.size(); ++i) {
                points.push_back(bandCenter(r, static_cast<int>(i)));
            }
        }
        if (points.size() > 1) c.polyline(points.data(), points.size(), accent().base, 2.2f);
        // D6-07: Interactive draggable handles on the 10-band EQ curve + live dB hover bubble.
        static constexpr std::array<const wchar_t*, 10> kBandLabels{
            L"31", L"62", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k"};
        for (int i = 0; i < static_cast<int>(state_->eqGainsDb.size()); ++i) {
            const Point pt = bandCenter(r, i);
            const bool active = (i == draggingBand_ || i == hoverBand_);
            const float rad = active ? 6.0f : 4.0f;
            c.fillCircle(pt, rad, active ? colors().fgPrimary : accent().base);
            c.text(kBandLabels[static_cast<std::size_t>(i)], gfx::type::monoMeta,
                   {pt.x - 14.0f, r.bottom - 18.0f, pt.x + 18.0f, r.bottom - 2.0f},
                   colors().fgTertiary);
        }
        const int focusBand = draggingBand_ >= 0 ? draggingBand_ : hoverBand_;
        if (focusBand >= 0 && focusBand < static_cast<int>(state_->eqGainsDb.size())) {
            const Point pt = bandCenter(r, focusBand);
            wchar_t tip[48]{};
            std::swprintf(tip, std::size(tip), L"%+.1f dB @ %ls Hz", state_->eqGainsDb[static_cast<std::size_t>(focusBand)],
                          kBandLabels[static_cast<std::size_t>(focusBand)]);
            const float bx = std::clamp(pt.x - 54.0f, r.left + 8.0f, r.right - 116.0f);
            const float by = (pt.y > r.top + 32.0f) ? (pt.y - 30.0f) : (pt.y + 12.0f);
            const Rect bubble{bx, by, bx + 108.0f, by + 22.0f};
            c.fillRounded(bubble, radii().tooltip, colors().bgElevated);
            c.strokeRounded(bubble, radii().tooltip, colors().hairStrong, 1.0f);
            c.text(tip, gfx::type::monoMeta, {bubble.left + 6.0f, bubble.top + 2.0f, bubble.right - 4.0f, bubble.bottom - 2.0f},
                   colors().fgPrimary, gfx::VAlign::Center);
        }
        c.text(ot::core::trW(L"+12 dB"), gfx::type::monoMeta, {r.left + 12, r.top + 6, r.left + 78, r.top + 22},
               colors().fgTertiary);
        c.text(ot::core::trW(L"Drag nodes · Double-click to reset"), gfx::type::caption,
               {r.right - 220, r.top + 6, r.right - 12, r.top + 22}, colors().fgTertiary);
        c.text(ot::core::trW(L"-12 dB"), gfx::type::monoMeta, {r.left + 12, r.bottom - 34, r.left + 78, r.bottom - 18},
               colors().fgTertiary);
    }

private:
    Point bandCenter(const Rect& r, int i) const {
        if (state_->eqGainsDb.empty() || i < 0 || static_cast<std::size_t>(i) >= state_->eqGainsDb.size())
            return {r.cx(), r.cy()};
        const float t = state_->eqGainsDb.size() >= 2
                            ? static_cast<float>(i) / static_cast<float>(state_->eqGainsDb.size() - 1)
                            : 0.5f;
        const float gain = std::clamp(state_->eqGainsDb[static_cast<std::size_t>(i)], -12.0f, 12.0f);
        return {r.left + 18.0f + (r.width() - 36.0f) * t, r.cy() - gain / 12.0f * (r.height() * 0.36f)};
    }
    int hitBand(Point p) const {
        const Rect r = rect();
        int best = -1;
        float bestDist = 18.0f;
        for (int i = 0; i < static_cast<int>(state_->eqGainsDb.size()); ++i) {
            const Point pt = bandCenter(r, i);
            const float dx = p.x - pt.x, dy = p.y - pt.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < bestDist) { bestDist = d; best = i; }
        }
        return best;
    }
    void updateGainFromY(int band, float y) {
        const Rect r = rect();
        const float half = (std::max)(12.0f, r.height() * 0.36f);
        const float norm = std::clamp((r.cy() - y) / half, -1.0f, 1.0f);
        const float snapped = std::round(norm * 12.0f * 2.0f) * 0.5f;
        state_->eqGainsDb[static_cast<std::size_t>(band)] = snapped;
        state_->eqPreset = "custom";
        state_->requestEqSettingsChange = true;
        invalidate();
    }

    ShellState* state_;
    int draggingBand_ = -1;
    int hoverBand_ = -1;
    int lastClickBand_ = -1;
    int64_t lastClickMs_ = 0;
};

std::wstring formatLyricsTime(const std::optional<int64_t>& timeMs) {
    if (!timeMs) return L"--:--.---";
    const int64_t minutes = *timeMs / 60'000;
    const int64_t seconds = (*timeMs / 1'000) % 60;
    const int64_t millis = *timeMs % 1'000;
    wchar_t buffer[40]{};
    std::swprintf(buffer, std::size(buffer), L"%lld:%02lld.%03lld", static_cast<long long>(minutes),
                  static_cast<long long>(seconds), static_cast<long long>(millis));
    return buffer;
}

void selectLyricsLine(ShellState& state, std::size_t index, bool shift) {
    const auto& lines = state.lyricsEditor.lines();
    if (index >= lines.size()) return;
    state.lyricsSelectedLine = index;
    state.lyricsTextEntry = lines[index].text;
    state.lyricsTextFocused = false;
    if (shift) {
        if (!state.lyricsHasFirstAnchor || state.lyricsHasSecondAnchor) {
            state.lyricsFirstAnchor = index;
            state.lyricsSecondAnchor = index;
            state.lyricsHasFirstAnchor = true;
            state.lyricsHasSecondAnchor = false;
        } else {
            state.lyricsSecondAnchor = index;
            state.lyricsHasSecondAnchor = true;
        }
    } else if (state.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate && !state.lyricsHasFirstAnchor) {
        state.lyricsFirstAnchor = index;
        state.lyricsSecondAnchor = index;
        state.lyricsHasFirstAnchor = true;
        state.lyricsHasSecondAnchor = false;
    } else if (state.lyricsEditor.step() != ot::lyrics::SyncStep::Interpolate) {
        state.lyricsHasFirstAnchor = false;
        state.lyricsHasSecondAnchor = false;
    }
}

class LyricsLineList final : public Widget {
public:
    explicit LyricsLineList(ShellState& state) : state_(&state) {
        focusable = true;
        setTooltip(L"sync-studio.lyric-lines");
    }
    float preferredHeight(float) override {
        const std::size_t count = state_->lyricsEditor.lines().size();
        return count == 0 ? 92.0f : static_cast<float>(count) * kRowPitch + 8.0f;
    }
    FocusShape focusShape() const override { return FocusShape::Rect; }
    bool activatable() const override { return true; }
    Rect focusRect() const override {
        const std::size_t count = state_->lyricsEditor.lines().size();
        if (count == 0) return rect();
        const std::size_t index = (std::min)(state_->lyricsSelectedLine, count - 1);
        const float top = rect().top + static_cast<float>(index) * kRowPitch;
        return {rect().left, top, rect().right, top + kRowHeight};
    }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        pressedLine_ = lineAt(e.pos.y - rect().top);
        pressedShift_ = e.shift;
        return pressedLine_ != kNoLine;
    }
    void onMouseUp(const MouseEvent& e) override {
        if (pressedLine_ == kNoLine) return;
        const std::size_t line = lineAt(e.pos.y - rect().top);
        if (line == pressedLine_) activateLine(line, pressedShift_ || e.shift);
        pressedLine_ = kNoLine;
        pressedShift_ = false;
    }
    void onPointerCancel() override { pressedLine_ = kNoLine; pressedShift_ = false; }
    bool onKeyDown(const KeyEvent& e) override {
        const auto& lines = state_->lyricsEditor.lines();
        if (e.ctrl || e.alt || lines.empty()) return false;
        if (e.vk == VK_UP && state_->lyricsSelectedLine > 0) {
            selectLyricsLine(*state_, state_->lyricsSelectedLine - 1, false);
            scrollIntoView(focusRect());
            invalidate();
            return true;
        }
        if (e.vk == VK_DOWN && state_->lyricsSelectedLine + 1 < lines.size()) {
            selectLyricsLine(*state_, state_->lyricsSelectedLine + 1, false);
            scrollIntoView(focusRect());
            invalidate();
            return true;
        }
        if (e.vk == VK_RETURN) return onActivate();
        return false;
    }
    bool onActivate() override {
        if (state_->lyricsEditor.lines().empty()) return false;
        activateLine((std::min)(state_->lyricsSelectedLine, state_->lyricsEditor.lines().size() - 1), false);
        return true;
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        const auto& lines = state_->lyricsEditor.lines();
        if (lines.empty()) {
            const Rect empty{r.left, r.top, r.right, r.top + 84};
            c.fillRounded(empty, radii().surface, colors().bgRaised);
            c.strokeRounded(empty.inset(0.5f, 0.5f), radii().surface, colors().hairDefault, 1.0f);
            c.text(ot::core::trW(L"No timed lines yet. Paste text, align the clipboard, or fetch online lyrics."),
                   gfx::type::body, {r.left + 16, r.top + 12, r.right - 16, r.top + 70},
                   colors().fgSecondary, gfx::VAlign::Center);
            return;
        }
        const Rect clip = c.clip();
        const int first = std::clamp(static_cast<int>(std::floor((clip.top - r.top) / kRowPitch)), 0,
                                     static_cast<int>(lines.size()));
        const int last = std::clamp(static_cast<int>(std::ceil((clip.bottom - r.top) / kRowPitch)) + 1,
                                    first, static_cast<int>(lines.size()));
        for (int n = first; n < last; ++n) {
            const auto index = static_cast<std::size_t>(n);
            const Rect row{r.left, r.top + n * kRowPitch, r.right, r.top + n * kRowPitch + kRowHeight};
            const bool selected = index == state_->lyricsSelectedLine;
            const bool anchor = state_->lyricsHasFirstAnchor && index == state_->lyricsFirstAnchor ||
                                state_->lyricsHasSecondAnchor && index == state_->lyricsSecondAnchor;
            if (selected) c.fillRounded(row, radii().surface, accent().tint12);
            c.hline(row.left, row.right, row.bottom - 1.0f, colors().hairSubtle);
            if (anchor) c.strokeRounded(row, radii().surface, accent().base, 1.25f);
            c.text(formatLyricsTime(lines[index].timestampMs), gfx::type::monoDuration,
                   {row.left + 12, row.top + 5, row.left + 124, row.bottom - 5},
                   selected ? accent().base : colors().fgTertiary, gfx::VAlign::Center);
            c.text(lines[index].text, gfx::type::body, {row.left + 138, row.top + 5, row.right - 12, row.bottom - 5},
                   colors().fgPrimary, gfx::VAlign::Center);
        }
        if (keyboardFocused()) c.strokeRounded(focusRect(), radii().surface, accent().base, 1.5f);
    }

private:
    static constexpr std::size_t kNoLine = (std::numeric_limits<std::size_t>::max)();
    static constexpr float kRowHeight = 48.0f;
    static constexpr float kRowPitch = 56.0f;

    std::size_t lineAt(float localY) const {
        if (localY < 0.0f) return kNoLine;
        const std::size_t index = static_cast<std::size_t>(localY / kRowPitch);
        if (index >= state_->lyricsEditor.lines().size() || localY - index * kRowPitch > kRowHeight) return kNoLine;
        return index;
    }
    void activateLine(std::size_t index, bool shift) {
        selectLyricsLine(*state_, index, shift);
        if (state_->lyricsEditor.step() == ot::lyrics::SyncStep::Preview && state_->playbackActive &&
            state_->playbackDurationMs > 0) {
            if (const auto timestamp = state_->lyricsEditor.lines()[index].timestampMs)
                state_->requestSeekMs = std::clamp<int64_t>(*timestamp + state_->lyricsOffsetMs,
                                                           0, state_->playbackDurationMs);
        }
        invalidate();
    }

    ShellState* state_;
    std::size_t pressedLine_ = kNoLine;
    bool pressedShift_ = false;
};

class SettingsHeader final : public Widget {
public:
    SettingsHeader(ShellState& state, std::function<void()> layoutChanged)
        : state_(&state), layoutChanged_(std::move(layoutChanged)),
          title_(add<Label>(ot::core::trW(L"Settings"), gfx::type::displayM.withSize(38.0f), Tone::Primary)),
          detail_(add<Label>(ot::core::trW(L"Tune playback, services, devices and appearance."), gfx::type::secondary, Tone::Secondary)),
          search_(add<TextBox>(TextBox::Look::Search, L"Search settings")),
          expand_(add<Button>(ButtonKind::Link, ot::core::trW(L"Expand all"))),
          collapse_(add<Button>(ButtonKind::Link, ot::core::trW(L"Collapse all"))) {
        hitTestVisible = false;
        setTooltip(L"settings.header");
        search_->setConfig({128, false, false, false, false});
        search_->setTooltip(L"settings.search");
        search_->setText(state.settingsSearchQuery);
        search_->onChange = [this](const std::wstring& value) {
            if (!state_) return;
            state_->settingsSearchQuery = value;
            if (layoutChanged_) layoutChanged_();
        };
        search_->onEscape = [this] {
            if (!state_) return;
            state_->settingsSearchQuery.clear();
            search_->setText({}, false);
            if (layoutChanged_) layoutChanged_();
            if (window()) window()->setFocus(nullptr);
        };
        expand_->setTooltip(L"settings.expand-all");
        expand_->onClick = [this] {
            if (!state_) return;
            state_->settingsExpandedCards = 0xFFFFFFFFu;
            if (layoutChanged_) layoutChanged_();
        };
        collapse_->setTooltip(L"settings.collapse-all");
        collapse_->onClick = [this] {
            if (!state_) return;
            state_->settingsExpandedCards = 0;
            if (layoutChanged_) layoutChanged_();
        };
    }
    TextBox* search() const { return search_; }
    float preferredHeight(float width) override { return width < 900.0f ? 116.0f : 72.0f; }
    void layout() override {
        const Rect r = rect();
        const bool compact = r.width() < 900.0f;
        const float expW = std::ceil(expand_->naturalWidth()) + 4.0f;
        const float colW = std::ceil(collapse_->naturalWidth()) + 4.0f;
        if (!compact) {
            const float searchW = 264.0f;
            const float actionsRight = r.width() - searchW - 20.0f;
            title_->setRect({0, 0, actionsRight - expW - colW - 24.0f, 44});
            detail_->setRect({0, 44, actionsRight, 66});
            search_->setRect({r.width() - searchW, 12, r.width(), 60});
            collapse_->setRect({actionsRight - colW, 20, actionsRight, 52});
            expand_->setRect({actionsRight - colW - 18.0f - expW, 20, actionsRight - colW - 18.0f, 52});
        } else {
            title_->setRect({0, 0, r.width() - expW - colW - 28.0f, 40});
            detail_->setRect({0, 38, r.width(), 58});
            collapse_->setRect({r.width() - colW, 6, r.width(), 38});
            expand_->setRect({r.width() - colW - 14.0f - expW, 6, r.width() - colW - 14.0f, 38});
            search_->setRect({0, 64, r.width(), 112});
        }
    }
    void sync() {
        if (state_ && search_->text() != state_->settingsSearchQuery)
            search_->setText(state_->settingsSearchQuery, false);
    }

private:
    ShellState* state_;
    std::function<void()> layoutChanged_;
    Label* title_;
    Label* detail_;
    TextBox* search_;
    Button* expand_;
    Button* collapse_;
};

class VolumeRow final : public Widget {
public:
    explicit VolumeRow(ShellState& state)
        : state_(&state), title_(add<Label>(ot::core::trW(L"Playback volume"), gfx::type::body, Tone::Primary)),
          detail_(add<Label>(ot::core::trW(L"Adjust the system playback level."), gfx::type::secondary, Tone::Secondary)),
          slider_(add<Slider>(Slider::Look::Volume)), value_(add<Label>(L"70%", gfx::type::monoDuration, Tone::Secondary)) {
        hitTestVisible = false;
        value_->setAlign(gfx::TextAlign::Right);
        slider_->setTooltip(L"settings.playback.volume");
        slider_->keyStep = 0.05f;
        const auto apply = [this](float normalized) {
            if (!state_) return;
            state_->volumePercent = std::clamp(static_cast<int>(std::lround(normalized * 100.0f)), 0, 100);
            state_->requestAudioSettingsChange = true;
        };
        slider_->onScrub = apply;
        slider_->onCommit = apply;
    }
    float preferredHeight(float width) override { return width < 520.0f ? 96.0f : 68.0f; }
    void layout() override {
        const Rect r = rect();
        if (r.width() < 520) {
            title_->setRect({0, 10, r.width(), 32});
            detail_->setRect({0, 32, r.width(), 52});
            slider_->setRect({0, 56, r.width() - 56, 88});
            value_->setRect({r.width() - 52, 56, r.width(), 88});
        } else {
            title_->setRect({0, 13, r.width() * 0.42f, 35});
            detail_->setRect({0, 35, r.width() * 0.42f, 56});
            const float sliderW = (std::min)(240.0f, r.width() * 0.34f);
            const float valW = 48.0f;
            slider_->setRect({r.width() - valW - 10.0f - sliderW, 18, r.width() - valW - 10.0f, 50});
            value_->setRect({r.width() - valW, 18, r.width(), 50});
        }
    }
    void sync() {
        slider_->setValue(static_cast<float>(state_->volumePercent) / 100.0f);
        value_->setText(std::to_wstring(state_->volumePercent) + L"%" );
    }
    void paint(Canvas& c) override {
        const Rect r = rect();
        c.hline(r.left, r.right, r.bottom - 1.0f, colors().hairSubtle);
        paintChildren(c);
    }

private:
    ShellState* state_;
    Label* title_;
    Label* detail_;
    Slider* slider_;
    Label* value_;
};

class BandBank final : public Widget {
public:
    explicit BandBank(ShellState& state) {
        hitTestVisible = false;
        for (int i = 0; i < 10; ++i) controls_[static_cast<std::size_t>(i)] = add<DecibelControl>(state, i, false);
    }
    float preferredHeight(float) override { return 396.0f; }
    void layout() override {
        const Rect r = rect();
        constexpr float gap = 8.0f;
        constexpr float rowGap = 10.0f;
        const float cell = (r.width() - gap * 4.0f) / 5.0f;
        const float h = 190.0f;
        for (std::size_t i = 0; i < controls_.size(); ++i) {
            const std::size_t row = i / 5;
            const std::size_t col = i % 5;
            const float x = static_cast<float>(col) * (cell + gap);
            const float y = static_cast<float>(row) * (h + rowGap);
            controls_[i]->setRect({x, y, x + cell, y + h});
        }
    }

private:
    std::array<DecibelControl*, 10> controls_{};
};

} // namespace

struct SettingsStudioPage::Impl {
    explicit Impl(SettingsStudioPage& owner, Route pageRoute, ShellState& shellState)
        : page(&owner), route(pageRoute), state(&shellState) {
        build();
    }

    SettingsStudioPage* page;
    Route route;
    ShellState* state;
    SettingsHeader* settingsHeader = nullptr;
    std::vector<SettingsCard*> cards;
    std::vector<std::function<void()>> syncBindings;
    std::vector<std::pair<Button*, std::function<std::wstring()>>> dynamicButtons;
    std::vector<std::pair<Button*, std::function<bool()>>> dynamicEnabled;
    std::vector<std::pair<Button*, std::function<std::wstring()>>> dynamicTooltips;
    std::vector<std::pair<Toggle*, std::function<bool()>>> dynamicToggles;
    std::vector<std::pair<TextBox*, std::function<std::wstring()>>> dynamicFields;
    std::vector<std::pair<Label*, std::function<std::wstring()>>> dynamicLabels;
    std::vector<std::pair<Widget*, std::function<bool()>>> dynamicVisibility;
    std::vector<VolumeRow*> volumeRows;
    TextBox* lyricsText = nullptr;
    TextBox* autoEqSearch = nullptr;
    LyricsLineList* lyricsList = nullptr;
    Label* emptySearchLabel = nullptr;
    std::size_t lastLineCount = 0;
    bool fontCacheValid = false;
    std::wstring lastFontQuery;
    std::vector<std::wstring> cachedFontMatches;

    const std::vector<std::wstring>& matchingFonts() {
        if (!fontCacheValid || lastFontQuery != state->fontSearchQuery) {
            lastFontQuery = state->fontSearchQuery;
            cachedFontMatches = ot::core::enumerateUiFonts(lastFontQuery);
            fontCacheValid = true;
        }
        return cachedFontMatches;
    }

    void setMargins() {
        const auto margins = PageMargins::forWidth(static_cast<float>(state->windowWidth));
        page->body().setPadding(margins.x, margins.top, PageHostLayout::bottomMargin);
    }

    void addStatus(Column& parent, std::wstring text, Tone tone = Tone::Tertiary) {
        auto* label = parent.add<Label>(std::move(text), gfx::type::caption, tone);
        label->setWrap(true, 3);
    }

    Button* addAction(Column& parent, std::wstring title, std::wstring detail, std::wstring action,
                      std::string tooltip, std::function<void()> callback,
                      std::function<std::wstring()> label = {}, std::function<bool()> enabled = {}) {
        auto* row = parent.add<LabeledActionRow>(std::move(title), std::move(detail), std::move(action),
                                                 tooltip, std::move(callback));
        Button* button = row->button();
        if (label) dynamicButtons.emplace_back(button, std::move(label));
        if (enabled) dynamicEnabled.emplace_back(button, std::move(enabled));
        return button;
    }

    Toggle* addToggle(Column& parent, std::wstring title, std::wstring detail, std::string tooltip,
                      std::function<bool()> value, std::function<void(bool)> change) {
        auto* row = parent.add<ToggleRow>(std::move(title), std::move(detail), tooltip, std::move(change));
        Toggle* toggle = row->toggle();
        dynamicToggles.emplace_back(toggle, std::move(value));
        return toggle;
    }

    TextFieldRow* addTextField(Column& parent, std::wstring title, std::wstring placeholder, TextBox::Config config,
                               std::string tooltip, std::function<void(const std::wstring&)> changed,
                               std::function<void()> submitted, std::function<void(bool)> focusChanged,
                               std::function<std::wstring()> value) {
        auto* row = parent.add<TextFieldRow>(std::move(title), std::move(placeholder), config, tooltip,
                                             std::move(changed), std::move(submitted), std::move(focusChanged));
        dynamicFields.emplace_back(row->field(), std::move(value));
        return row;
    }

    SettingsCard* addCard(std::size_t index, std::string icon, std::wstring title,
                          std::wstring summary, std::wstring keywords) {
        auto* card = page->body().add<SettingsCard>(*state, index, std::move(icon), std::move(title),
                                                    std::move(summary), std::move(keywords));
        cards.push_back(card);
        return card;
    }

    void build() {
        setMargins();
        if (route == Route::Settings) buildSettings();
        else if (route == Route::Equalizer) buildEqualizer();
        else if (route == Route::ThemeStudio) buildThemeStudio();
        else if (route == Route::SyncStudio) buildSyncStudio();
        lastLineCount = state->lyricsEditor.lines().size();
        sync();
    }

    void buildSettings() {
        page->body().setGap(8.0f);
        settingsHeader = page->body().add<SettingsHeader>(*state, [this] {
            for (auto* card : cards) card->syncExpansion(true);
            page->body().requestLayout();
            page->contentChanged();
        });

        auto* general = addCard(10, "laptop", ot::core::trW(L"General / Startup & Tray"),
                                ot::core::trW(L"Startup, system tray, taskbar progress, notifications and language"),
                                ot::core::trW(L"startup tray mini player windows mono taskbar notifications language"));
        addToggle(general->body(), ot::core::trW(L"Start with Windows"), ot::core::trW(L"Launch OmniTune automatically when signing in to Windows."),
                  "settings.start-with-windows", [this] { return state->startWithWindows; }, [this](bool value) {
            state->startWithWindows = value; state->requestStartupSettingsChange = true;
        });
        addToggle(general->body(), ot::core::trW(L"Start in tray"), ot::core::trW(L"Keep the main window hidden when launching."),
                  "settings.start-in-tray", [this] { return state->startInTray; }, [this](bool value) {
            state->startInTray = value; state->requestStartupSettingsChange = true;
        });
        addToggle(general->body(), ot::core::trW(L"Close to tray"), ot::core::trW(L"Keep playback running when the main window closes."),
                  "settings.close-to-tray", [this] { return state->closeToTray; }, [this](bool value) {
            state->closeToTray = value; state->requestStartupSettingsChange = true;
        });
        addToggle(general->body(), ot::core::trW(L"Monochrome tray icon"), ot::core::trW(L"Use a monochrome system tray icon matching the Windows taskbar."),
                  "settings.tray-mono", [this] { return state->trayIconMono; }, [this](bool value) {
            state->trayIconMono = value; state->requestStartupSettingsChange = true;
        });
        addToggle(general->body(), ot::core::trW(L"Taskbar progress"), ot::core::trW(L"Display playback progress on the Windows taskbar button."),
                  "settings.taskbar-progress", [this] { return state->taskbarProgressEnabled; }, [this](bool value) {
            state->taskbarProgressEnabled = value; state->requestStartupSettingsChange = true;
        });
        addToggle(general->body(), ot::core::trW(L"Song change notifications"), ot::core::trW(L"Show a subtle toast notification when the playing track changes."),
                  "settings.song-notifications", [this] { return state->songNotificationsEnabled; }, [this](bool value) {
            state->songNotificationsEnabled = value; state->requestStartupSettingsChange = true;
        });
        addAction(general->body(), ot::core::trW(L"Mini player"), ot::core::trW(L"Open the separate compact player window."), ot::core::trW(L"Open mini player"),
                  "settings.mini-player", [this] { state->requestMiniPlayer = true; });
        addAction(general->body(), ot::core::trW(L"Language"), ot::core::trW(L"Choose the interface language (12 languages including Simplified Chinese)."), L"System",
                  "settings.language", [this] {
            static constexpr std::array<std::string_view, 13> kLangs{
                "", "en", "tr", "de", "es", "fr", "pt", "ru", "uk", "id", "ja", "ko", "zh"};
            const auto it = std::find(kLangs.begin(), kLangs.end(), state->languageCode);
            const std::size_t next = it == kLangs.end() ? 1 : (static_cast<std::size_t>(it - kLangs.begin()) + 1) % kLangs.size();
            state->languageCode = std::string(kLangs[next]);
            state->languageRestartRequired = false;
            state->requestLanguageChange = true;
        }, [this] {
            if (state->languageCode.empty()) return std::wstring(L"System");
            if (state->languageCode == "zh") return std::wstring(ot::core::trW(L"简体中文 (zh)"));
            if (state->languageCode == "ja") return std::wstring(ot::core::trW(L"日本語 (ja)"));
            if (state->languageCode == "ko") return std::wstring(ot::core::trW(L"한국어 (ko)"));
            if (state->languageCode == "tr") return std::wstring(ot::core::trW(L"Türkçe (tr)"));
            return ot::core::toWide(state->languageCode);
        });
        auto* langRestart = general->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(langRestart, [this] {
            return state->languageRestartRequired ? std::wstring(ot::core::trW(L"Restart required to fully apply the new language.")) : std::wstring{};
        });
        dynamicVisibility.emplace_back(langRestart, [this] { return state->languageRestartRequired; });
        auto* appearance = addCard(11, "palette", ot::core::trW(L"Appearance & Motion"),
                                   ot::core::trW(L"Theme Studio, accent, UI scale, motion and backdrop"),
                                   ot::core::trW(L"theme accent animation reduced motion custom colors wcag corner radius wave edge light scale zoom compact mica"));
        addToggle(appearance->body(), ot::core::trW(L"Reduced motion"), ot::core::trW(L"Limit decorative movement and page transitions."),
                  "settings.reduce-motion", [this] { return state->reduceMotion; }, [this](bool value) {
            state->reduceMotion = value; state->requestThemeChange = true;
        });
        addToggle(appearance->body(), ot::core::trW(L"Wavy seek bar"), ot::core::trW(L"Animate a smooth sine-wave seek bar while playing."),
                  "settings.seek-wave", [this] { return state->seekWaveEnabled; }, [this](bool value) {
            state->seekWaveEnabled = value; state->requestThemeChange = true;
        });
        addToggle(appearance->body(), ot::core::trW(L"Edge light"), ot::core::trW(L"Show a subtle traveling accent glow along the window edge while playing."),
                  "settings.edge-light", [this] { return state->edgeLightEnabled; }, [this](bool value) {
            state->edgeLightEnabled = value; state->requestThemeChange = true;
        });
        addToggle(appearance->body(), ot::core::trW(L"Page transitions"), ot::core::trW(L"Animate navigation transitions between routes."),
                  "settings.page-transitions", [this] { return state->pageTransitionsEnabled; }, [this](bool value) {
            state->pageTransitionsEnabled = value; state->requestThemeChange = true;
        });
        addAction(appearance->body(), ot::core::trW(L"UI scale"), ot::core::trW(L"Scale interface typography and layout density (80% to 150%)."), L"100%",
                  "settings.ui-zoom", [this] {
            static constexpr std::array<int, 6> kZooms{80, 90, 100, 110, 125, 150};
            const auto it = std::find(kZooms.begin(), kZooms.end(), state->uiZoomPercent);
            const std::size_t next = it == kZooms.end() ? 2 : (static_cast<std::size_t>(it - kZooms.begin()) + 1) % kZooms.size();
            state->uiZoomPercent = kZooms[next];
            state->requestThemeChange = true;
        }, [this] { return std::to_wstring(state->uiZoomPercent) + L"%"; });
        addToggle(appearance->body(), ot::core::trW(L"Compact lists"), ot::core::trW(L"Use tighter vertical spacing for track and playlist tables."),
                  "settings.compact-lists", [this] { return state->compactLists; }, [this](bool value) {
            state->compactLists = value; state->requestThemeChange = true;
        });
        addToggle(appearance->body(), ot::core::trW(L"Mica backdrop"), ot::core::trW(L"Enable Windows 11 Mica translucent window backdrop."),
                  "settings.mica-backdrop", [this] { return state->micaBackdropEnabled; }, [this](bool value) {
            state->micaBackdropEnabled = value; state->requestThemeChange = true;
        });
        appearance->body().add<CornerRadiusSlider>(*state);
        auto* library = addCard(12, "folder", ot::core::trW(L"Library & Local Folders"),
                                ot::core::trW(L"Local music folders, scanning, BPM and Camelot key notation"),
                                ot::core::trW(L"local files music folders scan library bpm key notation camelot"));
        addAction(library->body(), ot::core::trW(L"Music folders"), ot::core::trW(L"Add a folder to the local music library."), ot::core::trW(L"Add folder"),
                  "settings.local-folder", [this] { state->requestChooseLocalFilesFolder = true; });
        auto* foldersSummary = library->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        foldersSummary->setWrap(true, 4);
        dynamicLabels.emplace_back(foldersSummary, [this] {
            if (state->localFilesFolders.empty()) return std::wstring(ot::core::trW(L"No local music folders configured yet."));
            std::wstring out = L"Configured folders (" + std::to_wstring(state->localFilesFolders.size()) + L"): ";
            for (std::size_t i = 0; i < state->localFilesFolders.size(); ++i) {
                if (i > 0) out += L" · ";
                out += state->localFilesFolders[i];
            }
            return out;
        });
        addAction(library->body(), ot::core::trW(L"Remove last folder"), ot::core::trW(L"Unlink the most recently added local music folder."), ot::core::trW(L"Remove folder"),
                  "settings.local-folder-remove", [this] {
            if (!state->localFilesFolders.empty()) state->requestRemoveLocalFilesFolder = state->localFilesFolders.back();
        }, {}, [this] { return !state->localFilesFolders.empty(); });
        addToggle(library->body(), ot::core::trW(L"Background BPM & key analysis"), ot::core::trW(L"Analyze local tracks for BPM and musical key in the background."),
                  "settings.bpm-analysis", [this] { return state->bpmAnalysisEnabled; }, [this](bool value) {
            state->bpmAnalysisEnabled = value; state->requestBpmSettingsChange = true;
        });
        auto* bpmStatus = library->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        dynamicLabels.emplace_back(bpmStatus, [this] {
            return L"Analyzed tracks: " + std::to_wstring(state->bpmAnalyzedCount);
        });
        addAction(library->body(), ot::core::trW(L"Key notation"), ot::core::trW(L"Choose how musical keys are displayed in track lists and smart reorder."), ot::core::trW(L"Camelot"),
                  "settings.key-notation", [this] {
            static constexpr std::array<std::string_view, 4> kNotations{"camelot", "musical", "openkey", "both"};
            const auto it = std::find(kNotations.begin(), kNotations.end(), state->keyNotation);
            const std::size_t next = it == kNotations.end() ? 0 : (static_cast<std::size_t>(it - kNotations.begin()) + 1) % kNotations.size();
            state->keyNotation = std::string(kNotations[next]);
            state->requestBpmSettingsChange = true;
        }, [this] {
            if (state->keyNotation == "musical") return std::wstring(ot::core::trW(L"Musical (Am)"));
            if (state->keyNotation == "openkey") return std::wstring(ot::core::trW(L"Open Key (1m)"));
            if (state->keyNotation == "both") return std::wstring(ot::core::trW(L"Both (8A / Am)"));
            return std::wstring(ot::core::trW(L"Camelot (8A)"));
        });
        addAction(library->body(), ot::core::trW(L"Local files"), ot::core::trW(L"Browse indexed songs and manage folders."), ot::core::trW(L"Open local files"),
                  "settings.local-files", [this] { state->route = Route::LocalFiles; });
        auto* shortcuts = addCard(13, "keyboard", ot::core::trW(L"Keyboard Shortcuts"),
                                  ot::core::trW(L"Cheat sheet, keybindings and global media hotkeys"),
                                  ot::core::trW(L"keyboard keys shortcuts cheat sheet bindings rebind global hotkey reset"));
        addAction(shortcuts->body(), ot::core::trW(L"Shortcut reference"), ot::core::trW(L"View the current keyboard bindings by category."), ot::core::trW(L"View shortcuts"),
                  "settings.shortcuts", [this] { openShellOverlay(*state, ShellOverlayId::ShortcutSheet); });
        addAction(shortcuts->body(), ot::core::trW(L"Select shortcut action"), ot::core::trW(L"Choose which action to inspect or rebind."), ot::core::trW(L"Cycle action"),
                  "settings.shortcut-rebind", [this] { state->requestShortcutRebindCycle = true; }, [this] {
            return L"Action: " + ot::core::toWide(state->shortcutRebindActionId);
        });
        addAction(shortcuts->body(), ot::core::trW(L"Rebind selected key"), ot::core::trW(L"Click and press a new key combination (Esc cancels, Backspace unbinds)."), ot::core::trW(L"Bind key"),
                  "settings.shortcut-capture", [this] {
            state->shortcutRebindCapturing = !state->shortcutRebindCapturing;
            state->shortcutRebindStatus = state->shortcutRebindCapturing
                ? (L"Press new key combo for " + ot::core::toWide(state->shortcutRebindActionId) +
                   (state->shortcutRebindGlobal ? L" (Global)" : L" (In-app)") + L" — Esc cancels, Backspace unbinds.")
                : std::wstring(ot::core::trW(L"Key capture cancelled."));
        }, [this] {
            return state->shortcutRebindCapturing ? std::wstring(ot::core::trW(L"Press a key…")) : std::wstring(ot::core::trW(L"Bind key"));
        });
        addToggle(shortcuts->body(), ot::core::trW(L"Global system hotkey"), ot::core::trW(L"Register selected action as a Windows system-wide hotkey."),
                  "settings.shortcut-global", [this] { return state->shortcutRebindGlobal; }, [this](bool value) {
            state->shortcutRebindGlobal = value;
            state->requestShortcutToggleGlobal = true;
        });
        addAction(shortcuts->body(), ot::core::trW(L"Reset all shortcuts"), ot::core::trW(L"Restore all in-app shortcuts to defaults and clear global hotkeys."), ot::core::trW(L"Reset All"),
                  "settings.shortcut-reset-all", [this] { state->requestShortcutResetAll = true; });
        auto* shortcutStatus = shortcuts->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        shortcutStatus->setWrap(true, 3);
        dynamicLabels.emplace_back(shortcutStatus, [this] { return state->shortcutRebindStatus; });
        dynamicVisibility.emplace_back(shortcutStatus, [this] { return !state->shortcutRebindStatus.empty(); });

        auto* account = addCard(0, "user", ot::core::trW(L"Account & Profile"),
                                ot::core::trW(L"Spotify connection and account profile actions"),
                                ot::core::trW(L"spotify account profile"));
        addAction(account->body(), ot::core::trW(L"Spotify profile"), ot::core::trW(L"View your connected account and public playlists."), ot::core::trW(L"My Profile"),
                  "settings.profile", [this] {
            state->route = Route::Profile;
            state->profileId.clear(); state->profileName.clear(); state->profileUsername.clear();
            state->profileImage.clear(); state->profilePlaylists.clear(); state->profileLoading = true;
            state->profileStatus = L"Loading Spotify profile…"; state->requestLoadProfile = true;
        });
        addAction(account->body(), L"Spotify", ot::core::trW(L"Connect another account or finish sign-in in the browser."), ot::core::trW(L"Connect Spotify"),
                  "settings.spotify-login", [this] {
            if (!state->spotifyLoginBusy && !state->spotifySwitchBusy) state->requestSpotifyLogin = true;
        }, [this] {
            return state->spotifyLoginBusy ? L"Signing in…" : state->spotifyAccountName.empty() ? L"Connect Spotify" : L"Add account";
        }, [this] { return !state->spotifyLoginBusy && !state->spotifySwitchBusy; });
        addAction(account->body(), ot::core::trW(L"Saved Spotify accounts"), ot::core::trW(L"Switch to the next saved Spotify account."), ot::core::trW(L"Switch account"),
                  "settings.spotify-switch", [this] {
            if (state->spotifyLoginBusy || state->spotifySwitchBusy || state->spotifyAccounts.size() < 2) return;
            const auto active = std::find_if(state->spotifyAccounts.begin(), state->spotifyAccounts.end(),
                [this](const auto& item) { return item.id == state->activeSpotifyAccountId; });
            const std::size_t current = active == state->spotifyAccounts.end() ? state->spotifyAccounts.size() - 1
                : static_cast<std::size_t>(active - state->spotifyAccounts.begin());
            state->requestSpotifySwitchAccountId = state->spotifyAccounts[(current + 1) % state->spotifyAccounts.size()].id;
        }, [this] { return state->spotifySwitchBusy ? L"Verifying…" : L"Switch account"; },
             [this] { return state->spotifyAccounts.size() > 1 && !state->spotifyLoginBusy && !state->spotifySwitchBusy; });
        addAction(appearance->body(), ot::core::trW(L"Theme"), ot::core::trW(L"Choose a theme mode and adjust its palette."), ot::core::trW(L"Theme mode"),
                  "settings.theme-mode", [this] {
            state->themeMode = (std::clamp(state->themeMode, 0, 2) + 1) % 3;
            state->requestThemeChange = true;
        }, [this] {
            return state->themeMode == 1 ? L"Light" : state->themeMode == 2 ? L"System" : L"Dark";
        });
        addAction(appearance->body(), ot::core::trW(L"Theme Studio"), ot::core::trW(L"Presets, custom accent, font and motion settings."), ot::core::trW(L"Open Theme Studio"),
                  "settings.open-theme-studio", [this] { state->route = Route::ThemeStudio; });
        addAction(account->body(), ot::core::trW(L"Open catalog source"),
                  ot::core::trW(L"Switch between YouTube Music and MusicBrainz for Home, Search, albums, and artists."),
                  L"YouTube Music", "settings.open-catalog", [this] {
            state->requestSwitchCatalog = (state->openCatalog == "mb" || state->openCatalog == "musicbrainz") ? "ytmusic" : "musicbrainz";
        }, [this] { return (state->openCatalog == "mb" || state->openCatalog == "musicbrainz") ? L"MusicBrainz" : L"YouTube Music"; });
        addStatus(account->body(), L"Spotify status will appear here when account activity changes.");

        auto* downloads = addCard(1, "download", ot::core::trW(L"Downloads & Sync"),
                                  ot::core::trW(L"Format, bitrate, download folder, SponsorBlock and sync caps"),
                                  ot::core::trW(L"mp3 bitrate quality sponsorblock folder transcoding sync paused cap metered dropped"));
        addAction(downloads->body(), ot::core::trW(L"MP3 output quality"), ot::core::trW(L"Applies to the next download."), ot::core::trW(L"320 kbps"),
                  "settings.download-quality", [this] {
            auto it = std::find(kBitrates.begin(), kBitrates.end(), state->downloadMp3Kbps);
            const std::size_t next = it == kBitrates.end() ? 0 : (static_cast<std::size_t>(it - kBitrates.begin()) + 1) % kBitrates.size();
            state->downloadMp3Kbps = kBitrates[next]; state->requestDownloadSettingsChange = true;
        }, [this] { return state->downloadMp3Kbps > 0 ? std::to_wstring(state->downloadMp3Kbps) + L" kbps" : L"Original audio"; });
        addToggle(downloads->body(), ot::core::trW(L"Skip SponsorBlock segments"), ot::core::trW(L"Remove marked segments from MP3 output."),
                  "settings.sponsorblock", [this] { return state->sponsorBlockEnabled; }, [this](bool value) {
            state->sponsorBlockEnabled = value; state->requestDownloadSettingsChange = true;
        });
        addAction(downloads->body(), ot::core::trW(L"Download folder"), ot::core::trW(L"Choose where audio downloads are saved."), ot::core::trW(L"Choose folder"),
                  "settings.download-folder", [this] { state->requestChooseDownloadsDirectory = true; }, [this] {
            return state->downloadsDirectory.empty() ? L"Choose folder" : state->downloadsDirectory;
        });
        addToggle(downloads->body(), ot::core::trW(L"Pause download sync"), ot::core::trW(L"Temporarily pause automatic offline sync for synced playlists and albums."),
                  "settings.sync-paused", [this] { return state->syncPaused; }, [this](bool value) {
            state->syncPaused = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(downloads->body(), ot::core::trW(L"Remove dropped tracks"), ot::core::trW(L"Delete local copies when a track is removed from a synced playlist."),
                  "settings.sync-remove-dropped", [this] { return state->syncRemoveDropped; }, [this](bool value) {
            state->syncRemoveDropped = value; state->requestBehaviorSettingsChange = true;
        });
        addAction(downloads->body(), ot::core::trW(L"Sync storage cap"), ot::core::trW(L"Limit total disk space used by synced offline collections."), ot::core::trW(L"Unlimited"),
                  "settings.sync-cap-gb", [this] {
            static constexpr std::array<int, 6> kCaps{0, 2, 5, 10, 25, 50};
            const auto it = std::find(kCaps.begin(), kCaps.end(), state->syncCapGb);
            const std::size_t next = it == kCaps.end() ? 0 : (static_cast<std::size_t>(it - kCaps.begin()) + 1) % kCaps.size();
            state->syncCapGb = kCaps[next];
            state->requestBehaviorSettingsChange = true;
        }, [this] { return state->syncCapGb <= 0 ? std::wstring(ot::core::trW(L"Unlimited")) : (std::to_wstring(state->syncCapGb) + L" GB"); });

        auto* playback = addCard(2, "sliders", ot::core::trW(L"Audio, Playback & Output"),
            ot::core::trW(L"Volume, device, WASAPI, loudness, crossfade, equalizer and sleep timer"),
            L"volume output device wasapi exclusive audio format speed loudness replaygain lufs crossfade smart automix "
            L"transition sponsorblock quality preload endless shuffle taste preview headphone disconnect call sleep timer");
        addAction(playback->body(), ot::core::trW(L"Equalizer"), ot::core::trW(L"Ten bands, output-specific gains and headphone correction."), ot::core::trW(L"Open Equalizer"),
                  "settings.open-equalizer", [this] { state->route = Route::Equalizer; });
        addAction(playback->body(), ot::core::trW(L"Headphone crossfeed"),
                  ot::core::trW(L"Bauer stereophonic-to-binaural filter reduces hard-panned fatigue on headphones."),
                  ot::core::trW(L"Off"), "settings.crossfeed", [this] {
            static constexpr std::array<std::string_view, 4> kModes{"off", "light", "medium", "strong"};
            auto it = std::find(kModes.begin(), kModes.end(), state->crossfeedPreset);
            const std::size_t next = it == kModes.end() ? 1 : (static_cast<std::size_t>(it - kModes.begin()) + 1) % kModes.size();
            state->crossfeedPreset = std::string(kModes[next]);
            state->requestAudioSettingsChange = true;
        }, [this] {
            if (state->crossfeedPreset == "light") return std::wstring(ot::core::trW(L"Light (Meier)"));
            if (state->crossfeedPreset == "medium") return std::wstring(ot::core::trW(L"Medium (Chu Moy)"));
            if (state->crossfeedPreset == "strong") return std::wstring(ot::core::trW(L"Strong (bs2b)"));
            return std::wstring(ot::core::trW(L"Off"));
        });
        addAction(playback->body(), ot::core::trW(L"Streaming audio quality"), ot::core::trW(L"Preferred bitrate tier for online playback (High, Normal, or YouTube Premium Max 256 kbps)."), ot::core::trW(L"High"),
                  "settings.audio-quality", [this] {
            state->audioQualityTier = (state->audioQualityTier + 1) % 3;
            state->requestAudioSettingsChange = true;
        }, [this] {
            return state->audioQualityTier == 1 ? L"Normal (<=128k)"
                 : state->audioQualityTier == 2 ? L"Max (256 kbps Premium)"
                                                : L"High";
        });
        addToggle(playback->body(), ot::core::trW(L"YouTube Premium Max cookie"), ot::core::trW(L"Use authenticated YouTube cookie to unlock 256 kbps AAC/Opus streams."),
                  "settings.yt-max-cookie", [this] { return state->youtubeMaxCookieEnabled; }, [this](bool value) {
            state->youtubeMaxCookieEnabled = value;
            state->requestAudioSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"MaxCheck library scan"), ot::core::trW(L"Probe queue/library tracks for 256 kbps Max format availability."), ot::core::trW(L"Run MaxCheck"),
                  "settings.max-check", [this] { state->requestRunMaxCheck = true; });
        auto* maxStatus = playback->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        maxStatus->setWrap(true, 2);
        dynamicLabels.emplace_back(maxStatus, [this] { return state->maxCheckStatus; });
        dynamicVisibility.emplace_back(maxStatus, [this] { return !state->maxCheckStatus.empty(); });
        addToggle(playback->body(), ot::core::trW(L"Normalize volume (ReplayGain)"),
                  ot::core::trW(L"Level tracks to a consistent perceived loudness using ReplayGain and YouTube loudness tags."),
                  "settings.normalize-volume", [this] { return state->normalizeVolume; }, [this](bool value) {
            state->normalizeVolume = value;
            state->requestAudioSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"Volume level"),
                  ot::core::trW(L"Target LUFS: Quiet (-19), Normal (-14), Loud (-11), Very loud (-7, limiter-guarded +8 dB boost)."),
                  ot::core::trW(L"Normal (-14 LUFS)"), "settings.loudness-target", [this] {
            static constexpr int kLevels[]{ -19, -14, -11, -7 };
            auto it = std::find(std::begin(kLevels), std::end(kLevels), state->loudnessTarget);
            const std::size_t next = it == std::end(kLevels) ? 1 : (static_cast<std::size_t>(it - std::begin(kLevels)) + 1) % 4;
            state->loudnessTarget = kLevels[next];
            state->requestAudioSettingsChange = true;
        }, [this] {
            if (state->loudnessTarget <= -17) return std::wstring(ot::core::trW(L"Quiet (-19 LUFS)"));
            if (state->loudnessTarget >= -9)  return std::wstring(ot::core::trW(L"Very loud (-7 LUFS)"));
            if (state->loudnessTarget >= -12) return std::wstring(ot::core::trW(L"Loud (-11 LUFS)"));
            return std::wstring(ot::core::trW(L"Normal (-14 LUFS)"));
        });
        addAction(playback->body(), ot::core::trW(L"Song transitions"),
                  ot::core::trW(L"Off (gapless), Crossfade (equal-power), Smart (silence-aware), or AutoMix (beat-matched DJ transition)."),
                  ot::core::trW(L"Smart"), "settings.transition-mode", [this] {
            static constexpr std::array<std::string_view, 4> kModes{"off", "crossfade", "smart", "automix"};
            auto it = std::find(kModes.begin(), kModes.end(), state->transitionMode);
            const std::size_t next = it == kModes.end() ? 2 : (static_cast<std::size_t>(it - kModes.begin()) + 1) % kModes.size();
            state->transitionMode = std::string(kModes[next]);
            if (state->transitionMode == "off") state->crossfadeSec = 0;
            else if (state->crossfadeSec <= 0) state->crossfadeSec = 6;
            state->requestAudioSettingsChange = true;
        }, [this] {
            if (state->transitionMode == "off" || state->crossfadeSec <= 0) return std::wstring(ot::core::trW(L"Off"));
            if (state->transitionMode == "crossfade") return std::wstring(ot::core::trW(L"Crossfade"));
            if (state->transitionMode == "automix") return std::wstring(ot::core::trW(L"AutoMix"));
            return std::wstring(ot::core::trW(L"Smart"));
        });
        addAction(playback->body(), ot::core::trW(L"Transition duration"),
                  ot::core::trW(L"Crossfade length (1–12 s). AutoMix falls back to this length if beat grids cannot match."),
                  L"6 s", "settings.crossfade-sec", [this] {
            if (state->transitionMode == "off") state->transitionMode = "crossfade";
            state->crossfadeSec = state->crossfadeSec >= 12 ? 1 : (std::max)(1, state->crossfadeSec + 1);
            state->requestAudioSettingsChange = true;
        }, [this] {
            return state->crossfadeSec <= 0 ? std::wstring(ot::core::trW(L"Off")) : (std::to_wstring(state->crossfadeSec) + L" s");
        });
        addAction(playback->body(), ot::core::trW(L"Music playback speed"),
                  ot::core::trW(L"Pitch-preserving WSOLA time-stretch (0.5x–2.0x). Clean zero-overhead bypass at 1.0x."),
                  L"1.0x", "settings.music-speed", [this] {
            static constexpr float kSpeeds[]{0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
            int best = 2;
            for (int i = 0; i < 7; ++i) {
                if (std::fabs(kSpeeds[i] - state->musicSpeed) < std::fabs(kSpeeds[best] - state->musicSpeed)) best = i;
            }
            state->musicSpeed = kSpeeds[(best + 1) % 7];
            state->requestAudioSettingsChange = true;
        }, [this] {
            wchar_t buf[16]{};
            std::swprintf(buf, 16, L"%.2gx", state->musicSpeed);
            return std::wstring(buf);
        });
        addAction(playback->body(), ot::core::trW(L"Podcast playback speed"),
                  ot::core::trW(L"Separate pitch-preserving playback speed for podcast episodes (0.5x–2.0x)."),
                  L"1.0x", "settings.podcast-speed", [this] {
            static constexpr float kSpeeds[]{0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
            int best = 1;
            for (int i = 0; i < 6; ++i) {
                if (std::fabs(kSpeeds[i] - state->podcastSpeed) < std::fabs(kSpeeds[best] - state->podcastSpeed)) best = i;
            }
            state->podcastSpeed = kSpeeds[(best + 1) % 6];
            state->requestAudioSettingsChange = true;
        }, [this] {
            wchar_t buf[16]{};
            std::swprintf(buf, 16, L"%.2gx", state->podcastSpeed);
            return std::wstring(buf);
        });
        addToggle(playback->body(), ot::core::trW(L"SponsorBlock live skipping"),
                  ot::core::trW(L"Skip non-music & sponsor segments via sponsor.ajay.app k-anonymity (4-char SHA-256 prefix only)."),
                  "settings.sponsorblock-live", [this] { return state->sponsorBlockEnabled; }, [this](bool value) {
            state->sponsorBlockEnabled = value;
            state->requestDownloadSettingsChange = true;
            state->requestAudioSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"SponsorBlock categories"),
                  ot::core::trW(L"Choose which community segment categories are skipped automatically."),
                  ot::core::trW(L"Non-music & sponsors"), "settings.sponsorblock-categories", [this] {
            static constexpr std::array<std::string_view, 3> kPresets{
                "music_offtopic,sponsor,selfpromo,interaction",
                "music_offtopic,sponsor,selfpromo,interaction,intro,outro",
                "music_offtopic,sponsor,selfpromo,interaction,intro,outro,preview,filler"};
            auto it = std::find(kPresets.begin(), kPresets.end(), state->sponsorBlockCategories);
            const std::size_t next = it == kPresets.end() ? 0 : (static_cast<std::size_t>(it - kPresets.begin()) + 1) % kPresets.size();
            state->sponsorBlockCategories = std::string(kPresets[next]);
            state->requestAudioSettingsChange = true;
        }, [this] {
            if (state->sponsorBlockCategories.find("filler") != std::string::npos) return std::wstring(ot::core::trW(L"All categories"));
            if (state->sponsorBlockCategories.find("intro") != std::string::npos) return std::wstring(ot::core::trW(L"+ Intro / Outro"));
            return std::wstring(ot::core::trW(L"Non-music & sponsors"));
        });
        addAction(playback->body(), ot::core::trW(L"Sleep timer"),
                  ot::core::trW(L"Pause automatically after a countdown or at the end of the current track."),
                  ot::core::trW(L"Off"), "settings.sleep-timer", [this] {
            state->requestOpenSleepTimerMenu = true;
        }, [this] { return state->sleepTimerActive ? state->sleepTimerLabel : std::wstring(ot::core::trW(L"Off")); });
        addToggle(playback->body(), ot::core::trW(L"Preload next track"),
                  ot::core::trW(L"Prepare upcoming tracks before the current song finishes."),
                  "settings.preload-next", [this] { return state->preloadNext; }, [this](bool value) {
            state->preloadNext = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(playback->body(), ot::core::trW(L"Endless playback"),
                  ot::core::trW(L"Continue playing similar songs when the queue ends."),
                  "settings.endless-playback", [this] { return state->endlessPlayback; }, [this](bool value) {
            state->endlessPlayback = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(playback->body(), ot::core::trW(L"Smart shuffle"),
                  ot::core::trW(L"Mix tailored recommendations into shuffled playback."),
                  "settings.smart-shuffle", [this] { return state->smartShuffle; }, [this](bool value) {
            state->smartShuffle = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(playback->body(), ot::core::trW(L"Learning recommendations"),
                  ot::core::trW(L"Adapt recommendations locally on this PC from your listening."),
                  "settings.taste-model", [this] { return state->tasteModel; }, [this](bool value) {
            state->tasteModel = value; state->requestBehaviorSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"Backup audio source"),
                  ot::core::trW(L"Fallback service preference when YouTube streams fail."),
                  ot::core::trW(L"Off"), "settings.alt-source", [this] {
            static constexpr std::array<std::string_view, 3> kAlts{"off", "piped", "invidious"};
            auto it = std::find(kAlts.begin(), kAlts.end(), state->altSource);
            state->altSource = std::string(kAlts[it == kAlts.end() ? 0 : (static_cast<std::size_t>(it - kAlts.begin()) + 1) % 3]);
            state->requestBehaviorSettingsChange = true;
        }, [this] {
            return state->altSource == "piped" ? L"Piped" : state->altSource == "invidious" ? L"Invidious" : L"Off";
        });
        addToggle(playback->body(), ot::core::trW(L"SoundCloud fallback"),
                  ot::core::trW(L"Try SoundCloud when backup servers cannot play a song."),
                  "settings.alt-soundcloud", [this] { return state->altSoundCloud; }, [this](bool value) {
            state->altSoundCloud = value; state->requestBehaviorSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"Song preview mode"),
                  ot::core::trW(L"Choose how 20-second song previews are triggered."),
                  ot::core::trW(L"Hold"), "settings.preview-mode", [this] {
            static constexpr std::array<std::string_view, 3> kPrev{"hold", "menu", "off"};
            auto it = std::find(kPrev.begin(), kPrev.end(), state->previewMode);
            state->previewMode = std::string(kPrev[it == kPrev.end() ? 0 : (static_cast<std::size_t>(it - kPrev.begin()) + 1) % 3]);
            state->requestBehaviorSettingsChange = true;
        }, [this] {
            return state->previewMode == "menu" ? L"Menu only" : state->previewMode == "off" ? L"Off" : L"Hold";
        });
        addToggle(playback->body(), ot::core::trW(L"Pause on headphone disconnect"),
                  ot::core::trW(L"Pause playback when headphones or Bluetooth output disconnects."),
                  "settings.pause-on-loss", [this] { return state->pauseOnDeviceLoss; }, [this](bool value) {
            state->pauseOnDeviceLoss = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(playback->body(), ot::core::trW(L"Resume on reconnect"),
                  ot::core::trW(L"Resume automatically when the disconnected audio device returns."),
                  "settings.resume-on-return", [this] { return state->resumeOnDeviceReturn; }, [this](bool value) {
            state->resumeOnDeviceReturn = value; state->requestBehaviorSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"During calls"),
                  ot::core::trW(L"Choose how OmniTune reacts to incoming calls."),
                  ot::core::trW(L"Nothing"), "settings.call-action", [this] {
            static constexpr std::array<std::string_view, 3> kCalls{"none", "duck", "pause"};
            auto it = std::find(kCalls.begin(), kCalls.end(), state->callAction);
            state->callAction = std::string(kCalls[it == kCalls.end() ? 0 : (static_cast<std::size_t>(it - kCalls.begin()) + 1) % 3]);
            state->requestBehaviorSettingsChange = true;
        }, [this] {
            return state->callAction == "duck" ? L"Duck volume" : state->callAction == "pause" ? L"Pause" : L"Nothing";
        });
        addToggle(playback->body(), ot::core::trW(L"Compact track lists"),
                  ot::core::trW(L"Use tighter vertical spacing in track tables."),
                  "settings.compact-lists", [this] { return state->compactLists; }, [this](bool value) {
            state->compactLists = value; state->requestBehaviorSettingsChange = true;
        });
        addAction(playback->body(), ot::core::trW(L"Blocked tracks"),
                  ot::core::trW(L"Tracks skipped automatically during queue, radio, and smart shuffle playback."),
                  ot::core::trW(L"None"), "settings.blacklist-tracks", [this] {
            if (!state->blacklistTracks.empty()) {
                state->requestRemoveBlacklistId = state->blacklistTracks.front().first;
                state->requestRemoveBlacklistName = state->blacklistTracks.front().second;
                state->requestRemoveBlacklistTrack = true;
            }
        }, [this] {
            return state->blacklistTracks.empty()
                       ? std::wstring(ot::core::trW(L"None"))
                       : (std::to_wstring(state->blacklistTracks.size()) + L" blocked (remove latest)");
        });
        addAction(playback->body(), ot::core::trW(L"Blocked artists"),
                  ot::core::trW(L"Artists excluded automatically from queue, radio, and recommendations."),
                  ot::core::trW(L"None"), "settings.blacklist-artists", [this] {
            if (!state->blacklistArtists.empty()) {
                state->requestRemoveBlacklistId = state->blacklistArtists.front().first;
                state->requestRemoveBlacklistName = state->blacklistArtists.front().second;
                state->requestRemoveBlacklistArtist = true;
            }
        }, [this] {
            return state->blacklistArtists.empty()
                       ? std::wstring(ot::core::trW(L"None"))
                       : (std::to_wstring(state->blacklistArtists.size()) + L" blocked (remove latest)");
        });
        // D6-13: Output device dropdown menu + live WASAPI Exclusive status row.
        addAction(playback->body(), ot::core::trW(L"Output device"), ot::core::trW(L"Choose an audio endpoint from the dropdown menu."), ot::core::trW(L"System default"),
                  "settings.output-device", [this] {
            state->outputDeviceMenuOpen = !state->outputDeviceMenuOpen;
        }, [this] {
            const std::wstring name = state->outputDeviceName.empty() ? L"System default" : state->outputDeviceName;
            return name + (state->outputDeviceMenuOpen ? L" \u25B4" : L" \u25BE");
        });
        auto* defDevBtn = addAction(playback->body(), ot::core::trW(L"System default endpoint"), ot::core::trW(L"Follow Windows default playback device."),
                                    ot::core::trW(L"Select"), "settings.output-device.default", [this] {
            state->outputDeviceId.clear(); state->outputDeviceName.clear();
            state->outputDeviceMenuOpen = false; state->requestAudioSettingsChange = true;
        });
        dynamicVisibility.emplace_back(defDevBtn->parent(), [this] { return state->outputDeviceMenuOpen; });
        for (std::size_t di = 0; di < 6; ++di) {
            auto* devBtn = addAction(playback->body(), ot::core::trW(L"Audio endpoint"), ot::core::trW(L"Switch playback output to this device."), ot::core::trW(L"Select"),
                                     "settings.output-device." + std::to_string(di), [this, di] {
                if (di < state->audioOutputDevices.size()) {
                    state->outputDeviceId = state->audioOutputDevices[di].id;
                    state->outputDeviceName = state->audioOutputDevices[di].name;
                    state->outputDeviceMenuOpen = false;
                    state->requestAudioSettingsChange = true;
                }
            }, [this, di] {
                return di < state->audioOutputDevices.size() ? state->audioOutputDevices[di].name : std::wstring{};
            });
            dynamicVisibility.emplace_back(devBtn->parent(), [this, di] {
                return state->outputDeviceMenuOpen && di < state->audioOutputDevices.size();
            });
        }
        auto* volume = playback->body().add<VolumeRow>(*state);
        volumeRows.push_back(volume);
        addToggle(playback->body(), ot::core::trW(L"Exclusive audio output"), ot::core::trW(L"Request exclusive mode when the selected device supports it."),
                  "settings.exclusive-audio", [this] { return state->exclusiveAudio; }, [this](bool value) {
            state->exclusiveAudio = value; state->requestAudioSettingsChange = true;
        });
        auto* exclStatus = playback->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        exclStatus->setWrap(true, 2);
        dynamicLabels.emplace_back(exclStatus, [this] {
            return ot::core::formatExclusiveAudioStatus({
                state->outputDeviceName.empty() ? L"System default" : state->outputDeviceName,
                state->exclusiveAudio, state->audioExclusiveActive,
                state->audioSampleRateHz, state->audioBitDepth, state->audioFallbackReason});
        });

        auto* proxy = addCard(3, "lock", ot::core::trW(L"Privacy & Network"),
                              ot::core::trW(L"Proxy routing, credentials, bypass list and connectivity test"),
                              ot::core::trW(L"proxy host port credentials password http socks5 system bypass test"));
        addAction(proxy->body(), ot::core::trW(L"Proxy mode"), ot::core::trW(L"System, off, HTTP or SOCKS5."), L"System",
                  "settings.proxy-mode", [this] {
            const auto current = std::find(kProxyModes.begin(), kProxyModes.end(), state->proxyMode);
            const std::size_t next = current == kProxyModes.end() ? 0 : (static_cast<std::size_t>(current - kProxyModes.begin()) + 1) % kProxyModes.size();
            state->proxyMode = std::string(kProxyModes[next]); state->proxyInputsDirty = false;
            state->proxyError.clear(); state->requestProxySettingsChange = true;
        }, [this] { return std::wstring(state->proxyMode.begin(), state->proxyMode.end()); });
        const auto proxyFieldChanged = [this](std::wstring& value, bool& dirty) {
            auto* valuePtr = &value;
            auto* dirtyPtr = &dirty;
            return [this, valuePtr, dirtyPtr](const std::wstring& next) {
                *valuePtr = next; *dirtyPtr = true; state->proxyError.clear(); state->proxyTestStatus.clear();
            };
        };
        const auto proxyNormalizeAndApply = [this](bool dropFocus) {
            const auto norm = ot::core::normalizeProxyHostPort(ot::core::toUtf8(state->proxyHost), ot::core::toUtf8(state->proxyPort));
            state->proxyHost = ot::core::toWide(norm.host);
            if (norm.port > 0) state->proxyPort = std::to_wstring(norm.port);
            if (!norm.inferredScheme.empty() && (state->proxyMode == "system" || state->proxyMode == "off")) {
                state->proxyMode = norm.inferredScheme;
            }
            state->proxyInputsDirty = false;
            state->requestProxySettingsChange = true;
            if (dropFocus && page->window()) page->window()->setFocus(nullptr);
        };
        const auto proxySubmit = [proxyNormalizeAndApply] { proxyNormalizeAndApply(true); };
        const auto proxyFocus = [this](bool on, bool& field) { field = on; };
        auto* host = addTextField(proxy->body(), ot::core::trW(L"Proxy host"), ot::core::trW(L"127.0.0.1 (or host:port)"), {256, false, false, true, false},
            "settings.proxy-host", proxyFieldChanged(state->proxyHost, state->proxyInputsDirty), proxySubmit,
            [this, proxyNormalizeAndApply](bool on) {
                const bool wasFocused = state->proxyHostFocused;
                state->proxyHostFocused = on;
                if (wasFocused && !on && state->proxyInputsDirty) proxyNormalizeAndApply(false);
            }, [this] { return state->proxyHost; });
        auto* port = addTextField(proxy->body(), ot::core::trW(L"Proxy port"), L"7890", {5, true, false, true, false},
            "settings.proxy-port", proxyFieldChanged(state->proxyPort, state->proxyInputsDirty), proxySubmit,
            [this, proxyNormalizeAndApply](bool on) {
                const bool wasFocused = state->proxyPortFocused;
                state->proxyPortFocused = on;
                if (wasFocused && !on && state->proxyInputsDirty) proxyNormalizeAndApply(false);
            }, [this] { return state->proxyPort; });
        auto* username = addTextField(proxy->body(), ot::core::trW(L"Proxy username"), ot::core::trW(L"Username (optional)"), {128, false, false, true, false},
            "settings.proxy-user", proxyFieldChanged(state->proxyUser, state->proxyInputsDirty), proxySubmit,
            [this](bool on) { state->proxyUserFocused = on; }, [this] { return state->proxyUser; });
        auto* password = addTextField(proxy->body(), ot::core::trW(L"Proxy password"), ot::core::trW(L"Password (optional)"), {256, false, true, true, false},
            "settings.proxy-password", proxyFieldChanged(state->proxyPassword, state->proxyInputsDirty), proxySubmit,
            [this](bool on) { state->proxyPasswordFocused = on; }, [this] { return state->proxyPassword; });
        for (Widget* fieldRow : {static_cast<Widget*>(host), static_cast<Widget*>(port), static_cast<Widget*>(username), static_cast<Widget*>(password)})
            dynamicVisibility.emplace_back(fieldRow, [this] { return state->proxyMode == "http" || state->proxyMode == "socks5"; });
        addStatus(proxy->body(), L"Saved proxy passwords are protected with Windows DPAPI.");
        addToggle(proxy->body(), ot::core::trW(L"Bypass proxy for local addresses"), ot::core::trW(L"Keep private network destinations direct."),
                  "settings.proxy-bypass-local", [this] { return state->proxyBypassLocal; }, [this](bool value) {
            state->proxyBypassLocal = value; state->proxyInputsDirty = false; state->requestProxySettingsChange = true;
        });
        addAction(proxy->body(), ot::core::trW(L"Apply proxy settings"), ot::core::trW(L"Save the current mode and credentials."), ot::core::trW(L"Apply"),
                  "settings.proxy-apply", [this] { state->proxyInputsDirty = false; state->requestProxySettingsChange = true; });
        addAction(proxy->body(), ot::core::trW(L"Clear saved password"), ot::core::trW(L"Remove the encrypted password for this proxy."), ot::core::trW(L"Clear password"),
                  "settings.proxy-clear-password", [this] {
            if (state->proxyPasswordSaved || !state->proxyPassword.empty()) {
                state->proxyPassword.clear(); state->proxyError.clear(); state->requestClearProxyPassword = true;
            }
        }, {}, [this] { return state->proxyPasswordSaved || !state->proxyPassword.empty(); });
        addAction(proxy->body(), ot::core::trW(L"Test connection"), ot::core::trW(L"Check the YouTube Music connectivity endpoint."), ot::core::trW(L"Test connection"),
                  "settings.proxy-test", [this] { if (!state->proxyTestBusy) state->requestTestProxyConnection = true; },
                  [this] { return state->proxyTestBusy ? L"Testing…" : L"Test connection"; }, [this] { return !state->proxyTestBusy; });
        auto* proxyStatus = proxy->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        proxyStatus->setWrap(true, 3);
        dynamicLabels.emplace_back(proxyStatus, [this] {
            if (!state->proxyError.empty()) return state->proxyError;
            if (!state->proxyTestStatus.empty()) return state->proxyTestStatus;
            return state->proxyInputsDirty ? std::wstring(ot::core::trW(L"Unsaved proxy credentials")) : std::wstring(ot::core::trW(L"Proxy settings are saved."));
        });
        dynamicVisibility.emplace_back(proxyStatus, [this] {
            return state->proxyMode == "http" || state->proxyMode == "socks5" || state->proxyTestBusy ||
                   !state->proxyError.empty() || !state->proxyTestStatus.empty() || state->proxyInputsDirty;
        });

        auto* services = addCard(4, "podcast", ot::core::trW(L"Podcasts & Listen Together"),
                                 ot::core::trW(L"Voice boost, silence skip, metered sync and jam broker"),
                                 ot::core::trW(L"podcasts silence voice boost metered connection releases genre lookup listen together jam name broker"));
        addToggle(services->body(), ot::core::trW(L"Podcast voice boost"), ot::core::trW(L"Improve spoken-word clarity during playback."),
                  "settings.podcast-voice-boost", [this] { return state->podcastVoiceBoost; }, [this](bool value) {
            state->podcastVoiceBoost = value; state->requestPodcastSettingsChange = true;
        });
        addToggle(services->body(), ot::core::trW(L"Trim podcast silence"), ot::core::trW(L"Skip quiet sections while listening."),
                  "settings.podcast-trim-silence", [this] { return state->podcastTrimSilence; }, [this](bool value) {
            state->podcastTrimSilence = value; state->requestPodcastSettingsChange = true;
        });
        // D6-15: Cumulative SpeechDsp SilenceTrimmer saved-time readout.
        auto* savedLabel = services->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(savedLabel, [this] {
            return ot::core::formatSpeechSavedTime(state->speechDspTotalSavedMs);
        });
        addTextField(services->body(), ot::core::trW(L"Listen Together display name"), ot::core::trW(L"Your name in Jam sessions"), {64, false, false, true, false},
            "settings.jam-name", [this](const std::wstring& v) { state->jamName = v; },
            [this] { state->requestJamSettingsChange = true; }, [this](bool on) { if (!on) state->requestJamSettingsChange = true; },
            [this] { return state->jamName; });
        addTextField(services->body(), ot::core::trW(L"Listen Together broker URL"), L"Optional custom wss:// broker URL", {256, false, false, true, false},
            "settings.jam-broker", [this](const std::wstring& v) { state->jamBroker = v; },
            [this] { state->requestJamSettingsChange = true; }, [this](bool on) { if (!on) state->requestJamSettingsChange = true; },
            [this] { return state->jamBroker; });
        addToggle(services->body(), ot::core::trW(L"Sync on metered networks"), ot::core::trW(L"Allow library refreshes on metered connections."),
                  "settings.sync-metered", [this] { return state->syncOnMetered; }, [this](bool value) {
            state->syncOnMetered = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(services->body(), ot::core::trW(L"New release notifications"), ot::core::trW(L"Show new albums from followed artists."),
                  "settings.new-release-notifications", [this] { return state->newReleaseNotifications; }, [this](bool value) {
            state->newReleaseNotifications = value; state->requestBehaviorSettingsChange = true;
        });
        addToggle(services->body(), ot::core::trW(L"Genre lookup"), ot::core::trW(L"Use available metadata for genre labels."),
                  "settings.genre-lookup", [this] { return state->genreLookup; }, [this](bool value) {
            state->genreLookup = value; state->requestBehaviorSettingsChange = true;
        });

        auto* filters = addCard(5, "filter", ot::core::trW(L"Content Filters & Blocklist"),
                                ot::core::trW(L"AI artist filter, explicit skip, snooze and genre metadata"),
                                ot::core::trW(L"ai artist filter blocklist explicit skip snooze corrections musicbrainz genre remote adapter lan address"));
        addToggle(filters->body(), ot::core::trW(L"Skip explicit tracks"), ot::core::trW(L"Automatically skip tracks tagged as explicit during playback."),
                  "settings.skip-explicit", [this] { return state->skipExplicitEnabled; }, [this](bool value) {
            state->skipExplicitEnabled = value; state->requestBehaviorSettingsChange = true;
        });
        addAction(filters->body(), ot::core::trW(L"Remote server address"), ot::core::trW(L"Choose the local network adapter used by phone remote."), ot::core::trW(L"Automatic"),
                  "settings.remote-adapter", [this] {
            const std::size_t count = state->lanAdapters.size() + 1;
            const auto current = std::find_if(state->lanAdapters.begin(), state->lanAdapters.end(),
                [this](const auto& adapter) { return adapter.ip == state->remoteAddress; });
            const std::size_t currentIndex = state->remoteAddress.empty() ? 0 : current == state->lanAdapters.end()
                ? count : static_cast<std::size_t>(current - state->lanAdapters.begin()) + 1;
            const std::size_t next = currentIndex >= count ? 0 : (currentIndex + 1) % count;
            state->remoteAddress = next == 0 ? std::string{} : state->lanAdapters[next - 1].ip;
            state->requestRemoteSettingsChange = true;
        }, [this] {
            if (state->remoteAddress.empty()) return std::wstring(ot::core::trW(L"Automatic"));
            const auto it = std::find_if(state->lanAdapters.begin(), state->lanAdapters.end(),
                [this](const auto& adapter) { return adapter.ip == state->remoteAddress; });
            return it == state->lanAdapters.end() ? ot::core::toWide(state->remoteAddress) : it->label;
        });
        addAction(filters->body(), ot::core::trW(L"AI artist filter"), ot::core::trW(L"Choose how artists marked as AI-generated are handled."), ot::core::trW(L"Off"),
                  "settings.ai-filter", [this] {
            const auto current = std::find(kAiModes.begin(), kAiModes.end(), state->aiFilter);
            const std::size_t next = current == kAiModes.end() ? 0 : (static_cast<std::size_t>(current - kAiModes.begin()) + 1) % kAiModes.size();
            state->aiFilter = std::string(kAiModes[next]); state->requestAiFilterChange = true;
        }, [this] {
            const auto it = std::find(kAiModes.begin(), kAiModes.end(), state->aiFilter);
            if (it == kAiModes.end() || *it == "off") return std::wstring(ot::core::trW(L"Off"));
            return *it == "mark" ? std::wstring(ot::core::trW(L"Mark")) : std::wstring(ot::core::trW(L"Hide"));
        });
        addAction(filters->body(), ot::core::trW(L"Community blocklist"), ot::core::trW(L"Refresh the shared blocklist from its source."), ot::core::trW(L"Refresh"),
                  "settings.ai-blocklist-refresh", [this] {
            if (!state->aiBlocklistBusy) state->requestRefreshAiBlocklist = true;
        }, [this] { return state->aiBlocklistBusy ? L"Refreshing…" : L"Refresh"; },
             [this] { return !state->aiBlocklistBusy; });
        auto* filterStatus = filters->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        filterStatus->setWrap(true, 4);
        dynamicLabels.emplace_back(filterStatus, [this] {
            std::wstring out = state->aiBlocklistStatus;
            if (!state->aiUserCorrectionsSummary.empty()) {
                if (!out.empty()) out += L" · ";
                out += state->aiUserCorrectionsSummary;
            }
            if (state->mbKnownArtistsCount > 0) {
                if (!out.empty()) out += L" · ";
                out += L"MusicBrainz genre index: " + std::to_wstring(state->mbKnownArtistsCount) + L" artists";
            }
            return out;
        });
        auto* snoozeBlockSummary = filters->body().add<Label>(L"", gfx::type::caption, Tone::Secondary);
        snoozeBlockSummary->setWrap(true, 3);
        dynamicLabels.emplace_back(snoozeBlockSummary, [this] {
            return state->blocklistSnoozeSummary.empty() ? std::wstring(ot::core::trW(L"Blocked songs/artists: 0 · Snoozed (30d): 0")) : state->blocklistSnoozeSummary;
        });
        addAction(filters->body(), ot::core::trW(L"Blocked & snoozed items"), ot::core::trW(L"Clear all locally blocked tracks/artists and active 30-day snoozes."), ot::core::trW(L"Clear all"),
                  "settings.clear-blocklist-snooze", [this] { state->requestClearSnoozeAndBlacklist = true; });

        auto* video = addCard(6, "video", ot::core::trW(L"Video preferences"),
                              ot::core::trW(L"YouTube video quality, official videos and mode memory"),
                              ot::core::trW(L"youtube video quality official music video remember mode"));
        addAction(video->body(), ot::core::trW(L"Preferred video quality"), ot::core::trW(L"Used when a video is selected for the current track."), L"720p",
                  "settings.video-quality", [this] {
            static constexpr int qualities[]{144, 240, 360, 480, 720, 1080, 1440, 2160};
            auto it = std::find(std::begin(qualities), std::end(qualities), state->videoQuality);
            state->videoQuality = it == std::end(qualities) ? 720 : *(it + 1 == std::end(qualities) ? std::begin(qualities) : it + 1);
            state->requestVideoSettingsChange = true;
        }, [this] { return std::to_wstring(state->videoQuality) + L"p"; });
        addToggle(video->body(), ot::core::trW(L"Prefer official music videos"), ot::core::trW(L"Prefer official artist or label uploads when available."),
                  "settings.video-official", [this] { return state->videoOfficial; }, [this](bool value) {
            state->videoOfficial = value; state->requestVideoSettingsChange = true;
        });
        addToggle(video->body(), ot::core::trW(L"Remember video mode"), ot::core::trW(L"Restore the previous video mode next time."),
                  "settings.video-remember", [this] { return state->rememberVideoMode; }, [this](bool value) {
            state->rememberVideoMode = value; state->requestVideoSettingsChange = true;
        });

        auto* lyrics = addCard(7, "lyrics", ot::core::trW(L"Lyrics"),
                               ot::core::trW(L"Providers, romanization, sidecars and Sync Studio"),
                               ot::core::trW(L"lyrics sources romanize download embed sync studio synced lyrics"));
        addToggle(lyrics->body(), ot::core::trW(L"Show lyrics"), ot::core::trW(L"Look up lyrics for the playing track."), "settings.lyrics-enabled",
                  [this] { return state->lyricsEnabled; }, [this](bool value) {
            state->lyricsEnabled = value; state->requestLyricsSettingsChange = true;
        });
        addToggle(lyrics->body(), ot::core::trW(L"Romanize lyrics"), ot::core::trW(L"Show romanized text when a script conversion is available."),
                  "settings.lyrics-romanize", [this] { return state->lyricsRomanize; }, [this](bool value) {
            state->lyricsRomanize = value; state->requestToggleLyricsRomanize = true; state->requestLyricsSettingsChange = true;
        });
        addAction(lyrics->body(), ot::core::trW(L"Translate lyrics to"), ot::core::trW(L"Target language for inline lyrics translation."), ot::core::trW(L"Off"),
                  "settings.lyrics-translate-to", [this] {
            static constexpr std::array<std::string_view, 13> kTargets{
                "", "en", "tr", "de", "es", "fr", "pt", "ru", "uk", "id", "ja", "ko", "zh"};
            const auto it = std::find(kTargets.begin(), kTargets.end(), state->lyricsTranslateTo);
            const std::size_t next = it == kTargets.end() ? 1 : (static_cast<std::size_t>(it - kTargets.begin()) + 1) % kTargets.size();
            state->lyricsTranslateTo = std::string(kTargets[next]);
            state->requestLyricsSettingsChange = true;
        }, [this] {
            if (state->lyricsTranslateTo.empty()) return std::wstring(ot::core::trW(L"Off"));
            if (state->lyricsTranslateTo == "zh") return std::wstring(ot::core::trW(L"简体中文 (zh)"));
            return ot::core::toWide(state->lyricsTranslateTo);
        });
        addToggle(lyrics->body(), ot::core::trW(L"Embed lyrics in downloads"), ot::core::trW(L"Include available lyric metadata in saved files."),
                  "settings.lyrics-downloads", [this] { return state->lyricsInDownloads; }, [this](bool value) {
            state->lyricsInDownloads = value; state->requestLyricsSettingsChange = true;
        });
        // D5-02: Per-source lyrics enable/disable toggle, WORD/LINE badges, Up/Down reorder, and Reset.
        for (std::size_t si = 0; si < 6; ++si) {
            addAction(lyrics->body(), ot::core::trW(L"Lyric provider"), ot::core::trW(L"Toggle source enabled or move up in priority."), ot::core::trW(L"Toggle"),
                      "settings.lyrics-source." + std::to_string(si), [this, si] {
                auto list = ot::core::parseLyricsSourcesCsv(state->lyricsSources);
                if (si < list.size()) {
                    ot::core::toggleLyricsSource(list, list[si].id);
                    state->lyricsSources = ot::core::serializeLyricsSourcesCsv(list);
                    state->requestLyricsSettingsChange = true;
                }
            }, [this, si] {
                const auto list = ot::core::parseLyricsSourcesCsv(state->lyricsSources);
                if (si >= list.size()) return std::wstring{};
                const auto& e = list[si];
                return std::to_wstring(si + 1) + L". " + e.label + (e.wordSynced ? L" [WORD] " : L" [LINE] ") +
                       (e.enabled ? L"\u2713 ON" : L"OFF");
            });
            addAction(lyrics->body(), ot::core::trW(L"Move provider up"), ot::core::trW(L"Raise this lyric provider's priority order."), ot::core::trW(L"\u2191 Move Up"),
                      "settings.lyrics-source-up." + std::to_string(si), [this, si] {
                auto list = ot::core::parseLyricsSourcesCsv(state->lyricsSources);
                if (ot::core::moveLyricsSourceUp(list, si)) {
                    state->lyricsSources = ot::core::serializeLyricsSourcesCsv(list);
                    state->requestLyricsSettingsChange = true;
                }
            }, {}, [si] { return si > 0; });
        }
        addAction(lyrics->body(), ot::core::trW(L"Reset lyric source order"), ot::core::trW(L"Restore default provider priority and enabled flags."), ot::core::trW(L"Reset defaults"),
                  "settings.lyrics-sources-reset", [this] {
            state->lyricsSources = ot::core::defaultLyricsSourcesCsv();
            state->requestLyricsSettingsChange = true;
        });
        addAction(lyrics->body(), ot::core::trW(L"Sync Studio"), ot::core::trW(L"Edit timestamps, interpolate and save a local .lrc sidecar."), ot::core::trW(L"Open Sync Studio"),
                  "settings.open-sync-studio", [this] { state->route = Route::SyncStudio; });

        auto* remote = addCard(8, "wifi", ot::core::trW(L"Phone remote & paired devices"),
                               ot::core::trW(L"QR pairing, LAN server port and device revocation"),
                               ot::core::trW(L"remote qr code pairing revoke phone server port"));
        addToggle(remote->body(), ot::core::trW(L"Enable phone remote"), ot::core::trW(L"Allow devices on your local network to control playback."),
                  "settings.remote-enabled", [this] { return state->remoteEnabled; }, [this](bool value) {
            state->remoteEnabled = value; state->requestRemoteSettingsChange = true;
        });
        addTextField(remote->body(), ot::core::trW(L"Remote server port"), L"48484 (1024-65535)", {5, true, false, true, false},
            "settings.remote-port", [this](const std::wstring& v) { state->remotePortInput = v; state->remotePortError.clear(); },
            [this] {
                if (const auto parsed = ot::core::parseValidRemotePort(ot::core::toUtf8(state->remotePortInput))) {
                    state->remotePort = *parsed;
                    state->remotePortError.clear();
                    state->requestRemoteSettingsChange = true;
                } else {
                    state->remotePortError = L"Port must be between 1024 and 65535.";
                }
            }, [](bool) {}, [this] { return state->remotePortInput; });
        auto* portErr = remote->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(portErr, [this] { return state->remotePortError; });
        dynamicVisibility.emplace_back(portErr, [this] { return !state->remotePortError.empty(); });
        remote->body().add<InlineQrPreview>(*state);
        addAction(remote->body(), ot::core::trW(L"Pair a device"), ot::core::trW(L"Show the enlarged QR code and pairing URL."), ot::core::trW(L"Show QR code"),
                  "settings.remote-qr", [this] {
            if (state->remoteQrMatrix.empty() && !state->remotePairingUrl.empty())
                state->remoteQrMatrix = ot::remote::encodeQrCode(ot::core::toUtf8(state->remotePairingUrl));
            openShellOverlay(*state, ShellOverlayId::RemoteQr);
        }, {}, [this] { return state->remoteEnabled; });
        addAction(remote->body(), ot::core::trW(L"Pairing code (8-char)"), ot::core::trW(L"Human-readable 8-character code for manual entry on phone or browser."), ot::core::trW(L"Generate new code"),
                  "settings.remote-new-code", [this] { state->requestRemoteRotateSecret = true; }, [this] {
            return state->remotePairingCode.empty() ? std::wstring(ot::core::trW(L"Generate new code")) : (L"Code: " + state->remotePairingCode);
        }, [this] { return state->remoteEnabled; });
        addToggle(remote->body(), ot::core::trW(L"Play in this browser"), ot::core::trW(L"Stream audio directly to the paired web browser client."),
                  "settings.remote-web-player", [this] { return state->remoteWebPlayerEnabled; }, [this](bool value) {
            state->remoteWebPlayerEnabled = value;
            state->requestToggleRemoteWebPlayer = true;
        });
        for (std::size_t index = 0; index < state->remotePairedDevices.size(); ++index) {
            const auto tooltip = "settings.remote-revoke." + state->remotePairedDevices[index].id;
            auto* row = remote->body().add<LabeledActionRow>(L"", L"", L"Revoke", tooltip, [this, index] {
                if (index < state->remotePairedDevices.size())
                    state->requestRemoteRevokeDeviceId = state->remotePairedDevices[index].id;
            });
            dynamicLabels.emplace_back(row->titleLabel(), [this, index] {
                return index < state->remotePairedDevices.size() ? state->remotePairedDevices[index].name : L"";
            });
            dynamicLabels.emplace_back(row->detailLabel(), [this, index] {
                return index < state->remotePairedDevices.size() ? state->remotePairedDevices[index].seenText : L"";
            });
            dynamicTooltips.emplace_back(row->button(), [this, index] {
                return index < state->remotePairedDevices.size()
                    ? L"settings.remote-revoke." + ot::core::toWide(state->remotePairedDevices[index].id)
                    : std::wstring(L"settings.remote-revoke");
            });
            dynamicVisibility.emplace_back(row, [this, index] { return index < state->remotePairedDevices.size(); });
        }
        auto* remoteStatus = remote->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        remoteStatus->setWrap(true, 3);
        dynamicLabels.emplace_back(remoteStatus, [this] {
            if (!state->remoteError.empty()) return state->remoteError;
            if (!state->remoteUrl.empty()) return std::wstring(L"Remote URL: ") + state->remoteUrl;
            return state->remoteRunning ? std::wstring(ot::core::trW(L"Phone remote is running.")) : std::wstring(ot::core::trW(L"Phone remote is stopped."));
        });

        auto* integrations = addCard(14, "link", ot::core::trW(L"Scrobbling & Discord RPC"),
            ot::core::trW(L"Last.fm, ListenBrainz, YouTube Music history and Discord status"),
            ot::core::trW(L"lastfm listenbrainz scrobble youtube music history sync likes playlists discord rich presence rpc private session"));
        addToggle(integrations->body(), ot::core::trW(L"Last.fm scrobbling"), ot::core::trW(L"Send now-playing and scrobbles via Last.fm (suppressed during Private Session)."),
                  "settings.lastfm-enabled", [this] { return state->lastfmEnabled; }, [this](bool value) {
            state->lastfmEnabled = value; state->requestScrobbleSettingsChange = true;
        });
        addTextField(integrations->body(), ot::core::trW(L"Last.fm API key"), ot::core::trW(L"Paste Last.fm API key (DPAPI-protected)"), {128, false, true, true, false},
                     "settings.lastfm-apikey", [this](const std::wstring& v) { state->lastfmApiKeyInput = v; },
                     [this] { state->requestScrobbleSettingsChange = true; }, [](bool) {},
                     [this] { return state->lastfmApiKeyInput; });
        addToggle(integrations->body(), ot::core::trW(L"ListenBrainz scrobbling"), ot::core::trW(L"Submit listens to api.listenbrainz.org with offline retry queue."),
                  "settings.listenbrainz-enabled", [this] { return state->listenBrainzEnabled; }, [this](bool value) {
            state->listenBrainzEnabled = value; state->requestScrobbleSettingsChange = true;
        });
        addTextField(integrations->body(), ot::core::trW(L"ListenBrainz user token"), ot::core::trW(L"Paste ListenBrainz token"), {128, false, true, true, false},
                     "settings.listenbrainz-token", [this](const std::wstring& v) { state->listenBrainzTokenInput = v; },
                     [this] { state->requestVerifyListenBrainz = true; }, [](bool) {},
                     [this] { return state->listenBrainzTokenInput; });
        addAction(integrations->body(), ot::core::trW(L"Verify ListenBrainz token"), ot::core::trW(L"Validate token against ListenBrainz API."), ot::core::trW(L"Verify token"),
                  "settings.listenbrainz-verify", [this] { state->requestVerifyListenBrainz = true; });
        addTextField(integrations->body(), ot::core::trW(L"Scrobble import username"), ot::core::trW(L"Last.fm or ListenBrainz username"), {128, false, false, true, false},
                     "settings.scrobble-import-user", [this](const std::wstring& v) { state->scrobbleApiUsernameInput = v; },
                     {}, [](bool) {}, [this] { return state->scrobbleApiUsernameInput; });
        addAction(integrations->body(), ot::core::trW(L"Import Last.fm history (API)"), ot::core::trW(L"Fetch recent scrobbles from Last.fm API into Listening Stats."), ot::core::trW(L"Import Last.fm"),
                  "settings.scrobble-import-lastfm", [this] { state->requestImportLastfmApi = true; });
        addAction(integrations->body(), ot::core::trW(L"Import ListenBrainz history (API)"), ot::core::trW(L"Fetch listens from ListenBrainz API into Listening Stats."), ot::core::trW(L"Import ListenBrainz"),
                  "settings.scrobble-import-lb", [this] { state->requestImportListenBrainzApi = true; });
        auto* scrobbleInfo = integrations->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        scrobbleInfo->setWrap(true, 3);
        dynamicLabels.emplace_back(scrobbleInfo, [this] {
            if (state->privateSessionActive) return std::wstring(ot::core::trW(L"Private Session active — scrobbling, YTM history, and Discord RPC are paused."));
            return state->scrobbleStatus.empty() ? std::wstring(L"Offline queue: ") + std::to_wstring(state->scrobbleQueuedCount) + L" track(s)" : state->scrobbleStatus;
        });
        addToggle(integrations->body(), ot::core::trW(L"YouTube Music history scrobbling"), ot::core::trW(L"Report plays to YouTube Music watch history using SAPISIDHASH cookie."),
                  "settings.ytm-history", [this] { return state->ytmHistoryEnabled; }, [this](bool value) {
            state->ytmHistoryEnabled = value; state->requestYtmSettingsChange = true;
        });
        addTextField(integrations->body(), ot::core::trW(L"YouTube Music auth cookie"), ot::core::trW(L"Paste SAPISID cookie header"), {4096, false, true, true, false},
                     "settings.ytm-cookie", [this](const std::wstring& v) { state->ytmCookieInput = v; },
                     [this] { state->requestYtmSettingsChange = true; }, [](bool) {},
                     [this] { return state->ytmCookieInput; });
        addAction(integrations->body(), ot::core::trW(L"Preview YTM likes & playlists sync"), ot::core::trW(L"Inspect new likes and playlists before one-way import."), ot::core::trW(L"Preview sync"),
                  "settings.ytm-preview", [this] { state->requestYtmPreviewSync = true; });
        addAction(integrations->body(), ot::core::trW(L"Apply YTM one-way sync"), ot::core::trW(L"Import selected likes and playlists idempotently into OmniTune."), ot::core::trW(L"Sync now"),
                  "settings.ytm-apply", [this] { state->requestYtmApplySync = true; });
        auto* ytmInfo = integrations->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        ytmInfo->setWrap(true, 3);
        dynamicLabels.emplace_back(ytmInfo, [this] {
            return !state->ytmPreviewSummary.empty() ? state->ytmPreviewSummary : state->ytmSyncStatus;
        });
        dynamicVisibility.emplace_back(ytmInfo, [this] { return !state->ytmPreviewSummary.empty() || !state->ytmSyncStatus.empty(); });
        addToggle(integrations->body(), ot::core::trW(L"Discord Rich Presence"), ot::core::trW(L"Publish current track to local Discord IPC pipe (cleared during Private Session)."),
                  "settings.discord-enabled", [this] { return state->discordEnabled; }, [this](bool value) {
            state->discordEnabled = value; state->requestDiscordSettingsChange = true;
        });
        addTextField(integrations->body(), ot::core::trW(L"Discord Application ID"), ot::core::trW(L"17–20 digit numeric App ID"), {24, true, false, true, false},
                     "settings.discord-appid", [this](const std::wstring& v) { state->discordAppIdInput = v; },
                     [this] { state->requestDiscordSettingsChange = true; }, [](bool) {},
                     [this] { return state->discordAppIdInput; });
        auto* discordInfo = integrations->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        discordInfo->setWrap(true, 2);
        dynamicLabels.emplace_back(discordInfo, [this] { return state->discordStatus; });
        dynamicVisibility.emplace_back(discordInfo, [this] { return !state->discordStatus.empty(); });

        auto* storage = addCard(15, "cache", ot::core::trW(L"Storage & Cache"),
                                ot::core::trW(L"Image, catalog, song audio cache and crash diagnostics"),
                                ot::core::trW(L"storage cache disk image catalog audio song cache crash reports clear"));
        auto* storageSum = storage->body().add<Label>(L"", gfx::type::caption, Tone::Secondary);
        storageSum->setWrap(true, 3);
        dynamicLabels.emplace_back(storageSum, [this] {
            return state->storageSummaryText.empty() ? std::wstring(ot::core::trW(L"Calculating local cache usage…")) : state->storageSummaryText;
        });
        addAction(storage->body(), ot::core::trW(L"Image cache"), ot::core::trW(L"Cached album artwork, artist portraits, and thumbnails."), ot::core::trW(L"Clear image cache"),
                  "settings.clear-image-cache", [this] { state->requestClearImageCache = true; },
                  [this] { return state->imageCacheSizeText.empty() ? std::wstring(ot::core::trW(L"Clear image cache")) : (L"Clear (" + state->imageCacheSizeText + L")"); });
        addAction(storage->body(), ot::core::trW(L"Catalog cache"), ot::core::trW(L"Cached browse shelves, search pages, and metadata responses."), ot::core::trW(L"Clear catalog cache"),
                  "settings.clear-catalog-cache", [this] { state->requestClearCatalogCache = true; },
                  [this] { return state->catalogCacheSizeText.empty() ? std::wstring(ot::core::trW(L"Clear catalog cache")) : (L"Clear (" + state->catalogCacheSizeText + L")"); });
        addAction(storage->body(), ot::core::trW(L"Song cache cap"), ot::core::trW(L"Maximum disk size for streamed audio segments."), ot::core::trW(L"1024 MB"),
                  "settings.audio-cache-cap", [this] {
            static constexpr std::array<int, 5> kCaps{256, 512, 1024, 2048, 4096};
            const auto it = std::find(kCaps.begin(), kCaps.end(), state->audioCacheMb);
            const std::size_t next = it == kCaps.end() ? 2 : (static_cast<std::size_t>(it - kCaps.begin()) + 1) % kCaps.size();
            state->audioCacheMb = kCaps[next];
            state->requestStorageSettingsChange = true;
        }, [this] { return std::to_wstring(state->audioCacheMb) + L" MB"; });
        addAction(storage->body(), ot::core::trW(L"Song audio cache"), ot::core::trW(L"Delete cached streamed audio segments to reclaim disk space."), ot::core::trW(L"Clear song cache"),
                  "settings.clear-audio-cache", [this] { state->requestClearAudioCache = true; },
                  [this] { return state->audioCacheSizeText.empty() ? std::wstring(ot::core::trW(L"Clear song cache")) : (L"Clear (" + state->audioCacheSizeText + L")"); });
        addAction(storage->body(), ot::core::trW(L"Crash reports"), ot::core::trW(L"Open the local crash reports and diagnostics folder."), ot::core::trW(L"Open folder"),
                  "settings.open-crash-reports", [this] { state->requestOpenCrashReportsFolder = true; },
                  [this] { return state->crashReportsSummaryText.empty() ? std::wstring(ot::core::trW(L"Open folder")) : state->crashReportsSummaryText; });

        auto* updates = addCard(9, "info", ot::core::trW(L"About & Updates"),
                                ot::core::trW(L"Version, release notes, update checks and uninstall"),
                                ot::core::trW(L"application version credits update check download cancel skip release notes uninstall"));
        auto* versionRow = updates->body().add<Label>(L"", gfx::type::body, Tone::Primary);
        dynamicLabels.emplace_back(versionRow, [this] { return state->appVersionText; });
        addStatus(updates->body(), L"Built with native C++20, Win32, Direct2D/DirectWrite, WASAPI, and FFmpeg/miniaudio.");
        auto* lastCheckLbl = updates->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        dynamicLabels.emplace_back(lastCheckLbl, [this] { return L"Last checked: " + state->lastUpdateCheckText; });
        addToggle(updates->body(), ot::core::trW(L"Check for updates"), ot::core::trW(L"Notify when a newer release is available."),
                  "settings.update-enabled", [this] { return state->updateCheckEnabled; }, [this](bool value) {
            state->updateCheckEnabled = value; state->requestUpdateCheckSettingChange = true;
        });
        updates->body().add<UpdateProgressBar>(*state);
        addAction(updates->body(), ot::core::trW(L"Application update"), ot::core::trW(L"Check, download, or cancel an available update."), ot::core::trW(L"Check now"),
                  "settings.update-action", [this] {
            if (state->updateDownloading) state->requestUpdateCancel = true;
            else if (state->updateAvailable) state->requestUpdateDownload = true;
            else if (!state->updateBusy) state->requestUpdateCheck = true;
        }, [this] {
            if (state->updateDownloading) return std::wstring(ot::core::trW(L"Cancel download"));
            if (state->updateAvailable) return std::wstring(L"Download ") + state->updateVersion;
            return state->updateBusy ? std::wstring(ot::core::trW(L"Checking…")) : std::wstring(ot::core::trW(L"Check now"));
        }, [this] { return !state->updateBusy || state->updateDownloading || state->updateAvailable; });
        addAction(updates->body(), ot::core::trW(L"Release notes"), ot::core::trW(L"Open the changelog for the latest OmniTune release."), ot::core::trW(L"View release notes"),
                  "settings.update-release-notes", [this] { state->requestOpenReleaseNotes = true; });
        addAction(updates->body(), ot::core::trW(L"Skip this release"), ot::core::trW(L"Hide the currently offered version."), ot::core::trW(L"Skip version"),
                  "settings.update-skip", [this] { state->requestUpdateSkip = true; }, {}, [this] { return state->updateAvailable; });
        addAction(updates->body(), ot::core::trW(L"Uninstall OmniTune"), ot::core::trW(L"Remove OmniTune cleanly with an option to keep or delete user data."), ot::core::trW(L"Uninstall…"),
                  "settings.uninstall", [this] { state->requestOpenUninstallDialog = true; });
        auto* updateStatus = updates->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        updateStatus->setWrap(true, 4);
        dynamicLabels.emplace_back(updateStatus, [this] { return state->updateStatus; });

        emptySearchLabel = page->body().add<Label>(L"", gfx::type::body, Tone::Tertiary);
        emptySearchLabel->setWrap(true, 2);
        emptySearchLabel->setLayoutVisible(false);
    }

    void buildEqualizer() {
        page->body().setGap(6.0f);
        page->body().add<Label>(ot::core::trW(L"Equalizer"), gfx::type::displayM.withSize(42.0f), Tone::Primary);
        addAction(page->body(), ot::core::trW(L"Settings"), ot::core::trW(L"Return to settings."), ot::core::trW(L"Back to Settings"), "equalizer.back-to-settings",
                  [this] { state->route = Route::Settings; });
        addToggle(page->body(), ot::core::trW(L"10-band equalizer"), ot::core::trW(L"Apply device-specific gain adjustments to playback."),
                  "equalizer.enabled", [this] { return state->eqEnabled; }, [this](bool value) {
            state->eqEnabled = value; state->requestEqSettingsChange = true;
        });
        // D6-07: 15-preset EQ dropdown selector menu.
        addAction(page->body(), ot::core::trW(L"Preset"), ot::core::trW(L"Open the 15-preset equalizer dropdown menu."), ot::core::trW(L"Flat"),
                  "equalizer.preset", [this] {
            state->eqPresetMenuOpen = !state->eqPresetMenuOpen;
        }, [this] {
            const auto index = ot::audio::findEqPresetIndex(state->eqPreset);
            const std::wstring base = index < ot::audio::kEqPresets.size()
                ? std::wstring(L"Preset: ") + ot::audio::kEqPresets[index].label
                : std::wstring(ot::core::trW(L"Preset: Custom"));
            return base + (state->eqPresetMenuOpen ? L" \u25B4" : L" \u25BE");
        });
        for (std::size_t pi = 0; pi < ot::audio::kEqPresets.size(); ++pi) {
            auto* pBtn = addAction(page->body(), ot::audio::kEqPresets[pi].label, ot::core::trW(L"Apply this 10-band EQ curve."),
                                   ot::audio::kEqPresets[pi].label, "equalizer.preset." + std::to_string(pi), [this, pi] {
                state->eqPreset = ot::audio::kEqPresets[pi].id;
                state->eqGainsDb = ot::audio::kEqPresets[pi].gainsDb;
                state->eqPresetMenuOpen = false;
                state->requestEqSettingsChange = true;
            });
            dynamicVisibility.emplace_back(pBtn->parent(), [this] { return state->eqPresetMenuOpen; });
        }
        addAction(page->body(), ot::core::trW(L"Reset equalizer"), ot::core::trW(L"Set preamp and all ten bands to zero."), ot::core::trW(L"Reset"), "equalizer.reset",
                  [this] {
            state->eqPreset = "flat"; state->eqPreampDb = 0.0f; state->eqGainsDb.fill(0.0f);
            state->requestEqSettingsChange = true;
        });
        auto* deviceInfo = page->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        dynamicLabels.emplace_back(deviceInfo, [this] {
            const std::wstring name = state->outputDeviceName.empty() ? L"System default" : state->outputDeviceName;
            return L"Gain settings for " + name + L". Auto headroom cut " + dbLabel(-state->eqAutoHeadroomDb) + L".";
        });
        auto* preamp = page->body().add<DecibelControl>(*state, -1, true);
        dynamicVisibility.emplace_back(preamp, [this] { return true; });
        page->body().add<EqResponsePlot>(*state);
        page->body().add<BandBank>(*state);

        auto* autoEqTitle = page->body().add<Label>(ot::core::trW(L"Headphone correction"), gfx::type::title, Tone::Primary);
        dynamicVisibility.emplace_back(autoEqTitle, [this] { return true; });
        auto* searchRow = page->body().add<TextFieldRow>(L"AutoEq profile search", L"Search headphone and IEM profiles",
            TextBox::Config{128, false, false, false, false}, "equalizer.autoeq-search",
            [this](const std::wstring& value) {
                state->autoEqSearchQuery = value;
                state->autoEqSuggestionsOpen = true;
                state->requestAutoEqSearch = true;
            }, [this] { state->requestAutoEqSearch = true; }, [this](bool focused) {
                state->autoEqSearchFocused = focused;
                if (focused) { state->autoEqSuggestionsOpen = true; state->requestAutoEqSearch = true; }
            });
        autoEqSearch = searchRow->field();
        dynamicFields.emplace_back(autoEqSearch, [this] { return state->autoEqSearchQuery; });
        autoEqSearch->onEscape = [this] {
            state->autoEqSuggestionsOpen = false;
            state->autoEqSearchFocused = false;
            if (autoEqSearch->window()) autoEqSearch->window()->setFocus(nullptr);
        };
        autoEqSearch->onKey = [this](const KeyEvent& e) {
            if (e.ctrl || e.alt) return false;
            if (e.vk == VK_DOWN && !state->autoEqResults.empty()) {
                const auto* window = autoEqSearch->window();
                if (!window) return false;
                std::function<Widget*(Widget*)> first = [&](Widget* node) -> Widget* {
                    for (const auto& child : node->children()) {
                        if (child->visible() && child->enabled() && child->tooltip().starts_with(L"equalizer.autoeq-result."))
                            return child.get();
                        if (auto* found = first(child.get())) return found;
                    }
                    return nullptr;
                };
                if (auto* result = first(page)) { autoEqSearch->window()->focusByKeyboard(result); return true; }
            }
            return false;
        };
        auto* applied = page->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(applied, [this] {
            return state->autoEqActiveProfile.empty() ? L"No correction profile selected"
                                                       : L"Applied to this output: " + state->autoEqActiveProfile;
        });
        auto* sourcePage = addAction(page->body(), ot::core::trW(L"AutoEq measurement"), ot::core::trW(L"Open the selected profile's source page."),
            ot::core::trW(L"Open source page"), "equalizer.autoeq-source", [this] { state->requestOpenAutoEqProfilePage = true; },
            {}, [this] { return !state->autoEqActiveProfilePath.empty(); });
        dynamicVisibility.emplace_back(sourcePage, [this] { return !state->autoEqActiveProfilePath.empty(); });
        auto* autoEqStatus = page->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        autoEqStatus->setWrap(true, 3);
        dynamicLabels.emplace_back(autoEqStatus, [this] {
            if (state->autoEqProfileLoading) return std::wstring(ot::core::trW(L"Loading and applying profile…"));
            if (state->autoEqSearching) return std::wstring(ot::core::trW(L"Searching AutoEq catalog…"));
            return state->autoEqStatus;
        });
        for (std::size_t i = 0; i < 3; ++i) {
            auto* row = page->body().add<LabeledActionRow>(L"", L"", L"Apply profile",
                "equalizer.autoeq-result." + std::to_string(i), [this, i] {
                    if (i >= state->autoEqResults.size()) return;
                    state->requestAutoEqProfilePath = state->autoEqResults[i].path;
                    state->autoEqProfileLoading = true;
                });
            row->button()->setTooltip(L"equalizer.autoeq-result." + std::to_wstring(i));
            dynamicLabels.emplace_back(row->titleLabel(), [this, i] {
                return i < state->autoEqResults.size() ? state->autoEqResults[i].name : L"";
            });
            dynamicLabels.emplace_back(row->detailLabel(), [this, i] {
                return i < state->autoEqResults.size() ? state->autoEqResults[i].source : L"";
            });
            dynamicEnabled.emplace_back(row->button(), [this, i] { return i < state->autoEqResults.size(); });
            dynamicVisibility.emplace_back(row, [this, i] {
                return state->autoEqSuggestionsOpen && i < state->autoEqResults.size();
            });
        }
        // D6-12: Dedicated AutoEq catalog browser toggle, form-factor filter, and filter count/preamp readout.
        addAction(page->body(), ot::core::trW(L"Browse AutoEq catalog"), ot::core::trW(L"Filter by form factor (Over-ear / In-ear / Earbud) and inspect filter count & preamp."),
                  ot::core::trW(L"Open browser"), "equalizer.autoeq-browser", [this] {
            state->autoEqBrowserOpen = !state->autoEqBrowserOpen;
            if (state->autoEqBrowserOpen) { state->autoEqSuggestionsOpen = true; state->requestAutoEqSearch = true; }
        }, [this] { return state->autoEqBrowserOpen ? std::wstring(ot::core::trW(L"Close browser")) : std::wstring(ot::core::trW(L"Browse catalog (120+)")); });
        addAction(page->body(), ot::core::trW(L"Form factor filter"), ot::core::trW(L"Cycle All / Over-ear / In-ear / Earbud profiles."), ot::core::trW(L"All"),
                  "equalizer.autoeq-formfactor", [this] {
            static constexpr std::array<std::string_view, 4> kForms{"All", "Over-ear", "In-ear", "Earbud"};
            const auto it = std::find(kForms.begin(), kForms.end(), state->autoEqFormFactorFilter);
            const std::size_t next = it == kForms.end() ? 0 : (static_cast<std::size_t>(it - kForms.begin()) + 1) % kForms.size();
            state->autoEqFormFactorFilter = std::string(kForms[next]);
            state->requestAutoEqSearch = true;
        }, [this] { return L"Form factor: " + ot::core::toWide(state->autoEqFormFactorFilter); });
        auto* autoEqMeta = page->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(autoEqMeta, [this] {
            wchar_t buf[128]{};
            std::swprintf(buf, std::size(buf), L"Active parametric filters: %d · Preamp: %+.1f dB · Matches: %zu",
                          state->autoEqFilterCount, state->autoEqPreampDb, state->autoEqResults.size());
            return std::wstring(buf);
        });
        addAction(page->body(), ot::core::trW(L"Import AutoEq profile"), ot::core::trW(L"Import a local Equalizer APO text profile."), ot::core::trW(L"Import .txt"),
                  "equalizer.autoeq-import", [this] { state->requestImportAutoEqProfile = true; });
        addAction(page->body(), ot::core::trW(L"Clear headphone correction"), ot::core::trW(L"Unbind the AutoEq profile for this output."), ot::core::trW(L"Clear"),
                  "equalizer.autoeq-clear", [this] { if (!state->autoEqActiveProfile.empty()) state->requestClearAutoEqProfile = true; },
                  {}, [this] { return !state->autoEqActiveProfile.empty(); });
    }

    void buildThemeStudio() {
        page->body().setGap(4.0f);
        page->body().add<Label>(ot::core::trW(L"Theme Studio"), gfx::type::displayM.withSize(42.0f), Tone::Primary);
        addAction(page->body(), ot::core::trW(L"Theme mode"), ot::core::trW(L"Cycle between System, Light and Dark appearance."), L"System",
                  "theme-studio.mode", [this] {
            state->themeMode = (std::clamp(state->themeMode, 0, 2) + 1) % 3;
            state->requestThemeChange = true;
        }, [this] {
            return state->themeMode == 1 ? L"Light" : state->themeMode == 2 ? L"System" : L"Dark";
        });
        // D9-13: Visual Theme Gallery with mini-app preview tiles & active dot.
        auto* galleryTitle = page->body().add<Label>(ot::core::trW(L"Theme gallery"), gfx::type::sectionTitle, Tone::Primary);
        page->body().setSpacingBefore(galleryTitle, 24.0f);
        struct PresetSwatch { std::wstring_view name; std::string_view key; gfx::Color bg; gfx::Color surface; gfx::Color accent; gfx::Color text; };
        static const std::array<PresetSwatch, 6> kDarkSwatches{{
            {L"Default", "dark", gfx::Color::rgb(0x0D0D10u), gfx::Color::rgb(0x14151Au), gfx::Color::rgb(0xE8E8EBu), gfx::Color::rgb(0xF2F3F6u)},
            {L"AMOLED", "amoled", gfx::Color::rgb(0x000000u), gfx::Color::rgb(0x0B0B0Bu), gfx::Color::rgb(0xE8E8EBu), gfx::Color::rgb(0xF4F4F4u)},
            {L"Graphite", "graphite", gfx::Color::rgb(0x26282Cu), gfx::Color::rgb(0x2E3035u), gfx::Color::rgb(0xFFD166u), gfx::Color::rgb(0xFFFFFFu)},
            {L"Nocturne Volt", "nocturne-volt", gfx::Color::rgb(0x0F0D0Bu), gfx::Color::rgb(0x191613u), gfx::Color::rgb(0xDDFF47u), gfx::Color::rgb(0xF4EFE6u)},
            {L"Nord", "nord", gfx::Color::rgb(0x2E3440u), gfx::Color::rgb(0x353C4Au), gfx::Color::rgb(0x88C0D0u), gfx::Color::rgb(0xECEFF4u)},
            {L"Sepia", "sepia", gfx::Color::rgb(0x1C1712u), gfx::Color::rgb(0x241E17u), gfx::Color::rgb(0xE3A857u), gfx::Color::rgb(0xEEE2CCu)},
        }};
        static const std::array<PresetSwatch, 3> kLightSwatches{{
            {L"Default", "light", gfx::Color::rgb(0xF3F4F6u), gfx::Color::rgb(0xFFFFFFu), gfx::Color::rgb(0x2C2F36u), gfx::Color::rgb(0x121316u)},
            {L"Pastel", "pastel", gfx::Color::rgb(0xF5F1FAu), gfx::Color::rgb(0xFBF9FDu), gfx::Color::rgb(0x6A4BC4u), gfx::Color::rgb(0x241F33u)},
            {L"Snow", "snow", gfx::Color::rgb(0xECEFF4u), gfx::Color::rgb(0xF5F7FAu), gfx::Color::rgb(0x46699Au), gfx::Color::rgb(0x232831u)},
        }};
        auto* presets = page->body().add<Grid>(200.0f, 16.0f, [](float) { return 112.0f; });
        page->body().setSpacingBefore(presets, 10.0f);
        if (state->theme.light) {
            for (std::size_t i = 0; i < kLightSwatches.size(); ++i) {
                const auto& sw = kLightSwatches[i];
                presets->add<ThemePreviewTile>(std::wstring(sw.name), sw.bg, sw.surface, sw.accent, sw.text,
                    [this, key = std::string(sw.key)] { return state->themeLight == key; },
                    [this, key = std::string(sw.key)] { state->themeLight = key; state->requestThemeChange = true; },
                    "theme-studio.preset." + std::to_string(i));
            }
        } else {
            for (std::size_t i = 0; i < kDarkSwatches.size(); ++i) {
                const auto& sw = kDarkSwatches[i];
                presets->add<ThemePreviewTile>(std::wstring(sw.name), sw.bg, sw.surface, sw.accent, sw.text,
                    [this, key = std::string(sw.key)] { return state->themeDark == key; },
                    [this, key = std::string(sw.key)] { state->themeDark = key; state->requestThemeChange = true; },
                    "theme-studio.preset." + std::to_string(i));
            }
        }
        auto* userThemesLabel = page->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        dynamicLabels.emplace_back(userThemesLabel, [this] {
            if (state->savedCustomThemeNames.empty()) return std::wstring(ot::core::trW(L"Saved custom themes: none yet (create one below)."));
            std::wstring out = L"Saved custom themes: ";
            for (std::size_t i = 0; i < state->savedCustomThemeNames.size(); ++i) {
                if (i > 0) out += L" · ";
                out += state->savedCustomThemeNames[i];
            }
            return out;
        });

        // D9-15: Accent source (Dynamic / Fixed / Theme) + quick swatches + live contrast ratio + Apply/Cancel.
        auto* accentTitle = page->body().add<Label>(ot::core::trW(L"Accent & contrast"), gfx::type::sectionTitle, Tone::Primary);
        page->body().setSpacingBefore(accentTitle, 24.0f);
        addAction(page->body(), ot::core::trW(L"Accent source"), ot::core::trW(L"Follow album artwork (Dynamic), active theme palette, or a fixed custom accent."), ot::core::trW(L"Dynamic"),
                  "theme-studio.accent-source", [this] {
            state->accentMode = (std::clamp(state->accentMode, 0, 2) + 1) % 3;
            state->requestThemeChange = true;
        }, [this] {
            if (state->accentMode == 0) return std::wstring(ot::core::trW(L"Dynamic (Cover)"));
            if (state->accentMode == 1) return std::wstring(ot::core::trW(L"Fixed"));
            return std::wstring(ot::core::trW(L"Theme"));
        });
        static constexpr std::array<std::pair<std::wstring_view, uint32_t>, 5> kQuickAccents{{
            {L"Chrome", 0xE8E8EBu}, {L"Volt", 0xDDFF47u}, {L"Ember", 0xFF5C3Au},
            {L"Ice", 0x7CE0FFu}, {L"Magenta", 0xFF4FA3u}
        }};
        for (std::size_t i = 0; i < kQuickAccents.size(); ++i) {
            const auto [swName, rgb] = kQuickAccents[i];
            addAction(page->body(), ot::core::trW(L"Quick swatch"), ot::core::trW(L"Apply a preset accent color in Fixed mode."), std::wstring(swName),
                      "theme-studio.swatch." + std::to_string(i), [this, rgb] {
                state->accentMode = 1;
                state->theme.accent = gfx::Color::rgb(rgb);
                state->fixedAccent = hexColor(state->theme.accent);
                state->accentDirty = true;
                state->requestThemeChange = true;
            });
        }
        auto* accentContrast = page->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(accentContrast, [this] {
            const uint32_t accRgb = (static_cast<uint32_t>(std::lround(state->theme.accent.r * 255.0f)) << 16) |
                                    (static_cast<uint32_t>(std::lround(state->theme.accent.g * 255.0f)) << 8) |
                                    static_cast<uint32_t>(std::lround(state->theme.accent.b * 255.0f));
            const uint32_t bgRgb = (static_cast<uint32_t>(std::lround(state->theme.bgBase.r * 255.0f)) << 16) |
                                   (static_cast<uint32_t>(std::lround(state->theme.bgBase.g * 255.0f)) << 8) |
                                   static_cast<uint32_t>(std::lround(state->theme.bgBase.b * 255.0f));
            const double ratio = ot::core::wcagContrastRatio(accRgb, bgRgb);
            wchar_t buf[96]{};
            std::swprintf(buf, 96, L"Live accent contrast on background: %.2f:1 (%ls)",
                          ratio, ratio >= 4.5 ? L"WCAG AA PASS" : ratio >= 3.0 ? L"Large text AA" : L"Low contrast");
            return std::wstring(buf);
        });
        addStatus(page->body(), L"Use the arrow keys to adjust saturation and value. Hold Shift with Left or Right to change hue.");
        page->body().add<AccentPicker>(*state);
        addAction(page->body(), ot::core::trW(L"Apply accent"), ot::core::trW(L"Persist the selected accent color."), ot::core::trW(L"Apply"),
                  "theme-studio.accent-apply", [this] { state->accentDirty = false; state->requestAccentApply = true; });
        addAction(page->body(), ot::core::trW(L"Revert accent"), ot::core::trW(L"Cancel unsaved accent edits and restore the previous accent."), ot::core::trW(L"Cancel"),
                  "theme-studio.accent-cancel", [this] { state->accentDirty = false; state->requestAccentCancel = true; });

        // D9-16: Corner roundness slider (0-16 px + live DWM window corners).
        auto* cornersTitle = page->body().add<Label>(ot::core::trW(L"Corners & motion"), gfx::type::sectionTitle, Tone::Primary);
        page->body().setSpacingBefore(cornersTitle, 24.0f);
        page->body().add<CornerRadiusSlider>(*state);
        addToggle(page->body(), ot::core::trW(L"Grain texture"), ot::core::trW(L"Add subtle grain to the background material."), "theme-studio.grain",
                  [this] { return state->grainEnabled; }, [this](bool value) {
            state->grainEnabled = value; state->requestThemeChange = true;
        });
        addToggle(page->body(), ot::core::trW(L"Reduced motion"), ot::core::trW(L"Limit decorative movement and page transitions."), "theme-studio.reduce-motion",
                  [this] { return state->reduceMotion; }, [this](bool value) {
            state->reduceMotion = value; state->requestThemeChange = true;
        });
        addToggle(page->body(), ot::core::trW(L"Wavy seek bar"), ot::core::trW(L"Animate a smooth sine-wave seek bar while playing."), "theme-studio.seek-wave",
                  [this] { return state->seekWaveEnabled; }, [this](bool value) {
            state->seekWaveEnabled = value; state->requestThemeChange = true;
        });
        addToggle(page->body(), ot::core::trW(L"Edge light"), ot::core::trW(L"Show a subtle traveling accent glow along the window edge while playing."), "theme-studio.edge-light",
                  [this] { return state->edgeLightEnabled; }, [this](bool value) {
            state->edgeLightEnabled = value; state->requestThemeChange = true;
        });
        addToggle(page->body(), ot::core::trW(L"Page transitions"), ot::core::trW(L"Animate navigation transitions between routes."), "theme-studio.page-transitions",
                  [this] { return state->pageTransitionsEnabled; }, [this](bool value) {
            state->pageTransitionsEnabled = value; state->requestThemeChange = true;
        });
        addToggle(page->body(), ot::core::trW(L"Compact lists"), ot::core::trW(L"Use tighter vertical spacing for track tables."), "theme-studio.compact-lists",
                  [this] { return state->compactLists; }, [this](bool value) {
            state->compactLists = value; state->requestThemeChange = true;
        });
        addToggle(page->body(), ot::core::trW(L"Mica backdrop"), ot::core::trW(L"Enable Windows 11 Mica translucent window backdrop."), "theme-studio.mica-backdrop",
                  [this] { return state->micaBackdropEnabled; }, [this](bool value) {
            state->micaBackdropEnabled = value; state->requestThemeChange = true;
        });

        // D9-17: System + bundled UI Font picker with search and live preview.
        auto* fontTitle = page->body().add<Label>(ot::core::trW(L"Interface font"), gfx::type::sectionTitle, Tone::Primary);
        page->body().setSpacingBefore(fontTitle, 24.0f);
        addTextField(page->body(), ot::core::trW(L"Search fonts"), ot::core::trW(L"Filter bundled & installed Windows fonts…"), {64, false, false, false, false},
                     "theme-studio.font-search", [this](const std::wstring& v) { state->fontSearchQuery = v; },
                     [] {}, [](bool) {}, [this] { return state->fontSearchQuery; });
        auto* fontPreview = page->body().add<Label>(L"", gfx::type::body, Tone::Secondary);
        dynamicLabels.emplace_back(fontPreview, [this] {
            const auto& matches = matchingFonts();
            const std::wstring active = state->uiFont.empty() ? std::wstring(ot::core::trW(L"Bricolage Grotesque")) : state->uiFont;
            return L"Active font: " + active + L" · " + std::to_wstring(matches.size()) + L" matching fonts — The quick brown fox jumps over 123 BPM";
        });
        for (std::size_t slot = 0; slot < 6; ++slot) {
            auto* btn = addAction(page->body(), ot::core::trW(L"Font choice"), ot::core::trW(L"Apply this font family across OmniTune."), ot::core::trW(L"Bricolage Grotesque"),
                                  "theme-studio.font." + std::to_string(slot), [this, slot] {
                const auto& matches = matchingFonts();
                if (slot < matches.size()) {
                    state->uiFont = matches[slot];
                    state->requestThemeChange = true;
                }
            }, [this, slot] {
                const auto& matches = matchingFonts();
                return slot < matches.size() ? matches[slot] : std::wstring{};
            }, [this, slot] {
                return slot < matchingFonts().size();
            });
            dynamicVisibility.emplace_back(btn->parent(), [this, slot] {
                return slot < matchingFonts().size();
            });
        }

        // D9-14: 5-color Custom Theme Editor with live WCAG 4.5:1 AA contrast check and JSON import/export.
        auto* customTitle = page->body().add<Label>(ot::core::trW(L"Custom Theme Editor (5-color)"), gfx::type::sectionTitle, Tone::Primary);
        page->body().setSpacingBefore(customTitle, 24.0f);
        addTextField(page->body(), ot::core::trW(L"Background hex"), L"#0F0D0B", {7, false, false, true, false}, "theme-studio.custom-bg",
                     [this](const std::wstring& v) { state->customThemeBg = v; }, [this] { state->requestSaveCustomTheme = true; },
                     [](bool) {}, [this] { return state->customThemeBg; });
        addTextField(page->body(), ot::core::trW(L"Surface hex"), L"#161311", {7, false, false, true, false}, "theme-studio.custom-surface",
                     [this](const std::wstring& v) { state->customThemeSurface = v; }, [this] { state->requestSaveCustomTheme = true; },
                     [](bool) {}, [this] { return state->customThemeSurface; });
        addTextField(page->body(), ot::core::trW(L"Accent hex"), L"#E8E8EB", {7, false, false, true, false}, "theme-studio.custom-accent",
                     [this](const std::wstring& v) { state->customThemeAccent = v; }, [this] { state->requestSaveCustomTheme = true; },
                     [](bool) {}, [this] { return state->customThemeAccent; });
        addTextField(page->body(), ot::core::trW(L"Primary text hex"), L"#F3EDE4", {7, false, false, true, false}, "theme-studio.custom-text",
                     [this](const std::wstring& v) { state->customThemeText = v; }, [this] { state->requestSaveCustomTheme = true; },
                     [](bool) {}, [this] { return state->customThemeText; });
        addTextField(page->body(), ot::core::trW(L"Muted text hex"), L"#A69E93", {7, false, false, true, false}, "theme-studio.custom-muted",
                     [this](const std::wstring& v) { state->customThemeMuted = v; }, [this] { state->requestSaveCustomTheme = true; },
                     [](bool) {}, [this] { return state->customThemeMuted; });
        auto* wcagLabel = page->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(wcagLabel, [this] {
            wchar_t buf[128]{};
            std::swprintf(buf, 128, L"WCAG AA contrast (text on background): %.2f:1 · %ls",
                          state->customThemeContrastRatio,
                          state->customThemeContrastPasses ? L"PASS (>= 4.5:1)" : L"FAIL (< 4.5:1)");
            return std::wstring(buf);
        });
        addAction(page->body(), ot::core::trW(L"Apply & save custom theme"), ot::core::trW(L"Validate hex colors and save to custom_themes.json."), ot::core::trW(L"Save theme"),
                  "theme-studio.custom-save", [this] { state->requestSaveCustomTheme = true; });
        addAction(page->body(), ot::core::trW(L"Export theme JSON"), ot::core::trW(L"Copy validated 5-color theme JSON to clipboard."), ot::core::trW(L"Export JSON"),
                  "theme-studio.custom-export", [this] { state->requestExportCustomTheme = true; });
        addAction(page->body(), ot::core::trW(L"Import theme JSON"), ot::core::trW(L"Load a 5-color custom theme JSON from clipboard."), ot::core::trW(L"Import JSON"),
                  "theme-studio.custom-import", [this] { state->requestImportCustomTheme = true; });
        auto* customStatus = page->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        customStatus->setWrap(true, 2);
        dynamicLabels.emplace_back(customStatus, [this] { return state->customThemeStatus; });
        dynamicVisibility.emplace_back(customStatus, [this] { return !state->customThemeStatus.empty(); });
    }

    void setLyricsStep(std::size_t step) {
        step = (std::min<std::size_t>)(step, 2);
        while (static_cast<std::size_t>(state->lyricsEditor.step()) < step) state->lyricsEditor.advanceStep();
        while (static_cast<std::size_t>(state->lyricsEditor.step()) > step) state->lyricsEditor.backStep();
        state->lyricsTextFocused = false;
        state->lyricsHasFirstAnchor = false;
        state->lyricsHasSecondAnchor = false;
        if (lyricsList) lyricsList->invalidate();
    }

    bool applyLyricsText() {
        const auto& current = state->lyricsEditor.lines();
        if (state->lyricsTextEntry.empty() && state->lyricsSelectedLine >= current.size()) return false;
        if (current.size() >= ot::lyrics::SyncEditor::kMaxAlignmentLines &&
            state->lyricsSelectedLine >= current.size() && !state->lyricsTextEntry.empty()) return false;
        std::vector<std::wstring> updated;
        const bool append = state->lyricsSelectedLine >= current.size() && !state->lyricsTextEntry.empty();
        updated.reserve(current.size() + (append ? 1u : 0u));
        for (std::size_t i = 0; i < current.size(); ++i) {
            if (i != state->lyricsSelectedLine) updated.push_back(current[i].text);
            else if (!state->lyricsTextEntry.empty()) updated.push_back(state->lyricsTextEntry);
        }
        if (append) updated.push_back(state->lyricsTextEntry);
        bool changed = updated.size() != current.size();
        for (std::size_t i = 0; !changed && i < current.size(); ++i) changed = updated[i] != current[i].text;
        if (changed && !state->lyricsEditor.alignEditedText(updated)) return false;
        if (changed) {
            state->lyricsDirty = true;
            state->lyricsStatus = state->lyricsTextEntry.empty() ? L"Removed a lyric line. Save to update the sidecar."
                                                                : L"Edited lyrics. Save to update the local sidecar.";
            state->lyricsSelectedLine = state->lyricsEditor.lines().empty() ? 0 :
                (std::min)(state->lyricsSelectedLine, state->lyricsEditor.lines().size() - 1);
            state->lyricsTextEntry = state->lyricsEditor.lines().empty() ? std::wstring{} :
                state->lyricsEditor.lines()[state->lyricsSelectedLine].text;
            state->lyricsHasFirstAnchor = false;
            state->lyricsHasSecondAnchor = false;
            if (lyricsList) lyricsList->invalidate();
        }
        state->lyricsTextFocused = false;
        return true;
    }

    bool appendLyricsText() {
        if (state->lyricsTextEntry.empty() ||
            state->lyricsEditor.lines().size() >= ot::lyrics::SyncEditor::kMaxAlignmentLines) return false;
        std::vector<std::wstring> updated;
        updated.reserve(state->lyricsEditor.lines().size() + 1);
        for (const auto& line : state->lyricsEditor.lines()) updated.push_back(line.text);
        updated.push_back(state->lyricsTextEntry);
        if (!state->lyricsEditor.alignEditedText(updated)) return false;
        state->lyricsSelectedLine = state->lyricsEditor.lines().size() - 1;
        state->lyricsTextEntry.clear();
        state->lyricsTextFocused = false;
        state->lyricsDirty = true;
        state->lyricsStatus = L"Added a lyric line. Save to update the local sidecar.";
        state->lyricsHasFirstAnchor = false;
        state->lyricsHasSecondAnchor = false;
        if (lyricsList) lyricsList->invalidate();
        return true;
    }

    void activateLyricsAction() {
        if (state->lyricsEditor.step() == ot::lyrics::SyncStep::Timestamp) {
            if (!state->playbackActive || state->lyricsSelectedLine >= state->lyricsEditor.lines().size()) {
                state->lyricsStatus = L"Select a lyric line and start playback before stamping.";
                return;
            }
            const auto previous = state->lyricsEditor.lines()[state->lyricsSelectedLine].timestampMs;
            if (!state->lyricsEditor.setTimestamp(state->lyricsSelectedLine, state->playbackPositionMs)) {
                state->lyricsStatus = L"This timestamp would cross an adjacent lyric anchor.";
                return;
            }
            if (previous != state->playbackPositionMs) {
                state->lyricsDirty = true;
                state->lyricsStatus = L"Timestamp set from the playback position.";
                if (lyricsList) lyricsList->invalidate();
            }
            if (state->lyricsSelectedLine + 1 < state->lyricsEditor.lines().size()) {
                ++state->lyricsSelectedLine;
                state->lyricsTextEntry = state->lyricsEditor.lines()[state->lyricsSelectedLine].text;
            }
        } else if (state->lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate) {
            if (!state->lyricsHasFirstAnchor || !state->lyricsHasSecondAnchor) {
                state->lyricsStatus = L"Select two timed lyric rows as interpolation anchors.";
                return;
            }
            const auto before = state->lyricsEditor.lines();
            if (!state->lyricsEditor.interpolateBetween(state->lyricsFirstAnchor, state->lyricsSecondAnchor)) {
                state->lyricsStatus = L"Interpolation needs two ordered, timed anchors.";
                return;
            }
            const auto& after = state->lyricsEditor.lines();
            bool changed = before.size() != after.size();
            for (std::size_t i = 0; !changed && i < before.size(); ++i) changed = before[i].timestampMs != after[i].timestampMs;
            if (changed) {
                state->lyricsDirty = true;
                state->lyricsStatus = L"Missing timestamps interpolated between the anchors.";
                if (lyricsList) lyricsList->invalidate();
            }
        }
    }

    void buildSyncStudio() {
        page->body().setGap(4.0f);
        page->body().add<Label>(ot::core::trW(L"Sync Studio"), gfx::type::displayM.withSize(42.0f), Tone::Primary);
        auto* steps = page->body().add<Column>(0.0f);
        constexpr std::array<std::wstring_view, 3> labels{L"Timestamp", L"Interpolate", L"Preview"};
        for (std::size_t step = 0; step < labels.size(); ++step) {
            auto* button = addAction(*steps, ot::core::trW(L"Editing stage"), ot::core::trW(L"Choose an editing step."), std::wstring(labels[step]),
                "sync-studio.step." + std::to_string(step), [this, step] { setLyricsStep(step); });
            syncBindings.push_back([this, button, step] {
                button->setActive(static_cast<std::size_t>(state->lyricsEditor.step()) == step);
            });
        }
        auto* entry = page->body().add<TextFieldRow>(L"Lyric text", L"Type or edit one lyric line",
            TextBox::Config{512, false, false, false, false}, "sync-studio.lyric-text",
            [this](const std::wstring& value) { state->lyricsTextEntry = value; state->lyricsTextFocused = true; },
            [this] { if (!applyLyricsText()) state->lyricsStatus = L"Enter a lyric line before applying it."; },
            [this](bool focus) { state->lyricsTextFocused = focus; });
        lyricsText = entry->field();
        dynamicFields.emplace_back(lyricsText, [this] { return state->lyricsTextEntry; });
        addAction(page->body(), ot::core::trW(L"Edit selected line"), ot::core::trW(L"Apply the text field to the selected lyric row."), ot::core::trW(L"Apply"),
                  "sync-studio.apply-text", [this] {
            if (!applyLyricsText()) state->lyricsStatus = L"Enter a lyric line before applying it.";
        });
        addAction(page->body(), ot::core::trW(L"Append lyric"), ot::core::trW(L"Add the text as a new line at the end."), ot::core::trW(L"Add line"),
                  "sync-studio.add-line", [this] {
            if (!appendLyricsText()) state->lyricsStatus = L"Enter a lyric line before adding it.";
        });
        addAction(page->body(), ot::core::trW(L"Timestamp action"), ot::core::trW(L"Stamp from playback or interpolate between selected anchors."), ot::core::trW(L"Stamp current time"),
                  "sync-studio.timestamp-action", [this] { activateLyricsAction(); }, [this] {
            return state->lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate ? L"Interpolate timestamps" : L"Stamp current time";
        });
        addAction(page->body(), ot::core::trW(L"Align clipboard"), ot::core::trW(L"Match copied lyric text against existing timestamps."), ot::core::trW(L"Align clipboard"),
                  "sync-studio.align-clipboard", [this] { state->requestSyncAlignClipboard = true; });
        addAction(page->body(), ot::core::trW(L"Fetch online lyrics"), ot::core::trW(L"Load the active online lyrics into this editor."), ot::core::trW(L"Fetch online"),
                  "sync-studio.fetch-online", [this] { state->requestSyncImportOnline = true; });
        addAction(page->body(), ot::core::trW(L"Undo lyric edit"), ot::core::trW(L"Restore the previous line or timestamp state."), ot::core::trW(L"Undo"),
                  "sync-studio.undo", [this] {
            if (!state->lyricsEditor.undo()) return;
            state->lyricsDirty = true;
            state->lyricsStatus = L"Undid the last lyric edit. Save to update the local sidecar.";
            if (!state->lyricsEditor.lines().empty()) {
                state->lyricsSelectedLine = (std::min)(state->lyricsSelectedLine, state->lyricsEditor.lines().size() - 1);
                state->lyricsTextEntry = state->lyricsEditor.lines()[state->lyricsSelectedLine].text;
            }
            if (lyricsList) lyricsList->invalidate();
        }, {}, [this] { return state->lyricsEditor.undoCount() > 0; });
        addAction(page->body(), ot::core::trW(L"Save sidecar"), ot::core::trW(L"Write the edited timestamps to this track's local .lrc file."), ot::core::trW(L"Save"),
                  "sync-studio.save", [this] {
            if (state->currentTrackPath.empty()) {
                state->lyricsStatus = L"Play a local track before saving a lyric sidecar.";
                return;
            }
            state->requestLyricsSave = true;
        }, [this] { return state->lyricsDirty ? L"Save changes" : L"Save"; },
             [this] { return !state->currentTrackPath.empty(); });
        // D5-04: LRCLIB Publish (SHA-256 PoW solver + POST /api/publish).
        addAction(page->body(), ot::core::trW(L"Publish to LRCLIB"), ot::core::trW(L"Solve SHA-256 PoW challenge and submit synced lyrics to LRCLIB."),
                  ot::core::trW(L"Publish to LRCLIB"), "sync-studio.lrclib-publish", [this] {
            state->requestLrclibPublish = true;
            state->lrclibPublishStatus = L"Solving LRCLIB SHA-256 proof-of-work challenge...";
        });
        auto* publishStatus = page->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        publishStatus->setWrap(true, 2);
        dynamicLabels.emplace_back(publishStatus, [this] { return state->lrclibPublishStatus; });
        dynamicVisibility.emplace_back(publishStatus, [this] { return !state->lrclibPublishStatus.empty(); });
        auto* lyricsStatus = page->body().add<Label>(L"", gfx::type::caption, Tone::Tertiary);
        lyricsStatus->setWrap(true, 4);
        dynamicLabels.emplace_back(lyricsStatus, [this] { return state->lyricsStatus; });
        auto* dirtyStatus = page->body().add<Label>(L"", gfx::type::caption, Tone::Accent);
        dynamicLabels.emplace_back(dirtyStatus, [this] { return state->lyricsDirty ? L"Unsaved lyric changes" : L"All changes saved"; });
        lyricsList = page->body().add<LyricsLineList>(*state);
        lastLineCount = state->lyricsEditor.lines().size();
        syncBindings.push_back([this] {
            const std::size_t count = state->lyricsEditor.lines().size();
            if (count != lastLineCount) {
                lastLineCount = count;
                page->body().requestLayout();
                page->contentChanged();
            }
        });
    }

    void sync() {
        if (!page || !state) return;
        setMargins();
        if (settingsHeader) {
            settingsHeader->sync();
            bool layoutChanged = false;
            const bool searching = !state->settingsSearchQuery.empty();
            int matchedCount = 0;
            for (auto* card : cards) {
                const bool wanted = card->matches(state->settingsSearchQuery);
                if (wanted) ++matchedCount;
                if (card->requestedVisible() != wanted) { card->setMatched(wanted); layoutChanged = true; }
                card->setSearchHighlighted(searching && wanted);
                if (searching && wanted) {
                    state->settingsExpandedCards |= (1u << card->cardIndex());
                }
                card->syncExpansion(searching);
            }
            if (emptySearchLabel) {
                const bool showEmpty = searching && matchedCount == 0;
                if (showEmpty) {
                    emptySearchLabel->setText(ot::core::trW(L"No settings match \"") + state->settingsSearchQuery + L"\". Try another keyword or press Esc to clear.");
                }
                if (emptySearchLabel->requestedVisible() != showEmpty) {
                    emptySearchLabel->setLayoutVisible(showEmpty);
                    layoutChanged = true;
                }
            }
            if (layoutChanged) { page->body().requestLayout(); page->contentChanged(); }
        }
        for (const auto& [button, label] : dynamicButtons) if (button && label) button->setLabel(label());
        for (const auto& [button, enabled] : dynamicEnabled) if (button && enabled) button->setEnabled(enabled());
        for (const auto& [button, tooltip] : dynamicTooltips) if (button && tooltip) button->setTooltip(tooltip());
        for (const auto& [toggle, value] : dynamicToggles)
            if (toggle && value && toggle->on() != value()) toggle->setOn(value(), false);
        for (const auto& [field, value] : dynamicFields)
            if (field && value && field->text() != value()) field->setText(value(), false);
        for (const auto& [label, value] : dynamicLabels) if (label && value) label->setText(value());
        for (const auto& [widget, visible] : dynamicVisibility) if (widget && visible) widget->setVisible(visible());
        for (auto* row : volumeRows) if (row) row->sync();
        for (const auto& fn : syncBindings) if (fn) fn();
        if (route == Route::Equalizer && autoEqSearch && state->autoEqSearchFocused && autoEqSearch->window() &&
            autoEqSearch->window()->focusedWidget() != autoEqSearch) {
            autoEqSearch->window()->setFocus(autoEqSearch);
        }
    }
};

SettingsStudioPage::SettingsStudioPage(Route route, ShellState& state)
    : ScrollPage(14.0f), route_(route), state_(&state), impl_(std::make_unique<Impl>(*this, route, state)) {}

SettingsStudioPage::~SettingsStudioPage() = default;

void SettingsStudioPage::syncFromState() { if (impl_) impl_->sync(); }

bool isSettingsStudioRoute(Route route) {
    return route == Route::Settings || route == Route::Equalizer || route == Route::ThemeStudio ||
           route == Route::SyncStudio;
}

} // namespace ot::ui::detail
