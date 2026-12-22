#pragma once
// Wave 10D: First-run ConnectScreen onboarding overlay shown when !settings.flag("catalogChosen").
// Uses native ot::ui::Button controls (Primary/Secondary pills + borderless Ghost actions)
// and ShadeTube-grade editorial typography and spacing.
#include "gfx/Text.h"
#include "ui/Shell.h"
#include "ui/Widget.h"
#include "ui/Window.h"

#include <string>
#include <string_view>

namespace ot::ui {

class Button;

// Records the user's onboarding choice on ShellState and dismisses ConnectScreen.
// Returns false for unrecognized choice ids.
bool applyConnectChoice(ShellState& state, std::string_view choice);

// Initializes first-run ConnectScreen visibility from persisted catalogChosen state.
// Headless/QA/perf/screenshot runs always skip onboarding.
void initConnectScreenState(ShellState& state, bool catalogChosen, bool skipOnboarding);

namespace detail {

class ConnectScreenOverlay final : public Widget, public OverlayLayer {
public:
    explicit ConnectScreenOverlay(ShellState& state);

    bool coversWindow() const override { return true; }
    void closeFromUi() {
        if (auto* w = window()) w->removeOverlay(this);
    }
    void layout() override;
    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent&) override { return true; }
    bool onKeyDown(const KeyEvent& e) override;

private:
    void choose(std::string_view choice);
    void openLanguageMenu();
    void refreshLocaleIfNeeded();

    ShellState& state_;
    std::string lastLang_;
    std::string lastStateLangCode_;

    Button* langBtn_ = nullptr;
    Button* ytmBtn_ = nullptr;
    Button* ytmSignInBtn_ = nullptr;
    Button* spotifyBtn_ = nullptr;
    Button* mbBtn_ = nullptr;
    Button* localBtn_ = nullptr;

    gfx::Text brand_;
    gfx::Text tag_;
    gfx::Text title1_;
    gfx::Text title2_;
    gfx::Text subtitle_;
    gfx::Text stepsHead_;
    gfx::Text steps_[3];
    gfx::Text altHead_;

    bool showBrand_ = true;
    bool compact_ = false;
    float heroSize_ = 64.0f;
    ot::gfx::Rect hero1_{};
    ot::gfx::Rect hero2_{};
    ot::gfx::Rect sub_{};
    ot::gfx::Rect stepsHeadR_{};
    ot::gfx::Rect stepRects_[3]{};
    ot::gfx::Rect altHeadR_{};
};

} // namespace detail
} // namespace ot::ui
