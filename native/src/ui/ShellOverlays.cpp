#include "ui/ShellOverlays.h"
#include "core/I18n.h"
#include "ui/ConnectScreen.h"
#include "core/ShareCard.h"
#include "app/Shortcuts.h"

#include "ui/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Popups.h"
#include "ui/ShellInternal.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"
#include "core/MatchOverrides.h"
#include "core/Util.h"
#include "lyrics/LyricsCache.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <functional>
#include <memory>
#include <vector>

namespace ot::ui::detail {

namespace {

// Focusable, activatable clickable control inside an overlay modal (proper press-capture + release cancel).
class ModalSlot final : public Widget {
public:
    using PaintFn = std::function<void(ot::gfx::Renderer&, const Rect&, bool hovered, bool pressed)>;

    explicit ModalSlot(std::wstring tip = {}) {
        focusable = true;
        if (!tip.empty()) setTooltip(std::move(tip));
    }

    std::function<void()> onClick;
    PaintFn onPaint;
    FocusShape shape = FocusShape::Rect;

    void place(const Rect& r, bool vis = true) {
        if (visible() != vis) setVisible(vis);
        if (vis) setRect(r);
    }

    void paint(Canvas& c) override {
        if (onPaint) onPaint(c.renderer(), rect(), hovered(), pressed());
    }

    bool onMouseDown(const MouseEvent& e) override {
        if (!enabled() || e.button != MouseButton::Left) return false;
        hover_.to(1, motion::microMs(motion::fast));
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
        hover_.to(1, motion::microMs(motion::fast));
        invalidate();
    }

    void onMouseLeave() override {
        hover_.to(0, motion::microMs(motion::fast));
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
    FocusShape focusShape() const override { return shape; }

private:
    Anim hover_;
};

class ModalPanelOverlay : public Widget, public OverlayLayer {
public:
    explicit ModalPanelOverlay(ShellState& state) : state_(state) {
        focusable = false;
        hitTestVisible = true;
    }

    ~ModalPanelOverlay() override { material_.release(); }

    void closeFromUi() {
        if (closing_) return;
        closing_ = true;
        material_.release();
        onClosing();
        if (auto* w = window()) w->removeOverlay(this);
    }

    void prepareBackdrop(Canvas& c, Window& w) override {
        if (panel_.width() >= 48.0f && panel_.height() >= 48.0f) {
            material_.capture(c, w, panel_, overlay::surfaceColor(overlay::Elevation::Dialog));
        } else {
            material_.release();
        }
    }

    void paint(Canvas& c) override {
        layout();
        ot::gfx::Renderer& r = c.renderer();
        const Rect full = rect();
        r.fillRect(full, state_.theme.scrim, 0.0f);
        paintOverlaySurface(c, panel_, overlay::Elevation::Dialog, &material_);
        paintPanelContent(r);
        paintChildren(c);
    }

    bool onMouseDown(const MouseEvent& e) override {
        scrimPress_ = !panel_.contains(e.windowPos);
        return true;
    }

    void onMouseUp(const MouseEvent& e) override {
        const bool close = scrimPress_ && !panel_.contains(e.windowPos);
        scrimPress_ = false;
        if (close) closeFromUi();
    }

    bool onWheel(float, float, const MouseEvent&) override { return true; }

    bool onKeyDown(const KeyEvent& e) override {
        if (e.vk == VK_ESCAPE && !e.ctrl && !e.alt) {
            closeFromUi();
            return true;
        }
        return false;
    }

    virtual void syncFromState() {}

protected:
    void syncLayoutKey(uint64_t key) {
        if (layoutKeyValid_ && layoutKey_ == key) return;
        layoutKeyValid_ = true;
        layoutKey_ = key;
        requestLayout();
    }

    virtual void onClosing() {}
    virtual void paintPanelContent(ot::gfx::Renderer& r) = 0;

    ShellState& state_;
    Rect panel_{};
    Acrylic material_;
    bool closing_ = false;
    bool scrimPress_ = false;
    bool layoutKeyValid_ = false;
    uint64_t layoutKey_ = 0;
};

class ShortcutSheetOverlay final : public ModalPanelOverlay {
public:
    explicit ShortcutSheetOverlay(ShellState& state) : ModalPanelOverlay(state) {
        close_ = add<ModalSlot>(ot::core::trW(L"Close shortcuts"));
        close_->onClick = [this] { closeFromUi(); };
    }
    bool coversWindow() const override { return true; }
    void layout() override {
        const auto r = rect();
        const float w = (std::min)(1060.f, (std::max)(1.f, r.width()-32));
        const float h = (std::min)(580.f, (std::max)(1.f, r.height()-32));
        panel_ = {(r.width()-w)/2, (r.height()-h)/2, (r.width()+w)/2, (r.height()+h)/2};
        close_->place({panel_.right-96, panel_.top+12, panel_.right-20, panel_.top+42});
    }
protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        using namespace ot::app::shortcuts;
        r.drawText(ot::core::trW(L"Keyboard shortcuts"), {panel_.left+24, panel_.top+11, panel_.right-116, panel_.top+43},
                   21, state_.theme.fgPrimary, TextAlign::Left, true);
        const Rect cb{panel_.right-96, panel_.top+12, panel_.right-20, panel_.top+42};
        r.fillRect(cb, state_.theme.bgRaised, 15.f);
        r.strokeRect(cb, state_.theme.hairlineStrong, 1.f, 15.f);
        r.drawText(ot::core::trW(L"Close"), {cb.left, cb.top + 7.5f, cb.right, cb.bottom}, 11.5f, state_.theme.fgPrimary, TextAlign::Center, true);
        r.fillRect({panel_.left+24, panel_.top+51, panel_.right-24, panel_.top+52}, state_.theme.hairlineStrong);
        std::vector<const Action*> list;
        for (auto cat : {Category::Playback, Category::Navigation, Category::View})
            for (const auto& a : actions()) if (a.category == cat) list.push_back(&a);
        const size_t perCol = (list.size()+2)/3;
        constexpr float kColGap = 28.f;
        const float cw = (panel_.width()-48.f-kColGap*2.f)/3.f;
        const float rowH = (std::min)(23.f, (panel_.height()-78.f)/(float)(perCol+2));
        for (size_t col=0; col<3; ++col) {
            float y=panel_.top+62.f;
            const float x=panel_.left+24.f+col*(cw+kColGap);
            const size_t end=(std::min)(list.size(), (col+1)*perCol);
            for (size_t i=col*perCol; i<end; ++i) {
                if (i==col*perCol || list[i]->category != list[i-1]->category) {
                    r.drawText(categoryName(list[i]->category), {x,y,x+cw,y+rowH}, 10,
                               state_.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
                    y+=rowH;
                }
                auto key=display(binding(state_.shortcutOverrides, list[i]->id, false));
                if (key.empty()) key=L"\u2014";
                const float kw=(std::min)(cw*0.44f, (std::max)(28.f, 12.f+key.size()*6.f));
                const Rect badge{x+cw-kw,y+2,x+cw,y+rowH-2};
                r.fillRect(badge,state_.theme.bgElevated,radii().badge);
                r.strokeRect(badge,state_.theme.hairlineStrong,1,radii().badge);
                r.drawText(key,badge,9.5f,state_.theme.fgSecondary,TextAlign::Center,false,false,TextFont::Monospace);
                r.drawText(list[i]->name(),{x,y,x+cw-kw-8.f,y+rowH},11,state_.theme.fgPrimary);
                y+=rowH;
            }
        }
    }
private:
    ModalSlot* close_ = nullptr;
};

class CastPickerOverlay final : public ModalPanelOverlay {
public:
    explicit CastPickerOverlay(ShellState& state) : ModalPanelOverlay(state) {
        scanBtn_ = add<ModalSlot>();
        scanBtn_->onClick = [this] { state_.requestCastDiscover = true; };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
        for (int i = 0; i < 4; ++i) {
            rows_[i] = add<ModalSlot>();
            rows_[i]->onClick = [this, i] {
                if (static_cast<std::size_t>(i) >= state_.castDevices.size()) return;
                if (state_.castDevices[static_cast<std::size_t>(i)].active) state_.requestCastDisconnect = true;
                else state_.requestCastConnectId = state_.castDevices[static_cast<std::size_t>(i)].id;
            };
        }
        ppBtn_ = add<ModalSlot>();
        ppBtn_->onClick = [this] { state_.requestCastTogglePause = true; };
        volDownBtn_ = add<ModalSlot>();
        volDownBtn_->onClick = [this] { state_.requestCastVolumeDelta -= 10; };
        volUpBtn_ = add<ModalSlot>();
        volUpBtn_->onClick = [this] { state_.requestCastVolumeDelta += 10; };
        discBtn_ = add<ModalSlot>();
        discBtn_->onClick = [this] { state_.requestCastDisconnect = true; };
    }

    void syncFromState() override {
        syncLayoutKey((state_.castConnected ? 1ULL : 0ULL) << 32 |
                      static_cast<uint64_t>((std::min<std::size_t>)(4, state_.castDevices.size())));
    }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        panel_ = castPickerPanelRect(ww, wh);
        scanBtn_->place(castPickerScanRect(panel_));
        closeBtn_->place(castPickerCloseRect(panel_));
        const std::size_t maxShow = (std::min<std::size_t>)(4, state_.castDevices.size());
        for (std::size_t i = 0; i < 4; ++i) {
            rows_[i]->place(castPickerDeviceRowRect(panel_, static_cast<int>(i)), i < maxShow);
        }
        const bool conn = state_.castConnected;
        ppBtn_->place(castPickerPlayPauseRect(panel_), conn);
        volDownBtn_->place(castPickerVolDownRect(panel_), conn);
        volUpBtn_->place(castPickerVolUpRect(panel_), conn);
        discBtn_->place(castPickerDisconnectRect(panel_), conn);
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        r.drawText(ot::core::trW(L"Cast to device"), {panel_.left + 20.0f, panel_.top + 18.0f, panel_.right - 210.0f, panel_.top + 46.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        const Rect scanBtn = castPickerScanRect(panel_);
        paintControlSurface(r, state_, scanBtn, 8.0f, false, false, false);
        paintButtonLabel(r, state_.castDiscovering ? ot::core::trW(L"Scanning...") : ot::core::trW(L"Scan LAN"), scanBtn, 11.0f, state_.theme.fgPrimary, true);

        const Rect closeBtn = castPickerCloseRect(panel_);
        paintControlSurface(r, state_, closeBtn, 8.0f, false, true, false);
        paintButtonLabel(r, ot::core::trW(L"Close"), closeBtn, 11.0f, state_.theme.onAccent, true);

        const std::wstring sub = state_.castConnected
                                     ? (L"Active: " + state_.castActiveDeviceName + L" (" + state_.castActiveKind + L")")
                                     : (state_.castDiscovering ? L"Searching Chromecast, Sonos, and DLNA speakers on your LAN..."
                                                               : L"Pick a Chromecast, Sonos, or DLNA renderer");
        r.drawText(sub, {panel_.left + 20.0f, panel_.top + 52.0f, panel_.right - 20.0f, panel_.top + 76.0f}, 11.5f,
                   state_.theme.fgSecondary);

        const std::size_t maxShow = (std::min<std::size_t>)(4, state_.castDevices.size());
        for (std::size_t i = 0; i < maxShow; ++i) {
            const auto& dev = state_.castDevices[i];
            const Rect row = castPickerDeviceRowRect(panel_, static_cast<int>(i));
            r.fillRect(row, dev.active ? state_.theme.accent.withAlpha(0.16f) : state_.theme.bgRaised, radii().surface);
            r.strokeRect(row, dev.active ? state_.theme.accent : state_.theme.hairlineSubtle, 1.0f, radii().surface);
            r.drawText(dev.name, {row.left + 12.0f, row.top + 7.0f, row.right - 108.0f, row.top + 28.0f}, 13.0f,
                       state_.theme.fgPrimary, TextAlign::Left, true);
            const std::wstring meta = std::wstring(dev.kind.begin(), dev.kind.end()) + L"  \u2022  " + dev.address;
            r.drawText(meta, {row.left + 12.0f, row.top + 30.0f, row.right - 108.0f, row.bottom - 6.0f}, 10.5f,
                       state_.theme.fgTertiary);
            r.drawText(dev.active ? L"CONNECTED" : L"CONNECT",
                       {row.right - 104.0f, row.top + 18.0f, row.right - 12.0f, row.bottom - 10.0f}, 10.0f,
                       dev.active ? state_.theme.accent : state_.theme.fgSecondary, TextAlign::Right, true, false,
                       TextFont::Monospace);
        }
        if (state_.castDevices.empty() && !state_.castDiscovering) {
            const Rect localRow{panel_.left + 20.0f, panel_.top + 96.0f, panel_.right - 20.0f, panel_.top + 150.0f};
            r.fillRect(localRow, state_.theme.accent.withAlpha(0.14f), radii().surface);
            r.strokeRect(localRow, state_.theme.accent.withAlpha(0.65f), 1.0f, radii().surface);
            r.drawText(ot::core::trW(L"This computer"), {localRow.left + 14.0f, localRow.top + 8.0f, localRow.right - 108.0f, localRow.top + 28.0f},
                       13.0f, state_.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(ot::core::trW(L"System default audio output"), {localRow.left + 14.0f, localRow.top + 28.0f, localRow.right - 108.0f, localRow.bottom - 6.0f},
                       11.0f, state_.theme.fgSecondary);
            r.drawText(L"ACTIVE", {localRow.right - 96.0f, localRow.top + 18.0f, localRow.right - 14.0f, localRow.bottom - 10.0f},
                       10.0f, state_.theme.accent, TextAlign::Right, true, false, TextFont::Monospace);
            r.drawText(ot::core::trW(L"No Chromecast, Sonos, or DLNA speakers discovered on local adapters yet."),
                       {panel_.left + 20.0f, panel_.top + 178.0f, panel_.right - 20.0f, panel_.top + 214.0f}, 12.0f,
                       state_.theme.fgTertiary, TextAlign::Center);
        }

        if (state_.castConnected) {
            const Rect pp = castPickerPlayPauseRect(panel_);
            r.fillRect(pp, state_.theme.accent, pp.height() * 0.5f);
            paintButtonLabel(r, state_.castPlaying ? ot::core::trW(L"Pause") : ot::core::trW(L"Play"), pp, 11.5f, state_.theme.bgBase, true);

            const Rect vd = castPickerVolDownRect(panel_);
            r.fillRect(vd, state_.theme.bgElevated, vd.height() * 0.5f);
            r.strokeRect(vd, state_.theme.hairlineDefault, 1.0f, vd.height() * 0.5f);
            paintButtonLabel(r, ot::core::trW(L"Vol -"), vd, 11.0f, state_.theme.fgSecondary, true);

            const Rect vu = castPickerVolUpRect(panel_);
            r.fillRect(vu, state_.theme.bgElevated, vu.height() * 0.5f);
            r.strokeRect(vu, state_.theme.hairlineDefault, 1.0f, vu.height() * 0.5f);
            paintButtonLabel(r, ot::core::trW(L"Vol +"), vu, 11.0f, state_.theme.fgSecondary, true);

            const std::wstring volText = std::to_wstring(state_.castVolumePercent) + L"%  " + state_.castStateText;
            r.drawText(volText, {vu.right + 10.0f, panel_.bottom - 44.0f, panel_.right - 128.0f, panel_.bottom - 20.0f},
                       11.0f, state_.theme.fgSecondary, TextAlign::Left, false, false, TextFont::Monospace);

            const Rect dc = castPickerDisconnectRect(panel_);
            r.fillRect(dc, state_.theme.bgElevated, dc.height() * 0.5f);
            r.strokeRect(dc, state_.theme.hairlineDefault, 1.0f, dc.height() * 0.5f);
            paintButtonLabel(r, ot::core::trW(L"Disconnect"), dc, 11.0f, state_.theme.fgPrimary, true);
        }
    }

private:
    ModalSlot* scanBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
    ModalSlot* rows_[4]{};
    ModalSlot* ppBtn_ = nullptr;
    ModalSlot* volDownBtn_ = nullptr;
    ModalSlot* volUpBtn_ = nullptr;
    ModalSlot* discBtn_ = nullptr;
};

class RemoteQrOverlay final : public ModalPanelOverlay {
public:
    explicit RemoteQrOverlay(ShellState& state) : ModalPanelOverlay(state) {
        rotateBtn_ = add<ModalSlot>();
        rotateBtn_->onClick = [this] { state_.requestRemoteRotateSecret = true; };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
    }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        panel_ = remoteQrPanelRect(ww, wh);
        rotateBtn_->place(remoteQrRotateRect(panel_));
        closeBtn_->place(remoteQrCloseRect(panel_));
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        ensureRemoteQrMatrix(state_);
        r.drawText(ot::core::trW(L"Pair your phone"), {panel_.left + 20.0f, panel_.top + 18.0f, panel_.right - 20.0f, panel_.top + 46.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(ot::core::trW(L"Scan with your phone's camera on the same Wi-Fi, or enter the code below."),
                   {panel_.left + 20.0f, panel_.top + 48.0f, panel_.right - 20.0f, panel_.top + 74.0f}, 11.5f,
                   state_.theme.fgSecondary);

        const float boxSide = 256.0f;
        const float boxLeft = panel_.left + (panel_.width() - boxSide) * 0.5f;
        const float boxTop = panel_.top + 86.0f;
        const Rect qrCard{boxLeft, boxTop, boxLeft + boxSide, boxTop + boxSide};
        r.fillRect(qrCard, Color{0.99f, 0.99f, 0.99f, 1.0f}, radii().surface);
        r.strokeRect(qrCard, state_.theme.hairlineDefault, 1.0f, radii().surface);

        if (!state_.remoteQrMatrix.empty()) {
            const int sz = state_.remoteQrMatrix.size;
            constexpr int kQuiet = 4;
            const float cell = std::floor((boxSide - 16.0f) / static_cast<float>(sz + 2 * kQuiet));
            const float gridSide = cell * static_cast<float>(sz);
            const float originX = std::floor(qrCard.left + (boxSide - gridSide) * 0.5f);
            const float originY = std::floor(qrCard.top + (boxSide - gridSide) * 0.5f);
            const Color darkModule{0.05f, 0.06f, 0.08f, 1.0f};
            for (int y = 0; y < sz; ++y) {
                for (int x = 0; x < sz; ++x) {
                    if (!state_.remoteQrMatrix.at(x, y)) continue;
                    const float rx = originX + static_cast<float>(x) * cell;
                    const float ry = originY + static_cast<float>(y) * cell;
                    r.fillRect({rx, ry, rx + cell, ry + cell}, darkModule, 0.0f);
                }
            }
        } else {
            r.drawText(!state_.remoteError.empty() ? state_.remoteError
                                                   : ot::core::trW(L"Enable Phone remote server in Settings to generate the LAN QR code."),
                       {qrCard.left + 16.0f, qrCard.top + 96.0f, qrCard.right - 16.0f, qrCard.bottom - 16.0f}, 12.0f,
                       Color{0.25f, 0.27f, 0.30f, 1.0f}, TextAlign::Center);
        }

        const std::wstring urlText = state_.remoteUrl.empty() ? L"Not listening" : state_.remoteUrl;
        r.drawText(urlText, {panel_.left + 20.0f, boxTop + boxSide + 16.0f, panel_.right - 20.0f, boxTop + boxSide + 38.0f},
                   12.5f, state_.theme.fgPrimary, TextAlign::Center, true, false, TextFont::Monospace);
        const std::wstring codeText = state_.remotePairingSecret.empty() ? L"Code: \u2014"
                                                                        : L"Code: " + state_.remotePairingSecret;
        r.drawText(codeText, {panel_.left + 20.0f, boxTop + boxSide + 40.0f, panel_.right - 20.0f, boxTop + boxSide + 64.0f},
                   12.0f, state_.theme.accent, TextAlign::Center, true, false, TextFont::Monospace);

        std::size_t activeCount = 0;
        for (const auto& dev : state_.remotePairedDevices) {
            if (dev.connected) ++activeCount;
        }
        const std::wstring statusText = std::to_wstring(state_.remotePairedDevices.size()) + L" paired  \u2022  " +
                                        std::to_wstring(activeCount) + L" connected";
        r.drawText(statusText,
                   {panel_.left + 20.0f, boxTop + boxSide + 68.0f, panel_.right - 20.0f, boxTop + boxSide + 90.0f},
                   11.0f, state_.theme.fgTertiary, TextAlign::Center);

        const Rect rotBtn = remoteQrRotateRect(panel_);
        r.fillRect(rotBtn, state_.theme.bgRaised, rotBtn.height() * 0.5f);
        r.strokeRect(rotBtn, state_.theme.hairlineDefault, 1.0f, rotBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"New code"), {rotBtn.left + 4.0f, rotBtn.top + 8.0f, rotBtn.right - 4.0f, rotBtn.bottom - 5.0f},
                   12.0f, state_.theme.fgSecondary, TextAlign::Center, true);
        const Rect closeBtn = remoteQrCloseRect(panel_);
        r.fillRect(closeBtn, state_.theme.accent, closeBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Close"), {closeBtn.left + 4.0f, closeBtn.top + 8.0f, closeBtn.right - 4.0f, closeBtn.bottom - 5.0f},
                   12.0f, state_.theme.bgBase, TextAlign::Center, true);
    }

private:
    ModalSlot* rotateBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

class VideoPickerOverlay final : public ModalPanelOverlay {
public:
    explicit VideoPickerOverlay(ShellState& state) : ModalPanelOverlay(state) {
        for (int i = 0; i < 5; ++i) {
            rows_[i] = add<ModalSlot>();
            rows_[i]->onClick = [this, i] {
                if (static_cast<std::size_t>(i) < state_.videoPickerChoices.size()) {
                    state_.requestSelectOfficialVideoId = state_.videoPickerChoices[static_cast<std::size_t>(i)].videoId;
                    closeFromUi();
                }
            };
        }
        origBtn_ = add<ModalSlot>();
        origBtn_->onClick = [this] {
            state_.requestUseOriginalVideo = true;
            closeFromUi();
        };
        disableBtn_ = add<ModalSlot>();
        disableBtn_->onClick = [this] {
            state_.requestRejectOfficialVideo = true;
            closeFromUi();
        };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
    }

    void syncFromState() override {
        syncLayoutKey(static_cast<uint64_t>((std::min<std::size_t>)(5, state_.videoPickerChoices.size())));
    }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        panel_ = videoPickerPanelRect(ww, wh);
        const std::size_t maxShow = (std::min<std::size_t>)(5, state_.videoPickerChoices.size());
        for (std::size_t i = 0; i < 5; ++i) {
            rows_[i]->place(videoPickerRowRect(panel_, static_cast<int>(i)), i < maxShow);
        }
        origBtn_->place(videoPickerOriginalRect(panel_));
        disableBtn_->place(videoPickerDisableRect(panel_));
        closeBtn_->place(videoPickerCloseRect(panel_));
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        r.drawText(ot::core::trW(L"Music video match"), {panel_.left + 20.0f, panel_.top + 18.0f, panel_.right - 20.0f, panel_.top + 46.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring sub = state_.videoPickerSearching
                                     ? L"Searching YouTube music video candidates..."
                                     : (!state_.videoPickerError.empty() ? state_.videoPickerError
                                                                         : L"Pick an official video to align against playback");
        r.drawText(sub, {panel_.left + 20.0f, panel_.top + 50.0f, panel_.right - 20.0f, panel_.top + 74.0f}, 12.0f,
                   state_.theme.fgSecondary);
        const std::size_t maxShow = (std::min<std::size_t>)(5, state_.videoPickerChoices.size());
        for (std::size_t i = 0; i < maxShow; ++i) {
            const auto& c = state_.videoPickerChoices[i];
            const Rect row = videoPickerRowRect(panel_, static_cast<int>(i));
            const bool active = !state_.videoPickerCurrentId.empty() && state_.videoPickerCurrentId == c.videoId;
            r.fillRect(row, active ? state_.theme.accent.withAlpha(0.16f) : state_.theme.bgRaised, radii().surface);
            r.strokeRect(row, active ? state_.theme.accent : state_.theme.hairlineSubtle, 1.0f, radii().surface);
            r.drawText(c.title, {row.left + 12.0f, row.top + 6.0f, row.right - 92.0f, row.top + 26.0f}, 12.5f,
                       state_.theme.fgPrimary, TextAlign::Left, true);
            std::wstring meta = c.channel;
            if (!c.duration.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + c.duration;
            r.drawText(meta, {row.left + 12.0f, row.top + 27.0f, row.right - 92.0f, row.bottom - 5.0f}, 10.5f,
                       state_.theme.fgTertiary);
            if (c.officialHint || active) {
                r.drawText(active ? L"ACTIVE" : L"OFFICIAL",
                           {row.right - 88.0f, row.top + 16.0f, row.right - 10.0f, row.bottom - 10.0f}, 10.0f,
                           state_.theme.accent, TextAlign::Right, true, false, TextFont::Monospace);
            }
        }
        if (!state_.videoPickerSearching && state_.videoPickerChoices.empty()) {
            r.drawText(ot::core::trW(L"No video candidates found for this track."),
                       {panel_.left + 20.0f, panel_.top + 140.0f, panel_.right - 20.0f, panel_.top + 170.0f}, 13.0f,
                       state_.theme.fgTertiary, TextAlign::Center);
        }
        const Rect origBtn = videoPickerOriginalRect(panel_);
        r.fillRect(origBtn, state_.theme.bgRaised, origBtn.height() * 0.5f);
        r.strokeRect(origBtn, state_.theme.hairlineDefault, 1.0f, origBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Use track upload"),
                   {origBtn.left + 4.0f, origBtn.top + 8.0f, origBtn.right - 4.0f, origBtn.bottom - 5.0f},
                   11.5f, state_.theme.fgSecondary, TextAlign::Center, true);
        const Rect offBtn = videoPickerDisableRect(panel_);
        r.fillRect(offBtn, state_.theme.bgRaised, offBtn.height() * 0.5f);
        r.strokeRect(offBtn, state_.theme.hairlineDefault, 1.0f, offBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Cover only"),
                   {offBtn.left + 4.0f, offBtn.top + 8.0f, offBtn.right - 4.0f, offBtn.bottom - 5.0f},
                   11.5f, state_.theme.fgSecondary, TextAlign::Center, true);
        const Rect closeBtn = videoPickerCloseRect(panel_);
        r.fillRect(closeBtn, state_.theme.accent, closeBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Close"),
                   {closeBtn.left + 4.0f, closeBtn.top + 8.0f, closeBtn.right - 4.0f, closeBtn.bottom - 5.0f},
                   11.5f, state_.theme.bgBase, TextAlign::Center, true);
    }

private:
    ModalSlot* rows_[5]{};
    ModalSlot* origBtn_ = nullptr;
    ModalSlot* disableBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

class MatchPickerOverlay final : public ModalPanelOverlay {
public:
    explicit MatchPickerOverlay(ShellState& state) : ModalPanelOverlay(state) {
        searchBox_ = add<TextBox>(TextBox::Look::Search, L"Search YouTube or paste a YouTube URL / video ID");
        searchBox_->setConfig({512, false, false, true, false});
        searchBox_->setText(state_.matchPickerQuery, false);
        searchBox_->onChange = [this](const std::wstring& txt) { state_.matchPickerQuery = txt; };
        searchBox_->onSubmit = [this](const std::wstring&) { submitSearchOrUrl(); };
        searchBox_->onEscape = [this] { closeFromUi(); };

        searchBtn_ = add<ModalSlot>(ot::core::trW(L"Search or use URL"));
        searchBtn_->onClick = [this] { submitSearchOrUrl(); };

        for (int i = 0; i < 6; ++i) {
            rows_[i] = add<ModalSlot>();
            rows_[i]->onClick = [this, i] {
                if (static_cast<std::size_t>(i) < state_.matchPickerChoices.size()) {
                    const auto& c = state_.matchPickerChoices[static_cast<std::size_t>(i)];
                    state_.requestMatchPickerSelectVideoId = c.videoId;
                    state_.requestMatchPickerSelectTitle = c.title;
                    state_.requestMatchPickerSelectChannel = c.channel;
                    closeFromUi();
                }
            };
        }

        clearBtn_ = add<ModalSlot>(ot::core::trW(L"Clear pinned match"));
        clearBtn_->onClick = [this] {
            state_.requestMatchPickerClearPin = true;
            closeFromUi();
        };
        closeBtn_ = add<ModalSlot>(ot::core::trW(L"Close"));
        closeBtn_->onClick = [this] { closeFromUi(); };
    }

    Widget* initialFocus(Widget*) override { return searchBox_; }

    void syncFromState() {
        if (searchBox_->text() != state_.matchPickerQuery) searchBox_->setText(state_.matchPickerQuery, false);
        state_.matchPickerQueryFocused = searchBox_->focused();
        syncLayoutKey(static_cast<uint64_t>((std::min<std::size_t>)(6, state_.matchPickerChoices.size())));
    }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        const float w = (std::min)(620.0f, (std::max)(380.0f, static_cast<float>(ww) - 64.0f));
        const float h = (std::min)(548.0f, (std::max)(380.0f, static_cast<float>(wh) - 64.0f));
        const float left = (static_cast<float>(ww) - w) * 0.5f;
        const float top = (static_cast<float>(wh) - h) * 0.5f;
        panel_ = {left, top, left + w, top + h};

        searchBox_->setRect({panel_.left + 20.0f, panel_.top + 82.0f, panel_.right - 122.0f, panel_.top + 120.0f});
        searchBtn_->place({panel_.right - 114.0f, panel_.top + 82.0f, panel_.right - 20.0f, panel_.top + 120.0f});

        const std::size_t maxShow = (std::min<std::size_t>)(6, state_.matchPickerChoices.size());
        for (std::size_t i = 0; i < 6; ++i) {
            const float rtop = panel_.top + 132.0f + static_cast<float>(i) * 58.0f;
            rows_[i]->place({panel_.left + 20.0f, rtop, panel_.right - 20.0f, rtop + 52.0f},
                            i < maxShow && rtop + 52.0f <= panel_.bottom - 62.0f);
        }
        clearBtn_->place({panel_.left + 20.0f, panel_.bottom - 50.0f, panel_.left + 168.0f, panel_.bottom - 16.0f});
        closeBtn_->place({panel_.right - 110.0f, panel_.bottom - 50.0f, panel_.right - 20.0f, panel_.bottom - 16.0f});
    }

protected:
    void onClosing() override { state_.matchPickerQueryFocused = false; }

    void paintPanelContent(ot::gfx::Renderer& r) override {
        syncFromState();
        r.drawText(ot::core::trW(L"Wrong match? Change YouTube source"),
                   {panel_.left + 20.0f, panel_.top + 18.0f, panel_.right - 20.0f, panel_.top + 44.0f},
                   17.5f, state_.theme.fgPrimary, TextAlign::Left, true);
        std::wstring sub = state_.matchPickerTrackTitle;
        if (!state_.matchPickerTrackArtist.empty()) sub += L"  \u2022  " + state_.matchPickerTrackArtist;
        if (state_.matchPickerSearching) sub = L"Searching YouTube candidates\u2026";
        else if (!state_.matchPickerError.empty()) sub = state_.matchPickerError;
        r.drawText(sub, {panel_.left + 20.0f, panel_.top + 46.0f, panel_.right - 20.0f, panel_.top + 70.0f},
                   11.5f, state_.matchPickerError.empty() ? state_.theme.fgSecondary : state_.theme.statusError);

        const Rect sBtn{panel_.right - 114.0f, panel_.top + 82.0f, panel_.right - 20.0f, panel_.top + 120.0f};
        paintControlSurface(r, state_, sBtn, sBtn.height() * 0.5f, false, true, false);
        paintButtonLabel(r, ot::core::trW(L"Search"), sBtn, 11.5f, state_.theme.onAccent, true);

        const std::size_t maxShow = (std::min<std::size_t>)(6, state_.matchPickerChoices.size());
        for (std::size_t i = 0; i < maxShow; ++i) {
            const float rtop = panel_.top + 132.0f + static_cast<float>(i) * 58.0f;
            if (rtop + 52.0f > panel_.bottom - 62.0f) break;
            const Rect row{panel_.left + 20.0f, rtop, panel_.right - 20.0f, rtop + 52.0f};
            const auto& c = state_.matchPickerChoices[i];
            const bool active = c.pinned || (!state_.matchPickerCurrentVideoId.empty() &&
                                             state_.matchPickerCurrentVideoId == c.videoId);
            r.fillRect(row, active ? state_.theme.accent.withAlpha(0.14f) : state_.theme.bgRaised, radii().surface);
            r.strokeRect(row, active ? state_.theme.accent : state_.theme.hairlineSubtle, 1.0f, radii().surface);
            // Candidate thumbnail via CoverImageCache (clean YT glyph fallback while loading/offline).
            const Rect thumb{row.left + 8.0f, row.top + 8.0f, row.left + 72.0f, row.bottom - 8.0f};
            r.fillRect(thumb, state_.theme.bgBase, radii().art);
            const std::wstring thumbUrl = L"https://i.ytimg.com/vi/" + ot::core::toWide(c.videoId) + L"/mqdefault.jpg";
            if (!r.drawCachedCover(thumbUrl, thumb, 1.0f, radii().art)) {
                r.strokeRect(thumb, active ? state_.theme.accent.withAlpha(0.55f) : state_.theme.hairlineSubtle, 1.0f, radii().art);
                r.drawText(L"YT", {thumb.left, thumb.top + 10.0f, thumb.right, thumb.bottom - 6.0f}, 10.5f,
                           active ? state_.theme.accent : state_.theme.fgTertiary, TextAlign::Center, true, false,
                           TextFont::Monospace);
            } else {
                r.strokeRect(thumb, active ? state_.theme.accent.withAlpha(0.65f) : state_.theme.hairlineSubtle, 1.0f, radii().art);
            }

            r.drawText(c.title, {row.left + 82.0f, row.top + 6.0f, row.right - 102.0f, row.top + 26.0f},
                       12.5f, state_.theme.fgPrimary, TextAlign::Left, true);
            std::wstring meta = c.channel;
            if (!c.duration.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + c.duration;
            meta += L"  \u2022  " + ot::core::toWide(c.videoId);
            r.drawText(meta, {row.left + 82.0f, row.top + 27.0f, row.right - 102.0f, row.bottom - 5.0f},
                       10.5f, state_.theme.fgTertiary);

            if (active || c.score > 0.0) {
                wchar_t badge[32]{};
                if (c.pinned) std::swprintf(badge, 32, L"PINNED");
                else if (active) std::swprintf(badge, 32, L"CURRENT");
                else std::swprintf(badge, 32, L"%d%%", static_cast<int>(std::clamp(c.score * 100.0, 0.0, 100.0)));
                r.drawText(badge, {row.right - 98.0f, row.top + 17.0f, row.right - 12.0f, row.bottom - 10.0f},
                           10.0f, active ? state_.theme.accent : state_.theme.fgSecondary,
                           TextAlign::Right, true, false, TextFont::Monospace);
            }
        }
        if (!state_.matchPickerSearching && state_.matchPickerChoices.empty()) {
            r.drawText(ot::core::trW(L"Paste a YouTube / YouTube Music link, 11-char video ID, or search keywords above."),
                       {panel_.left + 28.0f, panel_.top + 210.0f, panel_.right - 28.0f, panel_.top + 260.0f},
                       12.5f, state_.theme.fgTertiary, TextAlign::Center, false, true);
        }

        const Rect clr{panel_.left + 20.0f, panel_.bottom - 50.0f, panel_.left + 168.0f, panel_.bottom - 16.0f};
        paintControlSurface(r, state_, clr, clr.height() * 0.5f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Reset to Auto"), clr, 11.0f, state_.theme.fgSecondary, false);
        const Rect cls{panel_.right - 110.0f, panel_.bottom - 50.0f, panel_.right - 20.0f, panel_.bottom - 16.0f};
        paintControlSurface(r, state_, cls, cls.height() * 0.5f, false, true, false);
        paintButtonLabel(r, ot::core::trW(L"Close"), cls, 11.0f, state_.theme.onAccent, true);
    }

private:
    void submitSearchOrUrl() {
        const std::string raw = ot::core::toUtf8(state_.matchPickerQuery);
        if (const auto vid = ot::core::parseYouTubeVideoId(raw)) {
            state_.requestMatchPickerSelectVideoId = *vid;
            state_.requestMatchPickerSelectTitle = state_.matchPickerTrackTitle;
            state_.requestMatchPickerSelectChannel = L"YouTube";
            state_.matchPickerError.clear();
            closeFromUi();
            return;
        }
        if (raw.find("://") != std::string::npos || raw.find("youtube.") != std::string::npos ||
            raw.find("youtu.be") != std::string::npos) {
            state_.matchPickerError = L"Enter a valid HTTPS YouTube / YouTube Music URL or 11-char video ID.";
            invalidate();
            return;
        }
        state_.matchPickerError.clear();
        state_.requestMatchPickerSearch = true;
    }

    TextBox* searchBox_ = nullptr;
    ModalSlot* searchBtn_ = nullptr;
    ModalSlot* rows_[6]{};
    ModalSlot* clearBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

class ImportDialogOverlay final : public ModalPanelOverlay {
public:
    explicit ImportDialogOverlay(ShellState& state) : ModalPanelOverlay(state) {
        spotifyZipBtn_ = add<ModalSlot>(ot::core::trW(L"Import Spotify Data Export ZIP"));
        spotifyZipBtn_->onClick = [this] { state_.requestImportSpotifyZip = true; };
        spotifyHistBtn_ = add<ModalSlot>(ot::core::trW(L"Import Spotify Listening History"));
        spotifyHistBtn_->onClick = [this] { state_.requestImportSpotifyHistory = true; };
        playlistFileBtn_ = add<ModalSlot>(ot::core::trW(L"Import Playlist File"));
        playlistFileBtn_->onClick = [this] { state_.requestImportPlaylistFile = true; };
        closeBtn_ = add<ModalSlot>(ot::core::trW(L"Close"));
        closeBtn_->onClick = [this] {
            if (state_.importDialogBusy) state_.requestImportDialogCancel = true;
            else closeFromUi();
        };
    }

    void syncFromState() override { syncLayoutKey(state_.importDialogBusy ? 1u : 0u); }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        const float w = (std::min)(540.0f, (std::max)(360.0f, static_cast<float>(ww) - 64.0f));
        const float h = 340.0f;
        const float left = (static_cast<float>(ww) - w) * 0.5f;
        const float top = (static_cast<float>(wh) - h) * 0.5f;
        panel_ = {left, top, left + w, top + h};

        spotifyZipBtn_->place({panel_.left + 20.0f, panel_.top + 82.0f, panel_.right - 20.0f, panel_.top + 132.0f},
                              !state_.importDialogBusy);
        spotifyHistBtn_->place({panel_.left + 20.0f, panel_.top + 142.0f, panel_.right - 20.0f, panel_.top + 192.0f},
                               !state_.importDialogBusy);
        playlistFileBtn_->place({panel_.left + 20.0f, panel_.top + 202.0f, panel_.right - 20.0f, panel_.top + 252.0f},
                                !state_.importDialogBusy);
        closeBtn_->place({panel_.right - 122.0f, panel_.bottom - 50.0f, panel_.right - 20.0f, panel_.bottom - 16.0f});
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        const std::wstring title = state_.importDialogTitle.empty() ? L"Import Library & Playlists"
                                                                   : state_.importDialogTitle;
        r.drawText(title, {panel_.left + 20.0f, panel_.top + 18.0f, panel_.right - 20.0f, panel_.top + 46.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring sub = state_.importDialogSummary.empty()
                                     ? L"All files are parsed safely in memory on your device — nothing is uploaded."
                                     : state_.importDialogSummary;
        r.drawText(sub, {panel_.left + 20.0f, panel_.top + 48.0f, panel_.right - 20.0f, panel_.top + 72.0f},
                   11.5f, state_.importDialogError ? state_.theme.statusError : state_.theme.fgSecondary);

        if (state_.importDialogBusy) {
            const Rect barBg{panel_.left + 20.0f, panel_.top + 142.0f, panel_.right - 20.0f, panel_.top + 150.0f};
            r.fillRect(barBg, state_.theme.bgRaised, 4.0f);
            const float frac = static_cast<float>(std::clamp(state_.importDialogProgress, 0.0, 1.0));
            if (frac > 0.01f) {
                r.fillRect({barBg.left, barBg.top, barBg.left + barBg.width() * frac, barBg.bottom},
                           state_.theme.accent, 4.0f);
            }
            if (!state_.importDialogDetail.empty()) {
                r.drawText(state_.importDialogDetail,
                           {panel_.left + 20.0f, panel_.top + 162.0f, panel_.right - 20.0f, panel_.top + 220.0f},
                           12.0f, state_.theme.fgSecondary, TextAlign::Left, false, true);
            }
        } else {
            auto drawCard = [&](const Rect& cr, const wchar_t* label, const wchar_t* desc, const wchar_t* ext) {
                r.fillRect(cr, state_.theme.bgRaised, radii().surface);
                r.strokeRect(cr, state_.theme.hairlineSubtle, 1.0f, radii().surface);
                r.drawText(label, {cr.left + 14.0f, cr.top + 8.0f, cr.right - 96.0f, cr.top + 28.0f},
                           12.5f, state_.theme.fgPrimary, TextAlign::Left, true);
                r.drawText(desc, {cr.left + 14.0f, cr.top + 28.0f, cr.right - 96.0f, cr.bottom - 6.0f},
                           10.5f, state_.theme.fgTertiary);
                r.drawText(ext, {cr.right - 94.0f, cr.top + 17.0f, cr.right - 12.0f, cr.bottom - 10.0f},
                           9.5f, state_.theme.accent, TextAlign::Right, true, false, TextFont::Monospace);
            };
            drawCard({panel_.left + 20.0f, panel_.top + 82.0f, panel_.right - 20.0f, panel_.top + 132.0f},
                     L"Spotify Data Export (ZIP / Folder)",
                     L"Liked songs, playlists, descriptions, local tracks & follows", L".ZIP / .JSON");
            drawCard({panel_.left + 20.0f, panel_.top + 142.0f, panel_.right - 20.0f, panel_.top + 192.0f},
                     L"Spotify Listening History",
                     L"Extended & Account streaming history merged into Stats", L".JSON / .ZIP");
            drawCard({panel_.left + 20.0f, panel_.top + 202.0f, panel_.right - 20.0f, panel_.top + 252.0f},
                     L"Playlist File Import",
                     L"Exportify, TuneMyMusic, Soundiiz, M3U8, XSPF & JSON", L".M3U8/.CSV");
            if (!state_.importDialogDetail.empty()) {
                r.drawText(state_.importDialogDetail,
                           {panel_.left + 20.0f, panel_.top + 260.0f, panel_.right - 20.0f, panel_.top + 282.0f},
                           11.0f, state_.importDialogError ? state_.theme.statusError : state_.theme.accent);
            }
        }
        const Rect cls{panel_.right - 122.0f, panel_.bottom - 50.0f, panel_.right - 20.0f, panel_.bottom - 16.0f};
        paintControlSurface(r, state_, cls, cls.height() * 0.5f, false, !state_.importDialogBusy, false);
        paintButtonLabel(r, state_.importDialogBusy ? ot::core::trW(L"Cancel") : ot::core::trW(L"Done"), cls, 11.5f,
                         state_.importDialogBusy ? state_.theme.fgPrimary : state_.theme.onAccent, true);
    }

private:
    ModalSlot* spotifyZipBtn_ = nullptr;
    ModalSlot* spotifyHistBtn_ = nullptr;
    ModalSlot* playlistFileBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

class TagEditorOverlay final : public ModalPanelOverlay {
public:
    explicit TagEditorOverlay(ShellState& state) : ModalPanelOverlay(state) {
        auto makeField = [&](const wchar_t* placeholder, std::wstring ShellState::TagEditorState::* member, size_t maxLen = 240) {
            auto* tb = add<TextBox>(TextBox::Look::Field, placeholder);
            tb->setConfig({maxLen, false, false, false, false});
            tb->setText(state_.tagEditor.*member, false);
            tb->onChange = [this, member](const std::wstring& val) { state_.tagEditor.*member = val; };
            tb->onEscape = [this] { closeFromUi(); };
            return tb;
        };
        titleBox_ = makeField(L"Track title", &ShellState::TagEditorState::title);
        artistBox_ = makeField(L"Artist", &ShellState::TagEditorState::artist);
        albumBox_ = makeField(L"Album", &ShellState::TagEditorState::album);
        albumArtistBox_ = makeField(L"Album artist", &ShellState::TagEditorState::albumArtist);
        trackBox_ = makeField(L"#", &ShellState::TagEditorState::track, 12);
        discBox_ = makeField(L"#", &ShellState::TagEditorState::disc, 12);
        yearBox_ = makeField(L"YYYY", &ShellState::TagEditorState::year, 8);
        genreBox_ = makeField(L"Genre", &ShellState::TagEditorState::genre, 80);
        commentBox_ = makeField(L"Comment", &ShellState::TagEditorState::comment, 500);

        pickCoverBtn_ = add<ModalSlot>(ot::core::trW(L"Choose cover image (JPEG / PNG)"));
        pickCoverBtn_->onClick = [this] { state_.requestTagEditorPickCover = true; };
        removeCoverBtn_ = add<ModalSlot>(ot::core::trW(L"Remove embedded cover art"));
        removeCoverBtn_->onClick = [this] { state_.requestTagEditorRemoveCover = true; };
        cancelBtn_ = add<ModalSlot>(ot::core::trW(L"Cancel"));
        cancelBtn_->onClick = [this] { closeFromUi(); };
        saveBtn_ = add<ModalSlot>(ot::core::trW(L"Save tags & cover"));
        saveBtn_->onClick = [this] {
            if (!state_.tagEditor.busy) state_.requestTagEditorSave = true;
        };
    }

    Widget* initialFocus(Widget*) override { return state_.tagEditor.batch ? artistBox_ : titleBox_; }

    void syncFromState() override {
        auto syncBox = [](TextBox* b, const std::wstring& v) { if (b && b->text() != v) b->setText(v, false); };
        const auto& te = state_.tagEditor;
        syncBox(titleBox_, te.title);
        syncBox(artistBox_, te.artist);
        syncBox(albumBox_, te.album);
        syncBox(albumArtistBox_, te.albumArtist);
        syncBox(trackBox_, te.track);
        syncBox(discBox_, te.disc);
        syncBox(yearBox_, te.year);
        syncBox(genreBox_, te.genre);
        syncBox(commentBox_, te.comment);
    }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        const float w = (std::min)(680.0f, (std::max)(420.0f, static_cast<float>(ww) - 48.0f));
        const float h = (std::min)(540.0f, (std::max)(420.0f, static_cast<float>(wh) - 48.0f));
        const float left = (static_cast<float>(ww) - w) * 0.5f;
        const float top = (static_cast<float>(wh) - h) * 0.5f;
        panel_ = {left, top, left + w, top + h};

        const float coverSide = (std::min)(148.0f, w * 0.24f);
        const float cLeft = panel_.left + 22.0f;
        const float cTop = panel_.top + 84.0f;
        coverRect_ = {cLeft, cTop, cLeft + coverSide, cTop + coverSide};
        pickCoverBtn_->place({cLeft, coverRect_.bottom + 10.0f, cLeft + coverSide, coverRect_.bottom + 42.0f});
        removeCoverBtn_->place({cLeft, coverRect_.bottom + 48.0f, cLeft + coverSide, coverRect_.bottom + 80.0f});

        const float fx = coverRect_.right + 22.0f;
        const float fw = panel_.right - 22.0f - fx;
        const float half = (fw - 12.0f) * 0.5f;
        const float third = (fw - 24.0f) / 3.0f;
        const float rH = 34.0f;
        float y = panel_.top + 98.0f;
        titleBox_->setRect({fx, y, fx + fw, y + rH});
        y += 56.0f;
        artistBox_->setRect({fx, y, fx + half, y + rH});
        albumArtistBox_->setRect({fx + half + 12.0f, y, fx + fw, y + rH});
        y += 56.0f;
        albumBox_->setRect({fx, y, fx + fw, y + rH});
        y += 56.0f;
        trackBox_->setRect({fx, y, fx + third, y + rH});
        discBox_->setRect({fx + third + 12.0f, y, fx + third * 2.0f + 12.0f, y + rH});
        yearBox_->setRect({fx + third * 2.0f + 24.0f, y, fx + fw, y + rH});
        y += 56.0f;
        genreBox_->setRect({fx, y, fx + half, y + rH});
        commentBox_->setRect({fx + half + 12.0f, y, fx + fw, y + rH});

        cancelBtn_->place({panel_.right - 226.0f, panel_.bottom - 52.0f, panel_.right - 134.0f, panel_.bottom - 18.0f});
        saveBtn_->place({panel_.right - 124.0f, panel_.bottom - 52.0f, panel_.right - 22.0f, panel_.bottom - 18.0f});
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        syncFromState();
        const auto& te = state_.tagEditor;
        const auto& th = state_.theme;
        const std::wstring heading = te.batch
                                         ? (L"Batch Edit Tags (" + std::to_wstring(te.filePaths.size()) + L" tracks)")
                                         : L"Edit Tags & Cover Art";
        r.drawText(heading, {panel_.left + 22.0f, panel_.top + 18.0f, panel_.right - 120.0f, panel_.top + 44.0f},
                   18.0f, th.fgPrimary, TextAlign::Left, true);
        if (!te.formatLabel.empty()) {
            const Rect badge{panel_.right - 98.0f, panel_.top + 20.0f, panel_.right - 22.0f, panel_.top + 42.0f};
            r.fillRect(badge, th.accent.withAlpha(0.14f), 6.0f);
            r.strokeRect(badge, th.accent.withAlpha(0.55f), 1.0f, 6.0f);
            r.drawText(ot::core::toWide(te.formatLabel), {badge.left, badge.top + 4.0f, badge.right, badge.bottom - 2.0f},
                       10.0f, th.accent, TextAlign::Center, true, false, TextFont::Monospace);
        }
        const std::wstring sub = te.batch
                                     ? L"Leave a field blank or <keep existing> to preserve each file's own value."
                                     : (te.filePaths.empty() ? L"" : te.filePaths.front());
        r.drawText(sub, {panel_.left + 22.0f, panel_.top + 46.0f, panel_.right - 22.0f, panel_.top + 68.0f},
                   11.0f, th.fgSecondary);

        // Live cover preview
        r.fillRect(coverRect_, th.bgBase, radii().art);
        const bool hasCover = !te.coverRemoved && !te.coverPreviewPath.empty();
        if (!hasCover || !r.drawCachedCover(te.coverPreviewPath, coverRect_, 1.0f, radii().art)) {
            r.fillVerticalGradient(coverRect_, th.bgOverlay, th.bgBase, radii().art);
            r.strokeRect(coverRect_, th.hairlineDefault, 1.0f, radii().art);
            r.drawText(te.coverRemoved ? L"REMOVED" : ot::core::trW(L"NO COVER"),
                       {coverRect_.left + 8.0f, coverRect_.top + coverRect_.height() * 0.44f,
                        coverRect_.right - 8.0f, coverRect_.bottom - 12.0f},
                       10.0f, th.fgTertiary, TextAlign::Center, true, false, TextFont::Monospace);
        } else {
            r.strokeRect(coverRect_, te.coverChanged ? th.accent : th.hairlineDefault, 1.0f, radii().art);
        }

        const Rect pickR{coverRect_.left, coverRect_.bottom + 10.0f, coverRect_.right, coverRect_.bottom + 42.0f};
        paintControlSurface(r, state_, pickR, pickR.height() * 0.5f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Choose Cover"), pickR, 11.0f, th.fgPrimary, false);
        const Rect rmR{coverRect_.left, coverRect_.bottom + 48.0f, coverRect_.right, coverRect_.bottom + 80.0f};
        paintControlSurface(r, state_, rmR, 8.0f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Remove Cover"), rmR, 11.0f, th.fgSecondary, false);

        auto drawLabel = [&](TextBox* tb, const wchar_t* lbl) {
            const Rect br = tb->rect();
            r.drawText(lbl, {br.left, br.top - 16.0f, br.right, br.top - 2.0f},
                       9.0f, th.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        };
        drawLabel(titleBox_, L"TITLE");
        drawLabel(artistBox_, L"ARTIST");
        drawLabel(albumArtistBox_, L"ALBUM ARTIST");
        drawLabel(albumBox_, L"ALBUM");
        drawLabel(trackBox_, L"TRACK #");
        drawLabel(discBox_, L"DISC #");
        drawLabel(yearBox_, L"YEAR");
        drawLabel(genreBox_, L"GENRE");
        drawLabel(commentBox_, L"COMMENT");

        if (!te.status.empty()) {
            r.drawText(te.status, {panel_.left + 22.0f, panel_.bottom - 44.0f, panel_.right - 240.0f, panel_.bottom - 20.0f},
                       11.0f, te.error ? th.statusError : th.accent);
        }
        const Rect cancelR{panel_.right - 226.0f, panel_.bottom - 52.0f, panel_.right - 134.0f, panel_.bottom - 18.0f};
        paintControlSurface(r, state_, cancelR, 8.0f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Cancel"), cancelR, 11.5f, th.fgSecondary, false);
        const Rect saveR{panel_.right - 124.0f, panel_.bottom - 52.0f, panel_.right - 22.0f, panel_.bottom - 18.0f};
        paintControlSurface(r, state_, saveR, 8.0f, false, true, te.busy);
        paintButtonLabel(r, te.busy ? ot::core::trW(L"Saving\u2026") : ot::core::trW(L"Save"), saveR, 11.5f, th.onAccent, true);
    }

private:
    Rect coverRect_{};
    TextBox* titleBox_ = nullptr;
    TextBox* artistBox_ = nullptr;
    TextBox* albumBox_ = nullptr;
    TextBox* albumArtistBox_ = nullptr;
    TextBox* trackBox_ = nullptr;
    TextBox* discBox_ = nullptr;
    TextBox* yearBox_ = nullptr;
    TextBox* genreBox_ = nullptr;
    TextBox* commentBox_ = nullptr;
    ModalSlot* pickCoverBtn_ = nullptr;
    ModalSlot* removeCoverBtn_ = nullptr;
    ModalSlot* cancelBtn_ = nullptr;
    ModalSlot* saveBtn_ = nullptr;
};

class LyricsPickerOverlay final : public ModalPanelOverlay {
public:
    explicit LyricsPickerOverlay(ShellState& state) : ModalPanelOverlay(state) {
        for (int i = 0; i < 5; ++i) {
            rows_[i] = add<ModalSlot>();
            rows_[i]->onClick = [this, i] {
                if (static_cast<std::size_t>(i) < state_.lyricsPickerChoices.size()) {
                    state_.requestSelectLyricsHitIndex = i;
                    closeFromUi();
                }
            };
        }
        autoBtn_ = add<ModalSlot>();
        autoBtn_->onClick = [this] {
            state_.requestLyricsAuto = true;
            closeFromUi();
        };
        noneBtn_ = add<ModalSlot>();
        noneBtn_->onClick = [this] {
            state_.requestLyricsSetNone = true;
            closeFromUi();
        };
        importBtn_ = add<ModalSlot>();
        importBtn_->onClick = [this] {
            state_.requestLyricsPickerImportLrc = true;
            closeFromUi();
        };
        searchBtn_ = add<ModalSlot>();
        searchBtn_->onClick = [this] {
            state_.requestLyricsPickerManualSearch = true;
        };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
    }

    void syncFromState() override {
        syncLayoutKey(static_cast<uint64_t>((std::min<std::size_t>)(5, state_.lyricsPickerChoices.size())));
    }

    void layout() override {
        const int ww = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int wh = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        panel_ = lyricsPickerPanelRect(ww, wh);
        const std::size_t maxShow = (std::min<std::size_t>)(5, state_.lyricsPickerChoices.size());
        for (std::size_t i = 0; i < 5; ++i) {
            rows_[i]->place(lyricsPickerRowRect(panel_, static_cast<int>(i)), i < maxShow);
        }
        const Rect searchRect{panel_.right - 102.0f, panel_.top + 46.0f, panel_.right - 20.0f, panel_.top + 72.0f};
        searchBtn_->place(searchRect);
        const Rect autoR = lyricsPickerAutoRect(panel_);
        const Rect noneR = lyricsPickerNoneRect(panel_);
        const Rect importR{noneR.right + 8.0f, noneR.top, noneR.right + 102.0f, noneR.bottom};
        autoBtn_->place(autoR);
        noneBtn_->place(noneR);
        importBtn_->place(importR);
        closeBtn_->place(lyricsPickerCloseRect(panel_));
    }

    bool onKeyDown(const KeyEvent& event) override {
        if (event.vk == VK_RETURN) {
            state_.requestLyricsPickerManualSearch = true;
            return true;
        }
        if (event.vk == VK_BACK) {
            if (!state_.lyricsPickerQuery.empty()) {
                state_.lyricsPickerQuery.pop_back();
                invalidate();
            }
            return true;
        }
        return ModalPanelOverlay::onKeyDown(event);
    }

    bool onChar(wchar_t ch) override {
        if (ch >= 32 && ch != 127 && state_.lyricsPickerQuery.size() < 96) {
            state_.lyricsPickerQuery.push_back(ch);
            invalidate();
            return true;
        }
        return ModalPanelOverlay::onChar(ch);
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        r.drawText(ot::core::trW(L"Wrong lyrics?"), {panel_.left + 20.0f, panel_.top + 14.0f, panel_.right - 20.0f, panel_.top + 40.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        // D5-03: Free-text manual search bar + Search button inside Wrong lyrics? picker.
        const Rect queryBox{panel_.left + 20.0f, panel_.top + 46.0f, panel_.right - 110.0f, panel_.top + 72.0f};
        r.fillRect(queryBox, state_.theme.bgRaised, radii().field);
        r.strokeRect(queryBox, state_.theme.hairlineDefault, 1.0f, radii().field);
        const std::wstring qDisplay = state_.lyricsPickerQuery.empty()
                                          ? (state_.lyricsPickerSearching
                                                 ? L"Searching LRCLIB, Better Lyrics, Apple Music, KuGou & NetEase..."
                                                 : L"Search title / artist manually...")
                                          : state_.lyricsPickerQuery;
        r.drawText(qDisplay, {queryBox.left + 10.0f, queryBox.top + 5.0f, queryBox.right - 8.0f, queryBox.bottom - 4.0f},
                   11.5f, state_.lyricsPickerQuery.empty() ? state_.theme.fgTertiary : state_.theme.fgPrimary);
        const Rect searchBtn{panel_.right - 102.0f, panel_.top + 46.0f, panel_.right - 20.0f, panel_.top + 72.0f};
        r.fillRect(searchBtn, state_.theme.accent.withAlpha(0.18f), searchBtn.height() * 0.5f);
        r.strokeRect(searchBtn, state_.theme.accent.withAlpha(0.65f), 1.0f, searchBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Search"), {searchBtn.left + 4.0f, searchBtn.top + 5.0f, searchBtn.right - 4.0f, searchBtn.bottom - 4.0f},
                   11.0f, state_.theme.accent, TextAlign::Center, true);
        const std::size_t maxShow = (std::min<std::size_t>)(5, state_.lyricsPickerChoices.size());
        for (std::size_t i = 0; i < maxShow; ++i) {
            const auto& hit = state_.lyricsPickerChoices[i];
            const Rect row = lyricsPickerRowRect(panel_, static_cast<int>(i));
            const bool active = state_.activeRichLyrics.source == hit.source &&
                                (hit.id == 0 || hit.id == state_.activeRichLyrics.lrclibId);
            r.fillRect(row, active ? state_.theme.accent.withAlpha(0.16f) : state_.theme.bgRaised, radii().surface);
            r.strokeRect(row, active ? state_.theme.accent : state_.theme.hairlineSubtle, 1.0f, radii().surface);
            std::wstring title = ot::core::toWide(hit.title);
            if (!hit.artist.empty()) title += L"  \u2022  " + ot::core::toWide(hit.artist);
            r.drawText(title, {row.left + 12.0f, row.top + 6.0f, row.right - 134.0f, row.top + 26.0f}, 12.5f,
                       state_.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(ot::core::toWide(hit.preview),
                       {row.left + 12.0f, row.top + 27.0f, row.right - 134.0f, row.bottom - 5.0f}, 10.5f,
                       state_.theme.fgTertiary);
            const wchar_t* kindBadge = hit.lyrics.wordSynced ? L"WORD" : (hit.synced ? L"SYNCED" : L"PLAIN");
            r.drawText(lyricsSourceUpperBadge(hit.source) + L" \u2022 " + kindBadge,
                       {row.right - 132.0f, row.top + 16.0f, row.right - 10.0f, row.bottom - 10.0f}, 9.5f,
                       hit.lyrics.wordSynced ? state_.theme.accent : state_.theme.fgSecondary, TextAlign::Right, true, false,
                       TextFont::Monospace);
        }
        if (state_.lyricsPickerSearching && state_.lyricsPickerChoices.empty()) {
            // D10-07: Skeleton shimmer rows while searching lyric providers.
            for (int i = 0; i < 3; ++i) {
                const Rect row = lyricsPickerRowRect(panel_, i);
                r.fillRect(row, state_.theme.bgRaised, 8.0f);
                r.fillRect({row.left + 12.0f, row.top + 10.0f, row.left + 210.0f, row.top + 22.0f},
                           state_.theme.hairlineSubtle, 4.0f);
                r.fillRect({row.left + 12.0f, row.top + 28.0f, row.left + 148.0f, row.top + 38.0f},
                           state_.theme.hairlineSubtle.withAlpha(0.6f), 4.0f);
            }
        } else if (!state_.lyricsPickerSearching && state_.lyricsPickerChoices.empty()) {
            r.drawText(ot::core::trW(L"No lyric candidates matched this track yet."),
                       {panel_.left + 20.0f, panel_.top + 150.0f, panel_.right - 20.0f, panel_.top + 180.0f}, 13.0f,
                       state_.theme.fgTertiary, TextAlign::Center);
        }
        const Rect autoBtn = lyricsPickerAutoRect(panel_);
        r.fillRect(autoBtn, state_.theme.bgRaised, autoBtn.height() * 0.5f);
        r.strokeRect(autoBtn, state_.theme.hairlineDefault, 1.0f, autoBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Auto match"), {autoBtn.left + 4.0f, autoBtn.top + 8.0f, autoBtn.right - 4.0f, autoBtn.bottom - 5.0f},
                   11.5f, state_.theme.fgSecondary, TextAlign::Center, true);
        const Rect noneBtn = lyricsPickerNoneRect(panel_);
        r.fillRect(noneBtn, state_.theme.bgRaised, noneBtn.height() * 0.5f);
        r.strokeRect(noneBtn, state_.theme.hairlineDefault, 1.0f, noneBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"No lyrics"), {noneBtn.left + 4.0f, noneBtn.top + 8.0f, noneBtn.right - 4.0f, noneBtn.bottom - 5.0f},
                   11.5f, state_.theme.fgSecondary, TextAlign::Center, true);
        const Rect importBtn{noneBtn.right + 8.0f, noneBtn.top, noneBtn.right + 102.0f, noneBtn.bottom};
        r.fillRect(importBtn, state_.theme.bgRaised, importBtn.height() * 0.5f);
        r.strokeRect(importBtn, state_.theme.hairlineDefault, 1.0f, importBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Import .lrc"), {importBtn.left + 4.0f, importBtn.top + 8.0f, importBtn.right - 4.0f, importBtn.bottom - 5.0f},
                   11.5f, state_.theme.fgSecondary, TextAlign::Center, true);
        const Rect closeBtn = lyricsPickerCloseRect(panel_);
        r.fillRect(closeBtn, state_.theme.accent, closeBtn.height() * 0.5f);
        r.drawText(ot::core::trW(L"Close"), {closeBtn.left + 4.0f, closeBtn.top + 8.0f, closeBtn.right - 4.0f, closeBtn.bottom - 5.0f},
                   11.5f, state_.theme.bgBase, TextAlign::Center, true);
    }

private:
    ModalSlot* rows_[5]{};
    ModalSlot* autoBtn_ = nullptr;
    ModalSlot* noneBtn_ = nullptr;
    ModalSlot* importBtn_ = nullptr;
    ModalSlot* searchBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

class RadioCountryMenuOverlay final : public ModalPanelOverlay {
public:
    explicit RadioCountryMenuOverlay(ShellState& state) : ModalPanelOverlay(state) {
        const auto& list = radioCountries();
        rows_.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            auto* slot = add<ModalSlot>();
            slot->onClick = [this, i] {
                const auto& countries = radioCountries();
                if (i < countries.size()) {
                    state_.radioCountryCode = std::string(countries[i].first);
                    state_.radioTab = RadioTab::Discover;
                    state_.radioSearchOffset = 0;
                    state_.scrolls[scrollIndexFor(ScrollSurface::Radio)] = {};
                    if (!state_.radioLoading) state_.requestRadioSearch = true;
                }
                closeFromUi();
            };
            rows_.push_back(slot);
        }
    }

    void layout() override {
        const Rect content = shellContentRect(state_);
        const auto& countries = radioCountries();
        const Rect first = radioCountryOptionRect(state_, content, 0);
        const Rect last = radioCountryOptionRect(state_, content, countries.size() - 1);
        panel_ = {first.left, first.top, first.right, last.bottom};
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            rows_[i]->place(radioCountryOptionRect(state_, content, i));
        }
    }

    void paint(Canvas& c) override {
        layout();
        paintOverlaySurface(c, panel_, overlay::Elevation::Menu, &material_);
        paintPanelContent(c.renderer());
        paintChildren(c);
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        const Rect content = shellContentRect(state_);
        const auto& countries = radioCountries();
        for (std::size_t i = 0; i < countries.size(); ++i) {
            const Rect option = radioCountryOptionRect(state_, content, i);
            const bool selected = countries[i].first == state_.radioCountryCode;
            r.fillRect(option, selected ? state_.theme.accent.withAlpha(0.18f) : state_.theme.bgOverlay, radii().surface);
            r.drawText(countries[i].second,
                       {option.left + 10.0f, option.top + 5.0f, option.right - 8.0f, option.bottom - 4.0f},
                       10.0f, selected ? state_.theme.accent : state_.theme.fgSecondary, TextAlign::Left, selected);
            r.strokeRect(option, state_.theme.hairlineSubtle, 0.5f, radii().surface);
        }
    }

private:
    std::vector<ModalSlot*> rows_;
};

class RadioCustomDialogOverlay final : public ModalPanelOverlay {
public:
    explicit RadioCustomDialogOverlay(ShellState& state) : ModalPanelOverlay(state) {
        nameBox_ = add<TextBox>(TextBox::Look::Field, L"Station name");
        nameBox_->setConfig({160, false, false, false, false});
        nameBox_->setText(state_.radioCustomName, false);
        nameBox_->onChange = [this](const std::wstring& txt) { state_.radioCustomName = txt; };
        nameBox_->onSubmit = [this](const std::wstring&) {
            if (auto* w = window()) w->setFocus(urlBox_);
        };
        nameBox_->onEscape = [this] { closeFromUi(); };

        urlBox_ = add<TextBox>(TextBox::Look::Field, L"https://example.com/stream.mp3");
        urlBox_->setConfig({2048, false, false, true, false});
        urlBox_->setText(state_.radioCustomUrl, false);
        urlBox_->onChange = [this](const std::wstring& txt) { state_.radioCustomUrl = txt; };
        urlBox_->onSubmit = [this](const std::wstring&) { submitStation(); };
        urlBox_->onEscape = [this] { closeFromUi(); };

        cancelBtn_ = add<ModalSlot>();
        cancelBtn_->onClick = [this] { closeFromUi(); };
        saveBtn_ = add<ModalSlot>();
        saveBtn_->onClick = [this] { submitStation(); };
    }

    Widget* initialFocus(Widget*) override { return nameBox_; }

    void syncFromState() {
        if (nameBox_->text() != state_.radioCustomName) nameBox_->setText(state_.radioCustomName, false);
        if (urlBox_->text() != state_.radioCustomUrl) urlBox_->setText(state_.radioCustomUrl, false);
        state_.radioCustomNameFocused = nameBox_->focused();
        state_.radioCustomUrlFocused = urlBox_->focused();
    }

    void layout() override {
        const Rect content = shellContentRect(state_);
        panel_ = radioCustomPanelRect(content);
        nameBox_->setRect(radioCustomNameRect(panel_));
        urlBox_->setRect(radioCustomUrlRect(panel_));
        cancelBtn_->place(radioCustomCancelRect(panel_));
        saveBtn_->place(radioCustomSaveRect(panel_));
    }

protected:
    void onClosing() override {
        state_.radioCustomNameFocused = false;
        state_.radioCustomUrlFocused = false;
    }

    void paintPanelContent(ot::gfx::Renderer& r) override {
        syncFromState();
        r.drawText(ot::core::trW(L"Add a custom stream"), {panel_.left + 24.0f, panel_.top + 20.0f,
                   panel_.right - 24.0f, panel_.top + 52.0f}, 21.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(ot::core::trW(L"Use a public HTTP or HTTPS radio stream URL."),
                   {panel_.left + 24.0f, panel_.top + 54.0f, panel_.right - 24.0f, panel_.top + 74.0f},
                   10.0f, state_.theme.fgSecondary);
        const Rect name = radioCustomNameRect(panel_);
        const Rect url = radioCustomUrlRect(panel_);
        r.drawText(ot::core::trW(L"STATION NAME"), {name.left, name.top - 18.0f, name.right, name.top - 2.0f},
                   8.5f, state_.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(ot::core::trW(L"STREAM URL"), {url.left, url.top - 18.0f, url.right, url.top - 2.0f},
                   8.5f, state_.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        paintControlSurface(r, state_, radioCustomCancelRect(panel_), 8.0f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Cancel"), radioCustomCancelRect(panel_), 11.0f, state_.theme.fgSecondary, false);
        paintControlSurface(r, state_, radioCustomSaveRect(panel_), 8.0f, false, true, false);
        paintButtonLabel(r, ot::core::trW(L"Save Station"), radioCustomSaveRect(panel_), 11.0f, state_.theme.onAccent, true);
    }

private:
    void submitStation() {
        std::wstring url = state_.radioCustomUrl;
        std::transform(url.begin(), url.end(), url.begin(), [](wchar_t ch) { return std::towlower(ch); });
        if (state_.radioCustomName.empty()) {
            state_.radioSearchStatus = L"Enter a name for this station.";
            if (auto* w = window()) w->setFocus(nameBox_);
            return;
        }
        if (!(url.starts_with(L"http://") || url.starts_with(L"https://"))) {
            state_.radioSearchStatus = L"Use a valid HTTP or HTTPS stream URL.";
            if (auto* w = window()) w->setFocus(urlBox_);
            return;
        }
        state_.requestRadioSaveCustomStation = true;
        closeFromUi();
    }

    TextBox* nameBox_ = nullptr;
    TextBox* urlBox_ = nullptr;
    ModalSlot* cancelBtn_ = nullptr;
    ModalSlot* saveBtn_ = nullptr;
};

class LyricsFullscreenOverlay final : public Widget, public OverlayLayer {
public:
    explicit LyricsFullscreenOverlay(ShellState& state) : state_(state) {
        focusable = false;
        hitTestVisible = true;
        minusBtn_ = add<ModalSlot>();
        minusBtn_->onClick = [this] { state_.requestLyricsOffsetDeltaMs -= 250; };
        resetBtn_ = add<ModalSlot>();
        resetBtn_->onClick = [this] { state_.requestLyricsResetOffset = true; };
        plusBtn_ = add<ModalSlot>();
        plusBtn_->onClick = [this] { state_.requestLyricsOffsetDeltaMs += 250; };
        syncBtn_ = add<ModalSlot>();
        syncBtn_->onClick = [this] {
            closeFromUi();
            state_.route = Route::SyncStudio;
        };
        romBtn_ = add<ModalSlot>();
        romBtn_->onClick = [this] {
            state_.lyricsRomanize = !state_.lyricsRomanize;
            state_.requestToggleLyricsRomanize = true;
            state_.requestLyricsSettingsChange = true;
        };
        pickerBtn_ = add<ModalSlot>();
        pickerBtn_->onClick = [this] { state_.requestOpenLyricsPicker = true; };
        translateBtn_ = add<ModalSlot>();
        translateBtn_->onClick = [this] {
            state_.lyricsTranslateEnabled = !state_.lyricsTranslateEnabled;
            if (state_.lyricsTranslateEnabled) state_.requestTranslateLyrics = true;
        };
        shareBtn_ = add<ModalSlot>();
        shareBtn_->onClick = [this] { state_.requestOpenShareCard = true; };
        factsBtn_ = add<ModalSlot>();
        factsBtn_->onClick = [this] { state_.requestLoadSongFacts = true; };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
        playBtn_ = add<ModalSlot>();
        playBtn_->onClick = [this] {
            if (state_.playbackActive) state_.requestTogglePlayback = true;
        };
        for (std::size_t i = 0; i < 7; ++i) {
            lineBtns_[i] = add<ModalSlot>();
            lineBtns_[i]->onClick = [this, i] { activateLine(i); };
        }
    }

    bool coversWindow() const override { return true; }

    void closeFromUi() {
        if (closing_) return;
        closing_ = true;
        state_.lyricsFullscreenScrollOffset = 0;
        if (auto* w = window()) w->removeOverlay(this);
    }

    void layout() override {
        const int iw = rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth;
        const int ih = rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight;
        minusBtn_->place(lyricsFullscreenMinusRect(iw));
        resetBtn_->place(lyricsFullscreenResetRect(iw));
        plusBtn_->place(lyricsFullscreenPlusRect(iw));
        syncBtn_->place(lyricsFullscreenSyncRect(iw));
        romBtn_->place(lyricsFullscreenRomanizeRect(iw));
        pickerBtn_->place(lyricsFullscreenPickerRect(iw));
        closeBtn_->place(lyricsFullscreenCloseRect(iw));
        translateBtn_->place({static_cast<float>(iw) - 344.0f, 68.0f, static_cast<float>(iw) - 244.0f, 96.0f});
        shareBtn_->place({static_cast<float>(iw) - 236.0f, 68.0f, static_cast<float>(iw) - 132.0f, 96.0f});
        factsBtn_->place({static_cast<float>(iw) - 124.0f, 68.0f, static_cast<float>(iw) - 20.0f, 96.0f});
        playBtn_->place(lyricsFullscreenToggleRect(ih));

        const bool hasLines = state_.lyricsEnabled && !state_.lyricsNoneChosen && state_.activeRichLyrics.synced &&
                              !state_.activeRichLyrics.lines.empty();
        std::size_t shown = 0;
        if (hasLines) {
            const std::size_t count = state_.activeRichLyrics.lines.size();
            const int64_t adjPos = state_.playbackPositionMs - static_cast<int64_t>(state_.lyricsOffsetMs);
            const int activeIdx = ot::lyrics::activeRichLineIndex(state_.activeRichLyrics, adjPos);
            const int baseCenter = activeIdx >= 0 ? activeIdx : 0;
            const int shifted = std::clamp(baseCenter + state_.lyricsFullscreenScrollOffset, 0,
                                           static_cast<int>(count) - 1);
            const std::size_t center = static_cast<std::size_t>(shifted);
            const std::size_t first = count <= 7 ? 0 : (std::min)(center > 3 ? center - 3 : 0, count - 7);
            shown = (std::min<std::size_t>)(7, count - first);
        }
        for (std::size_t s = 0; s < 7; ++s) {
            lineBtns_[s]->place(lyricsFullscreenLineRect(iw, ih, s, shown > 0 ? shown : 1), s < shown);
        }
    }

    void paint(Canvas& c) override {
        layout();
        ot::gfx::Renderer& r = c.renderer();
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float h = rect().height() > 1.f ? rect().height() : static_cast<float>(state_.windowHeight);
        const int iw = static_cast<int>(w);
        const int ih = static_cast<int>(h);

        r.fillRect({0.0f, 0.0f, w, h}, state_.theme.bgBase);
        const Color halo = state_.coverAccentAvailable ? state_.coverAccent : state_.theme.accent;
        const Color topTint = gfx::Color::lerp(state_.theme.bgBase, halo, state_.theme.light ? 0.14f : 0.12f);
        r.fillVerticalGradient({0.0f, 0.0f, w, h}, topTint, state_.theme.bgBase, 0.0f);

        const Rect coverBox{28.0f, 28.0f, 76.0f, 76.0f};
        if (!state_.nowPlayingCoverSource.empty()) paintCoverArt(r, state_, coverBox, state_.nowPlayingCoverSource, radii().art);
        else {
            r.fillRect(coverBox, state_.theme.bgRaised, radii().art);
            r.strokeRect(coverBox, state_.theme.hairlineSubtle, 1.0f, radii().art);
        }
        r.drawText(state_.playbackActive
                       ? (state_.nowPlayingTitle.empty() ? L"Unknown track" : state_.nowPlayingTitle)
                       : ot::core::trW(L"No track playing"),
                   {88.0f, 28.0f, (std::max)(160.0f, w - 586.0f), 54.0f}, 17.0f, state_.theme.fgPrimary,
                   TextAlign::Left, true);
        std::wstring sub = state_.nowPlayingArtist;
        if (!state_.activeRichLyrics.source.empty()) {
            if (!sub.empty()) sub += L"   \u2022   ";
            sub += lyricsSourceUpperBadge(state_.activeRichLyrics.source);
        }
        if (const std::string scriptName = ot::lyrics::scriptDisplayLabel(
                state_.lyricsDetectedScript, state_.activeRichLyrics.language);
            !scriptName.empty()) {
            sub += L"   \u2022   " + ot::core::toWide(scriptName);
        }
        r.drawText(sub, {88.0f, 54.0f, (std::max)(160.0f, w - 586.0f), 76.0f}, 12.0f, state_.theme.fgSecondary);

        auto drawFsButton = [&](const Rect& br, std::wstring_view label, bool active) {
            r.fillRect(br, active ? state_.theme.accent.withAlpha(0.20f) : state_.theme.bgRaised, br.height() * 0.5f);
            r.strokeRect(br, active ? state_.theme.accent : state_.theme.hairlineDefault, 1.0f, br.height() * 0.5f);
            r.drawText(label, {br.left + 4.0f, br.top + 8.0f, br.right - 4.0f, br.bottom - 5.0f}, 11.5f,
                       active ? state_.theme.fgPrimary : state_.theme.fgSecondary, TextAlign::Center, true);
        };
        drawFsButton(lyricsFullscreenMinusRect(iw), L"-0.25", false);
        drawFsButton(lyricsFullscreenResetRect(iw), formatLyricsOffsetShort(state_.lyricsOffsetMs),
                     state_.lyricsOffsetMs != 0);
        drawFsButton(lyricsFullscreenPlusRect(iw), L"+0.25", false);
        drawFsButton(lyricsFullscreenSyncRect(iw), L"Sync Studio", false);
        drawFsButton(lyricsFullscreenRomanizeRect(iw), L"Romanize", state_.lyricsRomanize);
        drawFsButton(lyricsFullscreenPickerRect(iw), L"Wrong lyrics?", false);
        drawFsButton(lyricsFullscreenCloseRect(iw), L"Close (Esc)", false);
        drawFsButton(translateBtn_->rect(), state_.lyricsTranslateEnabled ? L"Translated" : L"Translate", state_.lyricsTranslateEnabled);
        drawFsButton(shareBtn_->rect(), L"Share Card", false);
        drawFsButton(factsBtn_->rect(), L"About Song", !state_.songFactsDescription.empty());

        const int64_t adjPos = state_.playbackPositionMs - static_cast<int64_t>(state_.lyricsOffsetMs);
        if (!state_.lyricsEnabled) {
            r.drawText(ot::core::trW(L"Lyrics are turned off in Settings."), {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 18.0f,
                       state_.theme.fgSecondary, TextAlign::Center);
        } else if (state_.lyricsLoading) {
            r.drawText(ot::core::trW(L"Searching lyrics providers..."), {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 18.0f,
                       state_.theme.fgSecondary, TextAlign::Center);
        } else if (state_.lyricsNoneChosen) {
            r.drawText(ot::core::trW(L"Lyrics muted for this track. Use Wrong lyrics? to pick a match."),
                       {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 16.0f, state_.theme.fgTertiary, TextAlign::Center);
        } else if (state_.activeRichLyrics.instrumental) {
            r.drawText(ot::core::trW(L"\u266A   Instrumental   \u266A"), {56.0f, h * 0.44f, w - 56.0f, h * 0.56f}, 24.0f,
                       state_.theme.fgSecondary, TextAlign::Center, true);
        } else if (state_.activeRichLyrics.lines.empty()) {
            r.drawText(ot::core::trW(L"No lyrics available yet. Try Wrong lyrics? or Sync Studio."),
                       {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 16.0f, state_.theme.fgTertiary, TextAlign::Center);
        } else {
            const int activeIdx = state_.activeRichLyrics.synced
                                      ? ot::lyrics::activeRichLineIndex(state_.activeRichLyrics, adjPos)
                                      : -1;
            constexpr std::size_t kFsSlots = 7;
            const std::size_t count = state_.activeRichLyrics.lines.size();
            const int baseCenter = activeIdx >= 0 ? activeIdx : 0;
            const int shifted = std::clamp(baseCenter + state_.lyricsFullscreenScrollOffset, 0,
                                           static_cast<int>(count) - 1);
            const std::size_t center = static_cast<std::size_t>(shifted);
            const std::size_t first = count <= kFsSlots ? 0 : (std::min)(center > 3 ? center - 3 : 0, count - kFsSlots);
            const std::size_t shown = (std::min)(kFsSlots, count - first);
            for (std::size_t slot = 0; slot < shown; ++slot) {
                const std::size_t lineIdx = first + slot;
                const Rect row = lyricsFullscreenLineRect(iw, ih, slot, shown);
                const bool isActive = activeIdx >= 0 && lineIdx == static_cast<std::size_t>(activeIdx);
                paintRichLyricLine(r, row, state_.activeRichLyrics, lineIdx, adjPos, state_.lyricsRomanize,
                                   !state_.reduceMotion, state_.theme, isActive ? 36.0f : 26.0f, isActive);
                if (state_.lyricsTranslateEnabled && lineIdx < state_.lyricsTranslatedLines.size() &&
                    !state_.lyricsTranslatedLines[lineIdx].empty()) {
                    r.drawText(state_.lyricsTranslatedLines[lineIdx],
                               {row.left, row.bottom - 20.0f, row.right, row.bottom},
                               13.5f, isActive ? state_.theme.accent : state_.theme.fgSecondary.withAlpha(0.75f),
                               TextAlign::Center, false, true);
                }
            }
        }
        if (!state_.songFactsDescription.empty()) {
            const float cardW = (std::min)(520.0f, w - 56.0f);
            const Rect factBox{28.0f, h - 156.0f, 28.0f + cardW, h - 72.0f};
            r.fillRect(factBox, state_.theme.bgRaised, radii().surface);
            r.strokeRect(factBox, state_.theme.accent.withAlpha(0.45f), 1.0f, radii().surface);
            r.drawText(ot::core::trW(L"ABOUT THE SONG") + (state_.songFactsMeta.empty() ? L"" : L"  \u2022  " + state_.songFactsMeta),
                       {factBox.left + 12.0f, factBox.top + 6.0f, factBox.right - 12.0f, factBox.top + 22.0f},
                       10.5f, state_.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
            r.drawText(state_.songFactsDescription,
                       {factBox.left + 12.0f, factBox.top + 24.0f, factBox.right - 12.0f, factBox.bottom - 8.0f},
                       12.0f, state_.theme.fgSecondary, TextAlign::Left, false, true);
        }

        const Rect playBtn = lyricsFullscreenToggleRect(ih);
        drawFsButton(playBtn, state_.playbackPlaying ? L"Pause" : L"Play", state_.playbackPlaying);
        const Rect seek = lyricsFullscreenSeekRect(iw, ih);
        r.fillRect({seek.left, seek.top + 6.0f, seek.right, seek.bottom - 6.0f}, state_.theme.hairlineDefault, 3.0f);
        if (state_.playbackDurationMs > 0) {
            const float ratio = std::clamp(
                static_cast<float>(state_.playbackPositionMs) / static_cast<float>(state_.playbackDurationMs), 0.0f,
                1.0f);
            const float fillR = seek.left + seek.width() * ratio;
            if (fillR > seek.left)
                r.fillRect({seek.left, seek.top + 6.0f, fillR, seek.bottom - 6.0f}, state_.theme.accent, 3.0f);
            r.fillCircle(fillR, (seek.top + seek.bottom) * 0.5f, 6.0f, state_.theme.accent);
        }
        r.drawText(formatPlaybackTime(state_.playbackPositionMs) + L" / " +
                       formatPlaybackTime(state_.playbackDurationMs),
                   {seek.right + 10.0f, static_cast<float>(ih) - 52.0f, w - 20.0f, static_cast<float>(ih) - 26.0f},
                   11.0f, state_.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
        paintChildren(c);
    }

    bool onMouseDown(const MouseEvent& e) override {
        const Rect seek = lyricsFullscreenSeekRect(
            rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth,
            rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight);
        if (e.button == MouseButton::Left && seek.contains(e.windowPos) && state_.playbackDurationMs > 0) {
            seekDown_ = true;
            return true;
        }
        return true;
    }

    void onMouseUp(const MouseEvent& e) override {
        if (!seekDown_) return;
        seekDown_ = false;
        const Rect seek = lyricsFullscreenSeekRect(
            rect().width() > 1.f ? static_cast<int>(rect().width()) : state_.windowWidth,
            rect().height() > 1.f ? static_cast<int>(rect().height()) : state_.windowHeight);
        if (seek.contains(e.windowPos) && state_.playbackDurationMs > 0) {
            const float ratio = std::clamp((e.windowPos.x - seek.left) / seek.width(), 0.0f, 1.0f);
            state_.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state_.playbackDurationMs));
        }
    }

    bool onWheel(float dy, float, const MouseEvent&) override {
        if (dy == 0.0f) return true;
        const int step = dy > 0.0f ? -1 : 1;
        const int maxLines = static_cast<int>(state_.activeRichLyrics.lines.size());
        state_.lyricsFullscreenScrollOffset = std::clamp(
            state_.lyricsFullscreenScrollOffset + step, -(std::max)(4, maxLines), (std::max)(4, maxLines));
        return true;
    }

    bool onKeyDown(const KeyEvent& e) override {
        if (e.vk == VK_ESCAPE && !e.ctrl && !e.alt) {
            closeFromUi();
            return true;
        }
        return false;
    }

    bool onChar(wchar_t ch) override {
        if (ch == L'[' || ch == L']') {
            state_.requestLyricsOffsetDeltaMs += (ch == L'[' ? -250 : 250);
            return true;
        }
        return false;
    }

private:
    void activateLine(std::size_t slot) {
        if (!state_.lyricsEnabled || state_.lyricsNoneChosen || !state_.activeRichLyrics.synced ||
            state_.activeRichLyrics.lines.empty())
            return;
        const int64_t adjPos = state_.playbackPositionMs - static_cast<int64_t>(state_.lyricsOffsetMs);
        const int activeIdx = ot::lyrics::activeRichLineIndex(state_.activeRichLyrics, adjPos);
        const std::size_t count = state_.activeRichLyrics.lines.size();
        const int baseCenter = activeIdx >= 0 ? activeIdx : 0;
        const int shifted = std::clamp(baseCenter + state_.lyricsFullscreenScrollOffset, 0,
                                       static_cast<int>(count) - 1);
        const std::size_t center = static_cast<std::size_t>(shifted);
        const std::size_t first = count <= 7 ? 0 : (std::min)(center > 3 ? center - 3 : 0, count - 7);
        if (first + slot >= count) return;
        const auto& line = state_.activeRichLyrics.lines[first + slot];
        if (line.timeMs >= 0 && state_.playbackDurationMs > 0) {
            state_.lyricsFullscreenScrollOffset = 0;
            state_.requestSeekMs = std::clamp<int64_t>(line.timeMs + static_cast<int64_t>(state_.lyricsOffsetMs), 0,
                                                       state_.playbackDurationMs);
        }
    }

    ShellState& state_;
    bool closing_ = false;
    bool seekDown_ = false;
    ModalSlot* minusBtn_ = nullptr;
    ModalSlot* resetBtn_ = nullptr;
    ModalSlot* plusBtn_ = nullptr;
    ModalSlot* syncBtn_ = nullptr;
    ModalSlot* romBtn_ = nullptr;
    ModalSlot* pickerBtn_ = nullptr;
    ModalSlot* translateBtn_ = nullptr;
    ModalSlot* shareBtn_ = nullptr;
    ModalSlot* factsBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
    ModalSlot* playBtn_ = nullptr;
    ModalSlot* lineBtns_[7]{};
};

// Wave 2C (D4-21, D5-11): Share Card & Lyrics Share Card Overlay (1080px PNG export + clipboard)
class ShareCardOverlay final : public Widget, public OverlayLayer {
public:
    explicit ShareCardOverlay(ShellState& state) : state_(state) {
        focusable = false;
        hitTestVisible = true;
        for (int i = 0; i < 3; ++i) {
            ratioBtns_[i] = add<ModalSlot>();
            ratioBtns_[i]->onClick = [this, i] { state_.shareCardRatio = i; };
        }
        for (int i = 0; i < 4; ++i) {
            styleBtns_[i] = add<ModalSlot>();
            styleBtns_[i]->onClick = [this, i] { state_.shareCardStyle = i; };
        }
        alignBtn_ = add<ModalSlot>();
        alignBtn_->onClick = [this] { state_.shareCardCentered = !state_.shareCardCentered; };
        lyricPrevBtn_ = add<ModalSlot>();
        lyricPrevBtn_->onClick = [this] {
            if (state_.shareCardLyricStart > 0) --state_.shareCardLyricStart;
        };
        lyricNextBtn_ = add<ModalSlot>();
        lyricNextBtn_->onClick = [this] {
            if (!state_.activeRichLyrics.lines.empty() &&
                state_.shareCardLyricStart + 1 < state_.activeRichLyrics.lines.size()) {
                ++state_.shareCardLyricStart;
            }
        };
        lyricCountBtn_ = add<ModalSlot>();
        lyricCountBtn_->onClick = [this] {
            state_.shareCardLyricCount = state_.shareCardLyricCount >= 6 ? 1 : (state_.shareCardLyricCount + 1);
        };
        copyBtn_ = add<ModalSlot>();
        copyBtn_->onClick = [this] { if (!state_.nowPlayingTitle.empty()) state_.requestCopyShareCard = true; };
        saveBtn_ = add<ModalSlot>();
        saveBtn_->onClick = [this] { if (!state_.nowPlayingTitle.empty()) state_.requestSaveShareCard = true; };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
    }
    bool coversWindow() const override { return true; }
    void closeFromUi() {
        if (closing_) return;
        closing_ = true;
        if (auto* w = window()) w->removeOverlay(this);
    }
    void layout() override {
        const Rect p = panelRect();
        float x = p.left + 24.0f;
        for (int i = 0; i < 3; ++i) {
            ratioBtns_[i]->place({x, p.top + 60.0f, x + 98.0f, p.top + 90.0f});
            x += 106.0f;
        }
        x = p.left + 24.0f;
        for (int i = 0; i < 4; ++i) {
            styleBtns_[i]->place({x, p.top + 98.0f, x + 86.0f, p.top + 128.0f});
            x += 94.0f;
        }
        alignBtn_->place({p.right - 134.0f, p.top + 98.0f, p.right - 24.0f, p.top + 128.0f});
        const bool hasLyrics = !state_.activeRichLyrics.lines.empty();
        lyricPrevBtn_->place({p.right - 248.0f, p.top + 60.0f, p.right - 196.0f, p.top + 90.0f}, hasLyrics);
        lyricNextBtn_->place({p.right - 190.0f, p.top + 60.0f, p.right - 138.0f, p.top + 90.0f}, hasLyrics);
        lyricCountBtn_->place({p.right - 132.0f, p.top + 60.0f, p.right - 24.0f, p.top + 90.0f}, hasLyrics);
        const bool hasTrack = !state_.nowPlayingTitle.empty();
        copyBtn_->place({p.left + 24.0f, p.bottom - 52.0f, p.left + 160.0f, p.bottom - 18.0f}, hasTrack);
        saveBtn_->place({p.left + 170.0f, p.bottom - 52.0f, p.left + 306.0f, p.bottom - 18.0f}, hasTrack);
        closeBtn_->place({p.right - 114.0f, p.bottom - 52.0f, p.right - 24.0f, p.bottom - 18.0f});
    }
    void paint(Canvas& c) override {
        layout();
        auto& r = c.renderer();
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float h = rect().height() > 1.f ? rect().height() : static_cast<float>(state_.windowHeight);
        r.fillRect({0, 0, w, h}, state_.theme.scrim);
        const Rect p = panelRect();
        r.fillRect(p, state_.theme.bgRaised, radii().dialog);
        r.strokeRect(p, state_.theme.hairlineDefault, 1.0f, radii().dialog);
        r.drawText(ot::core::trW(L"Share Lyrics & Track Card (1080px PNG)"),
                   {p.left + 24.0f, p.top + 18.0f, p.right - 24.0f, p.top + 48.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);

        auto drawPill = [&](const Rect& br, std::wstring_view lbl, bool active) {
            r.fillRect(br, active ? state_.theme.accent.withAlpha(0.22f) : state_.theme.bgBase, br.height() * 0.5f);
            r.strokeRect(br, active ? state_.theme.accent : state_.theme.hairlineDefault, 1.0f, br.height() * 0.5f);
            r.drawText(lbl, {br.left + 4.0f, br.top + 6.0f, br.right - 4.0f, br.bottom - 4.0f},
                       12.0f, active ? state_.theme.accent : state_.theme.fgSecondary, TextAlign::Center, active);
        };
        static constexpr const wchar_t* kRatios[3] = {L"Square 1:1", L"Story 9:16", L"Wide 16:9"};
        static constexpr const wchar_t* kStyles[4] = {L"Gradient", L"Blurred", L"Dark", L"Light"};
        for (int i = 0; i < 3; ++i) drawPill(ratioBtns_[i]->rect(), kRatios[i], state_.shareCardRatio == i);
        for (int i = 0; i < 4; ++i) drawPill(styleBtns_[i]->rect(), kStyles[i], state_.shareCardStyle == i);
        drawPill(alignBtn_->rect(), state_.shareCardCentered ? L"Align: Center" : L"Align: Left", state_.shareCardCentered);
        if (!state_.activeRichLyrics.lines.empty()) {
            drawPill(lyricPrevBtn_->rect(), L"\u2191 Prev", false);
            drawPill(lyricNextBtn_->rect(), L"Next \u2193", false);
            drawPill(lyricCountBtn_->rect(), L"Lines: " + std::to_wstring(std::clamp<std::size_t>(state_.shareCardLyricCount, 1, 6)), false);
        }

        // Live card preview plate
        const auto& activeAccent = state_.coverAccentAvailable ? state_.coverAccent : state_.theme.accent;
        const uint32_t accentRgb =
            (static_cast<uint32_t>(std::clamp(std::lround(activeAccent.r * 255.0f), 0L, 255L)) << 16) |
            (static_cast<uint32_t>(std::clamp(std::lround(activeAccent.g * 255.0f), 0L, 255L)) << 8) |
            static_cast<uint32_t>(std::clamp(std::lround(activeAccent.b * 255.0f), 0L, 255L));
        const auto ink = ot::core::resolveShareCardInk(
            static_cast<ot::core::ShareCardStyle>(std::clamp(state_.shareCardStyle, 0, 3)), accentRgb);
        const Rect pv{p.left + 24.0f, p.top + 144.0f, p.right - 24.0f, p.bottom - 76.0f};
        r.fillRect(pv, Color::rgb(ink.bgRgb, 1.0f), radii().surface);
        r.fillRect(pv.inset(14.0f), Color::rgb(ink.cardRgb, 0.96f), radii().surface);
        r.strokeRect(pv.inset(14.0f), Color::rgb(ink.primaryTextRgb, 0.16f), 1.0f, radii().surface);
        const bool hasTrack = !state_.nowPlayingTitle.empty();
        if (!hasTrack) {
            r.drawText(ot::core::trW(L"Play a track to generate a share card."),
                       {pv.left + 28.0f, pv.top + 80.0f, pv.right - 28.0f, pv.bottom - 56.0f},
                       17.0f, Color::rgb(ink.primaryTextRgb, 0.85f), TextAlign::Center, true, true);
        } else {
            const std::wstring title = state_.nowPlayingTitle;
            const std::wstring artist = state_.nowPlayingArtist;
            r.drawText(artist.empty() ? title : (title + L"  \u2022  " + artist),
                       {pv.left + 28.0f, pv.top + 26.0f, pv.right - 28.0f, pv.top + 52.0f},
                       14.0f, Color::rgb(ink.secondaryTextRgb, 1.0f), TextAlign::Left, true);
            std::wstring quote;
            if (!state_.activeRichLyrics.lines.empty()) {
                std::vector<std::wstring> allLines;
                allLines.reserve(state_.activeRichLyrics.lines.size());
                for (const auto& l : state_.activeRichLyrics.lines) allLines.push_back(l.text);
                const auto picked = ot::core::clampShareLyricLines(
                    allLines, state_.shareCardLyricStart, std::clamp<std::size_t>(state_.shareCardLyricCount, 1, 6));
                for (std::size_t i = 0; i < picked.size(); ++i) {
                    if (i > 0) quote += L"\n";
                    quote += picked[i];
                }
            } else {
                quote = artist.empty() ? (L"\u201C" + title + L"\u201D")
                                       : (L"\u201C" + title + L"\u201D\n" + artist);
            }
            r.drawText(quote, {pv.left + 28.0f, pv.top + 60.0f, pv.right - 28.0f, pv.bottom - 44.0f},
                       18.0f, Color::rgb(ink.primaryTextRgb, 1.0f),
                       state_.shareCardCentered ? TextAlign::Center : TextAlign::Left, true, true);
        }
        r.drawText(ot::core::trW(L"OMNITUNE  \u2022  1080PX PNG"),
                   {pv.left + 28.0f, pv.bottom - 34.0f, pv.right - 28.0f, pv.bottom - 14.0f},
                   10.5f, Color::rgb(ink.accentRgb, 1.0f), TextAlign::Left, true, false, TextFont::Monospace);

        if (!state_.shareCardStatus.empty()) {
            r.drawText(state_.shareCardStatus, {p.left + 318.0f, p.bottom - 46.0f, p.right - 122.0f, p.bottom - 20.0f},
                       11.5f, state_.theme.fgSecondary, TextAlign::Left);
        }
        if (hasTrack) {
            drawPill(copyBtn_->rect(), L"Copy PNG", true);
            drawPill(saveBtn_->rect(), L"Save PNG", false);
        } else {
            auto drawDisabledPill = [&](const Rect& br, std::wstring_view lbl) {
                r.fillRect(br, state_.theme.bgBase.withAlpha(0.45f), br.height() * 0.5f);
                r.strokeRect(br, state_.theme.hairlineDefault.withAlpha(0.45f), 1.0f, br.height() * 0.5f);
                r.drawText(lbl, {br.left + 4.0f, br.top + 6.0f, br.right - 4.0f, br.bottom - 4.0f},
                           12.0f, state_.theme.fgTertiary, TextAlign::Center, false);
            };
            drawDisabledPill(copyBtn_->rect(), L"Copy PNG");
            drawDisabledPill(saveBtn_->rect(), L"Save PNG");
        }
        drawPill(closeBtn_->rect(), L"Close", false);
        paintChildren(c);
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.vk == VK_ESCAPE) { closeFromUi(); return true; }
        return false;
    }
    bool onMouseDown(const MouseEvent&) override { return true; }
private:
    Rect panelRect() const {
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float h = rect().height() > 1.f ? rect().height() : static_cast<float>(state_.windowHeight);
        const float pw = (std::min)(640.0f, (std::max)(440.0f, w - 80.0f));
        const float ph = (std::min)(520.0f, (std::max)(380.0f, h - 80.0f));
        return {(w - pw) * 0.5f, (h - ph) * 0.5f, (w + pw) * 0.5f, (h + ph) * 0.5f};
    }
    ShellState& state_;
    bool closing_ = false;
    ModalSlot* ratioBtns_[3]{};
    ModalSlot* styleBtns_[4]{};
    ModalSlot* alignBtn_ = nullptr;
    ModalSlot* lyricPrevBtn_ = nullptr;
    ModalSlot* lyricNextBtn_ = nullptr;
    ModalSlot* lyricCountBtn_ = nullptr;
    ModalSlot* copyBtn_ = nullptr;
    ModalSlot* saveBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

// Wave 2C (D4-22): Song Recognition / Shazam Overlay
class RecognizeSongOverlay final : public Widget, public OverlayLayer {
public:
    explicit RecognizeSongOverlay(ShellState& state) : state_(state) {
        focusable = false;
        hitTestVisible = true;
        sourceBtn_ = add<ModalSlot>();
        sourceBtn_->onClick = [this] { state_.recognizeUseMic = !state_.recognizeUseMic; };
        listenBtn_ = add<ModalSlot>();
        listenBtn_->onClick = [this] { state_.requestStartRecognize = true; };
        playBtn_ = add<ModalSlot>();
        playBtn_->onClick = [this] { state_.requestPlayRecognizedTrack = true; };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
    }
    bool coversWindow() const override { return true; }
    void closeFromUi() {
        if (closing_) return;
        closing_ = true;
        if (auto* w = window()) w->removeOverlay(this);
    }
    void layout() override {
        const Rect p = panelRect();
        sourceBtn_->place({p.left + 24.0f, p.top + 64.0f, p.left + 220.0f, p.top + 96.0f});
        listenBtn_->place({p.left + 230.0f, p.top + 64.0f, p.left + 380.0f, p.top + 96.0f});
        playBtn_->place({p.right - 150.0f, p.top + 132.0f, p.right - 24.0f, p.top + 166.0f},
                        !state_.recognizeMatchTitle.empty());
        closeBtn_->place({p.right - 114.0f, p.bottom - 52.0f, p.right - 24.0f, p.bottom - 18.0f});
    }
    void paint(Canvas& c) override {
        layout();
        auto& r = c.renderer();
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float h = rect().height() > 1.f ? rect().height() : static_cast<float>(state_.windowHeight);
        r.fillRect({0, 0, w, h}, state_.theme.scrim);
        const Rect p = panelRect();
        r.fillRect(p, state_.theme.bgRaised, radii().dialog);
        r.strokeRect(p, state_.theme.hairlineDefault, 1.0f, radii().dialog);
        r.drawText(ot::core::trW(L"Song Recognition (Shazam)"),
                   {p.left + 24.0f, p.top + 18.0f, p.right - 24.0f, p.top + 48.0f},
                   18.0f, state_.theme.fgPrimary, TextAlign::Left, true);

        auto drawBtn = [&](const Rect& br, std::wstring_view lbl, bool primary) {
            r.fillRect(br, primary ? state_.theme.accent.withAlpha(0.22f) : state_.theme.bgBase, br.height() * 0.5f);
            r.strokeRect(br, primary ? state_.theme.accent : state_.theme.hairlineDefault, 1.0f, br.height() * 0.5f);
            r.drawText(lbl, {br.left + 6.0f, br.top + 7.0f, br.right - 6.0f, br.bottom - 5.0f},
                       12.0f, primary ? state_.theme.accent : state_.theme.fgSecondary, TextAlign::Center, primary);
        };
        drawBtn(sourceBtn_->rect(), state_.recognizeUseMic ? L"Source: Microphone" : L"Source: System Audio", false);
        drawBtn(listenBtn_->rect(), state_.recognizeListening ? L"Listening..." : L"Listen Now", true);

        const Rect matchCard{p.left + 24.0f, p.top + 114.0f, p.right - 24.0f, p.top + 194.0f};
        r.fillRect(matchCard, state_.theme.bgBase, radii().surface);
        r.strokeRect(matchCard, state_.theme.hairlineSubtle, 1.0f, radii().surface);
        if (!state_.recognizeMatchTitle.empty()) {
            r.drawText(state_.recognizeMatchTitle,
                       {matchCard.left + 16.0f, matchCard.top + 14.0f, matchCard.right - 148.0f, matchCard.top + 40.0f},
                       16.0f, state_.theme.fgPrimary, TextAlign::Left, true);
            std::wstring sub = state_.recognizeMatchArtist;
            if (!state_.recognizeMatchAlbum.empty()) sub += L"  \u2022  " + state_.recognizeMatchAlbum;
            r.drawText(sub, {matchCard.left + 16.0f, matchCard.top + 44.0f, matchCard.right - 148.0f, matchCard.bottom - 12.0f},
                       12.5f, state_.theme.fgSecondary, TextAlign::Left);
            drawBtn(playBtn_->rect(), L"Play Match", true);
        } else {
            const std::wstring msg = state_.recognizeStatus.empty()
                ? L"Identify music playing on your PC or nearby microphone. Only acoustic signatures are sent."
                : state_.recognizeStatus;
            r.drawText(msg, {matchCard.left + 16.0f, matchCard.top + 20.0f, matchCard.right - 16.0f, matchCard.bottom - 14.0f},
                       12.5f, state_.theme.fgSecondary, TextAlign::Left, false, true);
        }

        r.drawText(ot::core::trW(L"RECENT RECOGNITIONS"), {p.left + 24.0f, p.top + 210.0f, p.right - 24.0f, p.top + 228.0f},
                   10.5f, state_.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        float y = p.top + 234.0f;
        const std::size_t maxHist = (std::min<std::size_t>)(state_.recognizeHistory.size(), 5);
        for (std::size_t i = 0; i < maxHist; ++i) {
            r.drawText(state_.recognizeHistory[i].first + L"  —  " + state_.recognizeHistory[i].second,
                       {p.left + 24.0f, y, p.right - 24.0f, y + 24.0f},
                       12.5f, state_.theme.fgSecondary, TextAlign::Left);
            y += 28.0f;
        }
        if (state_.recognizeHistory.empty()) {
            r.drawText(ot::core::trW(L"No recognized tracks yet."), {p.left + 24.0f, y, p.right - 24.0f, y + 24.0f},
                       12.0f, state_.theme.fgTertiary, TextAlign::Left);
        }
        drawBtn(closeBtn_->rect(), L"Close", false);
        paintChildren(c);
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.vk == VK_ESCAPE) { closeFromUi(); return true; }
        return false;
    }
    bool onMouseDown(const MouseEvent&) override { return true; }
private:
    Rect panelRect() const {
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float h = rect().height() > 1.f ? rect().height() : static_cast<float>(state_.windowHeight);
        const float pw = (std::min)(580.0f, (std::max)(420.0f, w - 80.0f));
        const float ph = (std::min)(440.0f, (std::max)(340.0f, h - 80.0f));
        return {(w - pw) * 0.5f, (h - ph) * 0.5f, (w + pw) * 0.5f, (h + ph) * 0.5f};
    }
    ShellState& state_;
    bool closing_ = false;
    ModalSlot* sourceBtn_ = nullptr;
    ModalSlot* listenBtn_ = nullptr;
    ModalSlot* playBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

template <class OverlayT>
void openOverlayIfMissing(Window& window, ShellState& state) {
    if (!window.findOverlay<OverlayT>()) window.pushOverlay(std::make_unique<OverlayT>(state), true);
}

class VisualizerOverlay final : public Widget, public OverlayLayer {
public:
    explicit VisualizerOverlay(ShellState& state) : state_(state) {
        focusable = true;
        hitTestVisible = true;
        for (int i = 0; i < 4; ++i) {
            auto* b = add<ModalSlot>();
            b->onClick = [this, i] { setModeIndex(i); };
            modeBtns_[static_cast<size_t>(i)] = b;
        }
        lyricsBtn_ = add<ModalSlot>();
        lyricsBtn_->onClick = [this] {
            state_.visualizerLyrics = !state_.visualizerLyrics;
            state_.requestVisualizerSettingsChange = true;
        };
        closeBtn_ = add<ModalSlot>();
        closeBtn_->onClick = [this] { closeFromUi(); };
        peaks_.fill(0.0f);
        smoothBands_.fill(0.0f);
        lastFrame_ = frame::realNow();
    }

    void closeFromUi() {
        if (closing_) return;
        closing_ = true;
        if (auto* w = window()) w->removeOverlay(this);
    }

    bool exiting() const override { return closing_; }
    bool coversWindow() const override { return true; }

    void layout() override {
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float top = 20.0f;
        const float btnH = 30.0f;
        const float gap = 8.0f;
        float x = 28.0f;
        const float modeW = 74.0f;
        for (int i = 0; i < 4; ++i) {
            modeBtns_[static_cast<size_t>(i)]->place({x, top, x + modeW, top + btnH});
            x += modeW + gap;
        }
        const float closeW = 92.0f;
        const float lyricsW = 86.0f;
        closeBtn_->place({w - 28.0f - closeW, top, w - 28.0f, top + btnH});
        lyricsBtn_->place({w - 28.0f - closeW - gap - lyricsW, top, w - 28.0f - closeW - gap, top + btnH});
    }

    void paint(Canvas& c) override {
        const float w = rect().width() > 1.f ? rect().width() : static_cast<float>(state_.windowWidth);
        const float h = rect().height() > 1.f ? rect().height() : static_cast<float>(state_.windowHeight);
        const double now = frame::realNow();
        const float dt = static_cast<float>(std::clamp(now - lastFrame_, 0.001, 0.1));
        lastFrame_ = now;
        if (!state_.reduceMotion && state_.playbackPlaying) phase_ += dt;

        // Smooth FFT decay honoring Reduced Motion.
        const float rise = state_.reduceMotion ? 0.35f : std::min(1.0f, dt * 18.0f);
        const float fall = state_.reduceMotion ? 0.12f : std::min(1.0f, dt * 5.2f);
        const float peakFall = state_.reduceMotion ? 0.04f : dt * 0.42f;
        for (size_t i = 0; i < 64; ++i) {
            const float target = std::clamp(state_.visualizerBands[i], 0.0f, 1.0f);
            smoothBands_[i] += (target - smoothBands_[i]) * (target > smoothBands_[i] ? rise : fall);
            if (smoothBands_[i] > peaks_[i]) peaks_[i] = smoothBands_[i];
            else peaks_[i] = std::max(0.0f, peaks_[i] - peakFall);
        }

        const auto& t = state_.theme;
        const Color accent = state_.coverAccentAvailable ? state_.coverAccent : t.accent;
        const Color brass = t.accent;
        const Color bg = t.bgSunken;
        const Color pillIdleBg = t.overlayHover;
        const Color pillIdleStroke = t.hairlineStrong;

        auto& r = c.renderer();
        c.fillRect({0, 0, w, h}, bg);

        // Ambient cover-tinted soft backdrop glows (no neon slop).
        const float bassPulse = state_.reduceMotion ? 0.0f : std::clamp(state_.visualizerBass, 0.0f, 1.0f);
        drawSoftGlow(c, {w * 0.5f, h * 0.46f}, std::max(w, h) * (0.46f + 0.06f * bassPulse),
                     accent.withAlpha(0.14f + 0.07f * bassPulse));
        drawSoftGlow(c, {w * 0.2f, h * 0.8f}, std::max(w, h) * 0.34f,
                     brass.withAlpha(0.06f));

        const std::string& mode = state_.visualizerMode;
        const Rect vizArea{48.0f, 80.0f, w - 48.0f, h - 138.0f};
        if (mode == "bars") paintBars(c, vizArea, accent, brass);
        else if (mode == "wave") paintWave(c, vizArea, accent, brass);
        else if (mode == "aurora") paintAurora(c, {0, 0, w, h}, accent, brass);
        else paintRing(c, vizArea, accent, brass);

        // Top mode selector strip + Lyrics + Close pills (vertically centered).
        auto pillTextRect = [](const Rect& pill, float sz) {
            const float bh = sz * 1.45f;
            const float ty = (pill.top + pill.bottom - bh) * 0.5f;
            return Rect{pill.left, ty, pill.right, ty + bh};
        };
        static constexpr const wchar_t* kModeLabels[4] = {L"Bars", L"Ring", L"Wave", L"Aurora"};
        static constexpr const char* kModeIds[4] = {"bars", "ring", "wave", "aurora"};
        for (int i = 0; i < 4; ++i) {
            const Rect br = modeBtns_[static_cast<size_t>(i)]->rect();
            const bool active = (mode == kModeIds[i]);
            c.fillPill(br, active ? brass.withAlpha(0.20f) : pillIdleBg);
            c.strokePill(br, active ? brass.withAlpha(0.75f) : pillIdleStroke, 1.0f);
            r.drawText(kModeLabels[i], pillTextRect(br, 12.0f), 12.0f, active ? brass : t.fgPrimary,
                       gfx::TextAlign::Center, active);
        }
        const Rect lyrBtn = lyricsBtn_->rect();
        c.fillPill(lyrBtn, state_.visualizerLyrics ? brass.withAlpha(0.18f) : pillIdleBg);
        c.strokePill(lyrBtn, state_.visualizerLyrics ? brass.withAlpha(0.65f) : pillIdleStroke, 1.0f);
        r.drawText(ot::core::trW(L"Lyrics"), pillTextRect(lyrBtn, 12.0f), 12.0f, state_.visualizerLyrics ? brass : t.fgSecondary,
                   gfx::TextAlign::Center, state_.visualizerLyrics);

        const Rect clsBtn = closeBtn_->rect();
        c.fillPill(clsBtn, pillIdleBg);
        c.strokePill(clsBtn, pillIdleStroke, 1.0f);
        r.drawText(ot::core::trW(L"Close (Esc)"), pillTextRect(clsBtn, 11.5f), 11.5f, t.fgPrimary, gfx::TextAlign::Center, false);

        // Optional sung lyric line above bottom-left track readout.
        if (state_.visualizerLyrics && state_.lyricsEnabled && state_.activeRichLyrics.synced &&
            !state_.activeRichLyrics.lines.empty()) {
            const int64_t adjPos = state_.playbackPositionMs - static_cast<int64_t>(state_.lyricsOffsetMs);
            const int idx = ot::lyrics::activeRichLineIndex(state_.activeRichLyrics, adjPos);
            if (idx >= 0 && static_cast<size_t>(idx) < state_.activeRichLyrics.lines.size()) {
                const auto& line = state_.activeRichLyrics.lines[static_cast<size_t>(idx)].text;
                if (!line.empty()) {
                    r.drawText(line, {48.0f, h - 134.0f, w - 48.0f, h - 98.0f},
                               20.0f, t.fgPrimary.withAlpha(0.92f), gfx::TextAlign::Left, true);
                }
            }
        }

        // Bottom-left track metadata & thin progress bar.
        const std::wstring trackTitle = state_.nowPlayingTitle.empty() ? L"Nothing playing" : state_.nowPlayingTitle;
        const std::wstring trackArtist = state_.nowPlayingArtist.empty() ? L"Play a track to drive the visualizer"
                                                                         : state_.nowPlayingArtist;
        r.drawText(trackTitle, {48.0f, h - 90.0f, w * 0.65f, h - 64.0f}, 18.0f, t.fgPrimary, gfx::TextAlign::Left, true);
        r.drawText(trackArtist, {48.0f, h - 64.0f, w * 0.65f, h - 44.0f}, 12.5f, t.fgSecondary, gfx::TextAlign::Left, false);

        const float barLeft = 48.0f;
        const float barRight = w - 48.0f;
        const float barY = h - 30.0f;
        c.fillRect({barLeft, barY - 1.5f, barRight, barY + 1.5f}, t.hairlineStrong, 1.5f);
        if (state_.playbackDurationMs > 0) {
            const float ratio = std::clamp(
                static_cast<float>(state_.playbackPositionMs) / static_cast<float>(state_.playbackDurationMs),
                0.0f, 1.0f);
            c.fillRect({barLeft, barY - 1.5f, barLeft + (barRight - barLeft) * ratio, barY + 1.5f}, brass, 1.5f);
        }
        const std::wstring hint = ot::core::trW(L"1–4 modes  ·  M cycle  ·  L lyrics  ·  V / Esc close");
        r.drawText(hint, {w * 0.55f, h - 62.0f, w - 48.0f, h - 42.0f}, 11.0f, t.fgTertiary,
                   gfx::TextAlign::Right, false);

        if (state_.playbackPlaying && !state_.reduceMotion) {
            frame::requestNext();
        }
    }

    bool onKeyDown(const KeyEvent& e) override {
        if (e.vk == VK_ESCAPE || (e.vk == 'V' && !e.ctrl && !e.alt && !e.shift)) {
            closeFromUi();
            return true;
        }
        if (e.vk == '1') { setModeIndex(0); return true; }
        if (e.vk == '2') { setModeIndex(1); return true; }
        if (e.vk == '3') { setModeIndex(2); return true; }
        if (e.vk == '4') { setModeIndex(3); return true; }
        if (e.vk == 'M' && !e.ctrl && !e.alt) {
            setModeIndex((currentModeIndex() + 1) % 4);
            return true;
        }
        if (e.vk == 'L' && !e.ctrl && !e.alt) {
            state_.visualizerLyrics = !state_.visualizerLyrics;
            state_.requestVisualizerSettingsChange = true;
            return true;
        }
        return false;
    }

    bool onMouseDown(const MouseEvent&) override { return true; }

private:
    int currentModeIndex() const {
        if (state_.visualizerMode == "bars") return 0;
        if (state_.visualizerMode == "wave") return 2;
        if (state_.visualizerMode == "aurora") return 3;
        return 1; // ring
    }

    void setModeIndex(int idx) {
        static constexpr const char* kIds[4] = {"bars", "ring", "wave", "aurora"};
        const int c = std::clamp(idx, 0, 3);
        state_.visualizerMode = kIds[c];
        state_.requestVisualizerSettingsChange = true;
        if (auto* w = window(); w && w->onInvalidate) w->onInvalidate();
    }

    void paintBars(Canvas& c, const Rect& area, const Color& accent, const Color& brass) {
        constexpr int kBars = 48;
        const float gap = 5.0f;
        const float totalW = area.width();
        const float barW = std::max(3.0f, (totalW - gap * (kBars - 1)) / kBars);
        const float baselineY = area.top + area.height() * 0.72f;
        const float maxH = area.height() * 0.62f;

        // Subtle baseline hairline.
        c.hline(area.left, area.right, baselineY, brass.withAlpha(0.24f));

        for (int i = 0; i < kBars; ++i) {
            const float v = smoothBands_[static_cast<size_t>(i)];
            const float p = peaks_[static_cast<size_t>(i)];
            const float x = area.left + i * (barW + gap);
            const float h = std::max(3.0f, v * maxH);
            const float frac = static_cast<float>(i) / static_cast<float>(kBars - 1);
            const Color col = Color{
                brass.r + (accent.r - brass.r) * frac,
                brass.g + (accent.g - brass.g) * frac,
                brass.b + (accent.b - brass.b) * frac,
                0.88f};
            c.fillRounded({x, baselineY - h, x + barW, baselineY}, std::min(3.0f, barW * 0.45f), col);
            // Held peak cap.
            if (p > 0.03f) {
                const float py = baselineY - p * maxH - 4.0f;
                c.fillRect({x, py - 2.0f, x + barW, py}, brass.withAlpha(0.92f), 1.0f);
            }
            // Faint reflection beneath baseline.
            const float refH = h * 0.28f;
            c.fillRounded({x, baselineY + 3.0f, x + barW, baselineY + 3.0f + refH},
                          std::min(2.5f, barW * 0.4f), col.withAlpha(0.18f));
        }
    }

    void paintRing(Canvas& c, const Rect& area, const Color& accent, const Color& brass) {
        const Point center{(area.left + area.right) * 0.5f, (area.top + area.bottom) * 0.5f - 10.0f};
        const float minDim = std::min(area.width(), area.height());
        const float innerR = std::clamp(minDim * 0.21f, 70.0f, 148.0f);
        const float maxBar = std::clamp(minDim * 0.22f, 52.0f, 140.0f);
        const float bass = state_.reduceMotion ? 0.0f : std::clamp(state_.visualizerBass, 0.0f, 1.0f);

        // Expanding beat rings.
        if (bass > 0.25f) {
            c.strokeCircle(center, innerR + maxBar * (0.45f + 0.45f * bass),
                           brass.withAlpha(0.18f * bass), 1.5f);
        }
        c.strokeCircle(center, innerR - 4.0f, brass.withAlpha(0.32f), 1.25f);
        c.fillCircle(center, innerR - 10.0f, state_.theme.bgRaised.withAlpha(0.94f));
        c.strokeCircle(center, innerR - 10.0f, state_.theme.hairlineDefault, 1.0f);

        // Mirrored radial spectrum bars (64 bins around 360 deg).
        constexpr int kSpokes = 64;
        const float twoPi = 6.2831853f;
        for (int i = 0; i < kSpokes; ++i) {
            const int bin = i < kSpokes / 2 ? i : (kSpokes - 1 - i);
            const float v = smoothBands_[static_cast<size_t>(bin)];
            const float len = 6.0f + v * maxBar;
            const float angle = (static_cast<float>(i) / kSpokes) * twoPi - 1.5707963f;
            const float cs = std::cos(angle);
            const float sn = std::sin(angle);
            const float r0 = innerR + 4.0f;
            const float r1 = r0 + len;
            const float frac = static_cast<float>(bin) / static_cast<float>(kSpokes / 2);
            const Color col = Color{
                brass.r + (accent.r - brass.r) * frac,
                brass.g + (accent.g - brass.g) * frac,
                brass.b + (accent.b - brass.b) * frac,
                0.78f + 0.20f * v};
            c.line({center.x + cs * r0, center.y + sn * r0},
                   {center.x + cs * r1, center.y + sn * r1}, col, 3.2f);
        }

        // Center vinyl/brass emblem.
        const std::wstring mono = state_.nowPlayingTitle.empty() ? L"♪" : state_.nowPlayingTitle.substr(0, 1);
        c.renderer().drawText(mono, {center.x - 40.0f, center.y - 26.0f, center.x + 40.0f, center.y + 26.0f},
                              34.0f, brass.withAlpha(0.88f), gfx::TextAlign::Center, true);
    }

    void paintWave(Canvas& c, const Rect& area, const Color& accent, const Color& brass) {
        const float midY = (area.top + area.bottom) * 0.5f;
        const float amp = area.height() * 0.34f;
        c.hline(area.left, area.right, midY, state_.theme.hairlineSubtle);

        constexpr size_t kPts = 128;
        std::array<Point, kPts> pts{};
        for (int layer = 2; layer >= 0; --layer) {
            const float layerScale = layer == 0 ? 1.0f : (layer == 1 ? 0.72f : 0.48f);
            const float phaseOff = layer * 0.55f;
            for (size_t i = 0; i < kPts; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(kPts - 1);
                const float env = std::sin(u * 3.1415926f); // smooth tapered ends
                const float sample = state_.visualizerWave[(i * 2) % state_.visualizerWave.size()];
                const float breath = state_.reduceMotion ? 0.0f
                    : 0.06f * std::sin(phase_ * 2.2f + u * 8.0f + phaseOff);
                const float y = midY + (sample * 1.4f + breath) * amp * env * layerScale;
                pts[i] = {area.left + u * area.width(), y};
            }
            const Color col = layer == 0 ? brass.withAlpha(0.95f)
                            : layer == 1 ? accent.withAlpha(0.45f)
                                         : accent.withAlpha(0.20f);
            c.polyline(pts.data(), kPts, col, layer == 0 ? 2.6f : 1.5f, false);
        }
    }

    void paintAurora(Canvas& c, const Rect& full, const Color& accent, const Color& brass) {
        const float w = full.width();
        const float h = full.height();
        const float bass = std::clamp(state_.visualizerBass, 0.0f, 1.0f);
        const float mid = std::clamp(state_.visualizerMid, 0.0f, 1.0f);
        const float treble = std::clamp(state_.visualizerTreble, 0.0f, 1.0f);
        const float t = state_.reduceMotion ? 0.0f : phase_;

        // Smooth ambient wash (zero banding).
        drawSoftGlow(c, {w * 0.50f, h * 0.45f}, std::max(w, h) * (0.56f + 0.08f * bass),
                     accent.withAlpha(0.16f + 0.08f * bass));

        // Layered flowing silk aurora curtains responding to bass, mid, and treble.
        constexpr size_t kPts = 96;
        std::array<Point, kPts> pts{};
        auto& r = c.renderer();
        for (int curtain = 0; curtain < 4; ++curtain) {
            const float fc = static_cast<float>(curtain);
            const float energy = curtain == 0 ? bass : (curtain == 1 ? mid : (curtain == 2 ? treble : 0.5f * (bass + mid)));
            const float baseY = h * (0.32f + 0.11f * fc);
            const float amp = h * (0.08f + 0.09f * energy);
            const Color col = (curtain % 2 == 0) ? brass : accent;

            // Vertical aurora veil ribbons drawn from the flowing spine.
            for (size_t i = 0; i < kPts; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(kPts - 1);
                const float wave = std::sin(u * 6.2831853f * (1.1f + 0.25f * fc) + t * (0.55f + 0.12f * fc) + fc * 1.4f)
                                 + 0.45f * std::cos(u * 11.0f - t * 0.38f + fc);
                const float y = baseY + wave * amp * std::sin(u * 3.1415926f);
                pts[i] = {u * w, y};
            }
            const float stripW = w / static_cast<float>(kPts - 1) + 1.5f;
            for (size_t i = 0; i + 1 < kPts; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(kPts - 1);
                const float env = std::sin(u * 3.1415926f);
                const float hRibbon = h * (0.16f + 0.16f * energy) * env;
                const float alphaTop = (0.03f + 0.09f * energy) * env;
                r.fillVerticalGradient({pts[i].x, pts[i].y - hRibbon * 0.65f, pts[i].x + stripW, pts[i].y + hRibbon * 0.35f},
                                       col.withAlpha(0.0f), col.withAlpha(alphaTop));
                r.fillVerticalGradient({pts[i].x, pts[i].y + hRibbon * 0.35f, pts[i].x + stripW, pts[i].y + hRibbon * 0.90f},
                                       col.withAlpha(alphaTop * 0.85f), col.withAlpha(0.0f));
            }
            // Crisp luminous spine filament along each curtain.
            c.polyline(pts.data(), kPts, col.withAlpha(0.28f + 0.32f * energy), curtain == 0 ? 1.8f : 1.1f, false);
        }

        // Subtle drifting motes reacting to treble.
        for (int m = 0; m < 22; ++m) {
            const float fm = static_cast<float>(m);
            const float x = std::fmod(fm * 0.173f + t * 0.015f, 1.0f) * w;
            const float y = (0.14f + 0.66f * std::fmod(fm * 0.317f + 0.02f * std::sin(t * 0.7f + fm), 1.0f)) * h;
            const float sz = 1.4f + 2.0f * treble;
            c.fillCircle({x, y}, sz, brass.withAlpha(0.18f + 0.28f * treble));
        }
    }

    static void drawSoftGlow(Canvas& c, Point center, float radius, const Color& col) {
        if (radius <= 1.0f || col.a <= 0.001f) return;
        constexpr int kRings = 28;
        for (int i = kRings; i >= 1; --i) {
            const float frac = static_cast<float>(i) / static_cast<float>(kRings);
            // Smooth quadratic falloff across 28 concentric steps eliminates visible banding.
            const float alpha = col.a * (1.0f / static_cast<float>(kRings)) * (1.8f * (1.0f - frac * 0.65f));
            c.fillCircle(center, radius * frac, col.withAlpha(alpha));
        }
    }

    ShellState& state_;
    bool closing_ = false;
    double lastFrame_ = 0.0;
    float phase_ = 0.0f;
    std::array<float, 64> smoothBands_{};
    std::array<float, 64> peaks_{};
    std::array<ModalSlot*, 4> modeBtns_{};
    ModalSlot* lyricsBtn_ = nullptr;
    ModalSlot* closeBtn_ = nullptr;
};

template <class OverlayT>
void closeOverlay(Window& window) {
    if (auto* overlay = window.findOverlay<OverlayT>()) overlay->closeFromUi();
}

class RenameQueueDialogOverlay final : public ModalPanelOverlay {
public:
    explicit RenameQueueDialogOverlay(ShellState& state) : ModalPanelOverlay(state) {
        nameBox_ = add<TextBox>(TextBox::Look::Field, L"Queue name");
        nameBox_->setConfig({120, false, false, false, false});
        nameBox_->setText(state_.renameQueueDraft, false);
        nameBox_->onChange = [this](const std::wstring& txt) { state_.renameQueueDraft = txt; };
        nameBox_->onSubmit = [this](const std::wstring&) { submit(); };
        nameBox_->onEscape = [this] { closeFromUi(); };
        cancelBtn_ = add<ModalSlot>();
        cancelBtn_->onClick = [this] { closeFromUi(); };
        saveBtn_ = add<ModalSlot>();
        saveBtn_->onClick = [this] { submit(); };
    }

    Widget* initialFocus(Widget*) override { return nameBox_; }

    void syncFromState() {
        if (nameBox_ && !nameBox_->focused() && nameBox_->text() != state_.renameQueueDraft)
            nameBox_->setText(state_.renameQueueDraft, false);
    }

    void layout() override {
        const Rect content = shellContentRect(state_);
        const float pw = (std::min)(440.0f, (std::max)(320.0f, content.width() - 48.0f));
        const float ph = 200.0f;
        panel_ = {content.left + (content.width() - pw) * 0.5f, content.top + (content.height() - ph) * 0.5f,
                  content.left + (content.width() + pw) * 0.5f, content.top + (content.height() + ph) * 0.5f};
        nameBox_->setRect({panel_.left + 24.0f, panel_.top + 88.0f, panel_.right - 24.0f, panel_.top + 124.0f});
        cancelBtn_->place({panel_.right - 214.0f, panel_.bottom - 54.0f, panel_.right - 126.0f, panel_.bottom - 20.0f});
        saveBtn_->place({panel_.right - 116.0f, panel_.bottom - 54.0f, panel_.right - 24.0f, panel_.bottom - 20.0f});
    }

protected:
    void paintPanelContent(ot::gfx::Renderer& r) override {
        r.drawText(ot::core::trW(L"Rename queue"), {panel_.left + 24.0f, panel_.top + 20.0f, panel_.right - 24.0f, panel_.top + 50.0f},
                   20.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(ot::core::trW(L"QUEUE NAME"), {panel_.left + 24.0f, panel_.top + 68.0f, panel_.right - 24.0f, panel_.top + 84.0f},
                   8.5f, state_.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        paintControlSurface(r, state_, cancelBtn_->rect(), 8.0f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Cancel"), cancelBtn_->rect(), 11.0f, state_.theme.fgSecondary, false);
        paintControlSurface(r, state_, saveBtn_->rect(), 8.0f, false, true, false);
        paintButtonLabel(r, ot::core::trW(L"Rename"), saveBtn_->rect(), 11.0f, state_.theme.onAccent, true);
    }

private:
    void submit() {
        std::wstring trimmed = state_.renameQueueDraft;
        while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.erase(trimmed.begin());
        while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.pop_back();
        if (trimmed.empty()) {
            if (auto* w = window()) w->setFocus(nameBox_);
            return;
        }
        state_.renameQueueDraft = trimmed;
        state_.requestCommitRenameQueue = true;
        closeFromUi();
    }
    TextBox* nameBox_ = nullptr;
    ModalSlot* cancelBtn_ = nullptr;
    ModalSlot* saveBtn_ = nullptr;
};

class UninstallConfirmOverlay final : public ModalPanelOverlay {
public:
    explicit UninstallConfirmOverlay(ShellState& state) : ModalPanelOverlay(state) {
        cancelBtn_ = add<ModalSlot>();
        cancelBtn_->onClick = [this] { closeFromUi(); };
        confirmBtn_ = add<ModalSlot>();
        confirmBtn_->onClick = [this] {
            state_.requestConfirmUninstall = true;
            closeFromUi();
        };
    }

    void layout() override {
        const Rect content = shellContentRect(state_);
        const float pw = (std::min)(460.0f, (std::max)(340.0f, content.width() - 48.0f));
        const float ph = 216.0f;
        panel_ = {content.left + (content.width() - pw) * 0.5f, content.top + (content.height() - ph) * 0.5f,
                  content.left + (content.width() + pw) * 0.5f, content.top + (content.height() + ph) * 0.5f};
        cancelBtn_->place({panel_.right - 244.0f, panel_.bottom - 54.0f, panel_.right - 146.0f, panel_.bottom - 20.0f});
        confirmBtn_->place({panel_.right - 136.0f, panel_.bottom - 54.0f, panel_.right - 24.0f, panel_.bottom - 20.0f});
    }

protected:
    void onClosing() override { state_.uninstallConfirmOpen = false; }

    void paintPanelContent(ot::gfx::Renderer& r) override {
        r.drawText(ot::core::trW(L"Uninstall OmniTune?"), {panel_.left + 24.0f, panel_.top + 20.0f, panel_.right - 24.0f, panel_.top + 50.0f},
                   20.0f, state_.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring body = state_.uninstallCommandText.empty()
            ? L"No registered uninstaller was found (portable build). Open Windows Installed Apps or delete this folder manually."
            : L"This will launch the OmniTune Setup uninstaller where you can choose whether to keep your settings and library.";
        r.drawText(body, {panel_.left + 24.0f, panel_.top + 62.0f, panel_.right - 24.0f, panel_.bottom - 70.0f},
                   12.0f, state_.theme.fgSecondary, TextAlign::Left, false, true);
        paintControlSurface(r, state_, cancelBtn_->rect(), 8.0f, false, false, false);
        paintButtonLabel(r, ot::core::trW(L"Cancel"), cancelBtn_->rect(), 11.0f, state_.theme.fgSecondary, false);
        paintControlSurface(r, state_, confirmBtn_->rect(), 8.0f, false, true, false);
        paintButtonLabel(r, state_.uninstallCommandText.empty() ? ot::core::trW(L"Open Apps") : ot::core::trW(L"Uninstall"),
                         confirmBtn_->rect(), 11.0f, state_.theme.onAccent, true);
    }

private:
    ModalSlot* cancelBtn_ = nullptr;
    ModalSlot* confirmBtn_ = nullptr;
};

} // namespace

bool shellOverlayOpenImpl(const Window& window, ShellOverlayId overlay) {
    switch (overlay) {
    case ShellOverlayId::ShortcutSheet: return window.findOverlay<ShortcutSheetOverlay>() != nullptr;
    case ShellOverlayId::CastPicker: return window.findOverlay<CastPickerOverlay>() != nullptr;
    case ShellOverlayId::RemoteQr: return window.findOverlay<RemoteQrOverlay>() != nullptr;
    case ShellOverlayId::VideoPicker: return window.findOverlay<VideoPickerOverlay>() != nullptr;
    case ShellOverlayId::MatchPicker: return window.findOverlay<MatchPickerOverlay>() != nullptr;
    case ShellOverlayId::ImportDialog: return window.findOverlay<ImportDialogOverlay>() != nullptr;
    case ShellOverlayId::TagEditor: return window.findOverlay<TagEditorOverlay>() != nullptr;
    case ShellOverlayId::LyricsPicker: return window.findOverlay<LyricsPickerOverlay>() != nullptr;
    case ShellOverlayId::RadioCountryMenu: return window.findOverlay<RadioCountryMenuOverlay>() != nullptr;
    case ShellOverlayId::RadioCustomDialog: return window.findOverlay<RadioCustomDialogOverlay>() != nullptr;
    case ShellOverlayId::LyricsFullscreen: return window.findOverlay<LyricsFullscreenOverlay>() != nullptr;
    case ShellOverlayId::Visualizer: return window.findOverlay<VisualizerOverlay>() != nullptr;
    case ShellOverlayId::ShareCard: return window.findOverlay<ShareCardOverlay>() != nullptr;
    case ShellOverlayId::RecognizeSong: return window.findOverlay<RecognizeSongOverlay>() != nullptr;
    case ShellOverlayId::RenameQueueDialog: return window.findOverlay<RenameQueueDialogOverlay>() != nullptr;
    case ShellOverlayId::UninstallConfirmDialog: return window.findOverlay<UninstallConfirmOverlay>() != nullptr;
    case ShellOverlayId::ConnectScreen: return window.findOverlay<ConnectScreenOverlay>() != nullptr;
    }
    return false;
}

void openShellOverlayImpl(Window& window, ShellState& state, ShellOverlayId overlay) {
    switch (overlay) {
    case ShellOverlayId::ShortcutSheet: openOverlayIfMissing<ShortcutSheetOverlay>(window, state); break;
    case ShellOverlayId::CastPicker: openOverlayIfMissing<CastPickerOverlay>(window, state); break;
    case ShellOverlayId::RemoteQr: openOverlayIfMissing<RemoteQrOverlay>(window, state); break;
    case ShellOverlayId::VideoPicker: openOverlayIfMissing<VideoPickerOverlay>(window, state); break;
    case ShellOverlayId::MatchPicker: openOverlayIfMissing<MatchPickerOverlay>(window, state); break;
    case ShellOverlayId::ImportDialog: openOverlayIfMissing<ImportDialogOverlay>(window, state); break;
    case ShellOverlayId::TagEditor: openOverlayIfMissing<TagEditorOverlay>(window, state); break;
    case ShellOverlayId::LyricsPicker: openOverlayIfMissing<LyricsPickerOverlay>(window, state); break;
    case ShellOverlayId::RadioCountryMenu: openOverlayIfMissing<RadioCountryMenuOverlay>(window, state); break;
    case ShellOverlayId::RadioCustomDialog: openOverlayIfMissing<RadioCustomDialogOverlay>(window, state); break;
    case ShellOverlayId::LyricsFullscreen: openOverlayIfMissing<LyricsFullscreenOverlay>(window, state); break;
    case ShellOverlayId::Visualizer: openOverlayIfMissing<VisualizerOverlay>(window, state); break;
    case ShellOverlayId::ShareCard: openOverlayIfMissing<ShareCardOverlay>(window, state); break;
    case ShellOverlayId::RecognizeSong: openOverlayIfMissing<RecognizeSongOverlay>(window, state); break;
    case ShellOverlayId::RenameQueueDialog: openOverlayIfMissing<RenameQueueDialogOverlay>(window, state); break;
    case ShellOverlayId::UninstallConfirmDialog: openOverlayIfMissing<UninstallConfirmOverlay>(window, state); break;
    case ShellOverlayId::ConnectScreen: openOverlayIfMissing<ConnectScreenOverlay>(window, state); break;
    }
}

void closeShellOverlayImpl(Window& window, ShellState&, ShellOverlayId overlay) {
    switch (overlay) {
    case ShellOverlayId::ShortcutSheet: closeOverlay<ShortcutSheetOverlay>(window); break;
    case ShellOverlayId::CastPicker: closeOverlay<CastPickerOverlay>(window); break;
    case ShellOverlayId::RemoteQr: closeOverlay<RemoteQrOverlay>(window); break;
    case ShellOverlayId::VideoPicker: closeOverlay<VideoPickerOverlay>(window); break;
    case ShellOverlayId::MatchPicker: closeOverlay<MatchPickerOverlay>(window); break;
    case ShellOverlayId::ImportDialog: closeOverlay<ImportDialogOverlay>(window); break;
    case ShellOverlayId::TagEditor: closeOverlay<TagEditorOverlay>(window); break;
    case ShellOverlayId::LyricsPicker: closeOverlay<LyricsPickerOverlay>(window); break;
    case ShellOverlayId::RadioCountryMenu: closeOverlay<RadioCountryMenuOverlay>(window); break;
    case ShellOverlayId::RadioCustomDialog: closeOverlay<RadioCustomDialogOverlay>(window); break;
    case ShellOverlayId::LyricsFullscreen: closeOverlay<LyricsFullscreenOverlay>(window); break;
    case ShellOverlayId::Visualizer: closeOverlay<VisualizerOverlay>(window); break;
    case ShellOverlayId::ShareCard: closeOverlay<ShareCardOverlay>(window); break;
    case ShellOverlayId::RecognizeSong: closeOverlay<RecognizeSongOverlay>(window); break;
    case ShellOverlayId::RenameQueueDialog: closeOverlay<RenameQueueDialogOverlay>(window); break;
    case ShellOverlayId::UninstallConfirmDialog: closeOverlay<UninstallConfirmOverlay>(window); break;
    case ShellOverlayId::ConnectScreen: closeOverlay<ConnectScreenOverlay>(window); break;
    }
}

void syncShellOverlays(Window& window, ShellState& state) {
    if (state.homeCustomizeOpen) {
        state.homeCustomizeOpen = false;
        openHomeCustomizeMenu(state);
    }
    if (state.route != Route::Radio) {
        closeOverlay<RadioCountryMenuOverlay>(window);
        closeOverlay<RadioCustomDialogOverlay>(window);
    }
    if (state.connectScreenOpen && !window.findOverlay<ConnectScreenOverlay>())
        openOverlayIfMissing<ConnectScreenOverlay>(window, state);
    else if (!state.connectScreenOpen && window.findOverlay<ConnectScreenOverlay>())
        closeOverlay<ConnectScreenOverlay>(window);
    if (auto* video = window.findOverlay<VideoPickerOverlay>()) video->syncFromState();
    if (auto* match = window.findOverlay<MatchPickerOverlay>()) match->syncFromState();
    if (auto* imp = window.findOverlay<ImportDialogOverlay>()) imp->syncFromState();
    if (auto* tag = window.findOverlay<TagEditorOverlay>()) tag->syncFromState();
    if (auto* lyrics = window.findOverlay<LyricsPickerOverlay>()) lyrics->syncFromState();
    if (auto* cast = window.findOverlay<CastPickerOverlay>()) cast->syncFromState();
    if (auto* custom = window.findOverlay<RadioCustomDialogOverlay>()) custom->syncFromState();
    if (auto* rq = window.findOverlay<RenameQueueDialogOverlay>()) rq->syncFromState();
}

} // namespace ot::ui::detail
