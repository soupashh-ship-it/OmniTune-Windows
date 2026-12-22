#include "ui/ShellRetained.h"

#include "core/I18n.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Controls.h"
#include "ui/ArtistTrackInfoPage.h"
#include "ui/AudiobooksPage.h"
#include "ui/CollapsingHeader.h"
#include "ui/HomeSearchPage.h"
#include "ui/LocalDownloadsPage.h"
#include "ui/NowPlayingLayout.h"
#include "ui/PodcastsSocialProfilePage.h"
#include "ui/StatsReleasesPage.h"
#include "ui/RadioSmartPages.h"
#include "ui/SettingsStudioPages.h"
#include "ui/CollectionPage.h"
#include "ui/PageHost.h"
#include "ui/ShelfTrack.h"
#include "ui/TrackTable.h"
#include "ui/Layout.h"
#include "ui/Popups.h"
#include "ui/ShellInternal.h"
#include "ui/ShellOverlays.h"
#include "ui/SidebarLayout.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <typeinfo>
#include <string>
#include <vector>

namespace ot::ui::detail {

namespace {

struct FieldSpec {
    FieldId id;
    TextBox::Look look;
    TextBox::Config config;
    std::wstring ShellState::* textMember;
    bool ShellState::* focusedMember;
    const wchar_t* placeholder;
    bool inSettingsScroll;
};

constexpr std::array<FieldSpec, static_cast<std::size_t>(FieldId::Count)> kFieldSpecs{{
    {FieldId::SearchQuery, TextBox::Look::Search, {256, false, false, false, false}, &ShellState::query,
     &ShellState::searchFocused, L"Search songs, artists, albums and more", false},
    {FieldId::LibraryFilter, TextBox::Look::Field, {128, false, false, false, false}, &ShellState::libraryFilter,
     &ShellState::libraryFilterFocused, L"Filter...", false},
    {FieldId::ListenBrainzUsername, TextBox::Look::Field, {128, false, false, false, false},
     &ShellState::listenBrainzUsername, &ShellState::listenBrainzUsernameFocused, L"ListenBrainz username", false},
    {FieldId::LocalFilesFilter, TextBox::Look::Field, {128, false, false, false, false},
     &ShellState::localFilesFilter, &ShellState::localFilesFilterFocused, L"Filter songs, albums, artists\u2026", false},
    {FieldId::DownloadsUrl, TextBox::Look::Field, {2048, false, false, true, false}, &ShellState::youtubeUrl,
     &ShellState::youtubeUrlFocused, L"YouTube URL or video ID", false},
    {FieldId::PlaylistImportUrl, TextBox::Look::Field, {2048, false, false, true, false},
     &ShellState::playlistImportUrl, &ShellState::playlistImportUrlFocused,
     L"Paste YouTube Music, Deezer, Apple Music, or TIDAL link", false},
    {FieldId::PlaylistName, TextBox::Look::Field, {120, false, false, false, false}, &ShellState::playlistNameInput,
     &ShellState::playlistNameFocused, L"Playlist name", false},
    {FieldId::PlaylistDescription, TextBox::Look::Field, {500, false, false, false, false},
     &ShellState::playlistDescriptionInput, &ShellState::playlistDescriptionFocused, L"Description (optional)", false},
    {FieldId::AutoEqSearch, TextBox::Look::Search, {128, false, false, false, false}, &ShellState::autoEqSearchQuery,
     &ShellState::autoEqSearchFocused, L"Search 8,800+ AutoEq profiles", false},
    {FieldId::ProxyHost, TextBox::Look::Field, {256, false, false, true, false}, &ShellState::proxyHost,
     &ShellState::proxyHostFocused, L"127.0.0.1", true},
    {FieldId::ProxyPort, TextBox::Look::Field, {5, true, false, true, false}, &ShellState::proxyPort,
     &ShellState::proxyPortFocused, L"7890", true},
    {FieldId::ProxyUser, TextBox::Look::Field, {128, false, false, true, false}, &ShellState::proxyUser,
     &ShellState::proxyUserFocused, L"Username (optional)", true},
    {FieldId::ProxyPassword, TextBox::Look::Field, {256, false, true, true, false}, &ShellState::proxyPassword,
     &ShellState::proxyPasswordFocused, L"Password (optional)", true},
    {FieldId::PodcastQuery, TextBox::Look::Search, {512, false, false, false, false}, &ShellState::podcastQuery,
     &ShellState::podcastQueryFocused, L"Search podcasts or paste an RSS feed URL...", false},
    {FieldId::RadioSearch, TextBox::Look::Search, {128, false, false, false, false}, &ShellState::radioSearchQuery,
     &ShellState::radioSearchFocused, L"Search stations by name", false},
    {FieldId::LyricsText, TextBox::Look::Field, {512, false, false, false, false}, &ShellState::lyricsTextEntry,
     &ShellState::lyricsTextFocused, L"Type or edit one lyric line", false},
    {FieldId::SmartListName, TextBox::Look::Field, {100, false, false, false, false}, &ShellState::smartListNameInput,
     &ShellState::smartListNameFocused, L"List name", false},
    {FieldId::SmartListValue, TextBox::Look::Field, {80, false, false, false, false}, &ShellState::smartListValueInput,
     &ShellState::smartListValueFocused, L"Rule value", false},
    {FieldId::StationMixName, TextBox::Look::Field, {80, false, false, false, false}, &ShellState::stationMixName,
     &ShellState::stationMixNameFocused, L"Name this station", false},
    {FieldId::StationMixArtist, TextBox::Look::Field, {180, false, false, false, false}, &ShellState::stationMixArtist,
     &ShellState::stationMixArtistFocused, L"Artist or song name", false},
    {FieldId::StationMixTags, TextBox::Look::Field, {180, false, false, false, false}, &ShellState::stationMixTags,
     &ShellState::stationMixTagsFocused, L"Tags separated by commas", false},
    {FieldId::StationMixEraFrom, TextBox::Look::Field, {4, true, false, false, false}, &ShellState::stationMixEraFrom,
     &ShellState::stationMixEraFromFocused, L"From year", false},
    {FieldId::StationMixEraTo, TextBox::Look::Field, {4, true, false, false, false}, &ShellState::stationMixEraTo,
     &ShellState::stationMixEraToFocused, L"To year", false},
    {FieldId::JamInvite, TextBox::Look::Field, {2048, false, false, true, false}, &ShellState::jamInviteInput,
     &ShellState::jamInviteFocused, L"Paste omnitune://jam/... invite link", false},
    {FieldId::BlendInvite, TextBox::Look::Field, {2048, false, false, true, false}, &ShellState::blendInviteInput,
     &ShellState::blendInviteFocused, L"Paste omnitune://blend/... invite", false},
}};

class ScrollContentBox final : public Widget {
public:
    explicit ScrollContentBox() { hitTestVisible = false; }
    float preferredH = 0.0f;
    float preferredHeight(float) override { return preferredH; }
    void paint(Canvas& c) override { paintChildren(c); }
};

class ShellScrollView final : public ScrollView {
public:
    ShellScrollView() { contentBox_ = setContent<ScrollContentBox>(); }
    ScrollContentBox* contentBox() const { return contentBox_; }
    float gutterRightPad = 0.0f;
    std::function<void()> onUserScroll;

    bool onWheel(float dy, float dx, const MouseEvent& e) override {
        const bool handled = ScrollView::onWheel(dy, dx, e);
        if (handled && onUserScroll) onUserScroll();
        return handled;
    }

    bool onKeyDown(const KeyEvent& e) override {
        const bool handled = ScrollView::onKeyDown(e);
        if (handled && onUserScroll) onUserScroll();
        return handled;
    }

    Widget* hitTest(Point p) override {
        if (!visible() || !rect().contains(p)) return nullptr;
        const float barLeft = rect().right - 12.0f - gutterRightPad;
        if (maxScroll() > 0.0f && p.x >= barLeft) return this;
        return Widget::hitTest(p);
    }

    bool onMouseDown(const MouseEvent& e) override {
        const float barLeft = rect().right - 12.0f - gutterRightPad;
        if (maxScroll() <= 0.0f || e.pos.x < barLeft) return false;
        if (onUserScroll) onUserScroll();
        MouseEvent forwarded = e;
        forwarded.pos.x = rect().right - 4.0f;
        return ScrollView::onMouseDown(forwarded);
    }

    void onMouseMove(const MouseEvent& e) override {
        ScrollView::onMouseMove({{e.pos.x + gutterRightPad, e.pos.y}, e.windowPos, e.button, e.clicks});
    }

private:
    ScrollContentBox* contentBox_ = nullptr;
};

class ShellActionButton final : public Button {
public:
    explicit ShellActionButton(std::string key, std::wstring tip = {})
        : Button(ButtonKind::Icon), key_(std::move(key)) {
        if (!tip.empty()) setTooltip(std::move(tip));
    }
    const std::string& focusKey() const { return key_; }
    std::function<bool(const KeyEvent&)> onKey;
    FocusShape shape = FocusShape::Rect;
    void paint(Canvas& c) override { paintChildren(c); }
    bool onKeyDown(const KeyEvent& e) override {
        return (onKey && onKey(e)) || Button::onKeyDown(e);
    }
    FocusShape focusShape() const override { return shape; }
private:
    std::string key_;
};

class ShellSeekControl final : public Widget {
public:
    ShellSeekControl(ShellState& state, bool inPlayerBar) : state_(state), inPlayerBar_(inPlayerBar) {
        focusable = true;
        setTooltip(inPlayerBar ? ot::core::trW(L"Seek") : ot::core::trW(L"Now Playing seek"));
    }
    FocusShape focusShape() const override { return FocusShape::Pill; }
    LPCWSTR cursor() const override { return IDC_HAND; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        apply(e.windowPos.x);
        return true;
    }
    void onMouseMove(const MouseEvent& e) override { if (pressed()) apply(e.windowPos.x); }
    void onMouseUp(const MouseEvent& e) override { if (e.button == MouseButton::Left) apply(e.windowPos.x); }
    bool activatable() const override { return true; }
    bool onActivate() override {
        state_.seekFocused = true;
        state_.seekFocusedInPlayerBar = inPlayerBar_;
        return true;
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.ctrl || e.alt) return false;
        if (e.vk == VK_RETURN) return onActivate();
        if (state_.playbackDurationMs <= 0) return false;
        int64_t target = state_.playbackPositionMs;
        switch (e.vk) {
        case VK_LEFT: target -= 5'000; break;
        case VK_RIGHT: target += 5'000; break;
        case VK_PRIOR: target -= 30'000; break;
        case VK_NEXT: target += 30'000; break;
        case VK_HOME: target = 0; break;
        case VK_END: target = state_.playbackDurationMs; break;
        default: return false;
        }
        state_.seekFocused = true;
        state_.seekFocusedInPlayerBar = inPlayerBar_;
        state_.requestSeekMs = std::clamp<int64_t>(target, 0, state_.playbackDurationMs);
        return true;
    }
private:
    void apply(float x) {
        if (state_.playbackDurationMs <= 0 || rect().width() <= 0.0f) return;
        const Rect bounds = toWindow(rect());
        const float ratio = std::clamp((x - bounds.left) / bounds.width(), 0.0f, 1.0f);
        state_.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state_.playbackDurationMs));
        state_.seekFocused = true;
        state_.seekFocusedInPlayerBar = inPlayerBar_;
    }
    ShellState& state_;
    bool inPlayerBar_ = false;
};

class ShellVolumeControl final : public Widget {
public:
    explicit ShellVolumeControl(ShellState& state) : state_(state) {
        focusable = true;
        setTooltip(ot::core::trW(L"Volume"));
    }
    FocusShape focusShape() const override { return FocusShape::Pill; }
    LPCWSTR cursor() const override { return IDC_HAND; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        if (e.windowPos.x >= toWindow(rect()).left + 30.0f) state_.volumeDragging = true;
        apply(e.windowPos.x, true);
        return true;
    }
    void onMouseMove(const MouseEvent& e) override { if (pressed() && state_.volumeDragging) apply(e.windowPos.x, false); }
    void onMouseUp(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return;
        const bool wasDragging = state_.volumeDragging;
        state_.volumeDragging = false;
        apply(e.windowPos.x, !wasDragging);
    }
    void onPointerCancel() override { state_.volumeDragging = false; }
    bool activatable() const override { return true; }
    bool onActivate() override {
        if (state_.volumePercent > 0) {
            state_.volumeBeforeMute = state_.volumePercent;
            state_.volumePercent = 0;
        } else state_.volumePercent = (std::max)(1, state_.volumeBeforeMute);
        state_.requestAudioSettingsChange = true;
        return true;
    }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.ctrl || e.alt) return false;
        int value = state_.volumePercent;
        if (e.vk == VK_HOME) value = 0;
        else if (e.vk == VK_END) value = 100;
        else if (e.vk == VK_LEFT || e.vk == VK_DOWN) value -= 5;
        else if (e.vk == VK_RIGHT || e.vk == VK_UP) value += 5;
        else return false;
        state_.volumePercent = std::clamp(value, 0, 100);
        if (state_.volumePercent > 0) state_.volumeBeforeMute = state_.volumePercent;
        state_.requestAudioSettingsChange = true;
        return true;
    }
private:
    void apply(float x, bool allowMuteIcon) {
        const Rect bounds = toWindow(rect());
        const float sliderLeft = bounds.left + 30.0f;
        const float sliderRight = bounds.width() < 120.0f ? bounds.right - 6.0f : bounds.left + 108.0f;
        if (allowMuteIcon && x < sliderLeft) {
            if (state_.volumePercent > 0) {
                state_.volumeBeforeMute = state_.volumePercent;
                state_.volumePercent = 0;
            } else state_.volumePercent = (std::max)(1, state_.volumeBeforeMute);
        } else if (sliderRight > sliderLeft) {
            state_.volumePercent = std::clamp(
                static_cast<int>(std::lround(((x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
            if (state_.volumePercent > 0) state_.volumeBeforeMute = state_.volumePercent;
        }
        state_.requestAudioSettingsChange = true;
    }
    ShellState& state_;
};

class QueueRowControl final : public Widget {
public:
    QueueRowControl(ShellState& state, int index) : state_(state), index_(index) {
        focusable = true;
        setTooltip(ot::core::trW(L"Play queued track"));
    }
    FocusShape focusShape() const override { return FocusShape::Rect; }
    LPCWSTR cursor() const override { return IDC_HAND; }
    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        state_.queueDragSource = index_;
        state_.queueDragStartY = state_.queueDragY = e.windowPos.y;
        state_.queueDragging = false;
        return true;
    }
    void onMouseMove(const MouseEvent& e) override {
        if (state_.queueDragSource != index_) return;
        state_.queueDragY = e.windowPos.y;
        if (std::abs(e.windowPos.y - state_.queueDragStartY) >= 6.0f) state_.queueDragging = true;
    }
    void onMouseUp(const MouseEvent& e) override {
        if (e.button != MouseButton::Left || state_.queueDragSource != index_) return;
        const int first = detail::queueFirstUpcoming(state_);
        const QueuePanelLayout layout = detail::queuePanelLayout(state_);
        if (state_.queueDragging && layout.viewport.contains(e.windowPos)) {
            const float offset = state_.scrolls[scrollIndexFor(ScrollSurface::Queue)].offset;
            const int target = first + static_cast<int>(std::floor(
                (e.windowPos.y - layout.viewport.top + offset) / QueuePanelLayout::rowHeight));
            const int last = static_cast<int>(state_.queueRows.size()) - 1;
            if (first <= last && index_ >= first && index_ <= last) {
                const int to = std::clamp(target, first, last);
                if (index_ != to) {
                    state_.requestMoveQueueFrom = index_;
                    state_.requestMoveQueueTo = to;
                }
            }
        } else if (layout.viewport.contains(e.windowPos) &&
                   std::abs(e.windowPos.y - state_.queueDragStartY) < 6.0f) {
            state_.requestPlayQueueIndex = index_;
        }
        reset();
    }
    void onPointerCancel() override { reset(); }
    bool activatable() const override { return true; }
    bool onActivate() override { state_.requestPlayQueueIndex = index_; return true; }
    bool onKeyDown(const KeyEvent& e) override {
        if (e.ctrl) return false;
        if (e.vk == VK_DELETE && !e.alt) {
            if (!e.repeat) state_.requestRemoveQueueIndex = index_;
            return true;
        }
        if (e.alt && (e.vk == VK_UP || e.vk == VK_DOWN)) {
            const int first = detail::queueFirstUpcoming(state_);
            const int to = index_ + (e.vk == VK_UP ? -1 : 1);
            if (to >= first && to < static_cast<int>(state_.queueRows.size())) {
                state_.requestMoveQueueFrom = index_;
                state_.requestMoveQueueTo = to;
            }
            return true;
        }
        return false;
    }
private:
    void reset() { state_.queueDragSource = -1; state_.queueDragging = false; }
    ShellState& state_;
    int index_ = -1;
};

class PageHost final : public Widget {
public:
    PageHost() { clipsChildren = true; hitTestVisible = false; }
    std::function<PageLayer()> layer;
    void paint(Canvas& c) override {
        c.pushClip(rect());
        const PageLayer l = layer ? layer() : PageLayer{};
        if (!l.identity()) {
            c.pushTransform(l.dx, l.dy);
            c.pushOpacity(rect(), l.alpha);
        }
        paintChildren(c);
        if (!l.identity()) { c.popLayer(); c.popTransform(); }
        c.popClip();
    }
};

class NowPlayingPage final : public Widget {
public:
    explicit NowPlayingPage(ShellState& state) : state_(state) {
        focusable = false;
        hitTestVisible = false;
        addAction("now.close", [this] { detail::activateNowPlayingBack(state_); });
        if (state_.playbackActive || state_.playbackConnecting) {
            if (state_.playbackActive && !state_.playbackIsRadio && !state_.nowPlayingArtist.empty()) {
                addAction("now.artist", [this] {
                    state_.requestOpenArtistName = state_.nowPlayingArtist;
                    state_.artistBackRoute = Route::NowPlaying;
                    state_.artistName = state_.nowPlayingArtist;
                    state_.artistId.clear();
                    state_.artistLoading = true;
                    state_.artistStatus = L"Loading artist details...";
                    state_.route = Route::Artist;
                });
            }
            addAction("now.transport.0", [this] { state_.requestShuffleToggle = true; });
            addAction("now.transport.1", [this] { state_.requestPreviousTrack = true; });
            addAction("now.transport.2", [this] { state_.requestTogglePlayback = true; }, FocusShape::Circle);
            addAction("now.transport.3", [this] { state_.requestNextTrack = true; });
            addAction("now.transport.4", [this] { state_.requestRepeatCycle = true; });
            addAction("now.transport.5", [this] { state_.requestStopPlayback = true; });
            addAction("now.tool.0", [this] {
                state_.requestToggleLike = true;
                state_.requestLikeFromPlayerBar = false;
            });
            addAction("now.tool.1", [this] { state_.queueDrawerOpen = !state_.queueDrawerOpen; });
            addAction("now.tool.2", [this] {
                openShellOverlay(state_, ShellOverlayId::CastPicker);
                state_.requestCastDiscover = true;
            });
            addAction("now.tool.3", [this] { state_.requestMiniPlayer = true; });
            if (!state_.playbackIsRadio) {
                addAction("now.action.0", [this] {
                    if (!state_.podcastTranscriptCues.empty()) {
                        state_.nowPlayingShowTranscript = !state_.nowPlayingShowTranscript;
                        return;
                    }
                    toggleShellOverlay(state_, ShellOverlayId::LyricsFullscreen);
                    state_.lyricsFullscreenScrollOffset = 0;
                    state_.requestToggleLyricsFullscreen = true;
                });
                addAction("now.action.1", [this] { state_.requestOpenLyricsPicker = true; });
                addAction("now.action.2", [this] {
                    state_.lyricsRomanize = !state_.lyricsRomanize;
                    state_.requestToggleLyricsRomanize = true;
                    state_.requestLyricsSettingsChange = true;
                });
                addAction("now.action.3", [this] { state_.requestLyricsOffsetDeltaMs -= 250; });
                addAction("now.action.4", [this] { state_.requestLyricsOffsetDeltaMs += 250; });
                addAction("now.action.5", [this] { state_.requestLyricsResetOffset = true; });
                addAction("now.action.6", [this] { state_.requestToggleVideoMode = true; });
                addAction("now.action.7", [this] { state_.requestToggleVideoWindow = true; });
                addAction("now.action.8", [this] { state_.requestOpenVideoPicker = true; });
                addAction("now.action.9", [this] {
                    state_.trackInfoBackRoute = Route::NowPlaying;
                    state_.trackInfoTitle = state_.nowPlayingTitle;
                    state_.trackInfoArtist = state_.nowPlayingArtist;
                    state_.trackInfoAlbum = state_.nowPlayingAlbum;
                    state_.trackInfoLoading = true;
                    state_.trackInfoStatus.clear();
                    state_.trackCredits.clear();
                    state_.geniusFacts.clear();
                    state_.requestOpenTrackInfo = true;
                    state_.route = Route::TrackInfo;
                });
            }
            if (state_.playbackActive && !state_.playbackIsRadio && state_.playbackDurationMs > 0)
                seek_ = add<ShellSeekControl>(state_, false);
            if (state_.playbackActive || state_.playbackConnecting)
                volume_ = add<ShellVolumeControl>(state_);
            if (state_.playbackActive && !state_.playbackIsRadio && state_.playbackDurationMs > 0 &&
                !state_.podcastTranscriptCues.empty() &&
                (state_.nowPlayingShowTranscript || state_.currentTrackId.starts_with("pod:") ||
                 state_.currentTrackId.starts_with("podcast:"))) {
                const int count = static_cast<int>(state_.podcastTranscriptCues.size());
                const int shown = (std::min)({7, count, (std::max)(1, static_cast<int>(
                    NowPlayingLayout(static_cast<float>(state_.windowWidth),
                                     static_cast<float>(state_.windowHeight)).stage.height() / 56.0f))});
                lineButtons_ = static_cast<std::size_t>(shown);
                for (int i = 0; i < shown; ++i) {
                    const int slot = i;
                    addAction("now.lyric." + std::to_string(i), [this, slot, shown] {
                        const int countNow = static_cast<int>(state_.podcastTranscriptCues.size());
                        if (countNow < shown) return;
                        int activeNow = -1;
                        for (int j = 0; j < countNow; ++j) {
                            if (state_.podcastTranscriptCues[static_cast<std::size_t>(j)].first <= state_.playbackPositionMs)
                                activeNow = j;
                            else break;
                        }
                        const int firstNow = (std::clamp)((activeNow >= 0 ? activeNow : 0) - shown / 2, 0, countNow - shown);
                        const int64_t time = state_.podcastTranscriptCues[static_cast<std::size_t>(firstNow + slot)].first;
                        if (time >= 0) state_.requestSeekMs = time;
                    });
                }
            } else if (state_.playbackActive && !state_.playbackIsRadio && state_.playbackDurationMs > 0 &&
                state_.lyricsEnabled && !state_.lyricsLoading && !state_.lyricsNoneChosen &&
                !state_.activeRichLyrics.instrumental && state_.activeRichLyrics.synced &&
                !state_.activeRichLyrics.lines.empty()) {
                const int count = static_cast<int>(state_.activeRichLyrics.lines.size());
                const int shown = (std::min)({5, count, (std::max)(1, static_cast<int>(
                    NowPlayingLayout(static_cast<float>(state_.windowWidth),
                                     static_cast<float>(state_.windowHeight)).stage.height() / 32))});
                lineButtons_ = static_cast<std::size_t>(shown);
                for (int i = 0; i < shown; ++i) {
                    const int slot = i;
                    addAction("now.lyric." + std::to_string(i), [this, slot, shown] {
                        const int countNow = static_cast<int>(state_.activeRichLyrics.lines.size());
                        if (state_.playbackDurationMs <= 0 || countNow < shown || !state_.activeRichLyrics.synced) return;
                        const int activeNow = ot::lyrics::activeRichLineIndex(state_.activeRichLyrics,
                            state_.playbackPositionMs - static_cast<int64_t>(state_.lyricsOffsetMs));
                        const int firstNow = (std::clamp)(activeNow - shown / 2, 0, countNow - shown);
                        const int64_t time = state_.activeRichLyrics.lines[static_cast<std::size_t>(firstNow + slot)].timeMs;
                        if (time >= 0) state_.requestSeekMs = (std::clamp<int64_t>)(
                            time + state_.lyricsOffsetMs, 0, state_.playbackDurationMs);
                    });
                }
            }
        }
    }

    void layout() override {
        const NowPlayingLayout l(static_cast<float>(state_.windowWidth), static_cast<float>(state_.windowHeight));
        placeAction("now.close", l.close);
        placeAction("now.artist", l.artist);
        for (std::size_t i = 0; i < l.transport.size(); ++i)
            placeAction("now.transport." + std::to_string(i), l.transport[i]);
        for (std::size_t i = 0; i < l.tools.size(); ++i)
            placeAction("now.tool." + std::to_string(i), l.tools[i]);
        for (std::size_t i = 0; i < l.actions.size(); ++i)
            placeAction("now.action." + std::to_string(i), l.actions[i]);
        if (seek_) seek_->setRect(l.seek);
        if (volume_) volume_->setRect(l.volume);
        int lineIndex = 0;
        for (const auto& child : children()) {
            auto* action = dynamic_cast<ShellActionButton*>(child.get());
            if (!action || !action->focusKey().starts_with("now.lyric.")) continue;
            action->setRect(lyricRow(l, lineIndex++, static_cast<int>(lineButtons_)));
        }
    }

    void paint(Canvas& c) override {
        detail::paintNowPlayingSurface(c.renderer(), state_);
        paintChildren(c);
    }

private:
    static Rect lyricRow(const NowPlayingLayout& layout, int slot, int count) {
        const float h = (std::min)(44.0f, layout.stage.height() / (std::max)(1, count));
        return {layout.stage.left + 8.0f, layout.stage.top + slot * h,
                layout.stage.right - 8.0f, layout.stage.top + (slot + 1) * h};
    }
    ShellActionButton* addAction(std::string key, std::function<void()> fn,
                                 FocusShape shape = FocusShape::Rect) {
        auto* button = add<ShellActionButton>(std::move(key));
        button->shape = shape;
        button->onClick = std::move(fn);
        return button;
    }
    void placeAction(std::string_view key, const Rect& r) {
        for (const auto& child : children()) {
            auto* action = dynamic_cast<ShellActionButton*>(child.get());
            if (action && action->focusKey() == key) {
                action->setRect(r);
                return;
            }
        }
    }
    ShellState& state_;
    ShellSeekControl* seek_ = nullptr;
    ShellVolumeControl* volume_ = nullptr;
    std::size_t lineButtons_ = 0;
};

// Kept alive across slot rebuilds so pointer capture survives a resize.
class SidebarEdge final : public Widget {
public:
    explicit SidebarEdge(ShellState*& state) : state_(state) { setTooltip(ot::core::trW(L"Resize sidebar")); }
    LPCWSTR cursor() const override { return IDC_SIZEWE; }
    bool onMouseDown(const MouseEvent& e) override {
        if (!state_ || e.button != MouseButton::Left) return false;
        startWidth_ = state_->sidebarWidth;
        startCollapsed_ = state_->sidebarCollapsed;
        doubleClick_ = e.clicks == 2;
        if (doubleClick_) {
            state_->sidebarCollapsed = !state_->sidebarCollapsed;
            state_->requestSidebarPreferencesChange = true;
        }
        return true;
    }
    void onMouseMove(const MouseEvent& e) override {
        if (!pressed() || !state_ || doubleClick_) return;
        SidebarLayout::resize(e.windowPos.x, static_cast<float>(state_->windowWidth),
                              state_->sidebarWidth, state_->sidebarCollapsed);
    }
    void onMouseUp(const MouseEvent&) override {
        if (state_ && !doubleClick_ &&
            (state_->sidebarWidth != startWidth_ || state_->sidebarCollapsed != startCollapsed_))
            state_->requestSidebarPreferencesChange = true;
        doubleClick_ = false;
    }
    void onPointerCancel() override {
        if (state_ && !doubleClick_) {
            state_->sidebarWidth = startWidth_;
            state_->sidebarCollapsed = startCollapsed_;
        }
        doubleClick_ = false;
    }
private:
    ShellState*& state_;
    float startWidth_ = 0;
    bool startCollapsed_ = false, doubleClick_ = false;
};

class ShellSlotWidget final : public Widget {
public:
    ShellSlotWidget(ControlSlotDesc desc, const Rect& localRect, const Rect& windowRect, ShellState& state)
        : desc_(std::move(desc)), winRect_(windowRect), state_(state) {
        focusable = desc_.focusable;
        setRect(localRect);
        if (!desc_.tooltip.empty()) setTooltip(desc_.tooltip);
    }

    const ControlSlotDesc& desc() const { return desc_; }
    void updateRects(const Rect& localRect, const Rect& windowRect) {
        winRect_ = windowRect;
        setRect(localRect);
    }

    FocusShape focusShape() const override { return desc_.focusShape; }
    bool activatable() const override { return desc_.focusable; }

    void paint(Canvas& c) override {
        paintChildren(c);
    }

    bool onMouseDown(const MouseEvent& e) override {
        if (!enabled()) return false;
        if (e.button == MouseButton::Right) return desc_.onRightClick != nullptr;
        if (e.button != MouseButton::Left) return false;
        if (desc_.draggable && desc_.onDragStart) {
            ShellInput in;
            in.kind = ShellInputKind::PointerDown;
            in.x = e.windowPos.x;
            in.y = e.windowPos.y;
            desc_.onDragStart(in, winRect_);
        }
        invalidate();
        return true;
    }

    void onMouseMove(const MouseEvent& e) override {
        if (pressed() && desc_.draggable && desc_.onDragMove) {
            ShellInput in;
            in.kind = ShellInputKind::PointerMove;
            in.x = e.windowPos.x;
            in.y = e.windowPos.y;
            desc_.onDragMove(in, winRect_);
            invalidate();
        }
    }

    void onMouseUp(const MouseEvent& e) override {
        if (enabled() && e.button == MouseButton::Right && rect().contains(e.pos) && desc_.onRightClick) {
            ShellInput in;
            in.kind = ShellInputKind::PointerUp;
            in.mouseButton = 1;
            in.x = e.windowPos.x;
            in.y = e.windowPos.y;
            copyPointerModifiers(in);
            desc_.onRightClick(in, winRect_);
            invalidate();
            return;
        }
        const bool inside = enabled() && e.button == MouseButton::Left && rect().contains(e.pos);
        if (desc_.draggable && desc_.onDragEnd) {
            ShellInput in;
            in.kind = ShellInputKind::PointerUp;
            in.x = e.windowPos.x;
            in.y = e.windowPos.y;
            copyPointerModifiers(in);
            desc_.onDragEnd(in, winRect_);
        } else if (inside && desc_.onClick) {
            ShellInput in;
            in.kind = ShellInputKind::PointerUp;
            in.x = e.windowPos.x;
            in.y = e.windowPos.y;
            copyPointerModifiers(in);
            desc_.onClick(in, winRect_);
        }
        invalidate();
    }

    bool onActivate() override {
        if (!enabled()) return false;
        if (desc_.onClick) {
            ShellInput in;
            in.kind = ShellInputKind::PointerUp;
            in.x = (winRect_.left + winRect_.right) * 0.5f;
            in.y = (winRect_.top + winRect_.bottom) * 0.5f;
            in.shiftPressed = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            in.controlPressed = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
            desc_.onClick(in, winRect_);
            return true;
        }
        return false;
    }

    bool onKeyDown(const KeyEvent& e) override {
        if (desc_.onKey) {
            if (auto* w = window()) {
                if (desc_.onKey(e, *w, this)) return true;
            }
        }
        return Widget::onKeyDown(e);
    }

    void onMouseEnter() override { invalidate(); }
    void onMouseLeave() override { invalidate(); }
    void onPointerCancel() override {
        if (desc_.onCancel) desc_.onCancel();
        invalidate();
    }

private:
    void copyPointerModifiers(ShellInput& in) const {
        const auto* session = state_.retained.ptr.get();
        if (session && session->inputModifiersValid) {
            in.controlPressed = session->inputControlPressed;
            in.shiftPressed = session->inputShiftPressed;
            in.altPressed = session->inputAltPressed;
        } else {
            in.shiftPressed = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            in.controlPressed = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
            in.altPressed = (::GetKeyState(VK_MENU) & 0x8000) != 0;
        }
    }

    ControlSlotDesc desc_;
    Rect winRect_{};
    ShellState& state_;
};

uint64_t hashMix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ULL + (h << 6u) + (h >> 2u);
    return h;
}

uint64_t computeTopologySignature(const ShellState& s) {
    uint64_t h = 0x517cc1b727220a95ULL;
    h = hashMix(h, static_cast<uint64_t>(s.route));
    h = hashMix(h, std::hash<std::string>{}(ot::core::I18n::get().current()));
    h = hashMix(h, std::hash<std::string>{}(s.languageCode));
    h = hashMix(h, static_cast<uint64_t>(s.windowWidth));
    h = hashMix(h, static_cast<uint64_t>(s.windowHeight));
    h = hashMix(h, s.routeBackStack.empty() ? 0ULL : 1ULL);
    h = hashMix(h, s.routeForwardStack.empty() ? 0ULL : 1ULL);
    h = hashMix(h, s.moreNavExpanded ? 1ULL : 0ULL);
    h = hashMix(h, std::hash<float>{}(s.sidebarWidth));
    h = hashMix(h, s.sidebarCollapsed ? 1ULL : 0ULL);
    h = hashMix(h, s.queueDrawerOpen ? 1ULL : 0ULL);
    h = hashMix(h, s.playbackActive ? 1ULL : 0ULL);
    h = hashMix(h, s.playbackConnecting ? 1ULL : 0ULL);
    h = hashMix(h, s.playbackIsRadio ? 1ULL : 0ULL);
    h = hashMix(h, s.playbackDurationMs > 0 ? 1ULL : 0ULL);
    if (s.route == Route::NowPlaying) {
        h = hashMix(h, s.nowPlayingArtist.empty() ? 0ULL : 1ULL);
        h = hashMix(h, s.lyricsLoading ? 1ULL : 0ULL);
        h = hashMix(h, s.activeRichLyrics.instrumental ? 1ULL : 0ULL);
        h = hashMix(h, s.lyricsEnabled ? 1ULL : 0ULL);
        h = hashMix(h, s.lyricsNoneChosen ? 1ULL : 0ULL);
        h = hashMix(h, s.activeRichLyrics.synced ? 1ULL : 0ULL);
        h = hashMix(h, s.activeRichLyrics.lines.size());
        h = hashMix(h, s.videoModeActive ? 1ULL : 0ULL);
        h = hashMix(h, s.videoWindowOpen ? 1ULL : 0ULL);
        h = hashMix(h, s.nowPlayingShowTranscript ? 1ULL : 0ULL);
        h = hashMix(h, s.podcastTranscriptCues.size());
        h = hashMix(h, (s.currentTrackId.starts_with("pod:") || s.currentTrackId.starts_with("podcast:")) ? 1ULL : 0ULL);
    }
    h = hashMix(h, static_cast<uint64_t>(s.searchFilter));
    h = hashMix(h, s.searchMoodPageActive ? 1ULL : 0ULL);
    h = hashMix(h, s.searchMoodsLoaded ? 1ULL : 0ULL);
    h = hashMix(h, s.searchMoodsLoading ? 1ULL : 0ULL);
    h = hashMix(h, s.searchLoadingMore ? 1ULL : 0ULL);
    h = hashMix(h, s.searchSuggestionsOpen ? 1ULL : 0ULL);
    if (s.searchSuggestionsOpen) h = hashMix(h, std::hash<std::wstring>{}(s.query));
    h = hashMix(h, std::hash<std::string>{}(s.aiFilter));

    h = hashMix(h, s.searchInProgress ? 1ULL : 0ULL);
    h = hashMix(h, s.searchMoodLoading ? 1ULL : 0ULL);
    h = hashMix(h, s.searchHasMore ? 1ULL : 0ULL);
    h = hashMix(h, !s.searchError.empty() ? 1ULL : 0ULL);
    h = hashMix(h, !s.searchMoodsError.empty() ? 1ULL : 0ULL);
    h = hashMix(h, !s.searchMoodError.empty() ? 1ULL : 0ULL);
    h = hashMix(h, s.query.empty() ? 1ULL : 0ULL);
    h = hashMix(h, s.searchResults.size());
    for (const auto& row : s.searchResults) {
        h = hashMix(h, std::hash<std::string>{}(row.videoId));
        h = hashMix(h, std::hash<std::string>{}(row.browseId));
        h = hashMix(h, std::hash<std::string>{}(row.kind));
    }
    h = hashMix(h, static_cast<uint64_t>(s.audiobooksTab));
    h = hashMix(h, std::hash<std::string>{}(s.audiobooksGenre));
    h = hashMix(h, std::hash<std::string>{}(s.selectedAudiobookId));
    h = hashMix(h, s.audiobooksLoading ? 1ULL : 0ULL);
    h = hashMix(h, s.audiobookDetailLoading ? 1ULL : 0ULL);
    h = hashMix(h, s.audiobookDetailSaved ? 1ULL : 0ULL);
    h = hashMix(h, s.audiobookDiscover.size());
    h = hashMix(h, s.audiobookSearchResults.size());
    h = hashMix(h, s.audiobookSaved.size());
    h = hashMix(h, s.audiobookDetailChapters.size());
    h = hashMix(h, s.recentSearches.size());
    h = hashMix(h, s.searchMoods.size());
    h = hashMix(h, s.searchMoodShelves.size());
    h = hashMix(h, static_cast<uint64_t>(s.libraryTab));
    h = hashMix(h, static_cast<uint64_t>(s.libraryViewMode));
    h = hashMix(h, static_cast<uint64_t>(s.librarySortMode));
    h = hashMix(h, s.libraryFilter.size());
    h = hashMix(h, std::hash<std::wstring>{}(s.libraryFilter));
    h = hashMix(h, s.libraryHistory.size());
    h = hashMix(h, s.likedTracks.size());
    h = hashMix(h, s.localPlaylists.size());
    h = hashMix(h, s.sidebarSmartLists.size());
    h = hashMix(h, s.privateSessionActive ? 1ULL : 0ULL);
    h = hashMix(h, std::hash<std::wstring>{}(s.audioBadgeText));
    h = hashMix(h, s.activePlaylistContextId.size());
    h = hashMix(h, std::hash<std::string>{}(s.activePlaylistContextId));
    h = hashMix(h, s.previewActive ? 1ULL : 0ULL);
    h = hashMix(h, s.homePins.size());
    h = hashMix(h, s.homeHiddenShelves.size());
    for (const auto& sid : s.homeShelfOrder) h = hashMix(h, std::hash<std::string>{}(sid));
    h = hashMix(h, std::hash<std::wstring>{}(s.daylistTitle));
    h = hashMix(h, s.searchAutocompleteItems.size());
    h = hashMix(h, static_cast<uint64_t>(s.searchAutocompleteIndex + 2));
    h = hashMix(h, s.artistUpcomingReleases.size());
    h = hashMix(h, s.artistAppearsOn.size());
    h = hashMix(h, s.albumSaved ? 1ULL : 0ULL);
    h = hashMix(h, s.smartReorderPreviewOpen ? 1ULL : 0ULL);
    h = hashMix(h, s.blacklistTracks.size() * 131 + s.blacklistArtists.size());
    h = hashMix(h, s.smartRuleLists.size());
    h = hashMix(h, static_cast<uint64_t>(s.localFilesTab));
    h = hashMix(h, s.localFilesSelectedGroup.size());
    h = hashMix(h, std::hash<std::wstring>{}(s.localFilesSelectedGroup));
    h = hashMix(h, std::hash<std::wstring>{}(s.localFilesSelectedGroupArtist));
    h = hashMix(h, s.localFilesCurrentFolder.size());
    h = hashMix(h, std::hash<std::wstring>{}(s.localFilesFilter));
    h = hashMix(h, s.localFilesFolders.size());
    h = hashMix(h, s.localFileTracks.size());
    if (s.route == Route::LocalFiles) {
        h = hashMix(h, s.localFilesRevision);
        h = hashMix(h, s.localFilesLoading ? 1ULL : 0ULL);
        h = hashMix(h, s.localFilesLoaded ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.localFilesStatus));
        h = hashMix(h, static_cast<uint64_t>(s.localFilesScanRead));
        h = hashMix(h, static_cast<uint64_t>(s.localFilesScanReused));
        h = hashMix(h, static_cast<uint64_t>(s.localFilesScanFailed));
        for (const auto& folder : s.localFilesFolders) h = hashMix(h, std::hash<std::wstring>{}(folder));
        for (const auto& folder : s.localFilesMissingFolders) h = hashMix(h, std::hash<std::wstring>{}(folder));
    }
    h = hashMix(h, s.albumTracks.size());
    for (const auto& t : s.albumTracks) {
        h = hashMix(h, std::hash<std::string>{}(t.id));
        h = hashMix(h, std::hash<std::string>{}(t.videoId));
    }
    h = hashMix(h, s.albumIsPlaylist ? 1ULL : 0ULL);
    h = hashMix(h, s.newReleases.size());
    for (const auto& nr : s.newReleases) {
        h = hashMix(h, std::hash<std::string>{}(nr.id));
        h = hashMix(h, std::hash<std::string>{}(nr.kind));
    }
    h = hashMix(h, static_cast<uint64_t>(s.radioTab));
    h = hashMix(h, std::hash<std::wstring>{}(s.radioActiveTag));
    h = hashMix(h, std::hash<std::string>{}(s.radioCountryCode));
    h = hashMix(h, s.radioHasMore ? 1ULL : 0ULL);
    h = hashMix(h, s.radioLoading ? 1ULL : 0ULL);
    h = hashMix(h, !s.radioSearchStatus.empty() ? 1ULL : 0ULL);
    h = hashMix(h, s.radioStations.size());
    h = hashMix(h, s.radioFavorites.size());
    h = hashMix(h, s.radioRecent.size());
    if (s.route == Route::Radio) {
        const auto hashStations = [&](const auto& stations) {
            for (const auto& station : stations) {
                h = hashMix(h, std::hash<std::string>{}(station.id));
                h = hashMix(h, std::hash<std::wstring>{}(station.name));
                h = hashMix(h, std::hash<std::wstring>{}(station.country));
                h = hashMix(h, std::hash<std::wstring>{}(station.tags));
                h = hashMix(h, std::hash<std::string>{}(station.codec));
                h = hashMix(h, static_cast<uint64_t>(station.bitrate));
            }
        };
        hashStations(s.radioStations);
        hashStations(s.radioFavorites);
        hashStations(s.radioRecent);
        h = hashMix(h, std::hash<std::wstring>{}(s.radioSearchStatus));
        const std::size_t savedMixCount = (std::min<std::size_t>)(50, s.savedStationMixes.size());
        for (std::size_t i = 0; i < savedMixCount; ++i) {
            const auto& mix = s.savedStationMixes[i];
            h = hashMix(h, std::hash<std::string>{}(mix.id));
            h = hashMix(h, std::hash<std::wstring>{}(mix.name));
            h = hashMix(h, static_cast<uint64_t>(mix.discovery));
            h = hashMix(h, static_cast<uint64_t>(mix.eraFrom));
            h = hashMix(h, static_cast<uint64_t>(mix.eraTo));
            h = hashMix(h, static_cast<uint64_t>(mix.createdUnix));
            h = hashMix(h, static_cast<uint64_t>(mix.updatedUnix));
            for (const auto& seed : mix.seeds) {
                h = hashMix(h, static_cast<uint64_t>(seed.kind));
                h = hashMix(h, std::hash<std::string>{}(seed.id));
                h = hashMix(h, std::hash<std::string>{}(seed.mbid));
                h = hashMix(h, std::hash<std::wstring>{}(seed.name));
                h = hashMix(h, std::hash<std::wstring>{}(seed.artistName));
                h = hashMix(h, std::hash<std::wstring>{}(seed.imageUrl));
            }
            for (const auto& cover : mix.covers)
                h = hashMix(h, std::hash<std::wstring>{}(cover));
        }
    }
    h = hashMix(h, s.savedStationMixes.size());
    h = hashMix(h, static_cast<uint64_t>(s.stationMixCarouselPage));
    h = hashMix(h, s.stationMixSearchResults.size());
    h = hashMix(h, s.stationMixDraft.seeds.size());
    h = hashMix(h, s.stationMixDraft.id.size());
    h = hashMix(h, std::hash<std::string>{}(s.stationMixDraft.id));
    h = hashMix(h, static_cast<uint64_t>(s.smartListSelectedIndex + 10));
    if (s.route == Route::SmartLists) {
        h = hashMix(h, std::hash<std::string>{}(s.smartListField));
        h = hashMix(h, std::hash<std::string>{}(s.smartListOperator));
        h = hashMix(h, s.smartListAnyGroup ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.smartListStatus));
        for (const auto& list : s.smartRuleLists) {
            h = hashMix(h, std::hash<std::string>{}(list.id));
            h = hashMix(h, std::hash<std::string>{}(list.name));
            h = hashMix(h, static_cast<uint64_t>(list.lastCount));
            h = hashMix(h, list.groups.size());
            h = hashMix(h, list.rules.size());
            for (const auto& group : list.groups) {
                h = hashMix(h, group.matchAny ? 1ULL : 0ULL);
                h = hashMix(h, group.rules.size());
                for (const auto& rule : group.rules) {
                    h = hashMix(h, std::hash<std::string>{}(rule.field));
                    h = hashMix(h, std::hash<std::string>{}(rule.op));
                    h = hashMix(h, std::hash<std::string>{}(rule.value1));
                    h = hashMix(h, std::hash<std::string>{}(rule.value2));
                }
            }
            for (const auto& rule : list.rules) {
                h = hashMix(h, std::hash<std::string>{}(rule.field));
                h = hashMix(h, std::hash<std::string>{}(rule.op));
                h = hashMix(h, std::hash<std::string>{}(rule.value1));
                h = hashMix(h, std::hash<std::string>{}(rule.value2));
            }
        }
        h = hashMix(h, s.smartListResults.size());
        for (const auto& track : s.smartListResults) {
            h = hashMix(h, std::hash<std::string>{}(track.id));
            h = hashMix(h, std::hash<std::string>{}(track.title));
            h = hashMix(h, std::hash<std::string>{}(track.artist));
        }
    }
    if (s.route == Route::StationMix) {
        h = hashMix(h, s.stationMixLoading ? 1ULL : 0ULL);
        h = hashMix(h, s.stationMixSearchLoading ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.stationMixStatus));
        h = hashMix(h, std::hash<std::wstring>{}(s.stationMixDraft.name));
        h = hashMix(h, s.stationMixSeedRevision);
        for (const auto& seed : s.stationMixDraft.seeds) {
            h = hashMix(h, static_cast<uint64_t>(seed.kind));
            h = hashMix(h, std::hash<std::string>{}(seed.id));
            h = hashMix(h, std::hash<std::string>{}(seed.mbid));
            h = hashMix(h, std::hash<std::wstring>{}(seed.name));
            h = hashMix(h, std::hash<std::wstring>{}(seed.artistName));
            h = hashMix(h, std::hash<std::wstring>{}(seed.imageUrl));
        }
        for (const auto& seed : s.stationMixSearchResults) {
            h = hashMix(h, std::hash<std::string>{}(seed.id));
            h = hashMix(h, std::hash<std::string>{}(seed.mbid));
            h = hashMix(h, std::hash<std::wstring>{}(seed.name));
            h = hashMix(h, std::hash<std::wstring>{}(seed.artistName));
            h = hashMix(h, std::hash<std::wstring>{}(seed.imageUrl));
        }
        h = hashMix(h, s.stationMixRecordings.size());
        for (const auto& track : s.stationMixRecordings) {
            h = hashMix(h, std::hash<std::wstring>{}(track.title));
            h = hashMix(h, std::hash<std::wstring>{}(track.artist));
        }
    }
    if (s.route == Route::Downloads) {
        h = hashMix(h, s.downloads.size());
        for (const auto& d : s.downloads) {
            h = hashMix(h, d.id);
            h = hashMix(h, std::hash<std::wstring>{}(d.status));
        }
    }
    h = hashMix(h, s.selectedPlaylistId.size());
    h = hashMix(h, std::hash<std::string>{}(s.selectedPlaylistId));
    h = hashMix(h, s.playlistUndoAvailable ? 1ULL : 0ULL);
    h = hashMix(h, s.playlistStoreReady ? 1ULL : 0ULL);
    h = hashMix(h, s.selectedTrackIds.size());
    for (const auto& tid : s.selectedTrackIds) {
        h = hashMix(h, std::hash<std::string>{}(tid));
    }
    h = hashMix(h, s.trackColumnsMask);
    h = hashMix(h, static_cast<uint64_t>(s.trackSortColumn));
    h = hashMix(h, s.trackSortAscending ? 1ULL : 0ULL);
    h = hashMix(h, static_cast<uint64_t>(s.bpmPresetFilter));
    if (s.route == Route::LikedSongs)
        h = hashMix(h, std::hash<std::string>{}(s.keyNotation));
    if (s.route == Route::LikedSongs) {
        for (const auto& id : s.snoozedTrackIds) h = hashMix(h, std::hash<std::string>{}(id));
    }
    if (s.route == Route::Library || s.route == Route::Album || s.route == Route::LikedSongs ||
        s.route == Route::Playlists)
        h = hashMix(h, s.collectionDataRevision);
    if (s.route == Route::Album) {
        h = hashMix(h, std::hash<std::wstring>{}(s.albumName));
        h = hashMix(h, std::hash<std::wstring>{}(s.albumArtist));
        h = hashMix(h, std::hash<std::wstring>{}(s.albumDate));
        h = hashMix(h, std::hash<std::wstring>{}(s.albumLabel));
        h = hashMix(h, std::hash<std::wstring>{}(s.albumCover));
        h = hashMix(h, std::hash<std::wstring>{}(s.albumStatus));
        h = hashMix(h, s.albumLoading ? 1ULL : 0ULL);
    }
    if (s.route == Route::Library && s.libraryTab == LibraryTab::History) {
        h = hashMix(h, static_cast<uint64_t>(s.lastfmImportedCount));
        h = hashMix(h, static_cast<uint64_t>(s.listenBrainzImportedCount));
        h = hashMix(h, s.analyticsImportBusy ? 1ULL : 0ULL);
        h = hashMix(h, s.analyseNowBusy ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.analyticsImportStatus));
        h = hashMix(h, std::hash<std::wstring>{}(s.analyseNowStatus));
    }
    h = hashMix(h, isCustomProxyModeState(s.proxyMode) ? 1ULL : 0ULL);
    h = hashMix(h, (s.proxyPasswordSaved || !s.proxyPassword.empty()) ? 1ULL : 0ULL);
    h = hashMix(h, s.remotePairedDevices.size());
    h = hashMix(h, s.updateAvailable ? 1ULL : 0ULL);
    h = hashMix(h, s.spotifyAccounts.size());
    h = hashMix(h, s.autoEqResults.size());
    h = hashMix(h, !s.autoEqActiveProfile.empty() ? 1ULL : 0ULL);
    h = hashMix(h, s.autoEqSuggestionsOpen ? 1ULL : 0ULL);
    h = hashMix(h, static_cast<uint64_t>(s.lyricsEditor.step()));
    h = hashMix(h, s.lyricsEditor.lines().size());
    h = hashMix(h, static_cast<uint64_t>(s.podcastTab));
    h = hashMix(h, s.podcastShows.size());
    for (const auto& ps : s.podcastShows) {
        h = hashMix(h, std::hash<std::string>{}(ps.feedUrl));
        h = hashMix(h, ps.subscribed ? 1ULL : 0ULL);
    }
    h = hashMix(h, s.podcastEpisodes.size());
    for (const auto& pe : s.podcastEpisodes) {
        h = hashMix(h, std::hash<std::string>{}(pe.id));
        h = hashMix(h, pe.completed ? 1ULL : 0ULL);
        h = hashMix(h, pe.downloaded ? 1ULL : 0ULL);
    }
    h = hashMix(h, s.expandedChaptersEpisodeId.size());
    h = hashMix(h, std::hash<std::string>{}(s.expandedChaptersEpisodeId));
    h = hashMix(h, s.jamActive ? 1ULL : 0ULL);
    h = hashMix(h, s.jamIsHost ? 1ULL : 0ULL);
    h = hashMix(h, s.jamMembers.size());
    h = hashMix(h, s.blendRecords.size());
    for (const auto& br : s.blendRecords) {
        h = hashMix(h, std::hash<std::string>{}(br.id));
        h = hashMix(h, static_cast<uint64_t>(br.matchPercent + 10));
        h = hashMix(h, static_cast<uint64_t>(br.sharedCount));
    }
    h = hashMix(h, s.selectedBlendId.size());
    h = hashMix(h, std::hash<std::string>{}(s.selectedBlendId));
    h = hashMix(h, s.queueNames.size());
    h = hashMix(h, s.queueRows.size());
    for (const auto& qr : s.queueRows) {
        h = hashMix(h, std::hash<std::string>{}(qr.id));
        h = hashMix(h, std::hash<std::string>{}(qr.videoId));
        h = hashMix(h, std::hash<std::wstring>{}(qr.title));
    }
    if (s.queueDrawerOpen) {
        const auto current = std::find_if(s.queueRows.begin(), s.queueRows.end(),
                                          [](const auto& row) { return row.current; });
        h = hashMix(h, static_cast<uint64_t>(current - s.queueRows.begin()));
    }
    h = hashMix(h, s.theme.light ? 1ULL : 0ULL);
    h = hashMix(h, s.homeShelves.size());
    h = hashMix(h, isSupportCardVisible(s) ? 1ULL : 0ULL);
    h = hashMix(h, s.artistAlbums.size());
    h = hashMix(h, s.artistSingles.size());
    h = hashMix(h, s.artistSimilar.size());
    h = hashMix(h, s.profilePlaylists.size());
    if (s.route == Route::Podcasts) {
        h = hashMix(h, static_cast<uint64_t>(s.podcastTab));
        h = hashMix(h, s.podcastLoading ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.podcastStatus));
        h = hashMix(h, std::hash<std::string>{}(s.selectedPodcastFeedUrl));
        h = hashMix(h, static_cast<uint64_t>(s.podcastSavedTimeMs));
        h = hashMix(h, s.podcastMeteredConnection ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::string>{}(s.expandedChaptersEpisodeId));
        h = hashMix(h, s.podcastTranscriptCues.size());
        h = hashMix(h, s.podcastTranscriptLoading ? 1ULL : 0ULL);
        h = hashMix(h, s.podcastTranscriptFollowPlayback ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::string>{}(s.podcastTranscriptEpisodeId));
        h = hashMix(h, std::hash<std::wstring>{}(s.podcastTranscriptStatus));
        h = hashMix(h, s.podcastDataRevision);
    }
    if (s.route == Route::Social) {
        h = hashMix(h, s.jamActive ? 1ULL : 0ULL);
        h = hashMix(h, s.jamIsHost ? 1ULL : 0ULL);
        h = hashMix(h, s.jamConnected ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.jamRoomCode));
        h = hashMix(h, std::hash<std::wstring>{}(s.jamInviteLink));
        h = hashMix(h, std::hash<std::wstring>{}(s.jamSyncStatus));
        h = hashMix(h, s.jamGuestsCanControl ? 1ULL : 0ULL);
        h = hashMix(h, s.socialDataRevision);
        h = hashMix(h, s.blendBusy ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::string>{}(s.selectedBlendId));

    }
    if (s.route == Route::Profile) {
        h = hashMix(h, std::hash<std::string>{}(s.profileId));
        h = hashMix(h, std::hash<std::wstring>{}(s.profileName));
        h = hashMix(h, std::hash<std::wstring>{}(s.profileUsername));
        h = hashMix(h, std::hash<std::wstring>{}(s.profileImage));
        h = hashMix(h, std::hash<std::wstring>{}(s.profileStatus));
        h = hashMix(h, static_cast<uint64_t>(s.profileFollowers));
        h = hashMix(h, static_cast<uint64_t>(s.profileFollowing));
        h = hashMix(h, static_cast<uint64_t>(s.profilePublicPlaylists));
        h = hashMix(h, s.profileVerified ? 1ULL : 0ULL);
        h = hashMix(h, s.profileLoading ? 1ULL : 0ULL);
        for (const auto& playlist : s.profilePlaylists) {
            h = hashMix(h, std::hash<std::string>{}(playlist.id));
            h = hashMix(h, std::hash<std::wstring>{}(playlist.title));
            h = hashMix(h, std::hash<std::wstring>{}(playlist.owner));
            h = hashMix(h, std::hash<std::wstring>{}(playlist.cover));
            h = hashMix(h, static_cast<uint64_t>(playlist.trackCount));
        }
    }
    if (s.route == Route::Home) {
        h = hashMix(h, static_cast<uint64_t>(s.nowUnixSeconds / 3600));
        h = hashMix(h, s.homeShelvesLoading ? 1ULL : 0ULL);
        h = hashMix(h, s.collectionDataRevision);
        h = hashMix(h, s.homeShelvesRevision);
        h = hashMix(h, s.homeUpcomingRevision);
        h = hashMix(h, std::hash<std::string>{}(s.openCatalog));
        h = hashMix(h, std::hash<std::wstring>{}(s.nowPlayingTitle));
        h = hashMix(h, std::hash<std::wstring>{}(s.nowPlayingArtist));
        h = hashMix(h, std::hash<std::wstring>{}(s.nowPlayingCoverSource));

    }
    if (s.route == Route::Search) {
        for (const auto& result : s.searchResults) {
            h = hashMix(h, std::hash<std::wstring>{}(result.title));
            h = hashMix(h, std::hash<std::string>{}(result.videoId));
            h = hashMix(h, std::hash<std::string>{}(result.browseId));
            h = hashMix(h, std::hash<std::string>{}(result.kind));
            h = hashMix(h, result.localPath.empty() ? 0ULL : 1ULL);
            h = hashMix(h, result.videoId.empty() ? 0ULL : 1ULL);
        }
    }
    if (s.route == Route::Playlists) {
        h = hashMix(h, std::hash<std::wstring>{}(s.playlistStatus));
        h = hashMix(h, s.playlistImportBusy ? 1ULL : 0ULL);
        h = hashMix(h, static_cast<uint64_t>(s.selectedPlaylistTrack));
        h = hashMix(h, static_cast<uint64_t>(s.selectedPlaylistIndex));
        h = hashMix(h, s.playlistUndoAvailable ? 1ULL : 0ULL);
        if (!s.selectedPlaylistId.empty() && s.selectedPlaylistIndex < s.localPlaylists.size()) {
            const auto& selected = s.localPlaylists[s.selectedPlaylistIndex];
            h = hashMix(h, selected.id == s.selectedPlaylistId ? 1ULL : 0ULL);
            if (selected.id == s.selectedPlaylistId) {
                h = hashMix(h, selected.coverPath.empty() ? 0ULL : 1ULL);
                h = hashMix(h, selected.tracks.size());
                h = hashMix(h, std::hash<std::wstring>{}(selected.name));
                h = hashMix(h, std::hash<std::wstring>{}(selected.description));
            }
        }
    }
    if (s.route == Route::Downloads) {
        for (const auto& d : s.downloads) {
            h = hashMix(h, d.id);
            h = hashMix(h, (d.canCancel ? 1ULL : 0ULL) | (d.canPlay ? 2ULL : 0ULL) |
                             (d.canRetry ? 4ULL : 0ULL));
        }
        h = hashMix(h, std::hash<std::wstring>{}(s.downloadInputError));
    }
    if (s.route == Route::Artist) {
        h = hashMix(h, std::hash<std::string>{}(s.artistId));
        h = hashMix(h, static_cast<uint64_t>(s.artistBackRoute));
        h = hashMix(h, s.artistLoading ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.artistName));
        h = hashMix(h, std::hash<std::wstring>{}(s.artistBio));
        h = hashMix(h, std::hash<std::wstring>{}(s.artistCountry));
        h = hashMix(h, std::hash<std::wstring>{}(s.artistImage));
        h = hashMix(h, std::hash<std::wstring>{}(s.artistBanner));
        h = hashMix(h, s.artistFollowAvailable ? 1ULL : 0ULL);
        h = hashMix(h, s.artistFollowed ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.artistStatus));
        h = hashMix(h, static_cast<uint64_t>(s.artistMonthlyListeners));
        h = hashMix(h, std::hash<std::string>{}(s.currentTrackId));
        h = hashMix(h, s.playbackPlaying ? 1ULL : 0ULL);
        for (const auto& track : s.artistTopTracks) {
            h = hashMix(h, std::hash<std::string>{}(track.id));
            h = hashMix(h, std::hash<std::string>{}(track.videoId));
            h = hashMix(h, std::hash<std::wstring>{}(track.title));
            h = hashMix(h, std::hash<std::wstring>{}(track.album));
            h = hashMix(h, static_cast<uint64_t>(track.durationMs));
        }
        for (const auto& release : s.artistAlbums) {
            h = hashMix(h, std::hash<std::string>{}(release.id));
            h = hashMix(h, std::hash<std::wstring>{}(release.title));
            h = hashMix(h, std::hash<std::wstring>{}(release.year));
            h = hashMix(h, std::hash<std::wstring>{}(release.cover));
        }
        for (const auto& release : s.artistSingles) {
            h = hashMix(h, std::hash<std::string>{}(release.id));
            h = hashMix(h, std::hash<std::wstring>{}(release.title));
            h = hashMix(h, std::hash<std::wstring>{}(release.year));
            h = hashMix(h, std::hash<std::wstring>{}(release.cover));
        }
        for (const auto& release : s.artistCompilations) {
            h = hashMix(h, std::hash<std::string>{}(release.id));
            h = hashMix(h, std::hash<std::wstring>{}(release.title));
            h = hashMix(h, std::hash<std::wstring>{}(release.cover));
        }
        for (const auto& name : s.artistSimilar) h = hashMix(h, std::hash<std::wstring>{}(name));
        for (const auto& event : s.artistEvents) h = hashMix(h, std::hash<std::wstring>{}(event));
    }
    if (s.route == Route::TrackInfo) {
        h = hashMix(h, static_cast<uint64_t>(s.trackInfoBackRoute));
        h = hashMix(h, s.trackInfoLoading ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.trackInfoTitle));
        h = hashMix(h, std::hash<std::wstring>{}(s.trackInfoArtist));
        h = hashMix(h, std::hash<std::wstring>{}(s.trackInfoAlbum));
        h = hashMix(h, std::hash<std::wstring>{}(s.trackInfoProvider));
        h = hashMix(h, std::hash<std::wstring>{}(s.trackInfoStatus));
        for (const auto& credit : s.trackCredits) {
            h = hashMix(h, std::hash<std::wstring>{}(credit.group));
            h = hashMix(h, std::hash<std::wstring>{}(credit.name));
            h = hashMix(h, std::hash<std::wstring>{}(credit.roles));
        }
        for (const auto& fact : s.geniusFacts) {
            h = hashMix(h, std::hash<std::wstring>{}(fact.title));
            h = hashMix(h, std::hash<std::wstring>{}(fact.artist));
            h = hashMix(h, std::hash<std::wstring>{}(fact.snippet));
        }
    }
    if (s.route == Route::Stats) {
        h = hashMix(h, static_cast<uint64_t>(s.listeningStatsRange));
        h = hashMix(h, static_cast<uint64_t>(s.lastfmImportedCount));
        h = hashMix(h, static_cast<uint64_t>(s.listenBrainzImportedCount));
        h = hashMix(h, s.analyticsImportBusy ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.analyticsImportStatus));
        const int selected = std::clamp(s.listeningStatsRange, 0, 3);
        const auto& stats = s.listeningStats[static_cast<std::size_t>(selected)];
        h = hashMix(h, static_cast<uint64_t>(stats.totalPlayedMs));
        h = hashMix(h, static_cast<uint64_t>(stats.streams));
        h = hashMix(h, static_cast<uint64_t>(stats.distinctTracks));
        h = hashMix(h, static_cast<uint64_t>(stats.distinctArtists));
        for (const int64_t value : stats.heatmapMs) h = hashMix(h, static_cast<uint64_t>(value));
        const auto hashStatsRows = [&](const auto& rows) {
            for (const auto& row : rows) {
                h = hashMix(h, std::hash<std::wstring>{}(row.title));
                h = hashMix(h, std::hash<std::wstring>{}(row.detail));
                h = hashMix(h, std::hash<std::string>{}(row.id));
                h = hashMix(h, std::hash<std::wstring>{}(row.artist));
                h = hashMix(h, std::hash<std::wstring>{}(row.album));
                h = hashMix(h, std::hash<std::wstring>{}(row.coverSource));
                h = hashMix(h, static_cast<uint64_t>(row.streams));
                h = hashMix(h, static_cast<uint64_t>(row.listenedMs));
            }
        };
        hashStatsRows(stats.topTracks);
        hashStatsRows(stats.topArtists);
        hashStatsRows(stats.topAlbums);
        hashStatsRows(stats.topGenres);
        h = hashMix(h, s.collectionDataRevision);
    }
    if (s.route == Route::NewReleases) {
        h = hashMix(h, s.newReleasesLoading ? 1ULL : 0ULL);
        h = hashMix(h, s.newReleasesLoaded ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.newReleasesStatus));
        for (const auto& release : s.newReleases) {
            h = hashMix(h, std::hash<std::string>{}(release.id));
            h = hashMix(h, std::hash<std::string>{}(release.kind));
            h = hashMix(h, std::hash<std::wstring>{}(release.title));
            h = hashMix(h, std::hash<std::wstring>{}(release.subtitle));
            h = hashMix(h, std::hash<std::wstring>{}(release.coverSource));
            h = hashMix(h, std::hash<std::wstring>{}(release.searchQuery));
        }
    }
    if (s.route == Route::YearReview) {
        h = hashMix(h, static_cast<uint64_t>(s.yearReviewYear));
        h = hashMix(h, static_cast<uint64_t>(s.yearReviewSlide));
        h = hashMix(h, s.yearReviewExportBusy ? 1ULL : 0ULL);
        h = hashMix(h, std::hash<std::wstring>{}(s.yearReviewStatus));
        h = hashMix(h, s.yearReviewSlides.size());
        for (const auto& slide : s.yearReviewSlides) {
            h = hashMix(h, std::hash<std::wstring>{}(slide.eyebrow));
            h = hashMix(h, std::hash<std::wstring>{}(slide.headline));
            h = hashMix(h, std::hash<std::wstring>{}(slide.detail));
        }
        h = hashMix(h, s.yearReviewTracks.size());
    }
    return h;
}

} // namespace

class ShellRoot final : public Widget {
public:
    ShellRoot(ShellState& state, TransitionSourceFn transitionSource, void* transitionUser)
        : state_(&state), transitionSource_(transitionSource), transitionUser_(transitionUser) {
        focusable = false;
        hitTestVisible = true;
        sidebarContainer_ = add<ContainerBox>();
        sidebarScroll_ = sidebarContainer_->add<ShellScrollView>();
        pageHost_ = add<PageHost>();
        pageHost_->layer = [this] { return state_ ? retainedPageLayer(*state_) : PageLayer{}; };
        routeContainer_ = pageHost_->add<ContainerBox>();
        playerBarContainer_ = add<ContainerBox>();
        titleBarContainer_ = add<ContainerBox>();
        queueContainer_ = add<ContainerBox>();
        sidebarEdge_ = add<SidebarEdge>(state_);
        routeScroll_ = routeContainer_->add<ShellScrollView>();
        routeScroll_->onScroll = [this](float) { updatePodcastViewport(); };
        routeScroll_->onUserScroll = [this] {
            if (!state_) return;
            const auto surface = scrollSurfaceForRouteImpl(*state_, state_->route);
            if (surface != ScrollSurface::Count)
                state_->scrolls[scrollIndexFor(surface)].pendingRestore = -1.0f;
        };
        queueScroll_ = queueContainer_->add<ShellScrollView>();
        routeScroll_->setVisible(false);
        queueScroll_->setVisible(false);

        for (std::size_t i = 0; i < kFieldSpecs.size(); ++i) {
            const auto& spec = kFieldSpecs[i];
            auto tb = std::make_unique<TextBox>(spec.look, spec.placeholder);
            tb->setConfig(spec.config);
            tb->setVisible(false);
            const FieldId id = spec.id;
            tb->onChange = [this, id](const std::wstring& value) {
                if (!state_ || suppressingTextChange_) return;
                (*state_).*kFieldSpecs[static_cast<std::size_t>(id)].textMember = value;
                applyTextFieldChange(*state_, id);
            };
            tb->onSubmit = [this, id](const std::wstring&) {
                if (!state_) return;
                const bool blur = submitTextField(*state_, id, lastEnterShift_);
                lastEnterShift_ = false;
                if (blur && window()) window()->setFocus(nullptr);
                syncTextBoxFocusFlags();
            };
            tb->onEscape = [this, id] {
                if (!state_) return;
                if (window()) window()->setFocus(nullptr);
                (*state_).*kFieldSpecs[static_cast<std::size_t>(id)].focusedMember = false;
                if (id == FieldId::SearchQuery) state_->searchSuggestionsOpen = false;
                syncTextBoxFocusFlags();
            };
            tb->onFocus = [this, id] {
                if (state_ && id == FieldId::SearchQuery) {
                    state_->searchSuggestionsOpen = !state_->query.empty() && state_->query.size() <= 3;
                    state_->searchSuggestionIndex = 0;
                }
                if (state_ && id == FieldId::AutoEqSearch) {
                    state_->autoEqSuggestionsOpen = true;
                    state_->requestAutoEqSearch = true;
                }
            };
            tb->onBlur = [this, id] {
                if (!state_) return;
                (*state_).*kFieldSpecs[static_cast<std::size_t>(id)].focusedMember = false;
                if (id == FieldId::SearchQuery) state_->searchSuggestionsOpen = false;
            };
            tb->onKey = [this, id](const KeyEvent& e) -> bool {
                if (e.vk == VK_RETURN && !e.ctrl && !e.alt) lastEnterShift_ = e.shift;
                return handleTextFieldKey(id, e);
            };
            fieldBoxes_[i] = std::move(tb);
        }
    }

    ~ShellRoot() override {
        detachAllFields();
    }

    ShellState* state() const { return state_; }
    void rebindState(ShellState& state, TransitionSourceFn transitionSource, void* transitionUser) {
        if (state_ == &state && transitionSource_ == transitionSource && transitionUser_ == transitionUser) return;
        state_ = &state;
        transitionSource_ = transitionSource;
        transitionUser_ = transitionUser;
        lastSignature_ = 0;
        syncFromState();
    }

    void syncFromState() {
        if (!state_) return;
        ot::ui::setUiTheme(state_->theme);
        const float w = static_cast<float>((std::max)(1, state_->windowWidth));
        const float h = static_cast<float>((std::max)(1, state_->windowHeight));
        setRect({0.0f, 0.0f, w, h});

        syncTextBoxValues();

        const uint64_t sig = computeTopologySignature(*state_);
        if (sig != lastSignature_) {
            lastSignature_ = sig;
            layoutPageHost();
            rebuildTree();
        }
        if (studioPage_ && studioPage_->visible() && studioPage_->route() == state_->route)
            studioPage_->syncFromState();
        syncScrollFromState();
        updatePodcastViewport();
        syncTextBoxFocusFromState();
        syncTextBoxFocusFlags();
        if (auto* wnd = window()) syncShellOverlays(*wnd, *state_);
    }

    void syncScrollStateFromPhysics() {
        if (!state_) return;
        updatePodcastViewport();
        if (sidebarScroll_->visible()) state_->sidebarScrollOffset = sidebarScroll_->scrollY();
        const ScrollSurface surface = scrollSurfaceForRouteImpl(*state_, state_->route);
        if (studioPage_ && studioPage_->visible() && surface != ScrollSurface::Count &&
            state_->scrolls[scrollIndexFor(surface)].pendingRestore < 0.0f) {
            auto& sc = state_->scrolls[scrollIndexFor(surface)];
            sc.offset = studioPage_->scrollY();
            sc.targetOffset = studioPage_->scrollTarget();
            sc.velocity = studioPage_->scrolling() ? 1.0f : 0.0f;
            state_->scrollThumbDragging = studioPage_->dragging();
            if (studioPage_->dragging()) state_->scrollDragSurface = surface;
        } else if (surface != ScrollSurface::Count && routeScroll_->visible()) {
            auto& sc = state_->scrolls[scrollIndexFor(surface)];
            sc.offset = routeScroll_->scrollY();
            sc.targetOffset = routeScroll_->scrollTarget();
            sc.velocity = routeScroll_->scrolling() ? 1.0f : 0.0f;
            lastSyncedRouteOffset_ = sc.offset;
            lastSyncedRouteTarget_ = sc.targetOffset;
            state_->scrollThumbDragging = routeScroll_->dragging();
            if (state_->scrollThumbDragging) state_->scrollDragSurface = surface;
        }
        if (state_->route == Route::Artist && artistPage_ && artistPage_->visible()) {
            auto& sc = state_->scrolls[scrollIndexFor(ScrollSurface::Artist)];
            if (sc.pendingRestore < 0.0f) {
                auto& page = artistPage_->page();
                sc.offset = page.scrollY();
                sc.targetOffset = page.scrollTarget();
                sc.velocity = page.scrolling() ? 1.0f : 0.0f;
                lastSyncedArtistOffset_ = sc.offset;
                lastSyncedArtistTarget_ = sc.targetOffset;
                state_->scrollThumbDragging = page.dragging();
                if (page.dragging()) state_->scrollDragSurface = ScrollSurface::Artist;
            }
        }
        if (state_->queueDrawerOpen && queueScroll_->visible()) {
            auto& sc = state_->scrolls[scrollIndexFor(ScrollSurface::Queue)];
            sc.offset = queueScroll_->scrollY();
            sc.targetOffset = queueScroll_->scrollTarget();
            sc.velocity = queueScroll_->scrolling() ? 1.0f : 0.0f;
            lastSyncedQueueOffset_ = sc.offset;
            lastSyncedQueueTarget_ = sc.targetOffset;
            if (queueScroll_->dragging()) {
                state_->scrollThumbDragging = true;
                state_->scrollDragSurface = ScrollSurface::Queue;
            }
        }
    }

    void layout() override {
        const Rect full = rect();
        sidebarContainer_->setRect(full);
        layoutPageHost();
        playerBarContainer_->setRect(full);
        titleBarContainer_->setRect(full);
        queueContainer_->setRect(full);
    }

    void paint(Canvas& c) override {
        if (!state_) return;
        syncScrollStateFromPhysics();
        ot::ui::setUiTheme(state_->theme);
        const ShellState* txFrom = transitionSource_ ? transitionSource_(transitionUser_) : nullptr;
        advanceRetainedShellTransitions(*state_);
        c.fillRect(rect(), state_->theme.bgBase);
        paintChildren(c);
        paintNowPlayingTransition(c.renderer(), *state_, txFrom);
        paintRetainedShellChrome(c.renderer(), *state_);
        paintRetainedCoverFlight(c.renderer(), *state_);
        // Live Search Autocomplete Overlay dropdown (Wave 2B D2-10).
        if (state_->route == Route::Search && !state_->searchAutocompleteItems.empty() && state_->searchFocused) {
            auto& r = c.renderer();
            const float sbLeft = (state_->sidebarCollapsed ? 72.0f : state_->sidebarWidth) + 28.0f;
            const float sbTop = 40.0f + 28.0f + 48.0f + 6.0f;
            const float sbW = std::clamp(static_cast<float>(state_->windowWidth) - sbLeft - 48.0f, 240.0f, 640.0f);
            const std::size_t shown = (std::min<std::size_t>)(8, state_->searchAutocompleteItems.size());
            const float rowH = 34.0f;
            const Rect panel{sbLeft, sbTop, sbLeft + sbW, sbTop + 12.0f + static_cast<float>(shown) * rowH};
            r.fillElevationShadow(panel, 10.0f, state_->theme.surfaceShadow, 14.0f, 4.0f);
            r.fillRect(panel, state_->theme.bgOverlay.withAlpha(0.98f), 10.0f);
            r.strokeRect(panel, state_->theme.hairlineDefault, 1.0f, 10.0f);
            for (std::size_t i = 0; i < shown; ++i) {
                const bool active = static_cast<int>(i) == state_->searchAutocompleteIndex;
                const Rect row{panel.left + 6.0f, panel.top + 6.0f + static_cast<float>(i) * rowH,
                               panel.right - 6.0f, panel.top + 6.0f + static_cast<float>(i + 1) * rowH};
                if (active) r.fillRect(row, state_->theme.accent.withAlpha(0.18f), 6.0f);
                r.drawText(state_->searchAutocompleteItems[i],
                           {row.left + 12.0f, row.top + 7.0f, row.right - 12.0f, row.bottom - 5.0f},
                           13.0f, active ? state_->theme.accent : state_->theme.fgPrimary,
                           ot::gfx::TextAlign::Left, active);
            }
        }
        // Floating Aged Brass ghost pill for active internal track drag (Wave 1B D3-15).
        if (state_->trackDragActive && !state_->trackDragLabel.empty()) {
            auto& r = c.renderer();
            const float px = state_->trackDragX + 14.0f;
            const float py = state_->trackDragY - 14.0f;
            const std::wstring targetHint = state_->trackDragHoverTargetId == "liked"
                                                ? L"  \u2192  Liked Songs"
                                                : (state_->trackDragHoverTargetId == "queue"
                                                       ? L"  \u2192  Queue"
                                                       : (!state_->trackDragHoverTargetId.empty() ? L"  \u2192  Playlist" : L""));
            const std::wstring pillText = state_->trackDragLabel + targetHint;
            const float pillW = std::clamp(static_cast<float>(pillText.size()) * 7.2f + 28.0f, 128.0f, 340.0f);
            const Rect pill{px, py, px + pillW, py + 32.0f};
            r.fillRect(pill, state_->theme.bgOverlay.withAlpha(0.96f), 8.0f);
            r.strokeRect(pill, state_->trackDragHoverTargetId.empty() ? state_->theme.hairlineStrong : state_->theme.accent,
                         1.5f, 8.0f);
            r.drawText(pillText, {pill.left + 12.0f, pill.top + 7.0f, pill.right - 12.0f, pill.bottom - 5.0f},
                       11.5f, state_->trackDragHoverTargetId.empty() ? state_->theme.fgPrimary : state_->theme.accent,
                       ot::gfx::TextAlign::Left, true);
        }
    }

    bool onKeyDown(const KeyEvent& e) override {
        if (!state_) return false;
        // Live Search Autocomplete keyboard navigation (Wave 2B D2-10).
        if (state_->route == Route::Search && state_->searchFocused && !state_->searchAutocompleteItems.empty() &&
            !e.ctrl && !e.alt) {
            const int shown = static_cast<int>((std::min<std::size_t>)(8, state_->searchAutocompleteItems.size()));
            if (e.vk == VK_DOWN) {
                state_->searchAutocompleteIndex = (state_->searchAutocompleteIndex + 1) % shown;
                invalidate();
                return true;
            }
            if (e.vk == VK_UP) {
                state_->searchAutocompleteIndex = state_->searchAutocompleteIndex <= 0
                    ? (shown - 1) : (state_->searchAutocompleteIndex - 1);
                invalidate();
                return true;
            }
            if (e.vk == VK_RETURN && state_->searchAutocompleteIndex >= 0 &&
                state_->searchAutocompleteIndex < shown) {
                state_->query = state_->searchAutocompleteItems[static_cast<std::size_t>(state_->searchAutocompleteIndex)];
                state_->searchAutocompleteItems.clear();
                state_->searchAutocompleteIndex = -1;
                state_->requestSearchRefresh = true;
                invalidate();
                return true;
            }
            if (e.vk == VK_ESCAPE) {
                state_->searchAutocompleteItems.clear();
                state_->searchAutocompleteIndex = -1;
                invalidate();
                return true;
            }
        }
        if ((state_->route == Route::Home || state_->route == Route::Search) && !e.ctrl && !e.alt &&
            (e.vk == VK_UP || e.vk == VK_DOWN || e.vk == VK_LEFT || e.vk == VK_RIGHT)) {
            if (movePageFocus(window() ? window()->focusedWidget() : nullptr, e.vk)) return true;
        }
        if (e.vk == VK_TAB && !e.ctrl && !e.alt) return false;
        ShellInput in;
        in.kind = ShellInputKind::Key;
        in.virtualKey = e.vk;
        in.shiftPressed = e.shift;
        in.controlPressed = e.ctrl;
        in.altPressed = e.alt;
        in.repeat = e.repeat;
        return handleShellFallbackRouteKey(*state_, in);
    }

    bool onChar(wchar_t ch) override {
        if (!state_) return false;
        return handleShellFallbackCharacter(*state_, ch);
    }

    void onMouseMove(const MouseEvent& e) override {
        if (!state_) return;
        ShellInput in;
        in.kind = ShellInputKind::PointerMove;
        in.x = e.windowPos.x;
        in.y = e.windowPos.y;
        handleShellFallbackPointerMove(*state_, in);
    }

    void onMouseLeave() override {
        if (state_) handleShellFallbackPointerLeave(*state_);
    }

private:
    void updatePodcastViewport() {
        if (!podcastList_ || !routeScroll_->visible()) return;
        const auto view = routeScroll_->toWindow(routeScroll_->rect());
        const auto origin = podcastList_->toWindow(podcastList_->rect());
        podcastList_->updateViewport(view.top - origin.top, view.bottom - origin.top);
    }

    static void pageStops(Widget* node, std::vector<Widget*>& stops) {
        if (!node || !node->visible() || !node->enabled()) return;
        if (node->focusable) stops.push_back(node);
        for (const auto& child : node->children()) pageStops(child.get(), stops);
    }

    static bool hasPressedWidget(const Widget* node) {
        if (!node) return false;
        if (node->pressed()) return true;
        for (const auto& child : node->children())
            if (hasPressedWidget(child.get())) return true;
        return false;
    }

    bool movePageFocus(Widget* from, UINT key) {
        auto* wnd = window();
        if (!wnd || !from) return false;
        std::vector<Widget*> stops;
        pageStops(routeContainer_, stops);
        if (std::find(stops.begin(), stops.end(), from) == stops.end()) return false;
        const Rect a = from->toWindow(from->focusRect());
        Widget* best = nullptr;
        float score = (std::numeric_limits<float>::max)();
        for (auto* next : stops) {
            if (next == from) continue;
            const Rect b = next->toWindow(next->focusRect());
            const bool vertical = key == VK_UP || key == VK_DOWN;
            const float gap = key == VK_UP ? a.top - b.bottom : key == VK_DOWN ? b.top - a.bottom :
                              key == VK_LEFT ? a.left - b.right : b.left - a.right;
            if (gap < -4) continue;
            const float cross = vertical ? std::abs(a.cx() - b.cx()) : std::abs(a.cy() - b.cy());
            const float cost = (std::max)(0.f, gap) + cross * 0.5f;
            if (cost < score) { score = cost; best = next; }
        }
        if (!best) return false;
        wnd->focusByKeyboard(best);
        return true;
    }

    void layoutPageHost() {
        if (!state_ || !pageHost_) return;
        const Rect host = shellPageHostRect(*state_);
        pageHost_->setRect(host);
        // Route painters and slot descriptors use window DIPs. Keep their origin at the window origin
        // inside the clipped host until each route migrates to local retained layout.
        routeContainer_->setRect({-host.left, -host.top, rect().right - host.left, rect().bottom - host.top});
    }

    class ContainerBox final : public Widget {
    public:
        ContainerBox() { hitTestVisible = false; }
        void paint(Canvas& c) override { paintChildren(c); }
    };

    TextBox* rawField(FieldId id) const {
        const auto idx = static_cast<std::size_t>(id);
        return idx < kFieldSpecs.size() ? fieldBoxes_[idx].get() : nullptr;
    }

    void detachField(std::size_t i) {
        if (fieldBoxes_[i]) {
            if (auto* p = fieldBoxes_[i]->parent()) {
                auto owned = p->release(fieldBoxes_[i].get());
                fieldBoxes_[i].reset(static_cast<TextBox*>(owned.release()));
            }
            return;
        }
        // Reclaim pointer if already adopted into container
        if (fieldRaw_[i]) {
            if (auto* p = fieldRaw_[i]->parent()) {
                auto owned = p->release(fieldRaw_[i]);
                fieldBoxes_[i].reset(static_cast<TextBox*>(owned.release()));
            }
        }
    }

    void detachAllFields() {
        for (std::size_t i = 0; i < kFieldSpecs.size(); ++i) detachField(i);
    }

    TextBox* fieldPtr(FieldId id) const {
        const auto idx = static_cast<std::size_t>(id);
        if (fieldBoxes_[idx]) return fieldBoxes_[idx].get();
        return fieldRaw_[idx];
    }

    void attachFieldTo(Widget* parent, FieldId id, const Rect& localRect) {
        const auto idx = static_cast<std::size_t>(id);
        detachField(idx);
        TextBox* tb = fieldBoxes_[idx].get();
        if (!tb) return;
        fieldRaw_[idx] = tb;
        tb->setRect(localRect);
        tb->setVisible(true);
        parent->adopt(std::move(fieldBoxes_[idx]));
    }

    bool handleTextFieldKey(FieldId id, const KeyEvent& e) {
        if (!state_ || !window()) return false;
        if (id == FieldId::SearchQuery && state_->searchSuggestionsOpen &&
            (e.vk == VK_DOWN || e.vk == VK_UP) && !e.ctrl && !e.alt && !e.shift) {
            const std::size_t count = (std::min<std::size_t>)(3, state_->recentSearches.size()) + 1;
            if (e.vk == VK_DOWN) state_->searchSuggestionIndex = (state_->searchSuggestionIndex + 1) % count;
            else state_->searchSuggestionIndex = (state_->searchSuggestionIndex + count - 1) % count;
            for (std::size_t i = 0; i < searchSuggestionOptions_.size(); ++i)
                searchSuggestionOptions_[i]->setActive(i == state_->searchSuggestionIndex);
            invalidate();
            return true;
        }
        if (id == FieldId::SearchQuery && e.vk == VK_DOWN && !e.ctrl && !e.alt && !e.shift) {
            std::vector<Widget*> stops;
            pageStops(routeScroll_->contentBox(), stops);
            const auto table = std::find_if(stops.begin(), stops.end(),
                [](Widget* w) { return dynamic_cast<TrackTable*>(w) != nullptr; });
            if (table != stops.end()) {
                window()->focusByKeyboard(*table);
                return true;
            }
            if (!stops.empty()) {
                window()->focusByKeyboard(stops.front());
                return true;
            }
        }
        return false;
    }



    void syncTextBoxValues() {
        suppressingTextChange_ = true;
        for (std::size_t i = 0; i < kFieldSpecs.size(); ++i) {
            TextBox* tb = fieldPtr(kFieldSpecs[i].id);
            if (!tb) continue;
            const std::wstring& s = (*state_).*kFieldSpecs[i].textMember;
            if (tb->text() != s) tb->setText(s, false);
        }
        suppressingTextChange_ = false;
    }

    void syncTextBoxFocusFromState() {
        auto* wnd = window();
        if (!wnd || wnd->hasModal()) return;
        for (std::size_t i = 0; i < kFieldSpecs.size(); ++i) {
            TextBox* tb = retainedPageTextBox(kFieldSpecs[i].id);
            if (!tb) tb = fieldPtr(kFieldSpecs[i].id);
            if (!tb || !tb->visible() || !tb->parent()) continue;
            const bool wantFocus = (*state_).*kFieldSpecs[i].focusedMember;
            if (wantFocus && wnd->focusedWidget() != tb) {
                wnd->setFocus(tb);
                break;
            }
        }
    }

    TextBox* retainedPageTextBox(FieldId id) const {
        if (!state_) return nullptr;
        const wchar_t* tooltip = nullptr;
        if (state_->route == Route::Settings) {
            if (id == FieldId::ProxyHost) tooltip = L"settings.proxy-host";
            else if (id == FieldId::ProxyPort) tooltip = L"settings.proxy-port";
            else if (id == FieldId::ProxyUser) tooltip = L"settings.proxy-user";
            else if (id == FieldId::ProxyPassword) tooltip = L"settings.proxy-password";
        } else if (state_->route == Route::Equalizer && id == FieldId::AutoEqSearch) {
            tooltip = L"equalizer.autoeq-search";
        } else if (state_->route == Route::SyncStudio && id == FieldId::LyricsText) {
            tooltip = L"sync-studio.lyric-text";
        } else if (state_->route == Route::Radio && id == FieldId::RadioSearch) {
            tooltip = L"radio.search";
        } else if (state_->route == Route::SmartLists) {
            if (id == FieldId::SmartListName) tooltip = L"smartlist.name";
            else if (id == FieldId::SmartListValue) tooltip = L"smartlist.value";
        } else if (state_->route == Route::StationMix) {
            if (id == FieldId::StationMixName) tooltip = L"stationmix.name";
            else if (id == FieldId::StationMixArtist) tooltip = L"stationmix.artist";
            else if (id == FieldId::StationMixTags) tooltip = L"stationmix.tags";
            else if (id == FieldId::StationMixEraFrom) tooltip = L"stationmix.era-from";
            else if (id == FieldId::StationMixEraTo) tooltip = L"stationmix.era-to";
        } else if (state_->route == Route::Podcasts && id == FieldId::PodcastQuery) {
            tooltip = L"podcast.query";
        } else if (state_->route == Route::Social) {
            if (id == FieldId::JamInvite) tooltip = L"social.jam-invite";
            else if (id == FieldId::BlendInvite) tooltip = L"social.blend-invite";
        } else if (state_->route == Route::Library) {
            if (id == FieldId::LibraryFilter) tooltip = L"collection.library-filter";
            else if (id == FieldId::ListenBrainzUsername && state_->libraryTab == LibraryTab::History)
                tooltip = L"collection.listenbrainz-username";
        } else if (state_->route == Route::Playlists) {
            if (id == FieldId::PlaylistImportUrl && state_->selectedPlaylistId.empty())
                tooltip = L"collection.playlist-import";
            else if ((id == FieldId::PlaylistName || id == FieldId::PlaylistDescription) &&
                     std::any_of(state_->localPlaylists.begin(), state_->localPlaylists.end(), [&](const auto& item) {
                         return item.id == state_->selectedPlaylistId;
                     })) {
                tooltip = id == FieldId::PlaylistName ? L"collection.playlist-name" :
                                                       L"collection.playlist-description";
            }
        }
        if (!tooltip) return nullptr;
        const auto find = [](auto&& self, Widget* node, const wchar_t* target) -> TextBox* {
            if (!node) return nullptr;
            if (auto* box = dynamic_cast<TextBox*>(node); box && box->tooltip() == target) return box;
            for (const auto& child : node->children()) {
                if (auto* hit = self(self, child.get(), target)) return hit;
            }
            return nullptr;
        };
        return find(find, routeContainer_, tooltip);
    }

    void syncTextBoxFocusFlags() {
        if (!state_) return;
        for (std::size_t i = 0; i < kFieldSpecs.size(); ++i) {
            TextBox* tb = retainedPageTextBox(kFieldSpecs[i].id);
            if (!tb) tb = fieldPtr(kFieldSpecs[i].id);
            (*state_).*kFieldSpecs[i].focusedMember = tb && tb->visible() && tb->focused();
        }
    }

    void syncScrollFromState() {
        if (!state_) return;
        const ScrollSurface surface = scrollSurfaceForRouteImpl(*state_, state_->route);
        if (studioPage_ && studioPage_->visible() && surface != ScrollSurface::Count) {
            studioPage_->layout();
            studioPage_->body().layout();
            auto& sc = state_->scrolls[scrollIndexFor(surface)];
            if (sc.pendingRestore >= 0.0f) {
                if (studioPage_->maxScroll() + 0.01f >= sc.pendingRestore) {
                    studioPage_->scrollTo(sc.pendingRestore, false);
                    sc.offset = sc.targetOffset = studioPage_->scrollY();
                    sc.pendingRestore = -1.0f;
                    lastSyncedStudioOffset_ = sc.offset;
                    lastSyncedStudioTarget_ = sc.targetOffset;
                }
            }
            if (sc.pendingRestore < 0.0f) {
                if (std::abs(sc.offset - lastSyncedStudioOffset_) > 0.01f) {
                    studioPage_->scrollTo(sc.offset, false);
                    lastSyncedStudioOffset_ = studioPage_->scrollY();
                    lastSyncedStudioTarget_ = studioPage_->scrollTarget();
                } else if (std::abs(sc.targetOffset - lastSyncedStudioTarget_) > 0.01f) {
                    studioPage_->scrollTo(sc.targetOffset, !state_->reduceMotion);
                    lastSyncedStudioTarget_ = studioPage_->scrollTarget();
                }
            }
        }
        if (surface != ScrollSurface::Count && routeScroll_->visible()) {
            auto& sc = state_->scrolls[scrollIndexFor(surface)];
            if (sc.pendingRestore >= 0.0f && routeScroll_->maxScroll() + 0.01f >= sc.pendingRestore) {
                routeScroll_->scrollTo(sc.pendingRestore, false);
                sc.offset = sc.targetOffset = routeScroll_->scrollY();
                sc.pendingRestore = -1.0f;
                lastSyncedRouteOffset_ = sc.offset;
                lastSyncedRouteTarget_ = sc.targetOffset;
            }
            if (std::abs(sc.offset - lastSyncedRouteOffset_) > 0.01f) {
                routeScroll_->scrollTo(sc.offset, false);
                lastSyncedRouteOffset_ = routeScroll_->scrollY();
                lastSyncedRouteTarget_ = routeScroll_->scrollTarget();
            } else if (std::abs(sc.targetOffset - lastSyncedRouteTarget_) > 0.01f) {
                routeScroll_->scrollTo(sc.targetOffset, !state_->reduceMotion);
                lastSyncedRouteTarget_ = routeScroll_->scrollTarget();
            }
        }
        if (state_->route == Route::Artist && artistPage_ && artistPage_->visible()) {
            artistPage_->layout();
            auto& page = artistPage_->page();
            auto& sc = state_->scrolls[scrollIndexFor(ScrollSurface::Artist)];
            if (sc.pendingRestore >= 0.0f) {
                if (page.maxScroll() + 0.01f >= sc.pendingRestore || !state_->artistLoading) {
                    page.scrollTo(sc.pendingRestore, false);
                    sc.offset = sc.targetOffset = page.scrollY();
                    sc.pendingRestore = -1.0f;
                    lastSyncedArtistOffset_ = sc.offset;
                    lastSyncedArtistTarget_ = sc.targetOffset;
                }
            }
            if (sc.pendingRestore < 0.0f) {
                if (std::abs(sc.offset - lastSyncedArtistOffset_) > 0.01f) {
                    page.scrollTo(sc.offset, false);
                    lastSyncedArtistOffset_ = page.scrollY();
                    lastSyncedArtistTarget_ = page.scrollTarget();
                } else if (std::abs(sc.targetOffset - lastSyncedArtistTarget_) > 0.01f) {
                    page.scrollTo(sc.targetOffset, !state_->reduceMotion);
                    lastSyncedArtistTarget_ = page.scrollTarget();
                }
            }
        }
        if (state_->queueDrawerOpen && queueScroll_->visible()) {
            const auto& sc = state_->scrolls[scrollIndexFor(ScrollSurface::Queue)];
            if (std::abs(sc.offset - lastSyncedQueueOffset_) > 0.01f) {
                queueScroll_->scrollTo(sc.offset, false);
                lastSyncedQueueOffset_ = queueScroll_->scrollY();
                lastSyncedQueueTarget_ = queueScroll_->scrollTarget();
            }
        }
    }

    void rebuildTree() {
        auto* wnd = window();
        Widget* prevFocus = wnd ? wnd->focusedWidget() : nullptr;
        const bool prevFocusVis = wnd ? wnd->focusVisible() : false;
        FieldId focusedField = FieldId::Count;
        std::string previousFocusKey;
        Rect previousFocusRect{};
        FocusShape previousFocusShape = FocusShape::None;
        int previousFocusRegion = -1;
        bool previousInQueueScroll = false;
        std::vector<size_t> pageFocusPath;
        const std::type_info* pageFocusType = nullptr;
        struct ShelfPosition { float offset; int cursor; };
        std::vector<ShelfPosition> shelfPositions;
        const bool sameRetainedPage = configuredRoute_ && *configuredRoute_ == state_->route &&
            (state_->route == Route::Home || state_->route == Route::Search || state_->route == Route::Artist ||
             state_->route == Route::TrackInfo || state_->route == Route::LocalFiles ||
             state_->route == Route::Downloads || state_->route == Route::Stats ||
             state_->route == Route::NowPlaying ||
             state_->route == Route::NewReleases || state_->route == Route::YearReview ||
             state_->route == Route::Podcasts || state_->route == Route::Audiobooks ||
             state_->route == Route::Social ||
             state_->route == Route::Profile ||
             isSettingsStudioRoute(state_->route) ||
             isCollectionPageRoute(state_->route));
        if (sameRetainedPage) {
            Widget* child = prevFocus;
            while (child && child != routeContainer_) {
                Widget* parent = child->parent();
                if (!parent) break;
                const auto& siblings = parent->children();
                auto it = std::find_if(siblings.begin(), siblings.end(),
                    [child](const auto& p) { return p.get() == child; });
                if (it == siblings.end()) break;
                pageFocusPath.push_back(static_cast<size_t>(it - siblings.begin()));
                child = parent;
            }
            if (child == routeContainer_ && prevFocus && prevFocus->focusable) {
                std::reverse(pageFocusPath.begin(), pageFocusPath.end());
                pageFocusType = &typeid(*prevFocus);
            } else pageFocusPath.clear();
            std::function<void(Widget*)> saveShelves = [&](Widget* w) {
                if (auto* shelf = dynamic_cast<ShelfTrack*>(w))
                    shelfPositions.push_back({shelf->scrollTarget(), shelf->cursorIndex()});
                for (const auto& ch : w->children()) saveShelves(ch.get());
            };
            saveShelves(routeContainer_);
        }
        const auto regionForWidget = [&](const Widget* widget) {
            const Widget* top = widget;
            while (top && top->parent() != this) top = top->parent();
            if (top == sidebarContainer_) return 0;
            if (top == pageHost_) return 1;
            if (top == playerBarContainer_) return 2;
            if (top == titleBarContainer_) return 3;
            if (top == queueContainer_) return 4;
            return -1;
        };
        for (std::size_t i = 0; i < kFieldSpecs.size(); ++i) {
            if (prevFocus && fieldPtr(kFieldSpecs[i].id) == prevFocus) {
                focusedField = kFieldSpecs[i].id;
                break;
            }
        }
        if (const auto* slot = dynamic_cast<const ShellSlotWidget*>(prevFocus)) {
            previousFocusKey = slot->desc().focusKey;
            previousFocusRect = slot->desc().rect;
            previousFocusShape = slot->desc().focusShape;
            previousFocusRegion = regionForWidget(prevFocus);
            previousInQueueScroll = slot->desc().inQueueScroll;
        }

        // Preserve persistent TextBoxes before clearing route slots.
        detachAllFields();
        searchSuggestionOptions_.clear();

        sidebarScroll_->contentBox()->clearChildren();
        std::vector<Widget*> oldSidebarSlots;
        for (const auto& child : sidebarContainer_->children())
            if (child.get() != sidebarScroll_) oldSidebarSlots.push_back(child.get());
        for (auto* child : oldSidebarSlots) sidebarContainer_->removeChild(child);
        if (state_->volumeDragging && wnd) wnd->cancelPointerCapture();
        playerBarContainer_->clearChildren();
        titleBarContainer_->clearChildren();

        // Clear route slots (keep routeScroll_ alive).
        if (wnd && hasPressedWidget(routeContainer_)) wnd->cancelPointerCapture();
        podcastList_ = nullptr;
        artistPage_ = nullptr;
        studioPage_ = nullptr;
        nowPlayingPage_ = nullptr;
        auto clearNonScroll = [](Widget* parent, Widget* keep) {
            std::vector<Widget*> drop;
            for (const auto& c : parent->children()) {
                if (c.get() != keep) drop.push_back(c.get());
            }
            for (Widget* d : drop) parent->removeChild(d);
        };
        clearNonScroll(routeContainer_, routeScroll_);
        routeScroll_->contentBox()->clearChildren();
        if (state_->queueDragSource >= 0) {
            if (wnd) wnd->cancelPointerCapture();
            state_->queueDragSource = -1;
            state_->queueDragging = false;
        }
        clearNonScroll(queueContainer_, queueScroll_);
        queueScroll_->contentBox()->clearChildren();

        const bool retainedPage = isRetainedShellPageRoute(state_->route);
        const bool retainedHeaderPage = state_->route == Route::LocalFiles || state_->route == Route::Downloads;
        const bool retainedStudioRoute = isSettingsStudioRoute(state_->route);
        const bool retainedFlowPage = retainedPage && state_->route != Route::Artist &&
                                      state_->route != Route::YearReview && state_->route != Route::NowPlaying &&
                                      !retainedHeaderPage && !retainedStudioRoute;
        const Rect host = shellPageHostRect(*state_);
        const Rect content = shellContentRect(*state_);
        const auto margins = PageMargins::forWidth(static_cast<float>(state_->windowWidth));
        const float bodyWidth = (std::max)(0.f, host.width() - 2 * margins.x);
        HomeSearchModel pageModel;
        float pageHeight = 0;
        Column* pageBody = nullptr;
        LocalFilesHeaderLayout localFilesHeader;
        DownloadsHeaderLayout downloadsHeader;
        if (retainedFlowPage) {
            pageBody = routeScroll_->contentBox()->add<Column>(16.f, margins.x,
                state_->route == Route::Home ? margins.top : state_->route == Route::Search ? 12.f : margins.top,
                PageHostLayout::bottomMargin);
            if (state_->route == Route::Home || state_->route == Route::Search) {
                pageModel = makeHomeSearchModel(*state_);
                populateHomeSearchPage(*pageBody, pageModel, state_->route == Route::Home);
            } else if (state_->route == Route::TrackInfo) {
                populateTrackInfoPage(*pageBody, *state_);
            } else if (state_->route == Route::Stats) {
                populateListeningStatsPage(*pageBody, *state_);
            } else if (state_->route == Route::NewReleases) {
                populateNewReleasesPage(*pageBody, *state_);
            } else if (state_->route == Route::Radio) {
                populateRadioPage(*pageBody, *state_);
            } else if (state_->route == Route::SmartLists) {
                populateSmartListsPage(*pageBody, *state_);
            } else if (state_->route == Route::StationMix) {
                populateStationMixPage(*pageBody, *state_);
            } else if (state_->route == Route::Podcasts) {
                populatePodcastsPage(*pageBody, *state_);
            } else if (state_->route == Route::Audiobooks) {
                populateAudiobooksPage(*pageBody, *state_);
            } else if (state_->route == Route::Social) {
                populateSocialPage(*pageBody, *state_);
            } else if (state_->route == Route::Profile) {
                populateProfilePage(*pageBody, *state_);
            } else {
                populateCollectionPage(*pageBody, *state_);
            }
            pageHeight = pageBody->preferredHeight(host.width());
            pageBody->setRect(gfx::makeRect(0, 0, host.width(), pageHeight));
            std::function<void(Widget*)> connectTables = [&](Widget* w) {
                if (auto* list = dynamic_cast<PodcastEpisodeList*>(w)) podcastList_ = list;
                if (auto* table = dynamic_cast<TrackTable*>(w))
                    table->onEdge = [this, table](int dir) {
                        if (dir < 0 && state_ && state_->route == Route::Search && window()) {
                            if (auto* field = fieldPtr(FieldId::SearchQuery)) {
                                window()->focusByKeyboard(field);
                                return true;
                            }
                        }
                        return movePageFocus(table, dir < 0 ? VK_UP : VK_DOWN);
                    };
                for (const auto& ch : w->children()) connectTables(ch.get());
            };
            connectTables(pageBody);
        } else if (state_->route == Route::YearReview) {
            populateYearReviewPage(*routeContainer_, *state_, content);
        } else if (retainedHeaderPage) {
            const float listWidth = content.width();
            pageBody = routeScroll_->contentBox()->add<Column>(state_->route == Route::Downloads ? 10.f : 8.f,
                                                               0.0f, 0.0f, 8.0f);
            if (state_->route == Route::LocalFiles) {
                localFilesHeader = populateLocalFilesHeader(*routeContainer_, *state_, content);
                attachFieldTo(routeContainer_, FieldId::LocalFilesFilter, localFilesHeader.filter);
                populateLocalFilesBody(*pageBody, *state_);
            } else {
                downloadsHeader = populateDownloadsHeader(*routeContainer_, *state_, content);
                attachFieldTo(routeContainer_, FieldId::DownloadsUrl, downloadsHeader.url);
                populateDownloadsBody(*pageBody, *state_);
            }
            pageHeight = pageBody->preferredHeight(listWidth);
            pageBody->setRect(gfx::makeRect(0, 0, listWidth, pageHeight));
        } else if (retainedStudioRoute) {
            studioPage_ = routeContainer_->add<SettingsStudioPage>(state_->route, *state_);
            studioPage_->setClientWidth(host.width());
            studioPage_->setRect({host.left, host.top, host.right, host.bottom});
            studioPage_->syncFromState();
        } else if (state_->route == Route::NowPlaying) {
            nowPlayingPage_ = routeContainer_->add<NowPlayingPage>(*state_);
            nowPlayingPage_->setRect({0.0f, 0.0f, static_cast<float>(state_->windowWidth),
                                      static_cast<float>(state_->windowHeight)});
        }

        if (state_->route == Route::Artist) {
            const float backTop = host.top + 4.0f;
            auto* back = routeContainer_->add<Button>(ButtonKind::Ghost, ot::core::trW(L"Back"));
            back->setIcon("arrow-back");
            back->setRect({host.left + margins.x, backTop, host.left + margins.x + 96.0f, backTop + 36.0f});
            back->onClick = [this] {
                if (!state_) return;
                state_->routeTransitionDirection = -1;
                state_->routeTransitionDirectionExplicit = true;
                state_->route = state_->artistBackRoute;
            };
            artistPage_ = routeContainer_->add<CollapsingHeader>();
            artistPage_->setClientWidth(host.width());
            artistPage_->setRect({host.left, host.top + 48.0f, host.right, host.bottom});
            populateArtistPage(*artistPage_, *state_);
            artistPage_->page().onScroll = [this](float y) {
                if (!state_ || state_->route != Route::Artist || !artistPage_) return;
                auto& sc = state_->scrolls[scrollIndexFor(ScrollSurface::Artist)];
                if (sc.pendingRestore >= 0.0f) return;
                sc.offset = y;
                sc.targetOffset = artistPage_->page().scrollTarget();
                sc.velocity = artistPage_->page().scrolling() ? 1.0f : 0.0f;
                lastSyncedArtistOffset_ = sc.offset;
                lastSyncedArtistTarget_ = sc.targetOffset;
            };
        }

        // Configure routeScroll_ for active route
        const ScrollSurface rSurface = state_->route == Route::Artist
                                           ? ScrollSurface::Count
                                           : scrollSurfaceForRouteImpl(*state_, state_->route);
        if (configuredRoute_ != state_->route || configuredSurface_ != rSurface) {
            if (window() && (routeScroll_->pressed() || routeScroll_->dragging()))
                window()->cancelPointerCapture();
            configuredRoute_ = state_->route;
            configuredSurface_ = rSurface;
        }
        ScrollLayoutInfo rInfo{};
        if (retainedStudioRoute) {
            routeScroll_->setVisible(false);
            const auto index = scrollIndexFor(rSurface);
            auto& scroll = state_->scrolls[index];
            studioPage_->scrollTo(scroll.offset, false);
            if (scroll.pendingRestore >= 0.0f && studioPage_->maxScroll() + 0.01f >= scroll.pendingRestore) {
                studioPage_->scrollTo(scroll.pendingRestore, false);
                scroll.offset = scroll.targetOffset = studioPage_->scrollY();
                scroll.pendingRestore = -1.0f;
            }
            studioPage_->onScroll = [this, rSurface](float y) {
                if (!state_ || state_->route == Route::NowPlaying ||
                    scrollSurfaceForRouteImpl(*state_, state_->route) != rSurface) return;
                auto& sc = state_->scrolls[scrollIndexFor(rSurface)];
                sc.offset = y;
                sc.targetOffset = studioPage_ ? studioPage_->scrollTarget() : y;
                sc.velocity = studioPage_ && studioPage_->scrolling() ? 1.0f : 0.0f;
                sc.pendingRestore = -1.0f;
                lastSyncedStudioOffset_ = sc.offset;
                lastSyncedStudioTarget_ = sc.targetOffset;
            };
            lastSyncedStudioOffset_ = studioPage_->scrollY();
            lastSyncedStudioTarget_ = studioPage_->scrollTarget();
        } else if (rSurface != ScrollSurface::Count) {
            rInfo = scrollLayoutInfo(*state_, rSurface);
            if (retainedFlowPage) {
                rInfo.viewport = host;
                if (state_->route == Route::Search)
                    rInfo.viewport.top = (std::min)(host.bottom, host.top + searchHeaderHeight(bodyWidth));
                rInfo.contentHeight = pageHeight;
                rInfo.maxOffset = (std::max)(0.f, pageHeight - rInfo.viewport.height());
                rInfo.wheelStep = 192;
            } else if (retainedHeaderPage) {
                rInfo.viewport.top = state_->route == Route::LocalFiles
                    ? localFilesHeader.viewportTop : downloadsHeader.viewportTop;
                rInfo.contentHeight = pageHeight;
                rInfo.maxOffset = (std::max)(0.f, pageHeight - rInfo.viewport.height());
            }
            const float gutterPad = retainedFlowPage || rSurface == ScrollSurface::Social ? 0.0f : 22.0f;
            routeScroll_->gutterRightPad = gutterPad;
            routeScroll_->notchDip = rInfo.wheelStep;
            routeScroll_->contentBox()->preferredH = rInfo.contentHeight;
            routeScroll_->contentChanged();
            routeScroll_->setRect({rInfo.viewport.left, rInfo.viewport.top, rInfo.viewport.right + gutterPad,
                                   rInfo.viewport.bottom});
            routeScroll_->setVisible(true);
            auto& scroll = state_->scrolls[scrollIndexFor(rSurface)];
            routeScroll_->scrollTo(scroll.offset, false);
            if (scroll.pendingRestore >= 0.0f) {
                scroll.offset = scroll.targetOffset = routeScroll_->scrollY();
            }
            lastSyncedRouteOffset_ = routeScroll_->scrollY();
            lastSyncedRouteTarget_ = routeScroll_->scrollTarget();
        } else {
            routeScroll_->setVisible(false);
        }

        // Configure queueScroll_ when Queue drawer open
        ScrollLayoutInfo qInfo{};
        if (state_->queueDrawerOpen) {
            qInfo = scrollLayoutInfo(*state_, ScrollSurface::Queue);
            queueScroll_->gutterRightPad = 0.0f;
            queueScroll_->notchDip = qInfo.wheelStep;
            queueScroll_->wheelSpeedMultiplier = 1.0f;
            queueScroll_->contentBox()->preferredH = qInfo.contentHeight;
            queueScroll_->contentChanged();
            queueScroll_->setRect(qInfo.viewport);
            queueScroll_->setVisible(true);
            queueScroll_->scrollTo(state_->scrolls[scrollIndexFor(ScrollSurface::Queue)].offset, false);
            lastSyncedQueueOffset_ = queueScroll_->scrollY();
            lastSyncedQueueTarget_ = queueScroll_->scrollTarget();
        } else {
            queueScroll_->setVisible(false);
        }

        std::vector<ControlSlotDesc> sidebarDescs, playerDescs, titleDescs, queueDescs;
        const bool fullscreen = state_->route == Route::NowPlaying;
        if (!fullscreen) collectSidebarControls(*state_, sidebarDescs);
        const SidebarLayout sidebar(static_cast<float>(state_->windowWidth), state_->sidebarWidth, state_->sidebarCollapsed);
        const Rect sidebarViewport = SidebarLayout::scrollViewport(sidebar.width, static_cast<float>(state_->windowHeight));
        if (sidebar.compact && window() && (sidebarEdge_->pressed() || sidebarScroll_->pressed()))
            window()->cancelPointerCapture();
        sidebarEdge_->setRect({sidebar.width - 3, 40, sidebar.width + 3,
                               static_cast<float>(state_->windowHeight) - 88});
        sidebarEdge_->setVisible(!fullscreen && !sidebar.compact);
        sidebarScroll_->setVisible(!fullscreen && !sidebar.compact);
        float sidebarHeight = 0;
        for (const auto& d : sidebarDescs)
            if (d.inSidebarScroll) sidebarHeight = (std::max)(sidebarHeight, d.rect.bottom - sidebarViewport.top + 8);
        sidebarScroll_->contentBox()->preferredH = sidebarHeight;
        sidebarScroll_->notchDip = 96;
        sidebarScroll_->contentChanged();
        sidebarScroll_->setRect(sidebarViewport);
        sidebarScroll_->scrollTo(state_->sidebarScrollOffset, false);
        state_->sidebarScrollOffset = sidebarScroll_->scrollY();
        // Route content and interaction are composed from retained widgets above.
        if (!fullscreen) collectPlayerBarControls(*state_, playerDescs);
        collectTitleBarControls(*state_, titleDescs);
        if (state_->queueDrawerOpen) collectQueueDrawerControls(*state_, queueDescs);

        struct RebuiltSlot {
            ShellSlotWidget* widget = nullptr;
            int region = -1;
        };
        std::vector<RebuiltSlot> rebuiltSlots;
        auto addSlot = [&](Widget* parent, const Rect& localRect, const ControlSlotDesc& d) -> ShellSlotWidget* {
            auto slot = std::make_unique<ShellSlotWidget>(d, localRect, d.rect, *state_);
            ShellSlotWidget* raw = slot.get();
            parent->adopt(std::move(slot));
            rebuiltSlots.push_back({raw, regionForWidget(parent)});
            return raw;
        };

        for (const auto& d : sidebarDescs) {
            if (d.inSidebarScroll) {
                const Rect local{d.rect.left - sidebarViewport.left, d.rect.top - sidebarViewport.top,
                                 d.rect.right - sidebarViewport.left, d.rect.bottom - sidebarViewport.top};
                addSlot(sidebarScroll_->contentBox(), local, d);
            } else addSlot(sidebarContainer_, d.rect, d);
        }

        if (retainedPage && state_->route == Route::Search) {
            const float x = host.left + margins.x;
            attachFieldTo(routeContainer_, FieldId::SearchQuery,
                gfx::makeRect(x, host.top + HomeSearchGeometry::searchTop,
                              (std::min)(720.f, bodyWidth), HomeSearchGeometry::searchHeight));
            const auto rects = searchFilterRects(bodyWidth);
            for (size_t i = 0; i < pageModel.filters.size() && i < rects.size(); ++i) {
                const auto& filter = pageModel.filters[i];
                auto* button = routeContainer_->add<Button>(ButtonKind::Chip, filter.cell.title);
                button->setActive(filter.cell.context == "active");
                button->onClick = filter.open;
                const Rect r = rects[i];
                button->setRect({x + r.left, host.top + 92 + r.top, x + r.right, host.top + 92 + r.bottom});
            }
            const Rect more = searchAdvancedRect(bodyWidth);
            auto* moreButton = routeContainer_->add<Button>(ButtonKind::Chip, ot::core::trW(L"More"));
            moreButton->setRect({x + more.left, host.top + 92 + more.top,
                                 x + more.right, host.top + 92 + more.bottom});
            moreButton->onClick = [weak = weakSelf(), more, x, host] {
                auto token = weak.lock();
                if (!token || !*token) return;
                auto* self = static_cast<ShellRoot*>(*token);
                if (!self->state_) return;
                std::vector<MenuItem> items;
                const auto addSource = [&](std::wstring label, const char* icon, SearchFilterMode mode) {
                    MenuItem item{std::move(label), icon, L"", [weak, mode] {
                                      auto inner = weak.lock();
                                      if (!inner || !*inner) return;
                                      auto* live = static_cast<ShellRoot*>(*inner);
                                      if (live->state_) setSearchFilter(*live->state_, mode);
                                  }};
                    item.checked = self->state_->searchFilter == mode;
                    items.push_back(std::move(item));
                };
                addSource(ot::core::trW(L"Spotify Profiles"), "users", SearchFilterMode::SpotifyUsers);
                addSource(ot::core::trW(L"MusicBrainz Catalog"), "music-note", SearchFilterMode::MusicBrainz);
                addSource(ot::core::trW(L"Find by Lyric Line"), "lyrics", SearchFilterMode::Lyrics);
                Menu::open(self->window(), {x + more.left, host.top + 92 + more.bottom + 4.0f}, std::move(items));
            };
            if (state_->searchSuggestionsOpen && !state_->query.empty() && state_->query.size() <= 3) {
                const std::size_t recentCount = (std::min<std::size_t>)(3, state_->recentSearches.size());
                const std::size_t count = recentCount + 1;
                const float panelY = host.top + HomeSearchGeometry::searchTop +
                                     HomeSearchGeometry::searchHeight + 8.0f;
                const float panelWidth = (std::min)(720.0f, bodyWidth);
                const float panelHeight = 42.0f + static_cast<float>(count) * 40.0f;
                auto* panel = routeContainer_->add<Box>();
                panel->setRect(gfx::makeRect(x, panelY, panelWidth, panelHeight));
                panel->onPaint = [](Box& b, Canvas& c) {
                    c.fillRounded(b.rect(), 10.0f, colors().bgOverlay);
                    c.strokeRounded(b.rect(), 10.0f, colors().hairStrong);
                    c.text(L"SUGGESTIONS", gfx::type::monoBadge,
                           gfx::makeRect(b.rect().left + 12, b.rect().top + 8, 180, 16),
                           colors().fgTertiary);
                    c.text(ot::core::trW(L"↑  ↓  ENTER"), gfx::type::monoBadge,
                           gfx::makeRect(b.rect().right - 108, b.rect().top + 8, 96, 16),
                           colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Right);
                };
                for (std::size_t i = 0; i < count; ++i) {
                    const bool recent = i < recentCount;
                    const std::wstring label = recent ? state_->recentSearches[i].title
                        : L"Search for “" + state_->query + L"”";
                    auto* option = panel->add<Button>(ButtonKind::Secondary, label, "search");
                    option->setActive(i == state_->searchSuggestionIndex);
                    option->setRect(gfx::makeRect(8.0f,
                        30.0f + static_cast<float>(i) * 40.0f, panelWidth - 16.0f, 36.0f));
                    searchSuggestionOptions_.push_back(option);
                    option->onClick = [this, i, recent] {
                        if (!state_) return;
                        if (recent && i < state_->recentSearches.size()) {
                            state_->query = state_->recentSearches[i].title;
                            state_->searchFilter = SearchFilterMode::YouTubeSongs;
                            state_->searchResults.clear();
                            state_->searchError.clear();
                            state_->searchContinuation.clear();
                            state_->searchHasMore = false;
                        }
                        state_->searchSuggestionsOpen = false;
                        state_->requestSearchRefresh = true;
                    };
                }
            }
        }

        for (const auto& d : playerDescs) {
            addSlot(playerBarContainer_, d.rect, d);
        }
        for (const auto& d : titleDescs) {
            addSlot(titleBarContainer_, d.rect, d);
        }
        const float qOff = state_->queueDrawerOpen ? state_->scrolls[scrollIndexFor(ScrollSurface::Queue)].offset : 0.0f;
        for (const auto& d : queueDescs) {
            if (d.inQueueScroll) {
                const Rect local{d.rect.left - qInfo.viewport.left, (d.rect.top + qOff) - qInfo.viewport.top,
                                 d.rect.right - qInfo.viewport.left, (d.rect.bottom + qOff) - qInfo.viewport.top};
                addSlot(queueScroll_->contentBox(), local, d);
            } else {
                addSlot(queueContainer_, d.rect, d);
            }
        }

        if (sameRetainedPage) {
            size_t index = 0;
            std::function<void(Widget*)> restoreShelves = [&](Widget* w) {
                if (auto* shelf = dynamic_cast<ShelfTrack*>(w); shelf && index < shelfPositions.size()) {
                    const auto saved = shelfPositions[index++];
                    shelf->restorePosition(saved.offset, saved.cursor);
                }
                for (const auto& ch : w->children()) restoreShelves(ch.get());
            };
            restoreShelves(routeContainer_);
        }
        // Restore focus safely after rebuild
        bool retainedPageFocusRestored = false;
        if (wnd && pageFocusType && !pageFocusPath.empty()) {
            Widget* target = routeContainer_;
            for (size_t i : pageFocusPath) {
                if (i >= target->children().size()) { target = nullptr; break; }
                target = target->children()[i].get();
            }
            if (target && target->focusable && target->visible() && typeid(*target) == *pageFocusType) {
                if (prevFocusVis) wnd->focusByKeyboard(target);
                else wnd->setFocus(target);
                retainedPageFocusRestored = true;
            }
        }
        if (wnd && sameRetainedPage && pageFocusType && !retainedPageFocusRestored) {
            Widget* onlyMatch = nullptr;
            bool ambiguous = false;
            std::function<void(Widget*)> findSameType = [&](Widget* node) {
                if (node->focusable && node->visible() && typeid(*node) == *pageFocusType) {
                    if (onlyMatch) ambiguous = true;
                    else onlyMatch = node;
                }
                for (const auto& child : node->children()) findSameType(child.get());
            };
            findSameType(routeContainer_);
            if (onlyMatch && !ambiguous) {
                if (prevFocusVis) wnd->focusByKeyboard(onlyMatch);
                else wnd->setFocus(onlyMatch);
            }
        }
        if (wnd) {
            if (focusedField != FieldId::Count) {
                if (TextBox* tb = fieldPtr(focusedField); tb && tb->visible()) {
                    wnd->setFocus(tb);
                }
            } else if (previousFocusRegion >= 0) {
                const auto sameRect = [](const Rect& a, const Rect& b) {
                    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
                };
                const auto match = std::find_if(rebuiltSlots.begin(), rebuiltSlots.end(), [&](const RebuiltSlot& item) {
                    if (!item.widget->focusable || item.region != previousFocusRegion) return false;
                    const auto& desc = item.widget->desc();
                    if (!previousFocusKey.empty()) return desc.focusKey == previousFocusKey;
                    return desc.focusShape == previousFocusShape &&
                           desc.inQueueScroll == previousInQueueScroll && sameRect(desc.rect, previousFocusRect);
                });
                if (match != rebuiltSlots.end()) {
                    if (prevFocusVis) wnd->focusByKeyboard(match->widget);
                    else wnd->setFocus(match->widget);
                } else if (previousFocusRegion == 4 && !state_->queueDrawerOpen) {
                    const auto queue = std::find_if(rebuiltSlots.begin(), rebuiltSlots.end(), [](const RebuiltSlot& item) {
                        return (item.region == 2 && item.widget->desc().focusKey == "player.queue") ||
                               (item.region == 1 && item.widget->desc().focusKey == "now.tool.1");
                    });
                    if (queue != rebuiltSlots.end()) {
                        if (prevFocusVis) wnd->focusByKeyboard(queue->widget);
                        else wnd->setFocus(queue->widget);
                    }
                } else if (fullscreen) {
                    const auto close = std::find_if(rebuiltSlots.begin(), rebuiltSlots.end(), [](const RebuiltSlot& item) {
                        return item.region == 1 && item.widget->desc().focusKey == "now.close";
                    });
                    if (close != rebuiltSlots.end()) {
                        if (prevFocusVis) wnd->focusByKeyboard(close->widget);
                        else wnd->setFocus(close->widget);
                    }
                } else if (previousFocusRegion == 2) {
                    // A compact layout can hide the focused secondary control.
                    const auto play = std::find_if(rebuiltSlots.begin(), rebuiltSlots.end(), [](const RebuiltSlot& item) {
                        return item.region == 2 && item.widget->desc().focusKey == "player.play";
                    });
                    if (play != rebuiltSlots.end()) {
                        if (prevFocusVis) wnd->focusByKeyboard(play->widget);
                        else wnd->setFocus(play->widget);
                    }
                }
            }
        }
        if (wnd && retainedPage) {
            const wchar_t* wantedTooltip = nullptr;
            if (state_->route == Route::Library) {
                if (state_->listenBrainzUsernameFocused && state_->libraryTab == LibraryTab::History)
                    wantedTooltip = L"collection.listenbrainz-username";
                else if (state_->libraryFilterFocused) wantedTooltip = L"collection.library-filter";
            } else if (state_->route == Route::Playlists) {
                if (state_->selectedPlaylistId.empty() && state_->playlistImportUrlFocused)
                    wantedTooltip = L"collection.playlist-import";
                else if (!state_->selectedPlaylistId.empty() && state_->playlistNameFocused)
                    wantedTooltip = L"collection.playlist-name";
                else if (!state_->selectedPlaylistId.empty() && state_->playlistDescriptionFocused)
                    wantedTooltip = L"collection.playlist-description";
            }
            if (wantedTooltip) {
                TextBox* target = nullptr;
                std::function<void(Widget*)> findTextBox = [&](Widget* node) {
                    if (!target) {
                        if (auto* box = dynamic_cast<TextBox*>(node); box && box->tooltip() == wantedTooltip)
                            target = box;
                    }
                    if (!target) for (const auto& child : node->children()) findTextBox(child.get());
                };
                findTextBox(routeContainer_);
                if (target && target->visible()) wnd->focusByKeyboard(target);
            }
        }
    }

    ShellState* state_ = nullptr;
    TransitionSourceFn transitionSource_ = nullptr;
    void* transitionUser_ = nullptr;
    uint64_t lastSignature_ = 0;
    bool suppressingTextChange_ = false;
    bool lastEnterShift_ = false;
    float lastSyncedRouteOffset_ = 0.0f;
    float lastSyncedRouteTarget_ = 0.0f;
    float lastSyncedArtistOffset_ = 0.0f;
    float lastSyncedArtistTarget_ = 0.0f;
    float lastSyncedStudioOffset_ = 0.0f;
    float lastSyncedStudioTarget_ = 0.0f;
    float lastSyncedQueueOffset_ = 0.0f;
    float lastSyncedQueueTarget_ = 0.0f;

    ContainerBox* sidebarContainer_ = nullptr;
    PageHost* pageHost_ = nullptr;
    std::optional<Route> configuredRoute_;
    ScrollSurface configuredSurface_ = ScrollSurface::Count;
    ContainerBox* routeContainer_ = nullptr;
    ContainerBox* playerBarContainer_ = nullptr;
    ContainerBox* titleBarContainer_ = nullptr;
    ContainerBox* queueContainer_ = nullptr;
    ShellScrollView* routeScroll_ = nullptr;
    PodcastEpisodeList* podcastList_ = nullptr;
    SettingsStudioPage* studioPage_ = nullptr;
    NowPlayingPage* nowPlayingPage_ = nullptr;
    CollapsingHeader* artistPage_ = nullptr;
    ShellScrollView* queueScroll_ = nullptr;
    ShellScrollView* sidebarScroll_ = nullptr;
    SidebarEdge* sidebarEdge_ = nullptr;
    std::array<std::unique_ptr<TextBox>, static_cast<std::size_t>(FieldId::Count)> fieldBoxes_{};
    std::array<TextBox*, static_cast<std::size_t>(FieldId::Count)> fieldRaw_{};
    std::vector<Button*> searchSuggestionOptions_;
};

namespace {

std::shared_ptr<ShellRetainedSession> createOwnedSession(ShellState& state) {
    auto session = std::make_shared<ShellRetainedSession>();
    session->ownedWindow = std::make_unique<Window>();
    session->window = session->ownedWindow.get();
    session->windowLifetime = session->window->lifetimeToken();
    auto root = std::make_unique<ShellRoot>(state, nullptr, nullptr);
    session->root = root.get();
    session->window->setRoot(std::move(root));
    session->window->setActive(true);
    session->window->setClientRect(
        {0.0f, 0.0f, static_cast<float>((std::max)(1, state.windowWidth)),
         static_cast<float>((std::max)(1, state.windowHeight))});
    state.retained.ptr = session;
    return session;
}

std::shared_ptr<ShellRetainedSession> ensureSession(ShellState& state) {
    if (state.retained.ptr && state.retained.ptr->window && !state.retained.ptr->windowLifetime.expired()) {
        auto* root = dynamic_cast<ShellRoot*>(state.retained.ptr->window->root());
        if (!root) {
            mountShellWindowImpl(*state.retained.ptr->window, state, nullptr, nullptr);
            return state.retained.ptr;
        }
        state.retained.ptr->root = root;
        if (root->state() != &state) root->rebindState(state, nullptr, nullptr);
        return state.retained.ptr;
    }
    return createOwnedSession(state);
}

UINT shellKeyToVk(const ShellInput& input) {
    if (input.virtualKey != 0) return input.virtualKey;
    switch (input.key) {
    case ShellKey::Enter: return VK_RETURN;
    case ShellKey::Escape: return VK_ESCAPE;
    case ShellKey::Tab: return VK_TAB;
    case ShellKey::Up: return VK_UP;
    case ShellKey::Down: return VK_DOWN;
    case ShellKey::Left: return VK_LEFT;
    case ShellKey::Right: return VK_RIGHT;
    case ShellKey::PageUp: return VK_PRIOR;
    case ShellKey::PageDown: return VK_NEXT;
    case ShellKey::Home: return VK_HOME;
    case ShellKey::End: return VK_END;
    case ShellKey::Undo: return 'Z';
    default: return 0;
    }
}

} // namespace

void mountShellWindowImpl(Window& window, ShellState& state, TransitionSourceFn transitionSource, void* user) {
    auto session = std::make_shared<ShellRetainedSession>();
    session->window = &window;
    session->windowLifetime = window.lifetimeToken();
    auto root = std::make_unique<ShellRoot>(state, transitionSource, user);
    session->root = root.get();
    window.setRoot(std::move(root));
    window.setClientRect(
        {0.0f, 0.0f, static_cast<float>((std::max)(1, state.windowWidth)),
         static_cast<float>((std::max)(1, state.windowHeight))});
    state.retained.ptr = session;
    session->root->syncFromState();
}

void syncShellWindowImpl(Window& window, ShellState& state) {
    if (!state.retained.ptr || state.retained.ptr->window != &window ||
        state.retained.ptr->windowLifetime.expired()) {
        mountShellWindowImpl(window, state, nullptr, nullptr);
        return;
    }
    auto* root = dynamic_cast<ShellRoot*>(window.root());
    if (!root) {
        mountShellWindowImpl(window, state, nullptr, nullptr);
        return;
    }
    state.retained.ptr->root = root;
    if (root->state() != &state) root->rebindState(state, nullptr, nullptr);
    root->syncFromState();
    root->syncScrollStateFromPhysics();
}

Window* ensureShellWindowImpl(ShellState& state) {
    auto session = ensureSession(state);
    session->window->setClientRect(
        {0.0f, 0.0f, static_cast<float>((std::max)(1, state.windowWidth)),
         static_cast<float>((std::max)(1, state.windowHeight))});
    auto* root = dynamic_cast<ShellRoot*>(session->window->root());
    if (!root) return nullptr;
    session->root = root;
    root->syncFromState();
    return session->window;
}

bool dispatchShellInputImpl(ShellState& state, const ShellInput& input) {
    auto session = ensureSession(state);
    Window& win = *session->window;
    win.setClientRect(
        {0.0f, 0.0f, static_cast<float>((std::max)(1, state.windowWidth)),
         static_cast<float>((std::max)(1, state.windowHeight))});
    auto* root = dynamic_cast<ShellRoot*>(session->window->root());
    if (!root) return false;
    session->root = root;
    root->syncFromState();

    if (input.kind == ShellInputKind::PointerDown) {
        session->inputModifiersValid = true;
        session->inputControlPressed = input.controlPressed;
        session->inputShiftPressed = input.shiftPressed;
        session->inputAltPressed = input.altPressed;
    } else if (input.kind == ShellInputKind::PointerUp &&
               (!session->mousePressActive || input.controlPressed || input.shiftPressed || input.altPressed)) {
        session->inputModifiersValid = true;
        session->inputControlPressed = input.controlPressed;
        session->inputShiftPressed = input.shiftPressed;
        session->inputAltPressed = input.altPressed;
    }

    // Update pointer hover tracking fields used by canvas visuals
    if (input.kind == ShellInputKind::PointerMove || input.kind == ShellInputKind::PointerDown ||
        input.kind == ShellInputKind::PointerUp) {
        state.pointerInside = true;
        state.pointerX = input.x;
        state.pointerY = input.y;
    } else if (input.kind == ShellInputKind::PointerLeave) {
        state.pointerInside = false;
    }

    bool handled = false;
    switch (input.kind) {
    case ShellInputKind::PointerDown: {
        session->mousePressActive = true;
        const MouseButton btn = input.mouseButton == 1 ? MouseButton::Right
                                : input.mouseButton == 2 ? MouseButton::Middle : MouseButton::Left;
        handled = win.mouseDown({input.x, input.y}, btn, 1, input.controlPressed, input.shiftPressed, input.altPressed);
        session->mouseDownHandled = handled;
        break;
    }
    case ShellInputKind::PointerMove:
        win.mouseMove({input.x, input.y});
        handled = session->mouseDownHandled || state.seekHoverActive;
        break;
    case ShellInputKind::PointerLeave:
        handleShellFallbackPointerLeave(state);
        win.mouseMove({-10000.0f, -10000.0f});
        handled = true;
        break;
    case ShellInputKind::PointerUp: {
        const MouseButton btn = input.mouseButton == 1 ? MouseButton::Right
                                : input.mouseButton == 2 ? MouseButton::Middle : MouseButton::Left;
        const bool hadDown = session->mousePressActive;
        session->mousePressActive = false;
        handled = hadDown && session->mouseDownHandled;
        session->mouseDownHandled = false;
        win.mouseUp({input.x, input.y}, btn);
        session->inputModifiersValid = false;
        break;
    }
    case ShellInputKind::Wheel: {
        const float dy = static_cast<float>(input.wheelDelta) / 120.0f;
        handled = win.wheel({input.x, input.y}, dy, 0.0f, input.shiftPressed);
        break;
    }
    case ShellInputKind::Character:
        handled = win.charInput(input.character);
        break;
    case ShellInputKind::Key: {
        if (input.key == ShellKey::Like && input.controlPressed && input.shiftPressed) {
            toggleShellOverlay(state, ShellOverlayId::LyricsFullscreen);
            state.lyricsFullscreenScrollOffset = 0;
            state.requestToggleLyricsFullscreen = true;
            handled = true;
            break;
        }
        if (input.key == ShellKey::Like && input.controlPressed && state.playbackActive) {
            state.requestToggleLike = true;
            state.requestLikeFromPlayerBar = state.route != Route::NowPlaying;
            handled = true;
            break;
        }
        const UINT vk = shellKeyToVk(input);
        if (vk != 0) {
            handled = win.keyDown(vk, input.controlPressed, input.shiftPressed, input.altPressed, input.repeat);
        }
        break;
    }
    }
    root->syncFromState();
    root->syncScrollStateFromPhysics();
    return handled;
}

void paintShellRootImpl(ot::gfx::Renderer& renderer, ShellState& state, const ShellState* transitionFrom) {
    auto session = ensureSession(state);
    const float scale = renderer.dpiScale() > 0.1f ? renderer.dpiScale() : 1.0f;
    session->window->setDpiScale(scale);
    session->window->setClientRect(
        {0.0f, 0.0f, static_cast<float>(renderer.width()) / scale, static_cast<float>(renderer.height()) / scale});
    auto* root = dynamic_cast<ShellRoot*>(session->window->root());
    if (!root) return;
    session->root = root;
    root->syncFromState();
    (void)transitionFrom;
    session->window->paint(renderer);
}

void syncScrollStateFromPhysics(ShellState& state, float dt) {
    auto session = ensureSession(state);
    ot::ui::frame::begin(ot::ui::frame::now() + static_cast<double>(std::clamp(dt, 0.0f, 0.05f)) * 1000.0);
    auto* root = dynamic_cast<ShellRoot*>(session->window->root());
    if (!root) return;
    session->root = root;
    root->syncScrollStateFromPhysics();
}

} // namespace ot::ui::detail

namespace ot::ui {
RetainedSessionSlot::~RetainedSessionSlot() = default;
} // namespace ot::ui
