#pragma once
// Wave 10D: First-run ConnectScreen onboarding overlay shown when !settings.flag("catalogChosen").
// Uses OmniTune's locked palette (#0F0D0B/#161311/#211D19 dark, #F4EFE6 light), 2px editorial
// cards, 999px pill controls, and a top-right compact language picker pill.
#include "ui/Shell.h"
#include "ui/Widget.h"
#include "ui/Window.h"

#include <string>
#include <string_view>

namespace ot::ui {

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
    void refreshTooltipsIfNeeded();

    ShellState& state_;
    std::string lastLang_;
    class ActionSlot;
    ActionSlot* langBtn_ = nullptr;
    ActionSlot* ytmBtn_ = nullptr;
    ActionSlot* ytmSignInBtn_ = nullptr;
    ActionSlot* spotifyBtn_ = nullptr;
    ActionSlot* mbBtn_ = nullptr;
    ActionSlot* localBtn_ = nullptr;

    bool showBrand_ = true;
    bool compact_ = false;
    float heroSize_ = 56.0f;
    ot::gfx::Rect hero1_{};
    ot::gfx::Rect hero2_{};
    ot::gfx::Rect sub_{};
    ot::gfx::Rect stepsHead_{};
    ot::gfx::Rect stepRects_[3]{};
    ot::gfx::Rect dividerRect_{};
    ot::gfx::Rect altHead_{};
};

} // namespace detail
} // namespace ot::ui
