#include "ui/ConnectScreen.h"

#include "core/I18n.h"
#include "core/Util.h"
#include "gfx/Renderer.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Popups.h"
#include "ui/ShellInternal.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace ot::ui {

bool applyConnectChoice(ShellState& state, std::string_view choice) {
    if (choice != "ytm" && choice != "ytm-signin" && choice != "spotify" && choice != "mb" && choice != "local") {
        return false;
    }
    state.connectScreenOpen = false;
    state.connectScreenDismissed = true;
    state.requestConnectChoice = true;
    state.connectChoice = std::string(choice);
    state.openCatalog = (choice == "mb") ? "mb" : "ytm";
    return true;
}

void initConnectScreenState(ShellState& state, bool catalogChosen, bool skipOnboarding) {
    if (catalogChosen || skipOnboarding) {
        state.connectScreenOpen = false;
        if (catalogChosen) state.connectScreenDismissed = true;
    } else {
        state.connectScreenOpen = true;
        state.connectScreenDismissed = false;
    }
}

namespace detail {

class ConnectScreenOverlay::ActionSlot final : public Widget {
public:
    using PaintFn = std::function<void(ot::gfx::Renderer&, const Rect&, bool hovered, bool pressed)>;

    explicit ActionSlot(std::wstring tip = {}) {
        focusable = true;
        if (!tip.empty()) setTooltip(std::move(tip));
    }

    std::function<void()> onClick;
    PaintFn onPaint;

    void place(const Rect& r) { setRect(r); }

    void paint(Canvas& c) override {
        if (onPaint) onPaint(c.renderer(), rect(), hovered(), pressed());
    }

    bool onMouseDown(const MouseEvent& e) override {
        if (!enabled() || e.button != MouseButton::Left) return false;
        hover_.to(1.0f, motion::microMs(motion::fast));
        invalidate();
        return true;
    }

    void onMouseUp(const MouseEvent& e) override {
        const bool inside = enabled() && e.button == MouseButton::Left && rect().contains(e.pos);
        invalidate();
        if (inside && onClick) {
            auto cb = onClick;
            cb();
        }
    }

    void onMouseEnter() override {
        hover_.to(1.0f, motion::microMs(motion::fast));
        invalidate();
    }

    void onMouseLeave() override {
        hover_.to(0.0f, motion::microMs(motion::fast));
        invalidate();
    }

    LPCWSTR cursor() const override { return IDC_HAND; }
    bool activatable() const override { return true; }
    bool onActivate() override {
        if (!enabled() || !onClick) return false;
        auto cb = onClick;
        cb();
        return true;
    }
    FocusShape focusShape() const override { return FocusShape::Pill; }

private:
    Anim hover_;
};

namespace {

std::wstring currentLanguageLabel(const ShellState& state) {
    if (state.languageCode.empty()) return ot::core::trW(L"System");
    for (const auto& lang : ot::core::I18n::supported()) {
        if (lang.code == state.languageCode) return ot::core::toWide(lang.name);
    }
    return L"English";
}

void paintPillButton(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds,
                     std::wstring_view label, bool primary, bool hovered, bool pressed,
                     std::wstring_view iconRes = {}) {
    const float radius = bounds.height() * 0.5f;
    Color fill = primary ? s.theme.accent : s.theme.bgRaised;
    Color border = primary ? s.theme.accent : (hovered ? s.theme.hairlineStrong : s.theme.hairlineSubtle);
    Color ink = primary ? s.theme.onAccent : s.theme.fgPrimary;
    if (primary) {
        if (pressed) fill = s.theme.accentPressed;
        else if (hovered) fill = s.theme.accentHover;
    } else {
        if (pressed) fill = s.theme.bgSunken;
        else if (hovered) fill = s.theme.bgElevated;
    }
    r.fillRect(bounds, fill, radius);
    if (!primary || hovered) r.strokeRect(bounds, border, primary ? 1.0f : 1.0f, radius);
    float textLeft = bounds.left + 16.0f;
    if (!iconRes.empty()) {
        const float icSize = 15.0f;
        const float icTop = bounds.top + (bounds.height() - icSize) * 0.5f;
        r.drawEmbeddedSvg(iconRes, {bounds.left + 16.0f, icTop, bounds.left + 16.0f + icSize, icTop + icSize}, ink);
        textLeft += icSize + 8.0f;
    }
    r.drawText(label, {textLeft, bounds.top, bounds.right - 14.0f, bounds.bottom},
               12.5f, ink, iconRes.empty() ? TextAlign::Center : TextAlign::Left, primary || hovered);
}

void paintEditorialOption(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds,
                          std::wstring_view title, std::wstring_view subtitle,
                          std::wstring_view iconRes, bool hovered, bool pressed) {
    const Color fill = pressed ? s.theme.bgSunken : (hovered ? s.theme.bgOverlay : s.theme.bgRaised);
    r.fillRect(bounds, fill, 2.0f);
    r.strokeRect(bounds, hovered ? s.theme.accent.withAlpha(0.65f) : s.theme.hairlineSubtle, 1.0f, 2.0f);
    const float icSize = 16.0f;
    const float icTop = bounds.top + (bounds.height() - icSize) * 0.5f;
    r.drawEmbeddedSvg(iconRes, {bounds.left + 14.0f, icTop, bounds.left + 14.0f + icSize, icTop + icSize},
                      hovered ? s.theme.accent : s.theme.fgSecondary);
    r.drawText(title, {bounds.left + 40.0f, bounds.top + 8.0f, bounds.right - 32.0f, bounds.top + 26.0f},
               12.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(subtitle, {bounds.left + 40.0f, bounds.top + 26.0f, bounds.right - 32.0f, bounds.bottom - 6.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Left, false);
    r.drawText(L"\u2192", {bounds.right - 28.0f, bounds.top, bounds.right - 12.0f, bounds.bottom},
               13.0f, hovered ? s.theme.accent : s.theme.fgTertiary, TextAlign::Center, false);
}

} // namespace

ConnectScreenOverlay::ConnectScreenOverlay(ShellState& state) : state_(state) {
    focusable = false;
    hitTestVisible = true;

    langBtn_ = add<ActionSlot>(ot::core::trW(L"Choose interface language"));
    langBtn_->onClick = [this] { openLanguageMenu(); };
    langBtn_->onPaint = [this](ot::gfx::Renderer& r, const Rect& b, bool hov, bool prs) {
        const std::wstring label = currentLanguageLabel(state_);
        const float radius = b.height() * 0.5f;
        r.fillRect(b, prs ? state_.theme.bgSunken : (hov ? state_.theme.bgElevated : state_.theme.bgRaised), radius);
        r.strokeRect(b, hov ? state_.theme.hairlineStrong : state_.theme.hairlineSubtle, 1.0f, radius);
        r.drawText(label + L"  \u25BE", b, 11.5f, state_.theme.fgSecondary, TextAlign::Center, false);
    };

    ytmBtn_ = add<ActionSlot>(ot::core::trW(L"Browse and stream with no account required"));
    ytmBtn_->onClick = [this] { choose("ytm"); };
    ytmBtn_->onPaint = [this](ot::gfx::Renderer& r, const Rect& b, bool hov, bool prs) {
        paintPillButton(r, state_, b, ot::core::trW(L"YouTube Music (Open / No Sign-In)"), true, hov, prs, L"icons/16/play.svg");
    };

    ytmSignInBtn_ = add<ActionSlot>(ot::core::trW(L"Open YouTube Music sign-in & cookie settings"));
    ytmSignInBtn_->onClick = [this] { choose("ytm-signin"); };
    ytmSignInBtn_->onPaint = [this](ot::gfx::Renderer& r, const Rect& b, bool hov, bool prs) {
        paintPillButton(r, state_, b, ot::core::trW(L"Sign in to YouTube Music"), false, hov, prs, L"icons/16/user.svg");
    };

    spotifyBtn_ = add<ActionSlot>(ot::core::trW(L"Connect your Spotify account"));
    spotifyBtn_->onClick = [this] { choose("spotify"); };
    spotifyBtn_->onPaint = [this](ot::gfx::Renderer& r, const Rect& b, bool hov, bool prs) {
        paintPillButton(r, state_, b, ot::core::trW(L"Connect Spotify"), false, hov, prs, L"icons/16/spotify-link.svg");
    };

    mbBtn_ = add<ActionSlot>(ot::core::trW(L"Open music metadata catalog: MusicBrainz and ListenBrainz"));
    mbBtn_->onClick = [this] { choose("mb"); };
    mbBtn_->onPaint = [this](ot::gfx::Renderer& r, const Rect& b, bool hov, bool prs) {
        paintEditorialOption(r, state_, b, ot::core::trW(L"MusicBrainz / Open Catalog"),
                             ot::core::trW(L"Community metadata & ListenBrainz discovery"),
                             L"icons/16/album.svg", hov, prs);
    };

    localBtn_ = add<ActionSlot>(ot::core::trW(L"Pick folders of MP3, FLAC, M4A, or OGG files on this PC"));
    localBtn_->onClick = [this] { choose("local"); };
    localBtn_->onPaint = [this](ot::gfx::Renderer& r, const Rect& b, bool hov, bool prs) {
        paintEditorialOption(r, state_, b, ot::core::trW(L"Local Music Folders"),
                             ot::core::trW(L"Scan and play files stored on your computer"),
                             L"icons/16/folder.svg", hov, prs);
    };
}

void ConnectScreenOverlay::choose(std::string_view choice) {
    if (!applyConnectChoice(state_, choice)) return;
    if (auto* w = window()) w->removeOverlay(this);
}

void ConnectScreenOverlay::openLanguageMenu() {
    auto* w = window();
    if (!w) return;
    std::vector<MenuItem> items;
    MenuItem sys;
    sys.label = ot::core::trW(L"System");
    sys.checked = state_.languageCode.empty();
    sys.action = [this] {
        state_.languageCode.clear();
        state_.requestLanguageChange = true;
        invalidate();
    };
    items.push_back(std::move(sys));
    for (const auto& lang : ot::core::I18n::supported()) {
        MenuItem item;
        item.label = ot::core::toWide(lang.name);
        item.checked = state_.languageCode == lang.code;
        std::string code = lang.code;
        item.action = [this, code = std::move(code)] {
            state_.languageCode = code;
            state_.requestLanguageChange = true;
            invalidate();
        };
        items.push_back(std::move(item));
    }
    const Rect br = langBtn_->toWindow(langBtn_->rect());
    Menu::open(w, {br.left, br.bottom + 4.0f}, std::move(items));
}

bool ConnectScreenOverlay::onKeyDown(const KeyEvent& e) {
    // Keep onboarding open until a source is picked (match ShadeTube ConnectScreen),
    // but allow Tab/Shift+Tab navigation and Enter/Space activation via Window focus.
    if (e.vk == VK_ESCAPE) return true;
    return false;
}

void ConnectScreenOverlay::layout() {
    const float w = (std::max)(320.0f, rect().width() > 1.0f ? rect().width() : static_cast<float>(state_.windowWidth));
    const float h = (std::max)(320.0f, rect().height() > 1.0f ? rect().height() : static_cast<float>(state_.windowHeight));

    const float langW = 148.0f;
    const float langH = 30.0f;
    langBtn_->place({w - 32.0f - langW, 24.0f, w - 32.0f, 24.0f + langH});

    compact_ = w < 880.0f;
    showBrand_ = h >= 580.0f;

    if (compact_) {
        const float m = 28.0f;
        const float colW = (std::max)(280.0f, w - m * 2.0f);
        heroSize_ = w < 640.0f ? 34.0f : 42.0f;
        const float lineH = std::ceil(heroSize_ * 1.12f);
        float y = showBrand_ ? 86.0f : 62.0f;
        hero1_ = {m, y, m + colW, y + lineH};
        hero2_ = {m, y + lineH, m + colW, y + lineH * 2.0f};
        y += lineH * 2.0f + 12.0f;
        sub_ = {m, y, m + colW, y + 48.0f};
        y += 60.0f;
        stepsHead_ = {m, y, m + colW, y + 16.0f};
        y += 22.0f;
        for (int i = 0; i < 3; ++i) {
            stepRects_[i] = {m + 34.0f, y, m + colW, y + 28.0f};
            y += 32.0f;
        }
        y += 14.0f;
        ytmBtn_->place({m, y, m + colW, y + 42.0f});
        y += 50.0f;
        const float halfW = (colW - 10.0f) * 0.5f;
        ytmSignInBtn_->place({m, y, m + halfW, y + 36.0f});
        spotifyBtn_->place({m + halfW + 10.0f, y, m + colW, y + 36.0f});
        y += 46.0f;
        dividerRect_ = {m, y, m + colW, y + 1.0f};
        y += 12.0f;
        altHead_ = {m, y, m + colW, y + 16.0f};
        y += 22.0f;
        mbBtn_->place({m, y, m + colW, y + 48.0f});
        y += 56.0f;
        localBtn_->place({m, y, m + colW, y + 48.0f});
        return;
    }

    const float margin = std::clamp(w * 0.065f, 44.0f, 92.0f);
    const float gap = std::clamp(w * 0.055f, 44.0f, 84.0f);
    const float inner = (std::max)(360.0f, w - margin * 2.0f - gap);
    const float heroW = (std::min)(680.0f, std::floor(inner * 0.50f));
    const float colW = (std::min)(460.0f, inner - heroW);
    const float colX = w - margin - colW;

    heroSize_ = w >= 1280.0f ? 60.0f : (w >= 1040.0f ? 50.0f : 42.0f);
    const float lineH = std::ceil(heroSize_ * 1.12f);
    const float heroH = lineH * 2.0f + 22.0f + 62.0f;
    const float colH = 16.0f + 16.0f + (3 * 36.0f) + 26.0f + 44.0f + 10.0f + 36.0f + 18.0f + 16.0f + 10.0f + 50.0f + 8.0f + 50.0f;

    const float top = showBrand_ ? 96.0f : 40.0f;
    const float availH = (std::max)(colH, h - top - 32.0f);
    const float y0 = top + (std::max)(0.0f, std::floor((availH - (std::max)(heroH, colH)) * 0.5f));
    const float hy = y0 + std::floor(((std::max)(heroH, colH) - heroH) * 0.5f);

    hero1_ = {margin, hy, margin + heroW, hy + lineH};
    hero2_ = {margin, hy + lineH, margin + heroW, hy + lineH * 2.0f};
    sub_ = {margin, hy + lineH * 2.0f + 22.0f, margin + (std::min)(520.0f, heroW), hy + lineH * 2.0f + 92.0f};

    float y = y0;
    stepsHead_ = {colX, y, colX + colW, y + 16.0f};
    y += 30.0f;
    for (int i = 0; i < 3; ++i) {
        stepRects_[i] = {colX + 36.0f, y, colX + colW, y + 32.0f};
        y += 36.0f;
    }
    y += 22.0f;
    ytmBtn_->place({colX, y, colX + colW, y + 44.0f});
    y += 54.0f;
    const float halfW = (colW - 10.0f) * 0.5f;
    ytmSignInBtn_->place({colX, y, colX + halfW, y + 36.0f});
    spotifyBtn_->place({colX + halfW + 10.0f, y, colX + colW, y + 36.0f});
    y += 48.0f;
    dividerRect_ = {colX, y, colX + colW, y + 1.0f};
    y += 14.0f;
    altHead_ = {colX, y, colX + colW, y + 16.0f};
    y += 24.0f;
    mbBtn_->place({colX, y, colX + colW, y + 50.0f});
    y += 58.0f;
    localBtn_->place({colX, y, colX + colW, y + 50.0f});
}

void ConnectScreenOverlay::refreshTooltipsIfNeeded() {
    const std::string cur = ot::core::I18n::get().current();
    if (cur == lastLang_) return;
    lastLang_ = cur;
    if (langBtn_) langBtn_->setTooltip(ot::core::trW(L"Choose interface language"));
    if (ytmBtn_) ytmBtn_->setTooltip(ot::core::trW(L"Browse and stream with no account required"));
    if (ytmSignInBtn_) ytmSignInBtn_->setTooltip(ot::core::trW(L"Open YouTube Music sign-in & cookie settings"));
    if (spotifyBtn_) spotifyBtn_->setTooltip(ot::core::trW(L"Connect your Spotify account"));
    if (mbBtn_) mbBtn_->setTooltip(ot::core::trW(L"Open music metadata catalog: MusicBrainz and ListenBrainz"));
    if (localBtn_) localBtn_->setTooltip(ot::core::trW(L"Pick folders of MP3, FLAC, M4A, or OGG files on this PC"));
}

void ConnectScreenOverlay::paint(Canvas& c) {
    refreshTooltipsIfNeeded();
    ot::gfx::Renderer& r = c.renderer();
    const Rect full = rect();

    r.fillRect(full, state_.theme.bgBase, 0.0f);
    const std::array<std::pair<float, Color>, 2> glowStops{{
        {0.0f, state_.theme.accent.withAlpha(0.11f)},
        {1.0f, state_.theme.accent.withAlpha(0.0f)},
    }};
    r.fillLinearGradient(full, {full.left, full.bottom}, {full.right * 0.72f, full.top},
                         glowStops.data(), glowStops.size());

    // Brand header lockup.
    if (showBrand_) {
        const Rect iconRect{full.left + 36.0f, full.top + 26.0f, full.left + 64.0f, full.top + 54.0f};
        if (!r.drawEmbeddedImage(L"logo/omnitune-icon.png", iconRect, 1.0f)) {
            r.fillCircle(iconRect.left + 14.0f, iconRect.top + 14.0f, 13.0f, state_.theme.accent);
        }
        r.drawTextStyled(L"OmniTune", {full.left + 74.0f, full.top + 24.0f, full.left + 260.0f, full.top + 52.0f},
                         19.0f, state_.theme.fgPrimary, TextAlign::Left, 700, 0.0f, 0.0f, false, TextFont::Interface);
        r.drawText(ot::core::trW(L"NATIVE \u00B7 DIRECT2D \u00B7 NO ACCOUNT REQUIRED"),
                   {full.left + 36.0f, full.top + 60.0f, full.left + 440.0f, full.top + 76.0f},
                   9.5f, state_.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
    }

    // Hero copy (left column / top).
    r.drawTextStyled(ot::core::trW(L"Your music,"), hero1_, heroSize_, state_.theme.fgPrimary,
                     TextAlign::Left, 700, 0.0f, 0.0f, false, TextFont::Interface);
    r.drawTextStyled(ot::core::trW(L"your rules."), hero2_, heroSize_, state_.theme.fgPrimary,
                     TextAlign::Left, 300, 0.0f, 0.0f, false, TextFont::Interface);
    r.drawText(ot::core::trW(L"Songs, albums, podcasts, and artists come from open catalogs or your own folders. Audio stays fast, private, and on your machine."),
               sub_, 14.0f, state_.theme.fgSecondary, TextAlign::Left, false, true);

    // Right column: steps & divider.
    r.drawText(ot::core::trW(L"HOW IT WORKS"), stepsHead_, 9.5f, state_.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    static constexpr const wchar_t* kSteps[3] = {
        L"Pick a starting catalog or local music folders — you can switch anytime.",
        L"Likes, playlists, stats, and themes stay locally on this device.",
        L"Play immediately with studio EQ, synced lyrics, and zero clutter.",
    };
    for (int i = 0; i < 3; ++i) {
        const Rect& sr = stepRects_[i];
        const float cx = sr.left - 24.0f;
        const float cy = sr.top + 11.0f;
        r.strokeCircle(cx, cy, 10.5f, state_.theme.accent, 1.4f);
        r.drawText(std::to_wstring(i + 1), {cx - 10.0f, cy - 8.0f, cx + 10.0f, cy + 8.0f},
                   10.0f, state_.theme.accent, TextAlign::Center, true, false, TextFont::Monospace);
        r.drawText(ot::core::trW(kSteps[i]), sr, 12.0f, state_.theme.fgPrimary, TextAlign::Left, false, true);
    }

    r.fillRect(dividerRect_, state_.theme.hairlineSubtle, 0.0f);
    r.drawText(ot::core::trW(L"OR START WITH"), altHead_, 9.5f, state_.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);

    paintChildren(c);
}

} // namespace detail
} // namespace ot::ui
