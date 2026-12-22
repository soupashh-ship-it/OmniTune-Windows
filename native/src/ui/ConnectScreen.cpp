#include "ui/ConnectScreen.h"

#include "core/I18n.h"
#include "core/Util.h"
#include "gfx/Renderer.h"
#include "ui/Canvas.h"
#include "ui/Controls.h"
#include "ui/Popups.h"
#include "ui/ShellInternal.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <array>
#include <cmath>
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

namespace {

gfx::TextOptions wrapOpts(int maxLines) {
    gfx::TextOptions o;
    o.wrap = true;
    o.ellipsis = false;
    o.maxLines = maxLines;
    return o;
}

std::wstring currentLanguageLabel(const ShellState& state) {
    if (state.languageCode.empty()) return ot::core::trW(L"System");
    for (const auto& lang : ot::core::I18n::supported()) {
        if (lang.code == state.languageCode) return ot::core::toWide(lang.name);
    }
    return L"English";
}

Rect makeRect(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }

} // namespace

ConnectScreenOverlay::ConnectScreenOverlay(ShellState& state)
    : state_(state),
      brand_(L"OmniTune", gfx::type::body.withSize(20.0f).withWeight(700)),
      tag_(L"NATIVE \u00B7 DIRECT2D \u00B7 NO ACCOUNT REQUIRED", gfx::type::monoLabel),
      title1_(L"Your music,", gfx::type::displayL),
      title2_(L"your rules.", gfx::type::displayL.withWeight(300)),
      subtitle_(L"", gfx::type::bodyL),
      stepsHead_(L"HOW IT WORKS", gfx::type::monoLabel),
      altHead_(L"", gfx::type::caption) {
    focusable = false;
    hitTestVisible = true;

    subtitle_.setOptions(wrapOpts(4));
    for (auto& step : steps_) {
        step.setStyle(gfx::type::body);
        step.setOptions(wrapOpts(3));
    }

    langBtn_ = add<Button>(ButtonKind::Secondary, currentLanguageLabel(state_));
    langBtn_->setDropdown(true);
    langBtn_->onClick = [this] { openLanguageMenu(); };

    ytmBtn_ = add<Button>(ButtonKind::Primary, ot::core::trW(L"Start with YouTube Music"), "play");
    ytmBtn_->onClick = [this] { choose("ytm"); };

    ytmSignInBtn_ = add<Button>(ButtonKind::Ghost, ot::core::trW(L"Sign in to YouTube Music"));
    ytmSignInBtn_->onClick = [this] { choose("ytm-signin"); };

    spotifyBtn_ = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Connect Spotify"), "spotify-link");
    spotifyBtn_->onClick = [this] { choose("spotify"); };

    mbBtn_ = add<Button>(ButtonKind::Ghost, ot::core::trW(L"Explore with MusicBrainz"));
    mbBtn_->onClick = [this] { choose("mb"); };

    localBtn_ = add<Button>(ButtonKind::Ghost, ot::core::trW(L"Local music folders"));
    localBtn_->onClick = [this] { choose("local"); };

    refreshLocaleIfNeeded();
}

void ConnectScreenOverlay::choose(std::string_view choice) {
    if (!applyConnectChoice(state_, choice)) return;
    if (auto* w = window()) w->removeOverlay(this);
}

void ConnectScreenOverlay::openLanguageMenu() {
    auto* w = window();
    if (!w) return;
    auto weak = weakSelf();
    std::vector<MenuItem> items;
    MenuItem sys;
    sys.label = ot::core::trW(L"System");
    sys.checked = state_.languageCode.empty();
    sys.action = [weak] {
        auto token = weak.lock();
        if (!token || !*token) return;
        auto* self = static_cast<ConnectScreenOverlay*>(*token);
        self->state_.languageCode.clear();
        self->state_.requestLanguageChange = true;
        self->refreshLocaleIfNeeded();
        self->layout();
        self->invalidate();
    };
    items.push_back(std::move(sys));
    for (const auto& lang : ot::core::I18n::supported()) {
        MenuItem item;
        item.label = ot::core::toWide(lang.name);
        item.checked = state_.languageCode == lang.code;
        std::string code = lang.code;
        item.action = [weak, code = std::move(code)] {
            auto token = weak.lock();
            if (!token || !*token) return;
            auto* self = static_cast<ConnectScreenOverlay*>(*token);
            self->state_.languageCode = code;
            self->state_.requestLanguageChange = true;
            self->refreshLocaleIfNeeded();
            self->layout();
            self->invalidate();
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

void ConnectScreenOverlay::refreshLocaleIfNeeded() {
    const std::string cur = ot::core::I18n::get().current();
    if (cur == lastLang_ && state_.languageCode == lastStateLangCode_ && !subtitle_.empty()) return;
    lastLang_ = cur;
    lastStateLangCode_ = state_.languageCode;

    tag_.setText(ot::core::trW(L"NATIVE \u00B7 DIRECT2D \u00B7 NO ACCOUNT REQUIRED"));
    title1_.setText(ot::core::trW(L"Your music,"));
    title2_.setText(ot::core::trW(L"your rules."));
    subtitle_.setText(ot::core::trW(
        L"Songs, albums, podcasts, and artists come from open catalogs or your own folders. Audio stays fast, private, and on your machine."));
    stepsHead_.setText(ot::core::trW(L"HOW IT WORKS"));
    steps_[0].setText(ot::core::trW(L"Pick a starting catalog or local music folders — you can switch anytime."));
    steps_[1].setText(ot::core::trW(L"Likes, playlists, stats, and themes stay locally on this device."));
    steps_[2].setText(ot::core::trW(L"Play immediately with studio EQ, synced lyrics, and zero clutter."));
    altHead_.setText(ot::core::trW(L"Or connect an account or library"));

    if (langBtn_) {
        langBtn_->setLabel(currentLanguageLabel(state_));
        langBtn_->setTooltip(ot::core::trW(L"Choose interface language"));
    }
    if (ytmBtn_) {
        ytmBtn_->setLabel(ot::core::trW(L"Start with YouTube Music"));
        ytmBtn_->setTooltip(ot::core::trW(L"Browse and stream with no account required"));
    }
    if (ytmSignInBtn_) {
        ytmSignInBtn_->setLabel(ot::core::trW(L"Sign in to YouTube Music"));
        ytmSignInBtn_->setTooltip(ot::core::trW(L"Open YouTube Music sign-in & cookie settings"));
    }
    if (spotifyBtn_) {
        spotifyBtn_->setLabel(ot::core::trW(L"Connect Spotify"));
        spotifyBtn_->setTooltip(ot::core::trW(L"Connect your Spotify account"));
    }
    if (mbBtn_) {
        mbBtn_->setLabel(ot::core::trW(L"Explore with MusicBrainz"));
        mbBtn_->setTooltip(ot::core::trW(L"Open music metadata catalog: MusicBrainz and ListenBrainz"));
    }
    if (localBtn_) {
        localBtn_->setLabel(ot::core::trW(L"Local music folders"));
        localBtn_->setTooltip(ot::core::trW(L"Pick folders of MP3, FLAC, M4A, or OGG files on this PC"));
    }
}

void ConnectScreenOverlay::layout() {
    refreshLocaleIfNeeded();

    const float w = (std::max)(320.0f, rect().width() > 1.0f ? rect().width() : static_cast<float>(state_.windowWidth));
    const float h = (std::max)(320.0f, rect().height() > 1.0f ? rect().height() : static_cast<float>(state_.windowHeight));

    const float langW = std::clamp(langBtn_->naturalWidth(), 108.0f, 200.0f);
    const float langH = 32.0f;
    langBtn_->setRect(makeRect(w - 36.0f - langW, 28.0f, langW, langH));

    compact_ = w < 880.0f;
    const float connectH = metrics::pillH + 8.0f;

    if (compact_) {
        const float m = 24.0f;
        const float colW = (std::max)(260.0f, w - m * 2.0f);
        showBrand_ = false;
        for (const float size : {48.0f, 40.0f, 36.0f, 32.0f}) {
            heroSize_ = size;
            title1_.setStyle(gfx::type::displayL.withSize(size));
            title2_.setStyle(gfx::type::displayL.withSize(size).withWeight(300));
            if ((std::max)(title1_.measure().w, title2_.measure().w) <= colW) break;
        }
        const float lineH = std::ceil(heroSize_ * 1.12f);
        const float subH = std::ceil(subtitle_.measure(colW).h);
        float stepH[3]{};
        float stepsH = 0.0f;
        for (int i = 0; i < 3; ++i) {
            stepH[i] = (std::max)(24.0f, std::ceil(steps_[i].measure(colW - 40.0f).h));
            stepsH += stepH[i] + (i < 2 ? 14.0f : 0.0f);
        }
        const float total = lineH * 2.0f + 16.0f + subH + 32.0f + 34.0f + stepsH + 24.0f + connectH + 6.0f +
                            metrics::ghostH + 18.0f + 16.0f + 10.0f + metrics::pillH + 6.0f + metrics::ghostH * 2.0f;
        float y = (std::max)(72.0f, std::floor((h - total) * 0.5f));
        hero1_ = makeRect(m - 2.0f, y, colW + 4.0f, lineH);
        hero2_ = makeRect(m - 2.0f, y + lineH, colW + 4.0f, lineH);
        y += lineH * 2.0f + 16.0f;
        sub_ = makeRect(m, y, colW, subH + 2.0f);
        y += subH + 32.0f;
        stepsHeadR_ = makeRect(m, y, colW, 16.0f);
        y += 34.0f;
        for (int i = 0; i < 3; ++i) {
            stepRects_[i] = makeRect(m + 40.0f, y, colW - 40.0f, stepH[i] + 2.0f);
            y += stepH[i] + 14.0f;
        }
        y += 24.0f;
        ytmBtn_->setRect(makeRect(m, y, colW, connectH));
        y += connectH + 6.0f;
        ytmSignInBtn_->setRect(makeRect(m, y, colW, metrics::ghostH));
        y += metrics::ghostH + 18.0f;
        altHeadR_ = makeRect(m, y, colW, 16.0f);
        y += 26.0f;
        spotifyBtn_->setRect(makeRect(m, y, colW, metrics::pillH));
        y += metrics::pillH + 6.0f;
        mbBtn_->setRect(makeRect(m, y, colW, metrics::ghostH));
        y += metrics::ghostH + 2.0f;
        localBtn_->setRect(makeRect(m, y, colW, metrics::ghostH));
        return;
    }

    // Two-column editorial layout matching ShadeTube's ConnectScreen proportions.
    const float margin = std::clamp(w * 0.065f, 40.0f, 96.0f);
    const float gap = std::clamp(w * 0.05f, 40.0f, 80.0f);
    const float inner = (std::max)(320.0f, w - margin * 2.0f - gap);
    const float heroW = (std::min)(760.0f, std::floor(inner * 0.55f));
    const float colW = (std::min)(440.0f, inner - heroW);
    const float colX = w - margin - colW;
    const float hx = margin;

    for (const float size : {64.0f, 56.0f, 48.0f, 40.0f, 36.0f}) {
        heroSize_ = size;
        title1_.setStyle(gfx::type::displayL.withSize(size));
        title2_.setStyle(gfx::type::displayL.withSize(size).withWeight(300));
        if ((std::max)(title1_.measure().w, title2_.measure().w) <= heroW) break;
    }
    const float lineH = std::ceil(heroSize_ * 1.12f);
    const float subMaxW = (std::min)(540.0f, heroW);
    const float subH = std::ceil(subtitle_.measure(subMaxW).h);
    const float heroH = lineH * 2.0f + 22.0f + subH;

    float stepsH = 0.0f;
    float stepH[3]{};
    for (int i = 0; i < 3; ++i) {
        stepH[i] = (std::max)(24.0f, std::ceil(steps_[i].measure(colW - 40.0f).h));
        stepsH += stepH[i] + (i < 2 ? 14.0f : 0.0f);
    }

    const float btnW = (std::min)((std::max)({ytmBtn_->naturalWidth(), spotifyBtn_->naturalWidth(), 220.0f}), colW);
    const float signInW = (std::min)(ytmSignInBtn_->naturalWidth(), colW);
    const bool signInBeside = btnW + 8.0f + signInW <= colW;

    const float mbW = (std::min)(mbBtn_->naturalWidth(), colW);
    const float localW = (std::min)(localBtn_->naturalWidth(), colW);
    const bool linksBeside = mbW + 4.0f + localW <= colW + 12.0f;

    const float primaryBlockH = connectH + (signInBeside ? 0.0f : (4.0f + metrics::ghostH));
    const float linksBlockH = linksBeside ? metrics::ghostH : (metrics::ghostH * 2.0f + 2.0f);
    const float colH = 16.0f + 18.0f + stepsH + 36.0f + primaryBlockH + 22.0f + 16.0f + 10.0f + metrics::pillH +
                       8.0f + linksBlockH;

    showBrand_ = h >= 110.0f + (std::max)(heroH, colH) + 32.0f;
    const float top = showBrand_ ? 110.0f : 28.0f;
    const float bottom = h - 28.0f;
    const float y0 = (std::max)(top, std::floor(top + (bottom - top - (std::max)(heroH, colH)) * 0.5f));
    const float hy = (std::max)(top, std::floor(y0 + ((std::max)(heroH, colH) - heroH) * 0.5f));

    hero1_ = makeRect(hx - 3.0f, hy, heroW + 6.0f, lineH);
    hero2_ = makeRect(hx - 3.0f, hy + lineH, heroW + 6.0f, lineH);
    sub_ = makeRect(hx, hy + lineH * 2.0f + 22.0f, subMaxW, subH + 2.0f);

    float y = y0;
    stepsHeadR_ = makeRect(colX, y, colW, 16.0f);
    y += 16.0f + 18.0f;
    for (int i = 0; i < 3; ++i) {
        stepRects_[i] = makeRect(colX + 40.0f, y, colW - 40.0f, stepH[i] + 2.0f);
        y += stepH[i] + 14.0f;
    }
    y += 36.0f - 14.0f;

    ytmBtn_->setRect(makeRect(colX, y, btnW, connectH));
    if (signInBeside) {
        ytmSignInBtn_->setRect(makeRect(colX + btnW + 8.0f,
                                        y + std::round((connectH - metrics::ghostH) * 0.5f),
                                        signInW, metrics::ghostH));
        y += connectH + 22.0f;
    } else {
        y += connectH + 4.0f;
        ytmSignInBtn_->setRect(makeRect(colX - 12.0f, y, signInW, metrics::ghostH));
        y += metrics::ghostH + 18.0f;
    }

    altHeadR_ = makeRect(colX, y, colW, 16.0f);
    y += 16.0f + 10.0f;
    spotifyBtn_->setRect(makeRect(colX, y, btnW, metrics::pillH));
    y += metrics::pillH + 8.0f;

    if (linksBeside) {
        mbBtn_->setRect(makeRect(colX - 12.0f, y, mbW, metrics::ghostH));
        localBtn_->setRect(makeRect(colX - 12.0f + mbW + 4.0f, y, localW, metrics::ghostH));
    } else {
        mbBtn_->setRect(makeRect(colX - 12.0f, y, mbW, metrics::ghostH));
        y += metrics::ghostH + 2.0f;
        localBtn_->setRect(makeRect(colX - 12.0f, y, localW, metrics::ghostH));
    }
}

void ConnectScreenOverlay::paint(Canvas& c) {
    refreshLocaleIfNeeded();
    ot::gfx::Renderer& r = c.renderer();
    const auto& col = colors();
    const auto& acc = accent();
    const Rect full = rect();

    r.fillRect(full, col.bgBase, 0.0f);
    const std::array<std::pair<float, Color>, 2> glowStops{{
        {0.0f, acc.base.withAlpha(0.10f)},
        {1.0f, acc.base.withAlpha(0.0f)},
    }};
    r.fillLinearGradient(full, {full.left, full.bottom}, {full.right * 0.68f, full.top},
                         glowStops.data(), glowStops.size());

    // Brand lockup, top-left (hidden on short windows).
    if (showBrand_) {
        const Rect iconRect = makeRect(full.left + 40.0f, full.top + 32.0f, 26.0f, 26.0f);
        if (!r.drawEmbeddedImage(L"logo/omnitune-icon.png", iconRect, 1.0f)) {
            c.fillCircle({iconRect.left + 13.0f, iconRect.top + 13.0f}, 12.5f, acc.base);
        }
        c.text(brand_, makeRect(full.left + 76.0f, full.top + 30.0f, 260.0f, 30.0f), col.fgPrimary, gfx::VAlign::Center);
        c.text(tag_, makeRect(full.left + 40.0f, full.top + 68.0f, 440.0f, 16.0f), col.fgTertiary);
    }

    // Hero, left.
    c.text(title1_, hero1_, col.fgPrimary);
    c.text(title2_, hero2_, col.fgPrimary);
    c.text(subtitle_, sub_, col.fgSecondary);

    // Steps & secondary caption, right column.
    c.text(stepsHead_, stepsHeadR_, col.fgTertiary);
    for (int i = 0; i < 3; ++i) {
        const Rect& sr = stepRects_[i];
        const float cx = sr.left - 26.0f;
        const float cy = sr.top + 11.0f;
        c.strokeCircle({cx, cy}, 11.5f, acc.base, 1.5f);
        c.text(std::to_wstring(i + 1), gfx::type::monoLabel.withSize(11.0f),
               makeRect(cx - 11.0f, cy - 11.0f, 22.0f, 22.0f),
               acc.base, gfx::VAlign::Center, gfx::TextAlign::Center);
        c.text(steps_[i], sr, col.fgPrimary);
    }

    c.text(altHead_, altHeadR_, col.fgTertiary);

    paintChildren(c);
}

} // namespace detail
} // namespace ot::ui
