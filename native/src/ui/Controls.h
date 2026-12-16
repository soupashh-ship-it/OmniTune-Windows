#pragma once
// Basic controls, painted per the ShadeTube design tokens.
#include "gfx/Text.h"
#include "gfx/Theme.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Micro.h"
#include "ui/Widget.h"

#include <functional>
#include <string>
#include <vector>

namespace ot::ui {

using gfx::TextStyle;

// ---------------------------------------------------------------------------------------------------
// Label: a piece of text with a color role. Single line (ellipsis) or wrapping.
enum class Tone { Primary, Secondary, Tertiary, Accent, OnAccent, Error, Inverse };
gfx::Color toneColor(Tone t);

class Label : public Widget {
public:
    Label(std::wstring text = {}, TextStyle style = gfx::type::body, Tone tone = Tone::Primary);
    void setText(std::wstring text);
    void setText(std::string_view utf8);
    void setStyle(const TextStyle& s);
    void setTone(Tone t) { tone_ = t; invalidate(); }
    void setColor(gfx::Color c) { custom_ = c; hasCustom_ = true; invalidate(); }
    void setWrap(bool wrap, int maxLines = 0);
    void setAlign(gfx::TextAlign a);
    void setVAlign(gfx::VAlign v) { valign_ = v; }
    const std::wstring& text() const { return text_.text(); }
    float preferredHeight(float width) override;
    float naturalWidth();
    void paint(Canvas& c) override;
    std::wstring tooltip() const override;
    gfx::Text& textObj() { return text_; }

private:
    gfx::Text text_;
    Tone tone_;
    gfx::Color custom_{};
    bool hasCustom_ = false;
    gfx::VAlign valign_ = gfx::VAlign::Center;
    gfx::TextOptions opts_{};
};

// ---------------------------------------------------------------------------------------------------
enum class ButtonKind {
    Primary,
    Secondary,
    Ghost,
    Icon,
    IconOutline,
    Caption,
    CaptionClose,
    Nav,
    SidebarItem,
    Chip,
    Link,
    Tab,
};

class Button : public Widget {
public:
    explicit Button(ButtonKind kind, std::wstring label = {}, std::string icon = {});

    std::function<void()> onClick;
    std::function<void(const MouseEvent&)> onContext;

    void setLabel(std::wstring label);
    const std::wstring& label() const { return label_.text(); }
    void setIcon(std::string icon);
    const std::string& icon() const { return icon_; }
    void setActive(bool active);
    bool active() const { return active_; }
    void setTrailing(std::wstring trailing);
    void setIconSize(float s) { iconSize_ = s; }
    ButtonKind kind() const { return kind_; }
    void setHeart(std::string outline, std::string filled);
    void pulse();
    void setDestructive(bool on);
    bool destructive() const { return destructive_; }
    void setDropdown(bool on);

    float naturalWidth();

    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseEnter() override;
    void onMouseLeave() override;
    LPCWSTR cursor() const override;

    bool activatable() const override { return true; }
    bool onActivate() override;
    bool onKeyDown(const KeyEvent& e) override;
    FocusShape focusShape() const override;

protected:
    ButtonKind kind_;
    gfx::Text label_;
    gfx::Text trailing_;
    std::string icon_;
    float iconSize_ = 0;
    bool active_ = false;
    bool destructive_ = false, dropdown_ = false;
    Anim hover_, press_, activeA_;
    std::string heartOutline_, heartFilled_;
    HeartPop pop_;
};

// ---------------------------------------------------------------------------------------------------
class FocusProxy : public Widget {
public:
    explicit FocusProxy(std::wstring tip = {}) {
        focusable = true;
        hitTestVisible = false;
        setTooltip(std::move(tip));
    }
    std::function<void()> onActivateFn;
    void place(const Rect& r) {
        if (r.width() <= 0 || r.height() <= 0) {
            if (visible()) setVisible(false);
            return;
        }
        if (!visible()) setVisible(true);
        setRect(r);
    }
    bool activatable() const override { return true; }
    bool onActivate() override {
        if (!onActivateFn) return false;
        const auto fn = onActivateFn;
        fn();
        return true;
    }
    Widget* hitTest(gfx::Point) override { return nullptr; }
    void paint(Canvas&) override {}
};

// ---------------------------------------------------------------------------------------------------
class PlayButton : public Widget {
public:
    enum class Look { Accent, Outline };
    explicit PlayButton(Look look = Look::Accent);
    std::function<void()> onClick;
    void setPlaying(bool playing);
    bool playing() const { return playing_; }
    void setLoading(bool loading);
    void setLook(Look l) { look_ = l; }

    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseEnter() override { hover_.to(1, motion::microMs(motion::fast)); }
    void onMouseLeave() override { hover_.to(0, motion::microMs(motion::fast)); }
    LPCWSTR cursor() const override { return IDC_HAND; }
    bool activatable() const override { return true; }
    bool onActivate() override;
    FocusShape focusShape() const override { return FocusShape::Circle; }

private:
    void paintOutlineGlyph(Canvas& c, Point center, float size, gfx::Color color, float stroke);
    Look look_;
    bool playing_ = false;
    bool loading_ = false;
    Anim morph_, hover_, press_;
};

// ---------------------------------------------------------------------------------------------------
class Toggle : public Widget {
public:
    Toggle() { focusable = true; }
    std::function<void(bool)> onChange;
    void setOn(bool on, bool animate = true);
    bool on() const { return on_; }
    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseEnter() override { hover_.to(1, motion::microMs(motion::fast)); }
    void onMouseLeave() override { hover_.to(0, motion::microMs(motion::fast)); }
    LPCWSTR cursor() const override { return IDC_HAND; }
    bool activatable() const override { return true; }
    bool onActivate() override;
    Rect focusRect() const override { return rect().center(40, 22); }
    FocusShape focusShape() const override { return FocusShape::Pill; }

private:
    bool on_ = false;
    Anim knob_, hover_, press_;
};

// ---------------------------------------------------------------------------------------------------
struct WaveLine {
    float value = 0, buffered = 0;
    float amp = 0, wavelength = 26, phase = 0;
    float stroke = 2, restStroke = 2, gap = 0;
    gfx::Color played{}, rest{}, bufferedColor{};
    bool full = false;
};
void drawWaveLine(Canvas& c, float x, float y, float w, const WaveLine& s);
float wavePhase(double ms);
bool flatSeek();
void setFlatSeek(bool flat);
inline constexpr float kWaveAmp = 3.f;
inline constexpr double kWaveFrameMs = 25;

// ---------------------------------------------------------------------------------------------------
class Slider : public Widget {
public:
    enum class Look { Seek, Volume, Plain, Wave };
    explicit Slider(Look look = Look::Seek);

    std::function<void(float)> onScrub;
    std::function<void(float)> onCommit;
    std::function<void()> onCancel;

    void setValue(float v);
    float value() const { return dragging_ ? dragValue_ : value_; }
    void setBuffered(float b) { buffered_ = b; }
    bool dragging() const { return dragging_; }
    void setFlowing(bool on);
    void setLive(bool live) { live_ = live; }
    bool waveMoving() const;
    float hitPadding = 8;
    float keyStep = 0;

    void paint(Canvas& c) override;
    Widget* hitTest(Point p) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onPointerCancel() override;
    void onMouseEnter() override { hover_.to(1, motion::microMs(motion::fast)); }
    void onMouseLeave() override { hover_.to(0, motion::microMs(motion::fast)); }
    bool onWheel(float dy, float, const MouseEvent&) override;
    LPCWSTR cursor() const override { return IDC_HAND; }
    bool activatable() const override { return true; }
    bool onKeyDown(const KeyEvent& e) override;
    Rect focusRect() const override;
    FocusShape focusShape() const override { return FocusShape::Circle; }
    float hoverFraction() const { return hovered() ? hoverFrac_ : -1.f; }
    void setMarks(std::vector<float> marks);

private:
    float fractionAt(float x) const;
    void paintWave(Canvas& c);
    Look look_;
    void paintMarks(Canvas& c, float cy, float height, gfx::Color color);
    float value_ = 0, buffered_ = 0, dragValue_ = 0, hoverFrac_ = 0;
    std::vector<float> marks_;
    bool dragging_ = false;
    bool live_ = false;
    Anim hover_;
    Anim flow_;
    Anim drag_;
};

// ---------------------------------------------------------------------------------------------------
class Knob : public Widget {
public:
    Knob() { focusable = true; }
    std::function<void(float)> onChange;
    void setValue(float v);
    float value() const { return value_; }
    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent&) override { drag_.to(0, motion::microMs(motion::normal)); }
    void onPointerCancel() override { drag_.snap(0); invalidate(); }
    bool onWheel(float dy, float, const MouseEvent&) override;
    void onMouseEnter() override { hover_.to(1, motion::microMs(motion::normal)); }
    void onMouseLeave() override { hover_.to(0, motion::microMs(motion::normal)); }
    LPCWSTR cursor() const override { return IDC_SIZENS; }
    std::wstring tooltip() const override;
    bool activatable() const override { return true; }
    bool onKeyDown(const KeyEvent& e) override;
    bool onActivate() override;
    Rect focusRect() const override { return rect().center(36, 36); }
    FocusShape focusShape() const override { return FocusShape::Circle; }

private:
    float value_ = 0.7f;
    float unmuted_ = 0.7f;
    float dragStartValue_ = 0, dragStartY_ = 0;
    Anim angle_{0.7f}, hover_, drag_;
};

// ---------------------------------------------------------------------------------------------------
class Spinner : public Widget {
public:
    explicit Spinner(float size = 20) : size_(size) { hitTestVisible = false; }
    void paint(Canvas& c) override;

private:
    float size_;
};

// Separator hairline (horizontal).
class Hairline : public Widget {
public:
    Hairline() { hitTestVisible = false; }
    void paint(Canvas& c) override;
};

// Formats milliseconds as "m:ss" / "h:mm:ss" (tabular mono in the UI).
std::wstring formatDuration(int64_t ms, bool padMinutes = true);

} // namespace ot::ui
