#include "audio/KeyNotation.h"
#include "core/I18n.h"
#include "ui/Shell.h"
#include "ui/ShellInternal.h"
#include "ui/HomeSearchPage.h"
#include "ui/CollectionPage.h"
#include <ctime>
#include "ui/ShellOverlays.h"
#include "ui/ShellRetained.h"
#include "ui/TitleBar.h"
#include "ui/PageHost.h"
#include "ui/PlayerBarLayout.h"
#include "ui/SidebarLayout.h"
#include "ui/QueuePanelLayout.h"
#include "ui/NowPlayingLayout.h"

#include "app/CollapsingHeader.h"
#include "app/CoverBackdrop.h"
#include "app/EdgeLightUi.h"
#include "app/PageTransition.h"
#include "audio/EqPresets.h"
#include "core/Util.h"
#include "gfx/Acrylic.h"
#include "gfx/CoverImageCache.h"
#include "gfx/FrameClock.h"
#include "gfx/Window.h"
#include "lyrics/LyricsCache.h"
#include "ui/Anim.h"
#include "ui/Micro.h"
#include "ui/PageMotion.h"
#include "ui/Popups.h"
#include "ui/TextBox.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <cwctype>
#include <iomanip>
#include <limits>
#include <span>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ot::ui {

namespace {

using ot::gfx::Color;
using ot::gfx::Rect;
using ot::gfx::TextAlign;
using ot::gfx::TextFont;

ot::gfx::Window* g_shellWindow = nullptr;
Window* g_retainedToastHost = nullptr;
ot::ui::HeartPop g_heartPlayerBar;
ot::ui::HeartPop g_heartNowPlaying;
ot::app::CoverBackdrop g_nowPlayingBackdrop;
bool g_nowPlayingBackdropActive = false;
ot::app::HeaderTintAnimator g_albumTint;
ot::app::PageTransition g_pageTransition;
ot::app::EdgeLightView g_edgeLight;
constexpr uint64_t kOriginCoverOwnerId = 1;
constexpr uint64_t kTargetCoverOwnerId = 2;

constexpr float kTitleBarHeight = metrics::titleBarH;
constexpr float kPlayerHeight = metrics::playerBarH;
static_assert(kTitleBarHeight == PageHostLayout::titleHeight && kPlayerHeight == PageHostLayout::playerHeight &&
              kPlayerHeight == PlayerBarLayout::desktopHeight);

enum class ShellIcon {
    Home, Search, Library, Downloads, NowPlaying, Equalizer, Theme, Sync, Podcasts, Social,
    StationMix, Rules, Playlist, Settings, More, Add, Previous, Next, Shuffle, Repeat,
    RepeatOne, Cast, Queue, Video, Lyrics, Visualizer, MiniPlayer, Volume, VolumeMute, VolumeLow,
    VolumeMid, Close, Minimize, Maximize, Restore, Expand, Play, Pause, Heart, HeartFilled,
    MusicNote, Radio, Sparkle, Stats, Clock, ChevronLeft, ChevronRight, ChevronDown, ChevronUp
};

struct NavItem {
    Route route;
    const wchar_t* label;
    ShellIcon icon;
};

constexpr std::array<NavItem, 3> kPrimaryNav{{
    {Route::Home, L"Home", ShellIcon::Home},
    {Route::Search, L"Search", ShellIcon::Search},
    {Route::Library, L"Your Library", ShellIcon::Library},
}};

constexpr std::array<NavItem, 14> kMoreNav{{
    {Route::Downloads, L"Downloads", ShellIcon::Downloads},
    {Route::LocalFiles, L"Local Files", ShellIcon::MusicNote},
    {Route::Radio, L"Radio", ShellIcon::Radio},
    {Route::Podcasts, L"Podcasts", ShellIcon::Podcasts},
    {Route::Audiobooks, L"Audiobooks", ShellIcon::Library},
    {Route::Stats, L"Stats", ShellIcon::Stats},
    {Route::NewReleases, L"New Releases", ShellIcon::Sparkle},
    {Route::NowPlaying, L"Now Playing", ShellIcon::NowPlaying},
    {Route::Equalizer, L"Equalizer", ShellIcon::Equalizer},
    {Route::ThemeStudio, L"Theme Studio", ShellIcon::Theme},
    {Route::SyncStudio, L"Sync Studio", ShellIcon::Sync},
    {Route::Social, L"Social", ShellIcon::Social},
    {Route::StationMix, L"Station Mix", ShellIcon::StationMix},
    {Route::SmartLists, L"Smart Lists", ShellIcon::Rules},
}};

constexpr std::array<NavItem, 17> kNav{{
    kPrimaryNav[0], kPrimaryNav[1], kPrimaryNav[2],
    kMoreNav[0], kMoreNav[1], kMoreNav[2], kMoreNav[3], kMoreNav[4],
    kMoreNav[5], kMoreNav[6], kMoreNav[7], kMoreNav[8], kMoreNav[9], kMoreNav[10],
    kMoreNav[11], kMoreNav[12], kMoreNav[13],
}};

struct ThemePresetOption {
    std::string_view key;
    const wchar_t* label;
    Color accent;
};

constexpr std::array<ThemePresetOption, 6> kDarkThemePresets{{
    {"dark", L"Default", {0.863f, 0.894f, 0.949f, 1.0f}},
    {"amoled", L"AMOLED", {0.867f, 1.0f, 0.278f, 1.0f}},
    {"graphite", L"Graphite", {1.0f, 0.820f, 0.404f, 1.0f}},
    {"nocturne-volt", L"Nocturne Volt", {0.867f, 1.0f, 0.278f, 1.0f}},
    {"nord", L"Nord", {0.533f, 0.753f, 0.816f, 1.0f}},
    {"sepia", L"Sepia", {0.890f, 0.659f, 0.341f, 1.0f}},
}};

constexpr std::array<ThemePresetOption, 3> kLightThemePresets{{
    {"light", L"Default", {0.149f, 0.286f, 0.522f, 1.0f}},
    {"pastel", L"Pastel", {0.416f, 0.294f, 0.769f, 1.0f}},
    {"snow", L"Snow", {0.227f, 0.373f, 0.576f, 1.0f}},
}};

constexpr std::array<const wchar_t*, 10> kEqBandLabels{{L"31 Hz", L"62 Hz", L"125 Hz", L"250 Hz", L"500 Hz",
                                                        L"1 kHz", L"2 kHz", L"4 kHz", L"8 kHz", L"16 kHz"}};

constexpr float kDownloadRowHeight = 72.0f;
constexpr float kDownloadRowGap = 10.0f;
constexpr float kDownloadRowsTop = 214.0f;
constexpr float kSearchRowHeight = 56.0f;
constexpr float kSearchRowGap = 8.0f;
constexpr float kSearchRowsTop = 142.0f;

constexpr uint64_t kHoverAnimationDurationMs = static_cast<uint64_t>(timing::hoverMs);

struct HoverAnimationState {
    bool targetHovered = false;
    Anim anim{0.0f};
    uint64_t lastSeenAtMs = 0;
};

struct HoverHitTracker {
    bool hasFrame = false;
    bool recording = false;
    std::vector<Rect> rects;
};

HoverHitTracker g_hoverTracker;
bool g_hoverAnyRunning = false;

void recordHoverTarget(const Rect& bounds) {
    if (g_hoverTracker.recording) g_hoverTracker.rects.push_back(bounds);
}

uint64_t hoverHitSignature(float x, float y) {
    uint64_t hash = 0;
    for (std::size_t i = 0; i < g_hoverTracker.rects.size(); ++i) {
        if (g_hoverTracker.rects[i].contains(x, y)) {
            hash ^= static_cast<uint64_t>(i + 1) * 0x9E3779B97F4A7C15ull;
            hash = (hash << 7u) | (hash >> 57u);
        }
    }
    return hash;
}

float pointerHoverOpacity(const ShellState& state, const Rect& bounds) {
    recordHoverTarget(bounds);
    const bool hovered = state.pointerInside && bounds.contains(state.pointerX, state.pointerY);
    if (state.reduceMotion || !ot::ui::motion::micro()) return hovered ? 1.0f : 0.0f;

    static std::unordered_map<uint64_t, HoverAnimationState> animations;
    uint64_t key = static_cast<uint64_t>(state.route) + 0x9E3779B97F4A7C15ull;
    const auto combine = [&key](float value) {
        const uint64_t bits = std::bit_cast<uint32_t>(value);
        key ^= bits + 0x9E3779B97F4A7C15ull + (key << 6u) + (key >> 2u);
    };
    combine(bounds.left);
    combine(bounds.top);
    combine(bounds.right);
    combine(bounds.bottom);

    HoverAnimationState& animation = animations[key];
    animation.lastSeenAtMs = state.animationTimeMs;
    if (animation.targetHovered != hovered) {
        animation.targetHovered = hovered;
        animation.anim.to(hovered ? 1.0f : 0.0f, ot::ui::motion::microMs(timing::hoverMs),
                          ot::ui::Ease::Standard);
    }
    const float value = animation.anim.value();
    if (animation.anim.running()) {
        g_hoverAnyRunning = true;
        ot::ui::frame::requestNext();
    }

    constexpr std::size_t kMaxHoverAnimationEntries = 512;
    constexpr uint64_t kHoverAnimationRetentionMs = 1'000;
    if (animations.size() > kMaxHoverAnimationEntries) {
        std::erase_if(animations, [&](const auto& entry) {
            const auto& cached = entry.second;
            return !cached.targetHovered && !cached.anim.running() &&
                   state.animationTimeMs >= cached.lastSeenAtMs &&
                   state.animationTimeMs - cached.lastSeenAtMs > kHoverAnimationRetentionMs;
        });
        while (animations.size() > kMaxHoverAnimationEntries) {
            auto oldest = animations.end();
            for (auto it = animations.begin(); it != animations.end(); ++it) {
                if (it->second.targetHovered) continue;
                if (oldest == animations.end() || it->second.lastSeenAtMs < oldest->second.lastSeenAtMs)
                    oldest = it;
            }
            if (oldest == animations.end()) break;
            animations.erase(oldest);
        }
    }
    return value;
}

float pointerPressOpacity(const ShellState& state, const Rect& bounds) {
    const bool pressOrigin = state.pointerPressRoute == state.route &&
                             bounds.contains(state.pointerPressX, state.pointerPressY);
    if (!pressOrigin) return 0.0f;

    if (state.pointerPressActive) return 1.0f;
    const double nowMs = g_shellWindow ? ot::ui::frame::now() : static_cast<double>(state.animationTimeMs);
    if (state.reduceMotion || !ot::ui::motion::micro() || state.pointerPressReleasedAtMs == 0 ||
        nowMs < static_cast<double>(state.pointerPressReleasedAtMs))
        return 0.0f;
    const float progress = std::clamp(
        static_cast<float>(nowMs - static_cast<double>(state.pointerPressReleasedAtMs)) /
            static_cast<float>(timing::pressMs),
        0.0f, 1.0f);
    if (progress < 1.0f) ot::ui::frame::requestNext();
    return 1.0f - ot::ui::ease(ot::ui::Ease::Standard, progress);
}

void paintPressFill(ot::gfx::Renderer& renderer, const ShellState& state, const Rect& bounds, float radius) {
    const float pressOpacity = pointerPressOpacity(state, bounds);
    if (pressOpacity > 0.001f)
        renderer.fillRect(bounds, state.theme.overlayPressed.withAlpha(state.theme.overlayPressed.a * 1.4f * pressOpacity),
                          radius);
}

void paintHoverFill(ot::gfx::Renderer& renderer, const ShellState& state, const Rect& bounds,
                    Color color, float maxOpacity, float radius) {
    const float opacity = pointerHoverOpacity(state, bounds);
    if (opacity > 0.001f) renderer.fillRect(bounds, color.withAlpha(maxOpacity * opacity), radius);
    paintPressFill(renderer, state, bounds, radius);
}

Color mixColor(Color from, Color to, float amount) {
    const float t = std::clamp(amount, 0.0f, 1.0f);
    return {from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t,
            from.b + (to.b - from.b) * t, from.a + (to.a - from.a) * t};
}

// Shared crisp ShadeTube-style flat opaque surfaces (2px editorial radius, subtle hover tint, no glossy sheen strips).
void paintSurfaceCard(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 2.0f,
                      bool interactive = false, bool highlighted = false) {
    const float rad = std::min(radius, 2.0f);
    const Color fill = highlighted ? mixColor(s.theme.bgRaised, s.theme.accent, s.theme.light ? 0.08f : 0.10f)
                                   : s.theme.bgRaised;
    r.fillRect(bounds, fill, rad);
    if (interactive) paintHoverFill(r, s, bounds, s.theme.overlayHover, 1.0f, rad);
    if (highlighted) {
        r.strokeRect(bounds, s.theme.accent.withAlpha(0.65f), 1.0f, rad);
    } else {
        r.strokeRect(bounds, s.theme.hairlineSubtle, shape::hairlinePx, rad);
    }
}

class AcrylicPanelCache {
public:
    ot::gfx::Acrylic& acquire(const Rect& bounds) {
        if (!_hooked) {
            _hook.attach([this] { reset(); });
            _hooked = true;
        }
        uint64_t key = 14695981039346656037ull;
        const auto mix = [&key](float v) {
            const uint32_t bits = std::bit_cast<uint32_t>(std::round(v * 2.0f));
            key ^= bits;
            key *= 1099511628211ull;
        };
        mix(bounds.left);
        mix(bounds.top);
        mix(bounds.width());
        mix(bounds.height());
        Slot* chosen = &_slots[0];
        for (auto& slot : _slots) {
            if (slot.used && slot.key == key) {
                slot.lastUsed = ++_seq;
                return slot.material;
            }
            if (!slot.used || (chosen->used && slot.lastUsed < chosen->lastUsed)) chosen = &slot;
        }
        if (chosen->used && chosen->key != key) chosen->material.release();
        chosen->used = true;
        chosen->key = key;
        chosen->lastUsed = ++_seq;
        return chosen->material;
    }

    void reset() {
        for (auto& slot : _slots) {
            slot.material.release();
            slot.used = false;
            slot.key = 0;
            slot.lastUsed = 0;
        }
    }

private:
    struct Slot {
        bool used = false;
        uint64_t key = 0;
        uint64_t lastUsed = 0;
        ot::gfx::Acrylic material;
    };
    std::array<Slot, 6> _slots;
    uint64_t _seq = 0;
    ot::gfx::DeviceHook _hook;
    bool _hooked = false;
};

AcrylicPanelCache& acrylicPanelCache() {
    static AcrylicPanelCache cache;
    return cache;
}

uint64_t hashAcrylicTheme(const ot::gfx::Theme& t) {
    uint64_t h = t.light ? 0x517cc1b727220a95ull : 0x100000001b3ull;
    const auto addColor = [&h](const Color& c) {
        const auto add = [&h](float v) {
            const uint32_t q = static_cast<uint32_t>(std::clamp(std::lround(v * 255.0f), 0l, 255l));
            h ^= q + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        };
        add(c.r);
        add(c.g);
        add(c.b);
        add(c.a);
    };
    addColor(t.bgBase);
    addColor(t.bgElevated);
    addColor(t.bgOverlay);
    addColor(t.accent);
    return h;
}

void paintElevatedPanel(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 2.0f) {
    const float rad = std::min(radius, 2.0f);
    r.fillElevationShadow(bounds, rad, s.theme.surfaceShadow, 18.0f, 6.0f);
    r.fillRect(bounds, s.theme.bgOverlay, rad);
    r.strokeRect(bounds, s.theme.hairlineDefault, shape::hairlinePx, rad);
}

void paintControlSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 999.0f,
                         bool active = false, bool primary = false, bool disabled = false) {
    const float rad = (bounds.height() <= 44.0f && radius >= 6.0f) ? 999.0f : radius;
    if (disabled) {
        r.fillRect(bounds, s.theme.bgRaised, rad);
        r.strokeRect(bounds, s.theme.hairlineSubtle, shape::hairlinePx, rad);
        return;
    }
    const float hover = pointerHoverOpacity(s, bounds);
    const float press = pointerPressOpacity(s, bounds);
    if (primary) {
        Color fill = mixColor(s.theme.accent, s.theme.accentHover, hover);
        fill = mixColor(fill, s.theme.accentPressed, press);
        r.fillRect(bounds, fill, rad);
        return;
    }
    if (active) {
        const Color base = mixColor(s.theme.bgOverlay, s.theme.accent, s.theme.light ? 0.12f : 0.14f);
        const Color hovered = mixColor(s.theme.bgElevated, s.theme.accent, s.theme.light ? 0.18f : 0.20f);
        r.fillRect(bounds, mixColor(base, hovered, hover), rad);
        paintPressFill(r, s, bounds, rad);
        r.strokeRect(bounds, s.theme.accent.withAlpha(0.55f), shape::hairlinePx, rad);
        return;
    }
    const Color rest = s.theme.light ? s.theme.bgElevated : s.theme.bgOverlay;
    const Color target = s.theme.light ? mixColor(s.theme.bgElevated, s.theme.bgSunken, 0.45f) : s.theme.bgElevated;
    r.fillRect(bounds, mixColor(rest, target, hover), rad);
    paintPressFill(r, s, bounds, rad);
    r.strokeRect(bounds, mixColor(s.theme.hairlineSubtle, s.theme.hairlineControl, hover), shape::hairlinePx, rad);
}

void paintRowSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 2.0f,
                     bool selected = false, bool interactive = true) {
    const float rad = std::min(radius, 2.0f);
    const float hover = interactive ? pointerHoverOpacity(s, bounds) : 0.0f;
    if (selected) {
        r.fillRect(bounds, s.theme.overlaySelected, rad);
        if (hover > 0.01f) r.fillRect(bounds, s.theme.overlayHover.mulAlpha(hover), rad);
        if (interactive) paintPressFill(r, s, bounds, rad);
        r.fillRect({bounds.left, bounds.top + 6.0f, bounds.left + 2.0f, bounds.bottom - 6.0f},
                   s.theme.accent, 0.0f);
        return;
    }
    if (hover > 0.01f) r.fillRect(bounds, s.theme.overlayHover.mulAlpha(hover), rad);
    if (interactive) paintPressFill(r, s, bounds, rad);
}

std::wstring upper(std::wstring value) {
    for (auto& c : value) c = static_cast<wchar_t>(std::towupper(c));
    return value;
}

bool containsInsensitive(std::wstring_view text, std::wstring_view query) {
    if (query.empty()) return true;
    std::wstring foldedText(text);
    std::wstring foldedQuery(query);
    for (auto& c : foldedText) c = static_cast<wchar_t>(std::towlower(c));
    for (auto& c : foldedQuery) c = static_cast<wchar_t>(std::towlower(c));
    return foldedText.find(foldedQuery) != std::wstring::npos;
}

bool libraryFilterMatches(const ShellState& state, std::wstring_view first,
                          std::wstring_view second = {}, std::wstring_view third = {}) {
    return state.libraryFilter.empty() || containsInsensitive(first, state.libraryFilter) ||
           containsInsensitive(second, state.libraryFilter) || containsInsensitive(third, state.libraryFilter);
}

std::wstring_view shellIconSvgPath(ShellIcon icon, float sizeDip) {
    const int bucket = sizeDip <= 12.5f ? 12 : sizeDip <= 14.5f ? 14 : sizeDip <= 16.5f ? 16 : 18;
    if (bucket == 12) {
        switch (icon) {
            case ShellIcon::Minimize: return L"icons/12/minimize.svg";
            case ShellIcon::Maximize: return L"icons/12/maximize.svg";
            case ShellIcon::Close: return L"icons/12/close.svg";
            case ShellIcon::ChevronDown: return L"icons/12/chevron-down.svg";
            case ShellIcon::ChevronUp: return L"icons/12/chevron-up.svg";
            default: break;
        }
    }
    if (bucket == 14) {
        switch (icon) {
            case ShellIcon::Add: return L"icons/14/plus.svg";
            case ShellIcon::Maximize: return L"icons/14/maximize.svg";
            case ShellIcon::Expand: return L"icons/14/expand.svg";
            case ShellIcon::ChevronLeft: return L"icons/14/chevron-left.svg";
            case ShellIcon::ChevronRight: return L"icons/14/chevron-right.svg";
            default: break;
        }
    }
    if (bucket == 18) {
        switch (icon) {
            case ShellIcon::Home: return L"icons/18/home.svg";
            case ShellIcon::Search: return L"icons/18/search.svg";
            case ShellIcon::Library: return L"icons/18/library.svg";
            case ShellIcon::Settings: return L"icons/18/settings.svg";
            case ShellIcon::Shuffle: return L"icons/18/shuffle.svg";
            case ShellIcon::Previous: return L"icons/18/prev.svg";
            case ShellIcon::Next: return L"icons/18/next.svg";
            case ShellIcon::Repeat: return L"icons/18/repeat.svg";
            case ShellIcon::RepeatOne: return L"icons/18/repeat-one.svg";
            case ShellIcon::Play: return L"icons/18/play.svg";
            case ShellIcon::Pause: return L"icons/18/pause.svg";
            case ShellIcon::NowPlaying: return L"icons/18/play.svg";
            default: break;
        }
    }
    switch (icon) {
        case ShellIcon::Home: return L"icons/16/home.svg";
        case ShellIcon::Search: return L"icons/16/search.svg";
        case ShellIcon::Library: return L"icons/16/library.svg";
        case ShellIcon::Downloads: return L"icons/16/download.svg";
        case ShellIcon::NowPlaying: return L"icons/16/play.svg";
        case ShellIcon::Equalizer: return L"icons/16/equalizer.svg";
        case ShellIcon::Theme: return L"icons/16/palette.svg";
        case ShellIcon::Sync: return L"icons/16/refresh.svg";
        case ShellIcon::Podcasts: return L"icons/16/podcast.svg";
        case ShellIcon::Social: return L"icons/16/users.svg";
        case ShellIcon::StationMix: return L"icons/16/clock.svg";
        case ShellIcon::Clock: return L"icons/16/clock.svg";
        case ShellIcon::Rules: return L"icons/16/sliders.svg";
        case ShellIcon::Playlist: return L"icons/16/playlist.svg";
        case ShellIcon::Settings: return L"icons/16/settings.svg";
        case ShellIcon::More: return L"icons/16/more.svg";
        case ShellIcon::Add: return L"icons/16/plus.svg";
        case ShellIcon::Previous: return L"icons/16/prev.svg";
        case ShellIcon::Next: return L"icons/16/next.svg";
        case ShellIcon::Shuffle: return L"icons/16/shuffle.svg";
        case ShellIcon::Repeat: return L"icons/16/repeat.svg";
        case ShellIcon::RepeatOne: return L"icons/16/repeat-one.svg";
        case ShellIcon::Cast: return L"icons/16/cast.svg";
        case ShellIcon::Queue: return L"icons/16/queue.svg";
        case ShellIcon::Video: return L"icons/16/video.svg";
        case ShellIcon::Lyrics: return L"icons/16/lyrics.svg";
        case ShellIcon::Visualizer: return L"icons/16/visualizer.svg";
        case ShellIcon::MiniPlayer: return L"icons/16/mini-player.svg";
        case ShellIcon::Volume: return L"icons/16/volume-3.svg";
        case ShellIcon::VolumeMute: return L"icons/16/mute.svg";
        case ShellIcon::VolumeLow: return L"icons/16/volume-1.svg";
        case ShellIcon::VolumeMid: return L"icons/16/volume-2.svg";
        case ShellIcon::Close: return L"icons/16/close.svg";
        case ShellIcon::Minimize: return L"icons/16/minimize.svg";
        case ShellIcon::Maximize: return L"icons/16/maximize.svg";
        case ShellIcon::Restore: return L"icons/16/restore.svg";
        case ShellIcon::Expand: return L"icons/16/expand.svg";
        case ShellIcon::Play: return L"icons/16/play.svg";
        case ShellIcon::Pause: return L"icons/16/pause.svg";
        case ShellIcon::Heart: return L"icons/16/heart.svg";
        case ShellIcon::HeartFilled: return L"icons/16/heart-filled.svg";
        case ShellIcon::MusicNote: return L"icons/16/music-note.svg";
        case ShellIcon::Radio: return L"icons/16/radio.svg";
        case ShellIcon::Sparkle: return L"icons/16/sparkle.svg";
        case ShellIcon::Stats: return L"icons/16/stats.svg";
        case ShellIcon::ChevronLeft: return L"icons/16/chevron-left.svg";
        case ShellIcon::ChevronRight: return L"icons/16/chevron-right.svg";
        case ShellIcon::ChevronDown: return L"icons/16/chevron-down.svg";
        case ShellIcon::ChevronUp: return L"icons/16/chevron-up.svg";
    }
    return {};
}

void paintIcon(ot::gfx::Renderer& r, ShellIcon icon, const Rect& bounds, const Color& color, float weight = 1.55f,
               float svgSizeDip = 0.0f) {
    const float targetDip = svgSizeDip > 0.0f ? svgSizeDip : (std::min)(bounds.width(), bounds.height()) * 0.72f;
    const std::wstring_view svgPath = shellIconSvgPath(icon, targetDip);
    if (!svgPath.empty()) {
        const float cx = (bounds.left + bounds.right) * 0.5f;
        const float cy = (bounds.top + bounds.bottom) * 0.5f;
        const float half = targetDip * 0.5f;
        if (r.drawEmbeddedSvg(svgPath, {cx - half, cy - half, cx + half, cy + half}, color)) return;
    }
    const float size = (std::min)(bounds.width(), bounds.height()) * 0.72f;
    const float cx = (bounds.left + bounds.right) * 0.5f;
    const float cy = (bounds.top + bounds.bottom) * 0.5f;
    const float x = cx - size * 0.5f;
    const float y = cy - size * 0.5f;
    const auto line = [&](float x1, float y1, float x2, float y2) { r.drawLine(x1, y1, x2, y2, color, weight); };
    const auto rect = [&](float left, float top, float right, float bottom, float radius = 0.0f) {
        r.strokeRect({left, top, right, bottom}, color, weight, radius);
    };
    const auto circle = [&](float px, float py, float radius) { r.strokeCircle(px, py, radius, color, weight); };
    switch (icon) {
        case ShellIcon::Home:
            line(cx, y + size * 0.08f, x + size * 0.08f, y + size * 0.44f);
            line(cx, y + size * 0.08f, x + size * 0.92f, y + size * 0.44f);
            line(x + size * 0.18f, y + size * 0.40f, x + size * 0.18f, y + size * 0.91f);
            line(x + size * 0.82f, y + size * 0.40f, x + size * 0.82f, y + size * 0.91f);
            line(x + size * 0.18f, y + size * 0.91f, x + size * 0.47f, y + size * 0.91f);
            line(x + size * 0.56f, y + size * 0.91f, x + size * 0.82f, y + size * 0.91f);
            line(x + size * 0.45f, y + size * 0.66f, x + size * 0.45f, y + size * 0.91f);
            line(x + size * 0.58f, y + size * 0.66f, x + size * 0.58f, y + size * 0.91f);
            line(x + size * 0.45f, y + size * 0.66f, x + size * 0.58f, y + size * 0.66f);
            break;
        case ShellIcon::Search:
            circle(cx - size * 0.08f, cy - size * 0.08f, size * 0.29f);
            line(cx + size * 0.13f, cy + size * 0.13f, cx + size * 0.42f, cy + size * 0.42f);
            break;
        case ShellIcon::Library:
            line(x + size * 0.12f, y + size * 0.15f, x + size * 0.12f, y + size * 0.86f);
            line(x + size * 0.32f, y + size * 0.22f, x + size * 0.32f, y + size * 0.82f);
            rect(x + size * 0.46f, y + size * 0.17f, x + size * 0.86f, y + size * 0.84f, size * 0.035f);
            line(x + size * 0.54f, y + size * 0.34f, x + size * 0.78f, y + size * 0.34f);
            line(x + size * 0.54f, y + size * 0.50f, x + size * 0.78f, y + size * 0.50f);
            break;
        case ShellIcon::Downloads:
            line(cx, y + size * 0.08f, cx, y + size * 0.66f);
            line(cx, y + size * 0.66f, x + size * 0.72f, y + size * 0.43f);
            line(cx, y + size * 0.66f, x + size * 0.28f, y + size * 0.43f);
            line(x + size * 0.15f, y + size * 0.77f, x + size * 0.15f, y + size * 0.90f);
            line(x + size * 0.15f, y + size * 0.90f, x + size * 0.85f, y + size * 0.90f);
            line(x + size * 0.85f, y + size * 0.90f, x + size * 0.85f, y + size * 0.77f);
            break;
        case ShellIcon::NowPlaying:
        case ShellIcon::Play:
            circle(cx, cy, size * 0.42f);
            line(cx - size * 0.10f, cy - size * 0.20f, cx + size * 0.20f, cy);
            line(cx + size * 0.20f, cy, cx - size * 0.10f, cy + size * 0.20f);
            line(cx - size * 0.10f, cy + size * 0.20f, cx - size * 0.10f, cy - size * 0.20f);
            break;
        case ShellIcon::Equalizer:
        case ShellIcon::Visualizer:
        case ShellIcon::Stats:
            line(x + size * 0.18f, y + size * 0.88f, x + size * 0.18f, y + size * 0.54f);
            line(x + size * 0.40f, y + size * 0.88f, x + size * 0.40f, y + size * 0.20f);
            line(x + size * 0.62f, y + size * 0.88f, x + size * 0.62f, y + size * 0.38f);
            line(x + size * 0.84f, y + size * 0.88f, x + size * 0.84f, y + size * 0.08f);
            break;
        case ShellIcon::Theme:
            circle(cx, cy, size * 0.35f);
            circle(cx - size * 0.10f, cy - size * 0.10f, size * 0.06f);
            circle(cx + size * 0.12f, cy - size * 0.16f, size * 0.06f);
            circle(cx + size * 0.17f, cy + size * 0.08f, size * 0.06f);
            line(cx - size * 0.24f, cy + size * 0.25f, cx + size * 0.20f, cy + size * 0.25f);
            break;
        case ShellIcon::Sync:
            line(x + size * 0.18f, y + size * 0.35f, x + size * 0.78f, y + size * 0.35f);
            line(x + size * 0.78f, y + size * 0.35f, x + size * 0.63f, y + size * 0.20f);
            line(x + size * 0.78f, y + size * 0.35f, x + size * 0.63f, y + size * 0.50f);
            line(x + size * 0.82f, y + size * 0.68f, x + size * 0.22f, y + size * 0.68f);
            line(x + size * 0.22f, y + size * 0.68f, x + size * 0.37f, y + size * 0.53f);
            line(x + size * 0.22f, y + size * 0.68f, x + size * 0.37f, y + size * 0.83f);
            break;
        case ShellIcon::Podcasts:
            r.fillCircle(cx, cy + size * 0.20f, size * 0.07f, color);
            line(cx, cy + size * 0.28f, cx, cy + size * 0.50f);
            circle(cx, cy, size * 0.25f);
            line(x + size * 0.22f, y + size * 0.40f, x + size * 0.12f, y + size * 0.50f);
            line(x + size * 0.78f, y + size * 0.40f, x + size * 0.88f, y + size * 0.50f);
            break;
        case ShellIcon::Social:
            circle(cx, y + size * 0.32f, size * 0.14f);
            circle(x + size * 0.27f, y + size * 0.42f, size * 0.10f);
            circle(x + size * 0.73f, y + size * 0.42f, size * 0.10f);
            line(x + size * 0.18f, y + size * 0.87f, x + size * 0.82f, y + size * 0.87f);
            line(x + size * 0.18f, y + size * 0.87f, x + size * 0.24f, y + size * 0.67f);
            line(x + size * 0.82f, y + size * 0.87f, x + size * 0.76f, y + size * 0.67f);
            line(x + size * 0.24f, y + size * 0.67f, x + size * 0.38f, y + size * 0.58f);
            line(x + size * 0.76f, y + size * 0.67f, x + size * 0.62f, y + size * 0.58f);
            break;
        case ShellIcon::StationMix:
            circle(cx, cy, size * 0.39f);
            line(cx, cy - size * 0.22f, cx, cy + size * 0.08f);
            line(cx, cy + size * 0.08f, cx + size * 0.20f, cy + size * 0.19f);
            circle(cx, cy, size * 0.05f);
            break;
        case ShellIcon::Rules:
            for (int i = 0; i < 3; ++i) {
                const float yy = y + size * (0.24f + i * 0.26f);
                line(x + size * 0.14f, yy, x + size * 0.86f, yy);
            }
            circle(x + size * 0.38f, y + size * 0.24f, size * 0.07f);
            circle(x + size * 0.65f, y + size * 0.50f, size * 0.07f);
            circle(x + size * 0.31f, y + size * 0.76f, size * 0.07f);
            break;
        case ShellIcon::Playlist:
        case ShellIcon::Queue:
            line(x + size * 0.16f, y + size * 0.24f, x + size * 0.82f, y + size * 0.24f);
            line(x + size * 0.16f, y + size * 0.50f, x + size * 0.82f, y + size * 0.50f);
            line(x + size * 0.16f, y + size * 0.76f, x + size * 0.64f, y + size * 0.76f);
            if (icon == ShellIcon::Playlist) {
                line(x + size * 0.64f, y + size * 0.76f, x + size * 0.64f, y + size * 0.92f);
                r.fillCircle(x + size * 0.52f, y + size * 0.92f, size * 0.07f, color);
            }
            break;
        case ShellIcon::Heart:
        case ShellIcon::HeartFilled:
            line(cx, y + size * 0.82f, x + size * 0.15f, y + size * 0.40f);
            line(x + size * 0.15f, y + size * 0.40f, x + size * 0.20f, y + size * 0.22f);
            line(x + size * 0.20f, y + size * 0.22f, x + size * 0.38f, y + size * 0.16f);
            line(x + size * 0.38f, y + size * 0.16f, cx, y + size * 0.34f);
            line(cx, y + size * 0.34f, x + size * 0.62f, y + size * 0.16f);
            line(x + size * 0.62f, y + size * 0.16f, x + size * 0.80f, y + size * 0.22f);
            line(x + size * 0.80f, y + size * 0.22f, x + size * 0.85f, y + size * 0.40f);
            line(x + size * 0.85f, y + size * 0.40f, cx, y + size * 0.82f);
            break;
        case ShellIcon::MusicNote:
            line(x + size * 0.66f, y + size * 0.14f, x + size * 0.66f, y + size * 0.72f);
            line(x + size * 0.66f, y + size * 0.14f, x + size * 0.88f, y + size * 0.20f);
            line(x + size * 0.88f, y + size * 0.20f, x + size * 0.88f, y + size * 0.62f);
            line(x + size * 0.66f, y + size * 0.34f, x + size * 0.88f, y + size * 0.40f);
            r.fillCircle(x + size * 0.49f, y + size * 0.75f, size * 0.12f, color);
            r.fillCircle(x + size * 0.76f, y + size * 0.67f, size * 0.12f, color);
            break;
        case ShellIcon::Radio:
            line(x + size * 0.18f, y + size * 0.31f, x + size * 0.78f, y + size * 0.12f);
            rect(x + size * 0.13f, y + size * 0.34f, x + size * 0.87f, y + size * 0.84f, size * 0.07f);
            circle(x + size * 0.34f, y + size * 0.59f, size * 0.11f);
            line(x + size * 0.56f, y + size * 0.50f, x + size * 0.77f, y + size * 0.50f);
            line(x + size * 0.56f, y + size * 0.66f, x + size * 0.77f, y + size * 0.66f);
            break;
        case ShellIcon::Sparkle:
            line(cx, y + size * 0.08f, cx, y + size * 0.92f);
            line(x + size * 0.08f, cy, x + size * 0.92f, cy);
            line(x + size * 0.20f, y + size * 0.20f, x + size * 0.80f, y + size * 0.80f);
            line(x + size * 0.80f, y + size * 0.20f, x + size * 0.20f, y + size * 0.80f);
            break;
        case ShellIcon::Settings:
            circle(cx, cy, size * 0.33f);
            circle(cx, cy, size * 0.10f);
            for (int i = 0; i < 4; ++i) {
                const float angle = static_cast<float>(i) * 1.5707963f;
                line(cx + std::cos(angle) * size * 0.34f, cy + std::sin(angle) * size * 0.34f,
                     cx + std::cos(angle) * size * 0.47f, cy + std::sin(angle) * size * 0.47f);
            }
            break;
        case ShellIcon::More:
            r.fillCircle(cx - size * 0.28f, cy, size * 0.055f, color);
            r.fillCircle(cx, cy, size * 0.055f, color);
            r.fillCircle(cx + size * 0.28f, cy, size * 0.055f, color);
            break;
        case ShellIcon::Add:
            line(cx - size * 0.30f, cy, cx + size * 0.30f, cy);
            line(cx, cy - size * 0.30f, cx, cy + size * 0.30f);
            break;
        case ShellIcon::Previous:
            line(x + size * 0.21f, y + size * 0.18f, x + size * 0.21f, y + size * 0.82f);
            line(x + size * 0.78f, y + size * 0.18f, x + size * 0.40f, cy);
            line(x + size * 0.40f, cy, x + size * 0.78f, y + size * 0.82f);
            break;
        case ShellIcon::Next:
            line(x + size * 0.79f, y + size * 0.18f, x + size * 0.79f, y + size * 0.82f);
            line(x + size * 0.22f, y + size * 0.18f, x + size * 0.60f, cy);
            line(x + size * 0.60f, cy, x + size * 0.22f, y + size * 0.82f);
            break;
        case ShellIcon::Shuffle:
            line(x + size * 0.16f, y + size * 0.25f, x + size * 0.40f, y + size * 0.25f);
            line(x + size * 0.40f, y + size * 0.25f, x + size * 0.68f, y + size * 0.75f);
            line(x + size * 0.16f, y + size * 0.75f, x + size * 0.40f, y + size * 0.75f);
            line(x + size * 0.40f, y + size * 0.75f, x + size * 0.68f, y + size * 0.25f);
            line(x + size * 0.68f, y + size * 0.25f, x + size * 0.86f, y + size * 0.25f);
            line(x + size * 0.86f, y + size * 0.25f, x + size * 0.74f, y + size * 0.13f);
            line(x + size * 0.86f, y + size * 0.25f, x + size * 0.74f, y + size * 0.37f);
            line(x + size * 0.68f, y + size * 0.75f, x + size * 0.86f, y + size * 0.75f);
            line(x + size * 0.86f, y + size * 0.75f, x + size * 0.74f, y + size * 0.63f);
            line(x + size * 0.86f, y + size * 0.75f, x + size * 0.74f, y + size * 0.87f);
            break;
        case ShellIcon::Repeat:
        case ShellIcon::RepeatOne:
            line(x + size * 0.25f, y + size * 0.35f, x + size * 0.75f, y + size * 0.35f);
            line(x + size * 0.75f, y + size * 0.35f, x + size * 0.63f, y + size * 0.23f);
            line(x + size * 0.75f, y + size * 0.35f, x + size * 0.63f, y + size * 0.47f);
            line(x + size * 0.75f, y + size * 0.65f, x + size * 0.25f, y + size * 0.65f);
            line(x + size * 0.25f, y + size * 0.65f, x + size * 0.37f, y + size * 0.53f);
            line(x + size * 0.25f, y + size * 0.65f, x + size * 0.37f, y + size * 0.77f);
            break;
        case ShellIcon::Cast:
            rect(x + size * 0.18f, y + size * 0.12f, x + size * 0.88f, y + size * 0.73f, size * 0.04f);
            line(x + size * 0.18f, y + size * 0.88f, x + size * 0.20f, y + size * 0.88f);
            line(x + size * 0.18f, y + size * 0.75f, x + size * 0.42f, y + size * 0.95f);
            line(x + size * 0.18f, y + size * 0.60f, x + size * 0.57f, y + size * 0.95f);
            break;
        case ShellIcon::Video:
            rect(x + size * 0.10f, y + size * 0.22f, x + size * 0.70f, y + size * 0.78f, size * 0.08f);
            line(x + size * 0.72f, y + size * 0.38f, x + size * 0.94f, y + size * 0.24f);
            line(x + size * 0.94f, y + size * 0.24f, x + size * 0.94f, y + size * 0.76f);
            line(x + size * 0.94f, y + size * 0.76f, x + size * 0.72f, y + size * 0.62f);
            break;
        case ShellIcon::Lyrics:
            rect(x + size * 0.22f, y + size * 0.10f, x + size * 0.78f, y + size * 0.90f, size * 0.06f);
            line(x + size * 0.34f, y + size * 0.35f, x + size * 0.66f, y + size * 0.35f);
            line(x + size * 0.34f, y + size * 0.53f, x + size * 0.66f, y + size * 0.53f);
            line(x + size * 0.34f, y + size * 0.71f, x + size * 0.58f, y + size * 0.71f);
            break;
        case ShellIcon::MiniPlayer:
            rect(x + size * 0.11f, y + size * 0.16f, x + size * 0.89f, y + size * 0.84f, size * 0.07f);
            line(x + size * 0.12f, y + size * 0.32f, x + size * 0.88f, y + size * 0.32f);
            break;
        case ShellIcon::Volume:
        case ShellIcon::VolumeMute:
        case ShellIcon::VolumeLow:
        case ShellIcon::VolumeMid:
            line(x + size * 0.12f, y + size * 0.40f, x + size * 0.33f, y + size * 0.40f);
            line(x + size * 0.33f, y + size * 0.40f, x + size * 0.55f, y + size * 0.20f);
            line(x + size * 0.55f, y + size * 0.20f, x + size * 0.55f, y + size * 0.80f);
            line(x + size * 0.55f, y + size * 0.80f, x + size * 0.33f, y + size * 0.60f);
            line(x + size * 0.33f, y + size * 0.60f, x + size * 0.12f, y + size * 0.60f);
            line(x + size * 0.12f, y + size * 0.60f, x + size * 0.12f, y + size * 0.40f);
            line(x + size * 0.68f, y + size * 0.34f, x + size * 0.82f, cy);
            line(x + size * 0.82f, cy, x + size * 0.68f, y + size * 0.66f);
            break;
        case ShellIcon::Close:
            line(x + size * 0.25f, y + size * 0.25f, x + size * 0.75f, y + size * 0.75f);
            line(x + size * 0.75f, y + size * 0.25f, x + size * 0.25f, y + size * 0.75f);
            break;
        case ShellIcon::Minimize:
            line(x + size * 0.20f, cy, x + size * 0.80f, cy);
            break;
        case ShellIcon::Maximize:
        case ShellIcon::Expand:
            rect(x + size * 0.21f, y + size * 0.20f, x + size * 0.79f, y + size * 0.80f, size * 0.025f);
            break;
        case ShellIcon::Restore:
            rect(x + size * 0.20f, y + size * 0.36f, x + size * 0.64f, y + size * 0.80f, size * 0.025f);
            line(x + size * 0.36f, y + size * 0.36f, x + size * 0.36f, y + size * 0.20f);
            line(x + size * 0.36f, y + size * 0.20f, x + size * 0.80f, y + size * 0.20f);
            line(x + size * 0.80f, y + size * 0.20f, x + size * 0.80f, y + size * 0.64f);
            line(x + size * 0.80f, y + size * 0.64f, x + size * 0.64f, y + size * 0.64f);
            break;
        case ShellIcon::Pause:
            r.fillRect({cx - size * 0.22f, cy - size * 0.30f, cx - size * 0.06f, cy + size * 0.30f}, color, 1.0f);
            r.fillRect({cx + size * 0.06f, cy - size * 0.30f, cx + size * 0.22f, cy + size * 0.30f}, color, 1.0f);
            break;
        case ShellIcon::ChevronLeft:
            line(cx + size * 0.16f, cy - size * 0.30f, cx - size * 0.16f, cy);
            line(cx - size * 0.16f, cy, cx + size * 0.16f, cy + size * 0.30f);
            break;
        case ShellIcon::ChevronRight:
            line(cx - size * 0.16f, cy - size * 0.30f, cx + size * 0.16f, cy);
            line(cx + size * 0.16f, cy, cx - size * 0.16f, cy + size * 0.30f);
            break;
        case ShellIcon::ChevronDown:
            line(cx - size * 0.28f, cy - size * 0.12f, cx, cy + size * 0.16f);
            line(cx, cy + size * 0.16f, cx + size * 0.28f, cy - size * 0.12f);
            break;
        case ShellIcon::ChevronUp:
            line(cx - size * 0.28f, cy + size * 0.12f, cx, cy - size * 0.16f);
            line(cx, cy - size * 0.16f, cx + size * 0.28f, cy + size * 0.12f);
            break;
    }
}

bool moreNavActive(Route route);

SidebarLayout sidebarLayout(const ShellState& s) {
    return {static_cast<float>(s.windowWidth), s.sidebarWidth, s.sidebarCollapsed};
}

struct SidebarGeometry {
    SidebarLayout layout;
    float playerTop;
    bool showMore;
    explicit SidebarGeometry(const ShellState& s)
        : layout(sidebarLayout(s)), playerTop(static_cast<float>(s.windowHeight) - kPlayerHeight),
          showMore(s.moreNavExpanded || moreNavActive(s.route == Route::Album ? s.albumBackRoute : s.route)) {}
    Rect row(float top, float height) const {
        const float padX = layout.collapsed ? 12.0f : 16.0f;
        return {padX, top, layout.width - padX, top + height};
    }
    Rect primary(std::size_t i) const { return row(kTitleBarHeight + 24.0f + static_cast<float>(i) * 38.0f, 36.0f); }
    Rect more() const { return row(primary(kPrimaryNav.size() - 1).bottom + 2.0f, 32.0f); }
    Rect moreAction() const { const Rect r = more(); return {r.right - 26.0f, r.top + 3.0f, r.right, r.bottom - 3.0f}; }
    Rect moreToggle() const { Rect r = more(); r.right = moreAction().left; return r; }
    Rect extra(std::size_t i) const { return row(more().bottom + 2.0f + static_cast<float>(i) * 38.0f, 36.0f); }
    Rect settings() const { return row(playerTop - 16.0f - 36.0f, 36.0f); }
    float playlistTop() const { return (showMore ? extra(kMoreNav.size() - 1).bottom : more().bottom) + 18.0f; }
    Rect header() const {
        const float y = playlistTop();
        const float padX = layout.collapsed ? 12.0f : 16.0f;
        return {padX, y, layout.width - padX, y + 28.0f};
    }
    Rect add() const {
        const Rect r = header();
        if (layout.collapsed) {
            const float cx = (r.left + r.right) * 0.5f;
            return {cx - 12.0f, r.top + 2.0f, cx + 12.0f, r.top + 26.0f};
        }
        return {r.right - 24.0f, r.top + 2.0f, r.right, r.top + 26.0f};
    }
    float collectionRowH() const { return layout.collapsed ? 48.0f : metrics::playlistItemH; }
    Rect liked() const { return row(header().bottom + 4.0f, collectionRowH()); }
    Rect playlist(std::size_t i) const {
        const float step = collectionRowH();
        return row(liked().bottom + static_cast<float>(i) * step, step);
    }
    Rect smartList(std::size_t i, std::size_t playlistCount) const {
        const float step = collectionRowH();
        return row(liked().bottom + static_cast<float>(playlistCount + i) * step, step);
    }
    Rect viewport() const { return SidebarLayout::scrollViewport(layout.width, playerTop + kPlayerHeight); }
};

bool moreNavActive(Route route) {
    return std::any_of(kMoreNav.begin(), kMoreNav.end(), [route](const NavItem& item) { return item.route == route; });
}

Route navigationContextRoute(const ShellState& state) {
    return state.route == Route::Album ? state.albumBackRoute : state.route;
}

bool navItemActive(const ShellState& state, Route route) {
    if (route == state.route) return true;
    if (state.route == Route::Album && state.albumBackRoute == route) return true;
    if (route == Route::Library && (state.route == Route::LikedSongs || state.route == Route::Playlists)) return true;
    return route == Route::Library && state.route == Route::Library;
}

void paintSidebarNavRow(ot::gfx::Renderer& r, const ShellState& s, const NavItem& item, const Rect& row) {
    const bool active = navItemActive(s, item.route);
    const bool compact = row.height() < 24.0f;
    const float radius = 999.0f;
    const float hover = pointerHoverOpacity(s, row);
    if (active) {
        r.fillRect(row, s.theme.overlaySelected, radius);
        paintPressFill(r, s, row, radius);
    } else {
        if (hover > 0.001f) {
            r.fillRect(row, s.theme.overlayHover.mulAlpha(hover), radius);
        }
        paintPressFill(r, s, row, radius);
    }
    if (s.sidebarCollapsed) {
        const float cx = (row.left + row.right) * 0.5f;
        const float cy = (row.top + row.bottom) * 0.5f;
        paintIcon(r, item.icon, {cx - 9.0f, cy - 9.0f, cx + 9.0f, cy + 9.0f},
                  active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover), 1.5f, 18.0f);
        return;
    }
    const float iconSize = compact ? 14.0f : metrics::navIcon;
    const float iconTop = row.top + (row.height() - iconSize) * 0.5f;
    paintIcon(r, item.icon, {row.left + 12.0f, iconTop, row.left + 12.0f + iconSize, iconTop + iconSize},
              active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover),
              1.5f, iconSize);
    const float fontSize = compact ? 12.0f : 14.0f;
    const float textTop = row.top + (row.height() - fontSize * 1.32f) * 0.5f;
    r.drawTextStyled(item.label,
                     {row.left + (compact ? 34.0f : 42.0f), textTop, row.right - 12.0f, row.bottom},
                     fontSize,
                     active ? s.theme.fgPrimary : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover),
                     TextAlign::Left, active ? 600 : 500, 0.0f, 0.0f, false, TextFont::Interface);
}

void paintTitleBar(ot::gfx::Renderer& r, const ShellState& s) {
    const float width = static_cast<float>(s.windowWidth);
    const bool nowPlayingMode = (s.route == Route::NowPlaying);
    const TitleBarLayout layout(width, s.systemCaptionWidthDip, nowPlayingMode, s.castConnected);
    // Flat opaque ShadeTube obsidian/paper chrome with no gradient or harsh divider line.
    r.fillRect({0.0f, 0.0f, width, kTitleBarHeight}, s.theme.bgBase);

    if (!nowPlayingMode) {
        // Canonical OmniTune installer icon (20x20 DIP).
        const Rect iconRect{16.0f, (kTitleBarHeight - 20.0f) * 0.5f, 36.0f, (kTitleBarHeight + 20.0f) * 0.5f};
        if (!r.drawEmbeddedImage(L"logo/omnitune-icon.png", iconRect, 1.0f)) {
            r.fillCircle(26.0f, kTitleBarHeight * 0.5f, 9.0f, s.theme.bgElevated);
            r.strokeCircle(26.0f, kTitleBarHeight * 0.5f, 9.0f, s.theme.accent, 1.5f);
        }

        const float brandTop = (kTitleBarHeight - 13.0f * 1.32f) * 0.5f;
        r.drawTextStyled(L"OmniTune", {42.0f, brandTop, 126.0f, kTitleBarHeight}, 13.0f,
                         s.theme.fgPrimary, TextAlign::Left, 700, 0.0f, -0.01f, false, TextFont::Interface);
    } else {
        if (!layout.nowPlayingCollapse.empty()) {
            paintHoverFill(r, s, layout.nowPlayingCollapse, s.theme.overlayHover, 1.0f, 999.0f);
            paintIcon(r, ShellIcon::ChevronUp, layout.nowPlayingCollapse,
                      mixColor(s.theme.fgSecondary, s.theme.fgPrimary, pointerHoverOpacity(s, layout.nowPlayingCollapse)),
                      1.5f, 16.0f);
        }
        const float labelTop = (kTitleBarHeight - 10.0f * 1.32f) * 0.5f;
        const float lx = layout.nowPlayingCollapse.empty() ? 16.0f : (layout.nowPlayingCollapse.right + 12.0f);
        const float rightLimit = !layout.castPill.empty() ? layout.castPill.left - 12.0f : layout.minimize.left - 16.0f;
        if (rightLimit > lx + 40.0f) {
            r.drawTextStyled(ot::core::trW(L"NOW PLAYING"), {lx, labelTop, rightLimit, kTitleBarHeight}, 10.0f,
                             s.theme.fgTertiary, TextAlign::Left, 500, 0.0f, 0.14f, false, TextFont::Monospace);
        }
    }

    if (!layout.back.empty() && !s.routeBackStack.empty())
        paintHoverFill(r, s, layout.back, s.theme.overlayHover, 1.0f, 999.0f);
    if (!layout.forward.empty() && !s.routeForwardStack.empty())
        paintHoverFill(r, s, layout.forward, s.theme.overlayHover, 1.0f, 999.0f);
    if (!layout.back.empty())
        paintIcon(r, ShellIcon::ChevronLeft, layout.back,
                  s.routeBackStack.empty() ? s.theme.fgDisabled
                                           : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, pointerHoverOpacity(s, layout.back)),
                  1.5f, 16.0f);
    if (!layout.forward.empty())
        paintIcon(r, ShellIcon::ChevronRight, layout.forward,
                  s.routeForwardStack.empty() ? s.theme.fgDisabled
                                              : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, pointerHoverOpacity(s, layout.forward)),
                  1.5f, 16.0f);
    const Rect catalog = layout.account;
    const float catalogHover = pointerHoverOpacity(s, catalog);
    if (!catalog.empty()) {
        paintHoverFill(r, s, catalog, s.theme.overlayHover, 1.0f, 999.0f);
        const std::wstring catalogTag = (s.openCatalog == "mb" || s.openCatalog == "musicbrainz")
                                            ? L"OPEN DATA \u00B7 MUSICBRAINZ \u25BE"
                                            : L"OPEN DATA \u00B7 YOUTUBE MUSIC \u25BE";
        const std::wstring account = s.spotifyAccountName.empty()
                                         ? catalogTag
                                         : L"SPOTIFY \u00B7 " + upper(s.spotifyAccountName) + L" \u25BE";
        const float catTop = catalog.top + (catalog.height() - 10.0f * 1.32f) * 0.5f;
        r.drawTextStyled(account, {catalog.left + 12.0f, catTop, catalog.right - 10.0f, catalog.bottom},
                         10.0f, mixColor(s.theme.fgTertiary, s.theme.fgPrimary, catalogHover),
                         TextAlign::Left, 500, 0.0f, 0.12f, false, TextFont::Monospace);
    }
    // Wave 2A (D1-05): Persistent Private Session status chip beside the catalog switcher.
    if (s.privateSessionActive && !catalog.empty() && width >= 760.0f) {
        const float chipW = 92.0f;
        const Rect chip{catalog.right + 8.0f, 9.0f, catalog.right + 8.0f + chipW, 31.0f};
        const float rightGuard = !layout.castPill.empty() ? layout.castPill.left : layout.minimize.left;
        if (chip.right + 12.0f < rightGuard) {
            r.fillRect(chip, s.theme.accent.withAlpha(0.12f), 999.0f);
            r.strokeRect(chip, s.theme.accent.withAlpha(0.55f), 1.0f, 999.0f);
            paintHoverFill(r, s, chip, s.theme.accent, 0.10f, 999.0f);
            const float chipTextTop = chip.top + (chip.height() - 9.0f * 1.32f) * 0.5f;
            r.drawTextStyled(ot::core::trW(L"PRIVATE \u00D7"), {chip.left + 6.0f, chipTextTop, chip.right - 6.0f, chip.bottom},
                             9.0f, s.theme.accent, TextAlign::Center, 700, 0.0f, 0.10f, false, TextFont::Monospace);
        }
    }
    // Wave 3B (D1-01): Active Cast pill in TitleBar.
    if (!layout.castPill.empty()) {
        r.fillRect(layout.castPill, s.theme.accent.withAlpha(0.12f), 999.0f);
        r.strokeRect(layout.castPill, s.theme.accent.withAlpha(0.55f), 1.0f, 999.0f);
        paintHoverFill(r, s, layout.castPill, s.theme.accent, 0.10f, 999.0f);
        const std::wstring castLabel = s.castActiveDeviceName.empty() ? L"CASTING" : (L"CAST \u00B7 " + upper(s.castActiveDeviceName));
        const float castTextTop = layout.castPill.top + (layout.castPill.height() - 9.0f * 1.32f) * 0.5f;
        r.drawTextStyled(castLabel, {layout.castPill.left + 8.0f, castTextTop, layout.castPill.right - 8.0f, layout.castPill.bottom},
                         9.0f, s.theme.accent, TextAlign::Center, 700, 0.0f, 0.10f, false, TextFont::Monospace);
    }
    const Rect minimize = layout.minimize, maximize = layout.maximize, close = layout.close;
    const Color captionHover = s.theme.fgPrimary.withAlpha(0.08f);
    const Color closeHoverBg = Color::rgb(0xC42B1C);
    const Color closeHoverFg = Color::rgb(0xFFFFFF);
    const float minHover = pointerHoverOpacity(s, minimize);
    const float maxHover = pointerHoverOpacity(s, maximize);
    const float clsHover = pointerHoverOpacity(s, close);
    paintHoverFill(r, s, minimize, captionHover, 1.0f, 2.0f);
    paintHoverFill(r, s, maximize, captionHover, 1.0f, 2.0f);
    paintHoverFill(r, s, close, closeHoverBg, 1.0f, 2.0f);
    paintIcon(r, ShellIcon::Minimize, minimize, mixColor(s.theme.fgSecondary, s.theme.fgPrimary, minHover), 1.25f, 12.0f);
    paintIcon(r, g_shellWindow && g_shellWindow->isMaximized() ? ShellIcon::Restore : ShellIcon::Maximize,
              maximize, mixColor(s.theme.fgSecondary, s.theme.fgPrimary, maxHover), 1.25f, 12.0f);
    paintIcon(r, ShellIcon::Close, close, mixColor(s.theme.fgSecondary, closeHoverFg, clsHover), 1.25f, 12.0f);

    // Wave 3C-1 (D10-05): Persistent global offline / connectivity / session-expired top banner.
    if (s.offlineBannerActive || s.sessionExpiredBanner) {
        const Rect bar{0.0f, kTitleBarHeight, width, kTitleBarHeight + 30.0f};
        const Color fg = s.sessionExpiredBanner ? s.theme.statusError : s.theme.accent;
        const Color bg = mixColor(s.theme.bgRaised, fg, 0.14f);
        r.fillRect(bar, bg, 0.0f);
        r.fillRect({0.0f, bar.bottom - 1.0f, width, bar.bottom}, s.theme.hairlineDefault);
        const std::wstring msg = !s.offlineBannerMessage.empty()
                                     ? s.offlineBannerMessage
                                     : (s.sessionExpiredBanner
                                            ? L"Session expired — sign in again to sync playlists and library."
                                            : L"Offline mode — showing downloaded tracks and cached library.");
        const float msgTop = bar.top + (bar.height() - 12.0f * 1.32f) * 0.5f;
        r.drawText(msg, {16.0f, msgTop, width - 110.0f, bar.bottom}, 12.0f, s.theme.fgPrimary, TextAlign::Left, true);
        const Rect retry{width - 96.0f, bar.top + 4.0f, width - 14.0f, bar.bottom - 4.0f};
        r.fillRect(retry, fg.withAlpha(0.16f), 999.0f);
        r.strokeRect(retry, fg.withAlpha(0.55f), 1.0f, 999.0f);
        const float retryTop = retry.top + (retry.height() - 10.5f * 1.32f) * 0.5f;
        r.drawText(ot::core::trW(L"Retry"), {retry.left + 4.0f, retryTop, retry.right - 4.0f, retry.bottom},
                   10.5f, fg, TextAlign::Center, true);
    }
}

Rect compactNavRect(const ShellState& s, std::size_t i) {
    const float cell = static_cast<float>(s.windowWidth) / 4.0f;
    const float bottom = static_cast<float>(s.windowHeight);
    return {cell * static_cast<float>(i), bottom - SidebarLayout::compactNavHeight,
            cell * static_cast<float>(i + 1), bottom};
}

void paintCompactNav(ot::gfx::Renderer& r, const ShellState& s) {
    const std::array<NavItem, 4> items{{kPrimaryNav[0], kPrimaryNav[1], kPrimaryNav[2],
                                       {Route::Home, L"More", ShellIcon::More}}};
    const Rect first = compactNavRect(s, 0);
    r.fillRect({0, first.top, static_cast<float>(s.windowWidth), first.bottom}, s.theme.bgBase);
    r.fillRect({0, first.top, static_cast<float>(s.windowWidth), first.top + 1}, s.theme.hairlineSubtle);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Rect row = compactNavRect(s, i);
        const bool active = i == 3 ? moreNavActive(navigationContextRoute(s)) : navItemActive(s, items[i].route);
        const float cx = (row.left + row.right) * 0.5f;
        const Color color = active ? s.theme.accent : s.theme.fgSecondary;
        paintHoverFill(r, s, row, s.theme.overlayHover, 1.0f, 999.0f);
        paintIcon(r, items[i].icon, {cx - 9, row.top + 8, cx + 9, row.top + 26}, color, 1.5f, 18);
        r.drawText(items[i].label, {row.left + 2, row.top + 30, row.right - 2, row.bottom - 4},
                   11.0f, active ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, active);
    }
}

void paintSidebar(ot::gfx::Renderer& r, const ShellState& s) {
    const SidebarGeometry g(s);
    if (g.layout.compact) { paintCompactNav(r, s); return; }
    const float playerTop = g.playerTop;
    const float width = g.layout.width;
    // Flat opaque ShadeTube sidebar surface with 1px hairlineSubtle right divider.
    r.fillRect({0.0f, kTitleBarHeight, width, playerTop}, s.theme.bgBase);
    r.fillRect({width - 1.0f, kTitleBarHeight, width, playerTop}, s.theme.hairlineSubtle);
    const Rect viewport = g.viewport();
    r.pushClip(viewport);
    const auto screen = [&](Rect row) { row.top -= s.sidebarScrollOffset; row.bottom -= s.sidebarScrollOffset; return row; };
    for (std::size_t i = 0; i < kPrimaryNav.size(); ++i) {
        const Rect row = screen(g.primary(i));
        if (row.intersects(viewport)) paintSidebarNavRow(r, s, kPrimaryNav[i], row);
    }
    const Rect more = screen(g.more()), action = screen(g.moreAction());
    const bool moreActive = moreNavActive(navigationContextRoute(s));
    if (more.intersects(viewport)) {
        const float moreHover = pointerHoverOpacity(s, screen(g.moreToggle()));
        if (g.layout.collapsed) {
            paintHoverFill(r, s, screen(g.moreToggle()), s.theme.overlayHover, 1.0f, 999.0f);
            paintIcon(r, ShellIcon::ChevronDown, screen(g.moreToggle()),
                      moreActive ? s.theme.accent : mixColor(s.theme.fgTertiary, s.theme.fgPrimary, moreHover), 1.5f, 12);
        } else {
            const float labelTop = more.top + (more.height() - 10.0f * 1.32f) * 0.5f;
            const Color moreFg = mixColor(s.theme.fgTertiary, s.theme.fgPrimary, moreHover * 0.8f);
            r.drawTextStyled(L"MORE", {more.left + 12.0f, labelTop, more.left + 58.0f, more.bottom},
                             10.0f, moreFg, TextAlign::Left, 500, 0.0f, 0.14f, false, TextFont::Monospace);
            paintIcon(r, g.showMore ? ShellIcon::ChevronUp : ShellIcon::ChevronDown,
                      {more.left + 54.0f, more.top + (more.height() - 12.0f) * 0.5f,
                       more.left + 66.0f, more.top + (more.height() + 12.0f) * 0.5f},
                      moreFg, 1.3f, 12);
            if (!g.showMore && moreActive)
                r.fillCircle(more.left + 74.0f, (more.top + more.bottom) * 0.5f, 2.75f, s.theme.accent);
        }
        paintHoverFill(r, s, action, s.theme.overlayHover, 1.0f, 999.0f);
        paintIcon(r, g.layout.collapsed ? ShellIcon::ChevronRight : ShellIcon::ChevronLeft,
                  action, mixColor(s.theme.fgTertiary, s.theme.fgPrimary, pointerHoverOpacity(s, action)), 1.5f, 12);
    }
    if (g.showMore) {
        for (std::size_t i = 0; i < kMoreNav.size(); ++i) {
            const Rect row = screen(g.extra(i));
            if (row.intersects(viewport)) paintSidebarNavRow(r, s, kMoreNav[i], row);
        }
    }
    const Rect header = screen(g.header());
    if (header.intersects(viewport)) {
        if (!g.layout.collapsed) {
            const float labelTop = header.top + (header.height() - 10.0f * 1.32f) * 0.5f;
            r.drawTextStyled(L"PLAYLISTS", {header.left + 12.0f, labelTop, header.right - 32.0f, header.bottom},
                             10.0f, s.theme.fgTertiary, TextAlign::Left, 500, 0.0f, 0.14f, false, TextFont::Monospace);
        }
        paintHoverFill(r, s, screen(g.add()), s.theme.overlayHover, 1.0f, 999.0f);
        paintIcon(r, ShellIcon::Add, screen(g.add()),
                  mixColor(s.theme.fgSecondary, s.theme.fgPrimary, pointerHoverOpacity(s, screen(g.add()))), 1.4f, 14);
    }
    auto paintEqBars = [&](float rightX, float cy, Color color) {
        const double t = s.reduceMotion ? 0.0 : static_cast<double>(s.animationTimeMs) * 0.008;
        const float heights[3]{
            s.playbackPlaying ? (4.0f + 7.0f * std::fabs(static_cast<float>(std::sin(t)))) : 4.0f,
            s.playbackPlaying ? (5.0f + 8.0f * std::fabs(static_cast<float>(std::sin(t + 1.4)))) : 7.0f,
            s.playbackPlaying ? (3.5f + 6.5f * std::fabs(static_cast<float>(std::sin(t + 2.7)))) : 5.0f,
        };
        for (int b = 0; b < 3; ++b) {
            const float x = rightX - static_cast<float>(3 - b) * 4.0f;
            r.fillRect({x, cy - heights[b] * 0.5f, x + 2.2f, cy + heights[b] * 0.5f}, color, 1.0f);
        }
    };
    auto paintCollection = [&](Rect row, const std::wstring& name, std::size_t count, bool active, bool liked,
                               const std::string& dropId, bool smart = false, const std::wstring& cover = {}) {
        const bool isDropTarget = s.trackDragActive && !dropId.empty() && s.trackDragHoverTargetId == dropId;
        const bool isPlayingRow = !dropId.empty() && s.activePlaylistContextId == dropId && s.playbackActive;
        const float rad = g.layout.collapsed ? 2.0f : 999.0f;
        const float hover = pointerHoverOpacity(s, row);
        if (isDropTarget) {
            r.fillRect(row, s.theme.accent.withAlpha(0.12f), rad);
            r.strokeRect(row, s.theme.accent, 1.0f, rad);
        } else if (s.trackDragActive && !dropId.empty()) {
            r.strokeRect(row, s.theme.accent.withAlpha(0.32f), 1.0f, rad);
        } else if (active) {
            r.fillRect(row, s.theme.overlaySelected, rad);
        } else if (hover > 0.001f) {
            r.fillRect(row, s.theme.overlayHover.mulAlpha(hover), rad);
        }
        paintPressFill(r, s, row, rad);
        if (g.layout.collapsed) {
            // ShadeTube rail cover tile: 40x40 crisp 2px surface radius.
            const float cx = (row.left + row.right) * 0.5f;
            const float cy = (row.top + row.bottom) * 0.5f;
            const Rect tile{cx - 20.0f, cy - 20.0f, cx + 20.0f, cy + 20.0f};
            if (!cover.empty() && r.drawCachedCover(cover, tile, 1.0f, 2.0f)) {
                if (isDropTarget) r.strokeRect(tile, s.theme.accent, 1.5f, 2.0f);
            } else {
                r.fillRect(tile, liked ? s.theme.accent : (s.theme.light ? s.theme.bgSunken : s.theme.bgOverlay), 2.0f);
                paintIcon(r, liked ? ShellIcon::HeartFilled : (smart ? ShellIcon::Sparkle : ShellIcon::Playlist), tile,
                          liked ? s.theme.onAccent : ((active || isDropTarget || isPlayingRow) ? s.theme.accent : s.theme.fgTertiary),
                          1.4f, 16);
            }
            if (isPlayingRow) {
                r.fillCircle(tile.right - 3.0f, tile.bottom - 3.0f, 7.5f, s.theme.accent);
                paintEqBars(tile.right + 3.0f, tile.bottom - 3.0f, s.theme.onAccent);
            }
        } else {
            const float textTop = row.top + (row.height() - 13.0f * 1.32f) * 0.5f;
            const float metaTop = row.top + (row.height() - 10.0f * 1.32f) * 0.5f;
            r.drawTextStyled(name, {row.left + 12.0f, textTop, row.right - (isPlayingRow ? 38.0f : 38.0f), row.bottom},
                             13.0f, (active || isDropTarget || isPlayingRow)
                                        ? s.theme.fgPrimary
                                        : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover),
                             TextAlign::Left, (active || isDropTarget || isPlayingRow) ? 600 : 400, 0.0f, 0.0f, false,
                             TextFont::Interface);
            if (isDropTarget) {
                r.drawTextStyled(ot::core::trW(L"+ DROP"), {row.right - 54.0f, metaTop, row.right - 12.0f, row.bottom},
                                 9.5f, s.theme.accent, TextAlign::Right, 600, 0.0f, 0.10f, false, TextFont::Monospace);
            } else if (isPlayingRow) {
                paintEqBars(row.right - 12.0f, (row.top + row.bottom) * 0.5f, s.theme.accent);
            } else if (smart) {
                paintIcon(r, ShellIcon::Sparkle, {row.right - 26.0f, row.top + 8.0f, row.right - 12.0f, row.bottom - 8.0f},
                          s.theme.fgTertiary, 1.3f, 13);
            } else {
                r.drawTextStyled(std::to_wstring(count),
                                 {row.right - 40.0f, metaTop, row.right - 12.0f, row.bottom},
                                 10.0f, s.theme.fgTertiary, TextAlign::Right, 500, 0.0f, 0.06f, false, TextFont::Monospace);
            }
        }
    };
    if (screen(g.liked()).intersects(viewport))
        paintCollection(screen(g.liked()), L"Liked Songs", s.likedTracks.size(), s.route == Route::LikedSongs, true, "liked");
    for (std::size_t i = 0; i < s.localPlaylists.size(); ++i) {
        const Rect row = g.playlist(i);
        if (row.top - s.sidebarScrollOffset >= viewport.bottom) break;
        if (row.bottom - s.sidebarScrollOffset <= viewport.top) continue;
        const auto& playlist = s.localPlaylists[i];
        paintCollection(screen(row), playlist.name, playlist.tracks.size(),
                        s.route == Route::Playlists && s.selectedPlaylistId == playlist.id, false, playlist.id, false, playlist.coverPath);
    }
    for (std::size_t i = 0; i < s.sidebarSmartLists.size(); ++i) {
        const Rect row = g.smartList(i, s.localPlaylists.size());
        if (row.top - s.sidebarScrollOffset >= viewport.bottom) break;
        if (row.bottom - s.sidebarScrollOffset <= viewport.top) continue;
        paintCollection(screen(row), s.sidebarSmartLists[i].second, 0,
                        s.route == Route::SmartLists && s.activePlaylistContextId == s.sidebarSmartLists[i].first,
                        false, s.sidebarSmartLists[i].first, true);
    }
    r.popClip();
    const Rect settings = g.settings();
    const bool active = s.route == Route::Settings;
    const float settingsHover = pointerHoverOpacity(s, settings);
    if (active) r.fillRect(settings, s.theme.overlaySelected, 999.0f);
    else if (settingsHover > 0.001f) r.fillRect(settings, s.theme.overlayHover.mulAlpha(settingsHover), 999.0f);
    paintPressFill(r, s, settings, 999.0f);
    if (g.layout.collapsed) {
        paintIcon(r, ShellIcon::Settings, settings,
                  active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, settingsHover), 1.5f, 18);
    } else {
        const float iconTop = settings.top + (settings.height() - metrics::navIcon) * 0.5f;
        paintIcon(r, ShellIcon::Settings, {settings.left + 12.0f, iconTop, settings.left + 30.0f, iconTop + metrics::navIcon},
                  active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, settingsHover), 1.5f, 18);
        const float textTop = settings.top + (settings.height() - 14.0f * 1.32f) * 0.5f;
        r.drawTextStyled(ot::core::trW(L"Settings"), {settings.left + 42.0f, textTop, settings.right - 12.0f, settings.bottom},
                         14.0f, active ? s.theme.fgPrimary : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, settingsHover),
                         TextAlign::Left, active ? 600 : 500, 0.0f, 0.0f, false, TextFont::Interface);
    }
}

void paintButtonLabel(ot::gfx::Renderer& r, std::wstring_view text, const Rect& bounds, float fontSize,
                      Color color, bool bold = false, TextFont font = TextFont::Interface) {
    const float vpad = (std::max)(0.0f, (bounds.height() - fontSize * 1.35f) * 0.5f);
    r.drawText(text, {bounds.left + 4.0f, bounds.top + vpad, bounds.right - 4.0f, bounds.bottom - vpad * 0.4f},
               fontSize, color, TextAlign::Center, bold, false, font);
}

void paintCoverArt(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, std::wstring_view coverSource,
                   float radius, std::wstring_view glyph = L"\u266A", float opacity = 1.0f) {
    r.fillRect(bounds, s.theme.accent.withAlpha(0.16f * opacity), radius);
    if (!coverSource.empty() && r.drawCachedCover(coverSource, bounds, opacity, radius)) return;
    const float fontSize = (std::min)(22.0f, bounds.height() * 0.44f);
    const float vpad = (std::max)(0.0f, (bounds.height() - fontSize * 1.35f) * 0.5f);
    r.drawText(glyph, {bounds.left, bounds.top + vpad, bounds.right, bounds.bottom - vpad * 0.4f},
               fontSize, s.theme.accent.withAlpha(opacity), TextAlign::Center, true);
}

void paintCard(ot::gfx::Renderer& r, const ShellState& s, const Rect& card, const wchar_t* title,
               const wchar_t* subtitle, std::wstring_view coverSource = {}) {
    paintSurfaceCard(r, s, card, 14.0f, true);
    const Rect art{card.left + 16, card.top + 16, card.right - 16, card.top + 16 + (card.width() - 32) * 0.52f};
    r.fillRect(art, s.theme.bgOverlay, 10.0f);
    if (!coverSource.empty()) r.drawCachedCover(coverSource, art, 1.0f, 10.0f);
    r.drawText(title, {card.left + 16, card.bottom - 48, card.right - 16, card.bottom - 28}, 14.0f, s.theme.fgPrimary,
               TextAlign::Left, true);
    r.drawText(subtitle, {card.left + 16, card.bottom - 28, card.right - 16, card.bottom - 10}, 12.0f,
               s.theme.fgTertiary);
}



struct HomeShortcut {
    std::wstring label;
    ShellIcon icon = ShellIcon::Search;
    Route route = Route::Search;
    std::string playlistId;
    std::wstring coverSource;
};

std::vector<HomeShortcut> homeShortcuts(const ShellState& state) {
    std::vector<HomeShortcut> shortcuts;
    shortcuts.push_back({L"Liked Songs", ShellIcon::Heart, Route::LikedSongs, {}, {}});
    if (!state.libraryHistory.empty()) {
        const auto& recent = state.libraryHistory.front();
        shortcuts.push_back({recent.track, ShellIcon::MusicNote, Route::Library, {}, recent.coverSource});
    } else if (!state.localPlaylists.empty()) {
        const auto& pl = state.localPlaylists.front();
        std::wstring cover = pl.coverPath;
        if (cover.empty()) {
            for (const auto& tr : pl.tracks) {
                if (!tr.cover.empty()) { cover = tr.cover; break; }
            }
        }
        shortcuts.push_back({pl.name, ShellIcon::Playlist, Route::Playlists, pl.id, std::move(cover)});
    }
    shortcuts.push_back({L"Radio", ShellIcon::Radio, Route::Radio, {}, {}});
    shortcuts.push_back({L"Podcasts", ShellIcon::Podcasts, Route::Podcasts, {}, {}});
    shortcuts.push_back({L"Local files", ShellIcon::MusicNote, Route::LocalFiles, {}, {}});
    shortcuts.push_back({L"Downloads", ShellIcon::Downloads, Route::Downloads, {}, {}});
    shortcuts.push_back({L"Stats", ShellIcon::Stats, Route::Stats, {}, {}});
    shortcuts.push_back({L"Search", ShellIcon::Search, Route::Search, {}, {}});
    if (shortcuts.size() < 8) {
        shortcuts.push_back({L"New Releases", ShellIcon::Sparkle, Route::NewReleases, {}, {}});
    }
    return shortcuts;
}

int homeShortcutColumns(const Rect& content) {
    return content.width() < 740.0f ? 3 : 4;
}


float homeShelvesTop(const ShellState& state, const Rect& content) {
    const int columns = homeShortcutColumns(content);
    const std::size_t count = homeShortcuts(state).size();
    const int rows = static_cast<int>((count + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));
    return content.top + (rows > 2 ? 420.0f + static_cast<float>(rows - 2) * 68.0f : 420.0f);
}

constexpr float kHomeMediaCardWidth = 176.0f;
constexpr float kHomeMediaCardHeight = 218.0f;
constexpr float kHomeMediaCardGap = 14.0f;
constexpr float kHomeShelfStride = 300.0f;

float homeRecentTop(const ShellState& state, const Rect& content) {
    return homeShelvesTop(state, content);
}

float homeMadeForYouTop(const ShellState& state, const Rect& content) {
    return homeShelvesTop(state, content) + (state.libraryHistory.empty() ? 0.0f : kHomeShelfStride);
}

float homeYourPlaylistsTop(const ShellState& state, const Rect& content) {
    return homeMadeForYouTop(state, content) + kHomeShelfStride;
}

float homeCatalogShelvesTop(const ShellState& state, const Rect& content) {
    return homeYourPlaylistsTop(state, content) + kHomeShelfStride;
}

std::size_t homePlaylistCardCount(const ShellState& state) {
    return ((!state.likedTracks.empty() || state.localPlaylists.empty()) ? 1u : 0u) + state.localPlaylists.size();
}

std::size_t homeVisibleCardCount(const Rect& content, std::size_t itemCount) {
    const auto columns = static_cast<std::size_t>((std::max)(1.0f, std::floor(
        (content.width() + kHomeMediaCardGap) / (kHomeMediaCardWidth + kHomeMediaCardGap))));
    return (std::min)(itemCount, columns);
}



std::wstring playlistCoverSource(const LocalPlaylistRowState& playlist) {
    if (!playlist.coverPath.empty()) return playlist.coverPath;
    return playlist.tracks.empty() ? std::wstring{} : playlist.tracks.front().localPath;
}






float homeShelvesBottom(const ShellState& state, const Rect& content) {
    float bottom = homeYourPlaylistsTop(state, content) + 41.0f + kHomeMediaCardHeight;
    if (!state.homeShelves.empty()) {
        bottom = (std::max)(bottom, homeCatalogShelvesTop(state, content) +
            static_cast<float>(state.homeShelves.size() - 1) * kHomeShelfStride + 41.0f + kHomeMediaCardHeight);
    }
    if (!state.libraryHistory.empty())
        bottom = (std::max)(bottom, homeRecentTop(state, content) + 41.0f + kHomeMediaCardHeight);
    if (state.homeShelvesLoading) bottom = (std::max)(bottom, homeMadeForYouTop(state, content) + 80.0f);
    return bottom;
}

Rect homeSupportCardRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = homeShelvesBottom(state, content) + 12.0f - scrollOffset;
    return {content.left, top, content.right, top + 92.0f};
}



float homeContentHeight(const ShellState& state, const Rect& content) {
    float bottom = homeShelvesBottom(state, content) + 16.0f;
    if (isSupportCardVisible(state)) bottom = homeSupportCardRect(content, state).bottom + 16.0f;
    return (std::max)(0.0f, bottom - (content.top + 92.0f));
}

Rect searchBoxRect(const Rect& content) {
    return {content.left, content.top + 20.0f, content.right - 28.0f, content.top + 68.0f};
}

constexpr std::array<std::pair<SearchFilterMode, const wchar_t*>, 9> kSearchFilterModes{{
    {SearchFilterMode::YouTubeAll, L"All"},
    {SearchFilterMode::YouTubeSongs, L"Songs"},
    {SearchFilterMode::YouTubeArtists, L"Artists"},
    {SearchFilterMode::YouTubeAlbums, L"Albums"},
    {SearchFilterMode::YouTubePlaylists, L"Playlists"},
    {SearchFilterMode::YouTubeVideos, L"Videos"},
    {SearchFilterMode::Podcasts, L"Podcasts"},
    {SearchFilterMode::Audiobooks, L"Audiobooks"},
    {SearchFilterMode::Local, L"Local"},
}};

Rect searchFilterPillRect(const Rect& content, std::size_t index) {
    const Rect box = searchBoxRect(content);
    constexpr std::array<float, 9> widths{{56.0f, 64.0f, 70.0f, 68.0f, 86.0f, 64.0f, 80.0f, 92.0f, 58.0f}};
    constexpr float gap = 8.0f;
    float left = box.left;
    float top = box.bottom + 16.0f;
    for (std::size_t i = 0; i <= index && i < widths.size(); ++i) {
        const float w = widths[i];
        if (left > box.left && left + w > content.right) {
            left = box.left;
            top += 38.0f;
        }
        if (i == index) return {left, top, (std::min)(content.right, left + w), top + 32.0f};
        left += w + gap;
    }
    return {left, top, left + 78.0f, top + 32.0f};
}

float searchRowsTop(const Rect& content) {
    const Rect box = searchBoxRect(content);
    const Rect last = searchFilterPillRect(content, kSearchFilterModes.size() - 1);
    return (last.top > box.bottom + 20.0f) ? 180.0f : kSearchRowsTop;
}

float searchRecentChipWidth(std::wstring_view title) {
    return std::clamp(54.0f + static_cast<float>(title.size()) * 7.2f, 110.0f, 248.0f);
}

std::vector<Rect> searchRecentChipRects(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    std::vector<Rect> rects;
    const float left = content.left;
    const float right = content.right - 28.0f;
    float x = left;
    float y = content.top + searchRowsTop(content) + 36.0f - scrollOffset;
    for (std::size_t i = 0; i < state.recentSearches.size() && i < 8; ++i) {
        const float width = searchRecentChipWidth(state.recentSearches[i].title);
        if (x > left && x + width > right) {
            x = left;
            y += 42.0f;
        }
        rects.push_back({x, y, x + width, y + 32.0f});
        x += width + 8.0f;
    }
    return rects;
}




float searchMoodsHeadingTop(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    float top = content.top + searchRowsTop(content) - scrollOffset;
    if (state.recentSearches.empty()) return top;
    const auto chips = searchRecentChipRects(content, state, scrollOffset);
    return (chips.empty() ? top + 36.0f : chips.back().bottom) + 26.0f;
}

float searchMoodTilesTop(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    return searchMoodsHeadingTop(content, state, scrollOffset) + 44.0f;
}

int searchMoodColumnCount(const Rect& content) {
    constexpr float width = 196.0f;
    constexpr float gap = 12.0f;
    const float available = (std::max)(1.0f, content.width() - 28.0f);
    return (std::max)(1, static_cast<int>(std::floor((available + gap) / (width + gap))));
}



Rect searchMoodRetryRect(const Rect& content, const ShellState& state) {
    const float top = state.searchMoodPageActive
                          ? content.top + searchRowsTop(content) + 144.0f
                          : searchMoodsHeadingTop(content, state) + 72.0f;
    return {content.left, top, content.left + 140.0f, top + 32.0f};
}



float searchMoodShelfTitleTop(const Rect& content, std::size_t index) {
    return content.top + searchRowsTop(content) + 92.0f + static_cast<float>(index) * kHomeShelfStride;
}





constexpr std::array<std::pair<LibraryTab, const wchar_t*>, 5> kLibraryTabs{{
    {LibraryTab::Playlists, L"Playlists"},
    {LibraryTab::Albums, L"Albums"},
    {LibraryTab::Artists, L"Artists"},
    {LibraryTab::History, L"History"},
    {LibraryTab::Tracks, L"Tracks"},
}};
























float libraryItemsTop(LibraryTab tab) { return tab == LibraryTab::History ? 274.0f : 208.0f; }

constexpr float kLibraryPlaylistCardWidth = 176.0f;
constexpr float kLibraryPlaylistCardHeight = 220.0f;
constexpr float kLibraryPlaylistRowGap = 18.0f;

int libraryPlaylistColumns(const Rect& content) {
    constexpr float gap = 14.0f;
    return (std::clamp)(static_cast<int>((content.width() + gap) / (kLibraryPlaylistCardWidth + gap)), 1, 5);
}



float libraryRulePlaylistsTop(const Rect& content, std::size_t, float scrollOffset = 0.0f) {
    return content.top + 258.0f - scrollOffset;
}


float smartListPaneWidth(const Rect& content) {
    return content.width() < 900.0f ? (std::max)(170.0f, content.width() * 0.28f) : 270.0f;
}
float smartListEditorLeft(const Rect& content) {
    return content.left + smartListPaneWidth(content) + 30.0f;
}
bool stationMixCompact(const Rect& content) { return content.height() < 550.0f; }
std::size_t stationMixSearchResultLimit(const Rect& content) { return content.width() >= 900.0f ? 8 : 4; }

constexpr std::array<std::wstring_view, 9> kStationMixMoods{
    L"chill", L"happy", L"energetic", L"melancholic", L"romantic", L"dark", L"uplifting", L"dreamy", L"party"
};
constexpr std::array<std::wstring_view, 18> kStationMixGenres{
    L"pop", L"rock", L"indie", L"electronic", L"hip hop", L"jazz",
    L"soul", L"house", L"ambient", L"metal", L"folk", L"classical",
    L"r&b", L"techno", L"trip hop", L"punk", L"reggae", L"blues"
};

bool stationMixSameSeedName(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (std::towlower(left[i]) != std::towlower(right[i])) return false;
    return true;
}

bool stationMixSameSeed(const StationMixSeedUiState& left, const StationMixSeedUiState& right) {
    if (left.kind != right.kind) return false;
    if (!left.id.empty() && !right.id.empty()) return left.id == right.id;
    if (left.kind == 1 && !left.artistName.empty() && !right.artistName.empty())
        return stationMixSameSeedName(left.name, right.name) &&
               stationMixSameSeedName(left.artistName, right.artistName);
    return stationMixSameSeedName(left.name, right.name);
}

std::vector<StationMixSeedUiState> stationMixEffectiveSeeds(const ShellState& state) {
    if (!state.stationMixDraftSeedsDirty && !state.stationMixDraft.seeds.empty())
        return state.stationMixDraft.seeds;
    std::vector<StationMixSeedUiState> selected;
    const auto add = [&](StationMixSeedUiState seed) {
        if (seed.name.empty() || selected.size() >= 5) return;
        if (std::any_of(selected.begin(), selected.end(), [&](const auto& item) {
                return stationMixSameSeed(item, seed);
            })) return;
        const auto original = std::find_if(state.stationMixDraft.seeds.begin(), state.stationMixDraft.seeds.end(),
            [&](const auto& item) { return stationMixSameSeed(item, seed); });
        if (original != state.stationMixDraft.seeds.end()) {
            selected.push_back(*original);
        } else {
            selected.push_back(std::move(seed));
        }
    };
    for (const auto& seed : state.stationMixDraft.seeds)
        if (seed.kind == 0 || seed.kind == 1 || seed.kind == 3) add(seed);
    std::size_t begin = 0;
    while (begin <= state.stationMixTags.size()) {
        const std::size_t end = state.stationMixTags.find(L',', begin);
        const std::size_t first = state.stationMixTags.find_first_not_of(L" \t\r\n", begin);
        if (first != std::wstring::npos && (end == std::wstring::npos || first < end)) {
            const std::size_t last = state.stationMixTags.find_last_not_of(L" \t\r\n",
                end == std::wstring::npos ? state.stationMixTags.size() - 1 : end - 1);
            if (last != std::wstring::npos && last >= first) {
                const std::wstring_view name(state.stationMixTags.data() + first, last - first + 1);
                const bool mood = std::any_of(kStationMixMoods.begin(), kStationMixMoods.end(), [&](auto candidate) {
                    return stationMixSameSeedName(candidate, name);
                });
                StationMixSeedUiState seed;
                seed.kind = mood ? 3 : 2;
                seed.name = name;
                add(std::move(seed));
            }
        }
        if (end == std::wstring::npos) break;
        begin = end + 1;
    }
    return selected;
}

void removeStationMixSeed(ShellState& state, std::size_t previewIndex) {
    const auto selected = stationMixEffectiveSeeds(state);
    if (previewIndex >= selected.size()) return;
    const auto seed = selected[previewIndex];
    const auto original = std::find_if(state.stationMixDraft.seeds.begin(), state.stationMixDraft.seeds.end(),
        [&](const auto& item) { return stationMixSameSeed(item, seed); });
    if (original != state.stationMixDraft.seeds.end()) state.stationMixDraft.seeds.erase(original);
    if (seed.kind == 0 && stationMixSameSeedName(state.stationMixArtist, seed.name))
        state.stationMixArtist.clear();
    if ((seed.kind == 2 || seed.kind == 3) && !state.stationMixTags.empty()) {
        std::vector<std::wstring> remaining;
        std::size_t begin = 0;
        while (begin <= state.stationMixTags.size()) {
            const std::size_t end = state.stationMixTags.find(L',', begin);
            const std::size_t first = state.stationMixTags.find_first_not_of(L" \t\r\n", begin);
            if (first != std::wstring::npos && (end == std::wstring::npos || first < end)) {
                const std::size_t last = state.stationMixTags.find_last_not_of(L" \t\r\n",
                    end == std::wstring::npos ? state.stationMixTags.size() - 1 : end - 1);
                if (last != std::wstring::npos && last >= first) {
                    std::wstring name = state.stationMixTags.substr(first, last - first + 1);
                    if (!stationMixSameSeedName(name, seed.name)) remaining.push_back(std::move(name));
                }
            }
            if (end == std::wstring::npos) break;
            begin = end + 1;
        }
        state.stationMixTags.clear();
        for (const auto& name : remaining) {
            if (!state.stationMixTags.empty()) state.stationMixTags += L", ";
            state.stationMixTags += name;
        }
    }
    state.stationMixDraftSeedsDirty = true;
    state.stationMixSearchResults.clear();
}

void addStationMixSearchResult(ShellState& state, std::size_t resultIndex) {
    if (resultIndex >= state.stationMixSearchResults.size()) return;
    const auto seed = state.stationMixSearchResults[resultIndex];
    const auto selected = stationMixEffectiveSeeds(state);
    if (std::any_of(selected.begin(), selected.end(), [&](const auto& item) {
            return stationMixSameSeed(item, seed);
        })) {
        state.stationMixSearchResults.clear();
        state.stationMixStatus.clear();
        return;
    }
    if (selected.size() >= 5) {
        state.stationMixStatus = L"Maximum five seeds allowed.";
        return;
    }
    state.stationMixDraft.seeds.push_back(seed);
    state.stationMixDraftSeedsDirty = true;
    state.stationMixArtist = seed.kind == 0 ? seed.name : L"";
    state.stationMixSearchResults.clear();
    state.stationMixStatus.clear();
}

std::size_t stationMixSearchResultCount(const ShellState& state, const Rect& content) {
    return (std::min)(state.stationMixSearchResults.size(), stationMixSearchResultLimit(content));
}

void openStationMixDraft(ShellState& state, const SavedStationMixUiState& station, Route backRoute, bool play) {
    state.stationMixDraft = station;
    state.stationMixName = station.name;
    state.stationMixArtist.clear();
    state.stationMixTags.clear();
    for (const auto& seed : station.seeds) {
        if (seed.kind == 0 && state.stationMixArtist.empty()) state.stationMixArtist = seed.name;
        else if (seed.kind == 2) {
            if (!state.stationMixTags.empty()) state.stationMixTags += L", ";
            state.stationMixTags += seed.name;
        }
    }
    state.stationMixDiscovery = station.discovery;
    state.stationMixEraFrom = station.eraFrom > 0 ? std::to_wstring(station.eraFrom) : L"";
    state.stationMixEraTo = station.eraTo > 0 ? std::to_wstring(station.eraTo) : L"";
    state.stationMixDraftSeedsDirty = false;
    state.stationMixBackRoute = backRoute;
    state.stationMixRecordings.clear();
    state.stationMixSearchResults.clear();
    state.stationMixSearchLoading = false;
    state.stationMixSearchScheduledAtMs = 0;
    ++state.stationMixSearchRequestId;
    state.stationMixStatus.clear();
    state.stationMixNameFocused = false;
    state.stationMixArtistFocused = false;
    state.stationMixTagsFocused = false;
    state.stationMixEraFromFocused = false;
    state.stationMixEraToFocused = false;
    state.stationMixQueueOnComplete = play;
    state.requestStationMixGenerate = play;
    state.route = Route::StationMix;
}












int newReleaseColumnCount(const Rect& content) {
    constexpr float minCardWidth = 176.0f;
    constexpr float gap = 18.0f;
    return std::clamp(static_cast<int>((content.width() + gap) / (minCardWidth + gap)), 1, 6);
}

float newReleaseCardWidth(const Rect& content) {
    constexpr float gap = 18.0f;
    const int columns = newReleaseColumnCount(content);
    return (content.width() - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
}



constexpr std::array<std::pair<std::string_view, std::wstring_view>, 8> kRadioCountries{{
    {"", L"All Countries"}, {"US", L"United States"}, {"GB", L"United Kingdom"}, {"DE", L"Germany"},
    {"TR", L"Turkey"}, {"FR", L"France"}, {"JP", L"Japan"}, {"IN", L"India"}
}};

constexpr std::array<std::pair<std::wstring_view, std::wstring_view>, 12> kRadioGenres{{
    {L"pop", L"Pop"}, {L"rock", L"Rock"}, {L"jazz", L"Jazz"}, {L"classical", L"Classical"},
    {L"electronic", L"Electronic"}, {L"hiphop", L"Hip-Hop"}, {L"lofi", L"Lo-Fi"},
    {L"chillout", L"Chill"}, {L"news", L"News"}, {L"80s", L"80s"}, {L"90s", L"90s"},
    {L"indie", L"Indie"}
}};

int radioColumnCount(const Rect& content) {
    return (std::max)(1, static_cast<int>((content.width() + 12.0f) / 272.0f));
}

int radioGenreColumnCount(const Rect& content) {
    return std::clamp(static_cast<int>((content.width() + 6.0f) / 84.0f), 1, 12);
}


float radioStationMixSectionHeight(const ShellState& state) {
    return state.savedStationMixes.empty() ? 128.0f : 282.0f;
}

int radioStationMixColumnCount(const Rect& content) {
    return (std::max)(1, static_cast<int>((content.width() + 8.0f) / 192.0f));
}





float radioGridTop(const ShellState& state, const Rect& content) {
    const int columns = radioGenreColumnCount(content);
    const int rows = (static_cast<int>(kRadioGenres.size()) + columns - 1) / columns;
    return content.top + radioStationMixSectionHeight(state) + 193.0f + static_cast<float>(rows - 1) * 36.0f + 53.0f;
}

const std::vector<RadioStationUiState>& visibleRadioStations(const ShellState& state) {
    if (state.radioTab == RadioTab::Favorites) return state.radioFavorites;
    if (state.radioTab == RadioTab::Recent) return state.radioRecent;
    return state.radioStations;
}



Rect radioCountryRect(const ShellState& state, const Rect& content) {
    return {content.right - 192.0f, content.top + radioStationMixSectionHeight(state) + 94.0f,
            content.right, content.top + radioStationMixSectionHeight(state) + 134.0f};
}

Rect radioCountryOptionRect(const ShellState& state, const Rect& content, std::size_t index) {
    const Rect combo = radioCountryRect(state, content);
    const float top = combo.bottom + static_cast<float>(index) * 30.0f;
    return {combo.left, top, combo.right, top + 30.0f};
}







Rect radioCustomPanelRect(const Rect& content) {
    const float width = (std::min)(560.0f, content.width() - 48.0f);
    const float left = content.left + (content.width() - width) * 0.5f;
    return {left, content.top + 102.0f, left + width, content.top + 392.0f};
}

Rect radioCustomNameRect(const Rect& panel) {
    return {panel.left + 24.0f, panel.top + 84.0f, panel.right - 24.0f, panel.top + 126.0f};
}

Rect radioCustomUrlRect(const Rect& panel) {
    return {panel.left + 24.0f, panel.top + 154.0f, panel.right - 24.0f, panel.top + 196.0f};
}

Rect radioCustomSaveRect(const Rect& panel) {
    return {panel.right - 220.0f, panel.bottom - 62.0f, panel.right - 24.0f, panel.bottom - 20.0f};
}

Rect radioCustomCancelRect(const Rect& panel) {
    return {panel.right - 328.0f, panel.bottom - 62.0f, panel.right - 232.0f, panel.bottom - 20.0f};
}






Rect albumCoverRect(const Rect& content) {
    const Rect hero{content.left, content.top + 68.0f, content.right, content.top + 284.0f};
    return {hero.left + 20.0f, hero.top + 20.0f, hero.left + 196.0f, hero.top + 196.0f};
}




std::pair<int, int> albumVisibleTrackRange(const Rect& content, float scrollOffset, std::size_t trackCount,
                                           Rect* outClipVp = nullptr) {
    const float baseY = content.top + 68.0f;
    const float restTop = content.top + 310.0f;
    Rect clipVp{content.left, restTop, content.right, content.bottom};
    if (scrollOffset > 0.0f) {
        clipVp.top = std::max(baseY + ot::app::collapse::kBarH, restTop - scrollOffset);
    }
    if (outClipVp) *outClipVp = clipVp;
    if (trackCount == 0 || clipVp.height() <= 0.0f) return {0, 0};
    constexpr float stride = 56.0f;
    const int n = static_cast<int>(trackCount);
    const int first = std::clamp(
        static_cast<int>(std::floor((clipVp.top - restTop + scrollOffset) / stride)), 0, n - 1);
    const int end = std::clamp(
        static_cast<int>(std::ceil((clipVp.bottom - restTop + scrollOffset) / stride)), first + 1, n);
    return {first, end};
}










struct RichColumnHeaderSpec {
    TrackSortColumn sortKey = TrackSortColumn::None;
    const wchar_t* label = L"";
    Rect bounds{};
    bool rightAligned = false;
};

std::vector<RichColumnHeaderSpec> richTrackColumnHeaders(const Rect& content, uint32_t mask) {
    std::vector<RichColumnHeaderSpec> cols;
    const float headerTop = content.top + 106.0f;
    const float headerBottom = content.top + 132.0f;
    float rightCursor = content.right - 178.0f;

    auto pushRight = [&](TrackSortColumn col, const wchar_t* label, float width) {
        if (rightCursor - width < content.left + 210.0f) return;
        cols.push_back({col, label, {rightCursor - width, headerTop, rightCursor, headerBottom}, true});
        rightCursor -= (width + 6.0f);
    };

    pushRight(TrackSortColumn::Duration, L"DUR", 52.0f);
    if ((mask & 32u) != 0) pushRight(TrackSortColumn::Key, L"KEY", 58.0f);
    if ((mask & 16u) != 0) pushRight(TrackSortColumn::Bpm, L"BPM", 52.0f);
    if ((mask & 8u) != 0) pushRight(TrackSortColumn::Plays, L"PLAYS", 52.0f);
    if ((mask & 4u) != 0) pushRight(TrackSortColumn::Year, L"YEAR", 48.0f);
    if ((mask & 2u) != 0) pushRight(TrackSortColumn::Added, L"ADDED", 72.0f);
    if ((mask & 1u) != 0) {
        constexpr float w = 156.0f;
        if (rightCursor - w >= content.left + 210.0f) {
            cols.push_back({TrackSortColumn::Album, L"ALBUM",
                            {rightCursor - w, headerTop, rightCursor, headerBottom}, false});
            rightCursor -= (w + 10.0f);
        }
    }

    cols.push_back({TrackSortColumn::Title, L"TITLE",
                    {content.left + 44.0f, headerTop, (std::max)(content.left + 120.0f, rightCursor - 6.0f),
                     headerBottom},
                    false});
    return cols;
}









Rect playlistDetailCoverRect(const Rect& content) {
    return {content.left, content.top + 23.0f, content.left + 50.0f, content.top + 73.0f};
}

float coverFlightTargetOpacity(const ShellState& state, Route targetRoute) {
    if (g_pageTransition.flightActive() && state.coverFlightTargetRoute == targetRoute) {
        return g_pageTransition.presenceOf(state.coverFlightReverse ? kOriginCoverOwnerId : kTargetCoverOwnerId);
    }
    return 1.0f;
}

float coverFlightOriginOpacity(const ShellState& state, Route targetRoute, const Rect& originRect) {
    if (g_pageTransition.flightActive() && state.coverFlightReverse &&
        state.coverFlightTargetRoute == targetRoute) {
        const Rect& expected = state.coverFlightOriginRect;
        constexpr float tolerance = 1.5f;
        if (std::abs(expected.left - originRect.left) <= tolerance &&
            std::abs(expected.top - originRect.top) <= tolerance &&
            std::abs(expected.right - originRect.right) <= tolerance &&
            std::abs(expected.bottom - originRect.bottom) <= tolerance) {
            return g_pageTransition.presenceOf(kOriginCoverOwnerId);
        }
    }
    return 1.0f;
}










void requestLikedPlayback(ShellState& state, std::size_t index) {
    if (index >= state.likedTracks.size()) return;
    const auto& track = state.likedTracks[index];
    if (!track.localPath.empty()) {
        state.requestPlaybackPath = track.localPath;
        state.requestPlaybackTitle = track.title;
        state.requestPlaybackArtist = track.artist;
        state.requestPlaybackDurationMs = track.durationMs;
        return;
    }
    if (track.title.empty() && track.id.empty()) return;
    state.requestPlayTrack = {};
    state.requestPlayTrack.active = true;
    state.requestPlayTrack.trackId = track.id;
    state.requestPlayTrack.title = track.title;
    state.requestPlayTrack.artist = track.artist;
    state.requestPlayTrack.album = track.album;
    state.requestPlayTrack.coverSource = track.coverSource;
    state.requestPlayTrack.durationMs = track.durationMs;
}







bool isCustomProxyMode(std::string_view mode) {
    return mode == "http" || mode == "socks5";
}

constexpr std::array<std::pair<std::string_view, const wchar_t*>, 4> kProxyModes{{
    {"system", L"System"},
    {"off", L"Off"},
    {"http", L"HTTP"},
    {"socks5", L"SOCKS5"},
}};









float settingsProxyTestTop(const ShellState& state) {
    return isCustomProxyMode(state.proxyMode) ? 1040.0f : 764.0f;
}


float settingsAfterProxyTop(const ShellState& state) { return settingsProxyTestTop(state) + 102.0f; }
float settingsVoiceBoostTop(const ShellState& state) { return settingsAfterProxyTop(state) + 30.0f; }
float settingsTrimSilenceTop(const ShellState& state) { return settingsAfterProxyTop(state) + 122.0f; }
float settingsSyncMeteredTop(const ShellState& state) { return settingsAfterProxyTop(state) + 254.0f; }
float settingsNewReleasesTop(const ShellState& state) { return settingsAfterProxyTop(state) + 346.0f; }
float settingsGenreLookupTop(const ShellState& state) { return settingsAfterProxyTop(state) + 438.0f; }
float settingsRemoteAdapterTop(const ShellState& state) { return settingsAfterProxyTop(state) + 570.0f; }
float settingsAiFilterTop(const ShellState& state) { return settingsAfterProxyTop(state) + 702.0f; }
float settingsAiListTop(const ShellState& state) { return settingsAfterProxyTop(state) + 794.0f; }



constexpr std::array<std::pair<std::string_view, const wchar_t*>, 3> kAiFilterModes{{
    {"off", L"Off"},
    {"mark", L"Mark"},
    {"hide", L"Hide"},
}};



float settingsVideoHeaderTop(const ShellState& state) { return settingsAfterProxyTop(state) + 902.0f; }
float settingsVideoQualityTop(const ShellState& state) { return settingsAfterProxyTop(state) + 932.0f; }
float settingsVideoOfficialTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1024.0f; }
float settingsRememberVideoTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1116.0f; }

float settingsLyricsHeaderTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1230.0f; }
float settingsLyricsEnabledTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1260.0f; }
float settingsLyricsRomanizeTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1352.0f; }
float settingsLyricsDownloadsTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1444.0f; }
float settingsLyricsSourcesTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1536.0f; }

float settingsRemoteServerHeaderTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1656.0f; }
float settingsRemoteEnabledTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1686.0f; }
float settingsRemotePairingTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1778.0f; }
float settingsRemoteDevicesTop(const ShellState& state) { return settingsAfterProxyTop(state) + 1872.0f; }

float settingsRemoteDeviceRowTop(const ShellState& state, std::size_t index) {
    return settingsRemoteDevicesTop(state) + static_cast<float>(index) * 78.0f;
}

float settingsRemoteFooterTop(const ShellState& state) {
    return settingsRemoteDevicesTop(state) +
           (state.remotePairedDevices.empty() ? 4.0f : static_cast<float>(state.remotePairedDevices.size()) * 78.0f + 8.0f);
}

float settingsUpdateTop(const ShellState& state) { return settingsRemoteFooterTop(state) + 46.0f; }









int nextVideoQuality(int current) {
    switch (current) {
        case 360: return 480;
        case 480: return 720;
        case 720: return 1080;
        default: return 360;
    }
}

constexpr const char* kLyricsPresetWordFirst = "betterlyrics,apple,lrclib,spotify,kugou,-netease";
constexpr const char* kLyricsPresetAllAsian = "betterlyrics,kugou,netease,lrclib,apple,spotify";
constexpr const char* kLyricsPresetCommunity = "lrclib,betterlyrics,apple,spotify,-kugou,-netease";

std::wstring_view lyricsSourcesLabel(std::string_view sources) {
    if (sources == kLyricsPresetWordFirst || sources.empty()) return L"Word-first";
    if (sources == kLyricsPresetAllAsian) return L"All \u2022 Asian+";
    if (sources == kLyricsPresetCommunity) return L"Community";
    return L"Custom";
}

std::string nextLyricsSourcesPreset(std::string_view current) {
    if (current == kLyricsPresetWordFirst || current.empty()) return kLyricsPresetAllAsian;
    if (current == kLyricsPresetAllAsian) return kLyricsPresetCommunity;
    return kLyricsPresetWordFirst;
}

float settingsContentHeight(const ShellState& state) {
    return settingsUpdateTop(state) + 236.0f;
}

bool anyProxyInputFocused(const ShellState& state) {
    return state.proxyHostFocused || state.proxyPortFocused || state.proxyUserFocused || state.proxyPasswordFocused;
}

void commitProxyEditsIfDirty(ShellState& state) {
    if (!state.proxyInputsDirty) return;
    state.proxyInputsDirty = false;
    state.requestProxySettingsChange = true;
}

void clearProxyInputFocus(ShellState& state, bool commitIfDirty = true) {
    state.proxyHostFocused = false;
    state.proxyPortFocused = false;
    state.proxyUserFocused = false;
    state.proxyPasswordFocused = false;
    if (commitIfDirty) commitProxyEditsIfDirty(state);
}

bool settingsCompactHeader(const Rect& content) { return content.width() < 940.0f; }







Rect miniPlayerPlayRect() { return {264.0f, 7.0f, 302.0f, 49.0f}; }
Rect miniPlayerLikeRect() { return {307.0f, 7.0f, 341.0f, 49.0f}; }
Rect miniPlayerCloseRect() { return {346.0f, 7.0f, 374.0f, 49.0f}; }
Rect miniPlayerPlayRect(std::string_view mode, float width = 288.0f, float height = 288.0f) {
    if (mode == "square") {
        const float cx = width * 0.5f;
        const float halfW = width < 210.0f ? 26.0f : 34.0f;
        const float top = (std::max)(80.0f, height - (width < 210.0f ? 42.0f : 50.0f));
        return {cx - halfW, top, cx + halfW, top + (width < 210.0f ? 34.0f : 44.0f)};
    }
    if (mode == "wide") return {406.0f, 40.0f, 452.0f, 78.0f};
    return miniPlayerPlayRect();
}
Rect miniPlayerLikeRect(std::string_view mode, float width = 288.0f, float height = 288.0f) {
    if (mode == "square") {
        const Rect play = miniPlayerPlayRect("square", width, height);
        const float w = width < 210.0f ? 32.0f : 44.0f;
        const float gap = width < 210.0f ? 10.0f : 16.0f;
        const float left = (std::max)(8.0f, play.left - gap - w);
        return {left, play.top + 3.0f, left + w, play.bottom};
    }
    if (mode == "wide") return {460.0f, 40.0f, 506.0f, 78.0f};
    return miniPlayerLikeRect();
}
Rect miniPlayerCloseRect(std::string_view mode, float width = 288.0f, float /*height*/ = 288.0f) {
    if (mode == "square") return {(std::max)(8.0f, width - 40.0f), 8.0f, (std::max)(36.0f, width - 8.0f), 40.0f};
    if (mode == "wide") return {482.0f, 8.0f, 506.0f, 32.0f};
    return miniPlayerCloseRect();
}

constexpr std::array<std::wstring_view, 2> kThemeStudioFonts{{L"Bricolage Grotesque", L"JetBrains Mono"}};

std::span<const ThemePresetOption> themePresets(bool light) {
    return light ? std::span<const ThemePresetOption>(kLightThemePresets)
                 : std::span<const ThemePresetOption>(kDarkThemePresets);
}

struct HsvColor { float h = 0.0f, s = 0.0f, v = 0.0f; };

HsvColor toHsv(Color color) {
    const float high = (std::max)({color.r, color.g, color.b});
    const float low = (std::min)({color.r, color.g, color.b});
    const float delta = high - low;
    HsvColor hsv;
    hsv.v = high;
    hsv.s = high <= 0.0f ? 0.0f : delta / high;
    if (delta > 0.00001f) {
        if (high == color.r) hsv.h = 60.0f * std::fmod((color.g - color.b) / delta, 6.0f);
        else if (high == color.g) hsv.h = 60.0f * ((color.b - color.r) / delta + 2.0f);
        else hsv.h = 60.0f * ((color.r - color.g) / delta + 4.0f);
        if (hsv.h < 0.0f) hsv.h += 360.0f;
    }
    return hsv;
}

Color fromHsv(HsvColor hsv) {
    hsv.h = std::fmod((std::max)(0.0f, hsv.h), 360.0f);
    hsv.s = std::clamp(hsv.s, 0.0f, 1.0f);
    hsv.v = std::clamp(hsv.v, 0.0f, 1.0f);
    const float chroma = hsv.v * hsv.s;
    const float x = chroma * (1.0f - std::abs(std::fmod(hsv.h / 60.0f, 2.0f) - 1.0f));
    const float m = hsv.v - chroma;
    float r = 0, g = 0, b = 0;
    if (hsv.h < 60.0f) { r = chroma; g = x; }
    else if (hsv.h < 120.0f) { r = x; g = chroma; }
    else if (hsv.h < 180.0f) { g = chroma; b = x; }
    else if (hsv.h < 240.0f) { g = x; b = chroma; }
    else if (hsv.h < 300.0f) { r = x; b = chroma; }
    else { r = chroma; b = x; }
    return {r + m, g + m, b + m, 1.0f};
}

std::string colorHex(Color color) {
    const auto channel = [](float value) { return std::clamp(static_cast<int>(std::lround(value * 255.0f)), 0, 255); };
    char buffer[8]{};
    std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X", channel(color.r), channel(color.g), channel(color.b));
    return buffer;
}

void applyAccentColor(ShellState& state, HsvColor hsv) {
    state.theme.accent = fromHsv(hsv);
    state.theme.accentHover = {(std::min)(1.0f, state.theme.accent.r * 1.08f + 0.02f),
                               (std::min)(1.0f, state.theme.accent.g * 1.08f + 0.02f),
                               (std::min)(1.0f, state.theme.accent.b * 1.08f + 0.02f), 1.0f};
    state.theme.onAccent = ot::gfx::Theme::readable(state.theme.accent);
    state.fixedAccent = colorHex(state.theme.accent);
    state.accentMode = 1;
    state.requestThemeChange = true;
}

bool equalizerCompactHeight(const Rect& content) { return content.height() < 606.0f; }













std::wstring selectedOutputDeviceName(const ShellState& s) {
    if (s.outputDeviceId.empty()) return L"Windows Default Output";
    const auto found = std::find_if(s.audioOutputDevices.begin(), s.audioOutputDevices.end(), [&](const auto& device) {
        return device.id == s.outputDeviceId;
    });
    if (found != s.audioOutputDevices.end()) return found->name;
    return (s.outputDeviceName.empty() ? L"Previous output device" : s.outputDeviceName) + L" (Disconnected)";
}

std::wstring selectedRemoteAdapterLabel(const ShellState& s) {
    if (s.remoteAddress.empty()) return L"Automatic (best LAN)";
    const auto found = std::find_if(s.lanAdapters.begin(), s.lanAdapters.end(), [&](const auto& adapter) {
        return adapter.ip == s.remoteAddress;
    });
    if (found != s.lanAdapters.end()) return found->label;
    std::wstring wideIp;
    wideIp.reserve(s.remoteAddress.size());
    for (unsigned char ch : s.remoteAddress) wideIp.push_back(static_cast<wchar_t>(ch));
    return wideIp + L" (Offline)";
}

std::wstring eqPresetDisplayLabel(std::string_view presetId) {
    const std::size_t index = ot::audio::findEqPresetIndex(presetId);
    if (index < ot::audio::kEqPresets.size()) return ot::audio::kEqPresets[index].label;
    return L"Custom";
}

std::wstring themeModeLabel(int themeMode) {
    switch (themeMode) {
        case 1: return L"Theme: Light";
        case 2: return L"Theme: System";
        default: return L"Theme: Dark";
    }
}

void queueSearchResult(ShellState& state, std::size_t index) {
    if (index >= state.searchResults.size()) return;
    const auto& item = state.searchResults[index];
    state.requestQueueVideoId = item.videoId;
    state.requestQueueVideoTitle = item.title;
    state.requestQueueVideoArtist = item.artist;
    state.requestQueueVideoDurationMs = item.durationMs;
    state.searchFocused = false;
}

void armSharedCoverFlight(ShellState& state, Route targetRoute, Rect coverOrigin,
                          std::wstring coverSource, float originRadius = 6.0f,
                          bool reverse = false) {
    state.coverFlightArmed = coverOrigin.width() >= 8.0f && coverOrigin.height() >= 8.0f && !coverSource.empty();
    state.coverFlightReverse = reverse;
    state.coverFlightTargetRoute = targetRoute;
    state.coverFlightOriginRect = coverOrigin;
    state.coverFlightOriginRadius = originRadius;
    state.coverFlightSource = coverSource;
    state.coverFlightStartedAtMs = 0;
    if (state.coverFlightArmed) {
        const auto decoded = ot::gfx::CoverImageCache::get().request(coverSource, 128);
        ot::app::pagetx::arm(ot::app::pagetx::imageCover(
            reverse ? kTargetCoverOwnerId : kOriginCoverOwnerId, coverOrigin, originRadius, std::move(coverSource),
            ot::core::toUtf8(state.coverFlightSource), decoded != nullptr));
    }
}

void openAlbumRoute(ShellState& state, std::string id, Route backRoute, Rect coverOrigin = {},
                    std::wstring coverSource = {}, float originRadius = 6.0f) {
    if (id.empty()) return;
    if (id.find(':') == std::string::npos && id.size() == 22)
        id = "spotify:album:" + id;
    state.albumIsPlaylist = id.rfind("spotify:playlist:", 0) == 0;
    armSharedCoverFlight(state, Route::Album, coverOrigin, std::move(coverSource), originRadius);
    state.requestOpenAlbumId = id;
    state.albumId = id;
    state.albumBackRoute = backRoute;
    state.albumName.clear();
    state.albumArtist.clear();
    state.albumDate.clear();
    state.albumLabel.clear();
    state.albumCover.clear();
    state.albumTracks.clear();
    state.albumLoading = true;
    state.albumStatus = state.albumIsPlaylist ? L"Loading playlist tracks…" : L"Loading album details…";
    state.scrolls[static_cast<std::size_t>(ScrollSurface::Album)] = {};
    state.route = Route::Album;
}

void requestAutoEqProfile(ShellState& state, std::size_t index) {
    if (index >= state.autoEqResults.size()) return;
    state.requestAutoEqProfilePath = state.autoEqResults[index].path;
    state.autoEqProfileLoading = true;
    state.autoEqSearchFocused = false;
    state.autoEqSuggestionsOpen = false;
    state.autoEqSelection = static_cast<int>(index);
    state.autoEqStatus = L"Loading profile for this output…";
}








Rect lyricsPickerPanelRect(int windowWidth, int windowHeight) {
    const float w = (std::min)(580.0f, (std::max)(360.0f, static_cast<float>(windowWidth) - 64.0f));
    const float h = (std::min)(490.0f, (std::max)(320.0f, static_cast<float>(windowHeight) - 72.0f));
    const float left = (static_cast<float>(windowWidth) - w) * 0.5f;
    const float top = (static_cast<float>(windowHeight) - h) * 0.5f;
    return {left, top, left + w, top + h};
}

Rect lyricsPickerRowRect(const Rect& panel, int index) {
    const float top = panel.top + 86.0f + static_cast<float>(index) * 58.0f;
    return {panel.left + 20.0f, top, panel.right - 20.0f, top + 50.0f};
}

Rect lyricsPickerAutoRect(const Rect& panel) {
    return {panel.left + 20.0f, panel.bottom - 52.0f, panel.left + 150.0f, panel.bottom - 18.0f};
}

Rect lyricsPickerNoneRect(const Rect& panel) {
    return {panel.left + 160.0f, panel.bottom - 52.0f, panel.left + 286.0f, panel.bottom - 18.0f};
}

Rect lyricsPickerCloseRect(const Rect& panel) {
    return {panel.right - 110.0f, panel.bottom - 52.0f, panel.right - 20.0f, panel.bottom - 18.0f};
}

Rect remoteQrPanelRect(int windowWidth, int windowHeight) {
    const float w = (std::min)(460.0f, (std::max)(340.0f, static_cast<float>(windowWidth) - 64.0f));
    const float h = (std::min)(520.0f, (std::max)(400.0f, static_cast<float>(windowHeight) - 72.0f));
    const float left = (static_cast<float>(windowWidth) - w) * 0.5f;
    const float top = (static_cast<float>(windowHeight) - h) * 0.5f;
    return {left, top, left + w, top + h};
}

Rect remoteQrRotateRect(const Rect& panel) {
    return {panel.left + 20.0f, panel.bottom - 54.0f, panel.left + 164.0f, panel.bottom - 18.0f};
}

Rect remoteQrCloseRect(const Rect& panel) {
    return {panel.right - 124.0f, panel.bottom - 54.0f, panel.right - 20.0f, panel.bottom - 18.0f};
}

void ensureRemoteQrMatrix(ShellState& state) {
    if (!state.remoteQrMatrix.empty()) return;
    if (!state.remotePairingUrl.empty()) {
        state.remoteQrMatrix = ot::remote::encodeQrCode(ot::core::toUtf8(state.remotePairingUrl));
    }
}

Rect lyricsFullscreenCloseRect(int w) {
    return {static_cast<float>(w) - 110.0f, 36.0f, static_cast<float>(w) - 24.0f, 70.0f};
}

Rect lyricsFullscreenPickerRect(int w) {
    return {static_cast<float>(w) - 224.0f, 36.0f, static_cast<float>(w) - 120.0f, 70.0f};
}

Rect lyricsFullscreenRomanizeRect(int w) {
    return {static_cast<float>(w) - 320.0f, 36.0f, static_cast<float>(w) - 234.0f, 70.0f};
}

Rect lyricsFullscreenSyncRect(int w) {
    return {static_cast<float>(w) - 420.0f, 36.0f, static_cast<float>(w) - 330.0f, 70.0f};
}

Rect lyricsFullscreenPlusRect(int w) {
    return {static_cast<float>(w) - 472.0f, 36.0f, static_cast<float>(w) - 430.0f, 70.0f};
}

Rect lyricsFullscreenResetRect(int w) {
    return {static_cast<float>(w) - 524.0f, 36.0f, static_cast<float>(w) - 476.0f, 70.0f};
}

Rect lyricsFullscreenMinusRect(int w) {
    return {static_cast<float>(w) - 570.0f, 36.0f, static_cast<float>(w) - 528.0f, 70.0f};
}

Rect lyricsFullscreenToggleRect(int h) {
    return {28.0f, static_cast<float>(h) - 60.0f, 108.0f, static_cast<float>(h) - 24.0f};
}

Rect lyricsFullscreenSeekRect(int w, int h) {
    return {124.0f, static_cast<float>(h) - 50.0f, static_cast<float>(w) - 120.0f, static_cast<float>(h) - 32.0f};
}

Rect lyricsFullscreenLineRect(int w, int h, std::size_t slot, std::size_t visibleCount) {
    const float topBase = 112.0f;
    const float availH = (std::max)(220.0f, static_cast<float>(h) - 196.0f);
    const float stride = availH / static_cast<float>((std::max<std::size_t>)(1, visibleCount));
    const float top = topBase + static_cast<float>(slot) * stride;
    return {56.0f, top, static_cast<float>(w) - 56.0f, top + stride};
}

std::wstring formatLyricsOffsetShort(int ms) {
    if (ms == 0) return L"0s";
    const int absMs = std::abs(ms);
    wchar_t buf[32]{};
    if (absMs % 1000 == 0) {
        std::swprintf(buf, std::size(buf), L"%s%ds", ms > 0 ? L"+" : L"-", absMs / 1000);
    } else if (absMs % 10 == 0) {
        std::swprintf(buf, std::size(buf), L"%s%.2fs", ms > 0 ? L"+" : L"-", static_cast<double>(absMs) / 1000.0);
    } else {
        std::swprintf(buf, std::size(buf), L"%s%dms", ms > 0 ? L"+" : L"-", absMs);
    }
    return buf;
}

std::wstring lyricsSourceUpperBadge(std::string_view source) {
    if (source == ot::lyrics::kSourceBetterLyrics) return L"BETTER LYRICS";
    if (source == ot::lyrics::kSourceApple) return L"APPLE MUSIC";
    if (source == ot::lyrics::kSourceSpotify) return L"SPOTIFY";
    if (source == ot::lyrics::kSourceKugou) return L"KUGOU";
    if (source == ot::lyrics::kSourceNetease) return L"NETEASE";
    if (source == ot::lyrics::kSourceFile) return L".LRC FILE";
    if (source == ot::lyrics::kSourceTag) return L"EMBEDDED TAG";
    if (source == ot::lyrics::kSourceLrclib) return L"LRCLIB";
    return source.empty() ? L"LYRICS" : ot::core::toWide(source);
}

void paintRichLyricLine(ot::gfx::Renderer& r, const Rect& bounds, const ot::lyrics::RichLyrics& doc,
                        std::size_t index, int64_t adjustedPosMs, bool showRomanize, bool smooth,
                        const ot::gfx::Theme& theme, float fontSize, bool active) {
    if (index >= doc.lines.size()) return;
    const auto& line = doc.lines[index];
    const TextAlign align = line.voice == ot::lyrics::LyricsVoice::Two ? TextAlign::Right : TextAlign::Center;
    const bool hasRom = showRomanize && !line.romanized.empty();
    const bool hasBg = !line.bgText.empty();
    const float extraRowsHeight = (hasRom ? (fontSize * 0.62f + 6.0f) : 0.0f) +
                                  (hasBg ? (fontSize * 0.68f + 6.0f) : 0.0f);
    const Rect mainRect{bounds.left, bounds.top, bounds.right,
                        (std::max)(bounds.top + fontSize + 8.0f, bounds.bottom - extraRowsHeight)};

    if (active) {
        const float sweep = ot::lyrics::karaokeCharProgress(doc, index, adjustedPosMs, smooth);
        r.drawKaraokeLine(line.text, mainRect, fontSize, theme.accent, theme.fgPrimary.withAlpha(0.58f),
                          sweep, align, true, true);
    } else {
        const bool past = doc.synced && line.timeMs >= 0 && line.timeMs < adjustedPosMs;
        r.drawText(line.text, mainRect, fontSize * 0.86f,
                   theme.fgSecondary.withAlpha(past ? 0.34f : 0.50f), align, false, true);
    }

    float subTop = mainRect.bottom + 2.0f;
    if (hasBg && subTop + 14.0f <= bounds.bottom) {
        r.drawText(L"(" + line.bgText + L")",
                   {bounds.left, subTop, bounds.right, (std::min)(bounds.bottom, subTop + fontSize * 0.68f + 4.0f)},
                   (std::max)(10.5f, fontSize * 0.56f),
                   active ? theme.fgSecondary.withAlpha(0.85f) : theme.fgTertiary.withAlpha(0.65f),
                   align, false, false);
        subTop += fontSize * 0.68f + 4.0f;
    }
    if (hasRom && subTop + 13.0f <= bounds.bottom) {
        r.drawText(line.romanized,
                   {bounds.left, subTop, bounds.right, bounds.bottom},
                   (std::max)(10.5f, fontSize * 0.52f),
                   active ? theme.accent.withAlpha(0.85f) : theme.fgTertiary.withAlpha(0.75f),
                   align, false, false);
    }
}

Rect videoPickerPanelRect(int windowWidth, int windowHeight) {
    const float w = (std::min)(540.0f, (std::max)(340.0f, static_cast<float>(windowWidth) - 64.0f));
    const float h = (std::min)(460.0f, (std::max)(300.0f, static_cast<float>(windowHeight) - 72.0f));
    const float left = (static_cast<float>(windowWidth) - w) * 0.5f;
    const float top = (static_cast<float>(windowHeight) - h) * 0.5f;
    return {left, top, left + w, top + h};
}

Rect videoPickerRowRect(const Rect& panel, int index) {
    const float top = panel.top + 86.0f + static_cast<float>(index) * 58.0f;
    return {panel.left + 20.0f, top, panel.right - 20.0f, top + 50.0f};
}

Rect videoPickerOriginalRect(const Rect& panel) {
    return {panel.left + 20.0f, panel.bottom - 52.0f, panel.left + 168.0f, panel.bottom - 18.0f};
}

Rect videoPickerDisableRect(const Rect& panel) {
    return {panel.left + 178.0f, panel.bottom - 52.0f, panel.left + 322.0f, panel.bottom - 18.0f};
}

Rect videoPickerCloseRect(const Rect& panel) {
    return {panel.right - 110.0f, panel.bottom - 52.0f, panel.right - 20.0f, panel.bottom - 18.0f};
}







constexpr std::size_t kLyricsVisibleLines = 6;
constexpr float kLyricsLineTop = 280.0f;
constexpr float kLyricsLineStride = 54.0f;

std::size_t lyricsFirstVisibleIndex(const ShellState& state) {
    const std::size_t count = state.lyricsEditor.lines().size();
    if (count <= kLyricsVisibleLines || state.lyricsSelectedLine < kLyricsVisibleLines) return 0;
    return std::min(state.lyricsSelectedLine - kLyricsVisibleLines + 1, count - kLyricsVisibleLines);
}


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

void setLyricsStep(ShellState& state, std::size_t step) {
    step = std::min<std::size_t>(step, 2);
    while (static_cast<std::size_t>(state.lyricsEditor.step()) < step) state.lyricsEditor.advanceStep();
    while (static_cast<std::size_t>(state.lyricsEditor.step()) > step) state.lyricsEditor.backStep();
    state.lyricsTextFocused = false;
}

bool applyLyricsText(ShellState& state) {
    const auto& current = state.lyricsEditor.lines();
    if (state.lyricsTextEntry.empty() && state.lyricsSelectedLine >= current.size()) return false;
    if (current.size() >= ot::lyrics::SyncEditor::kMaxAlignmentLines &&
        state.lyricsSelectedLine >= current.size() && !state.lyricsTextEntry.empty()) return false;
    std::vector<std::wstring> updated;
    updated.reserve(current.size() + (state.lyricsSelectedLine >= current.size() && !state.lyricsTextEntry.empty() ? 1u : 0u));
    for (std::size_t index = 0; index < current.size(); ++index)
        if (index != state.lyricsSelectedLine) updated.push_back(current[index].text);
        else if (!state.lyricsTextEntry.empty()) updated.push_back(state.lyricsTextEntry);
    if (state.lyricsSelectedLine >= current.size() && !state.lyricsTextEntry.empty())
        updated.push_back(state.lyricsTextEntry);
    bool changed = updated.size() != current.size();
    for (std::size_t index = 0; !changed && index < current.size(); ++index)
        changed = updated[index] != current[index].text;
    if (changed && !state.lyricsEditor.alignEditedText(updated)) return false;
    if (changed) {
        state.lyricsDirty = true;
        state.lyricsStatus = state.lyricsTextEntry.empty() ? L"Removed a lyric line. Save to update the sidecar."
                                                           : L"Edited lyrics. Save to update the local sidecar.";
        state.lyricsSelectedLine = state.lyricsEditor.lines().empty()
                                       ? 0
                                       : std::min(state.lyricsSelectedLine, state.lyricsEditor.lines().size() - 1);
        state.lyricsTextEntry = state.lyricsEditor.lines().empty()
                                    ? std::wstring{}
                                    : state.lyricsEditor.lines()[state.lyricsSelectedLine].text;
        state.lyricsHasFirstAnchor = false;
        state.lyricsHasSecondAnchor = false;
    }
    state.lyricsTextFocused = false;
    return true;
}

bool appendLyricsText(ShellState& state) {
    if (state.lyricsTextEntry.empty() ||
        state.lyricsEditor.lines().size() >= ot::lyrics::SyncEditor::kMaxAlignmentLines) return false;
    std::vector<std::wstring> updated;
    updated.reserve(state.lyricsEditor.lines().size() + 1);
    for (const auto& line : state.lyricsEditor.lines()) updated.push_back(line.text);
    updated.push_back(state.lyricsTextEntry);
    if (!state.lyricsEditor.alignEditedText(updated)) return false;
    state.lyricsSelectedLine = state.lyricsEditor.lines().size() - 1;
    state.lyricsTextEntry.clear();
    state.lyricsTextFocused = false;
    state.lyricsDirty = true;
    state.lyricsStatus = L"Added a lyric line. Save to update the local sidecar.";
    state.lyricsHasFirstAnchor = false;
    state.lyricsHasSecondAnchor = false;
    return true;
}

void selectLyricsLine(ShellState& state, std::size_t index, bool shiftPressed) {
    const auto& lines = state.lyricsEditor.lines();
    if (index >= lines.size()) return;
    state.lyricsSelectedLine = index;
    state.lyricsTextEntry = lines[index].text;
    state.lyricsTextFocused = false;
    if (shiftPressed) {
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

bool playerBarVideoVisible(const ShellState& state) {
    return state.playbackActive || state.videoModeActive;
}

float playerBarTop(const ShellState& state) {
    const float width = static_cast<float>(state.windowWidth);
    return static_cast<float>(state.windowHeight) - PlayerBarLayout::height(width) -
        (width < SidebarLayout::compactBreakpoint ? SidebarLayout::compactNavHeight : 0.0f);
}

PlayerBarLayout narrowPlayerBar(const ShellState& state) {
    return {static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)};
}

bool playerBarSleepVisible(const ShellState& state) {
    return !PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)) && state.windowWidth >= 1024;
}

float playerBarSleepWidth(const ShellState& state) {
    if (!playerBarSleepVisible(state)) return 0.0f;
    return state.sleepTimerActive ? 64.0f : 32.0f;
}

bool playerBarSpeedVisible(const ShellState& state) {
    return state.playbackActive && !state.playbackIsRadio && state.windowWidth >= 1024;
}

float playerBarSpeedWidth(const ShellState& state) {
    return playerBarSpeedVisible(state) ? 44.0f : 0.0f;
}

bool playerBarCodecVisible(const ShellState& state) {
    return state.playbackActive && !state.audioBadgeText.empty() && state.windowWidth >= 1180;
}

float playerBarCodecWidth(const ShellState& state) {
    if (!playerBarCodecVisible(state)) return 0.0f;
    return state.audioBadgeText.size() > 7 ? 74.0f : 48.0f;
}

float playerBarRightClusterWidth(const ShellState& state) {
    const float base = playerBarVideoVisible(state) ? 436.0f : 400.0f;
    return base + (playerBarSleepVisible(state) ? (playerBarSleepWidth(state) + 4.0f) : 0.0f) +
           (playerBarSpeedVisible(state) ? (playerBarSpeedWidth(state) + 4.0f) : 0.0f) +
           (playerBarCodecVisible(state) ? (playerBarCodecWidth(state) + 6.0f) : 0.0f);
}

float playerBarCenterX(const ShellState& state) {
    const float width = static_cast<float>(state.windowWidth);
    if (PlayerBarLayout::narrow(width)) {
        const auto play = narrowPlayerBar(state).play;
        return (play.left + play.right) * 0.5f;
    }
    const float rightStart = width - 20.0f - playerBarRightClusterWidth(state);
    const float leftSafe = 320.0f;
    const float maxCenter = rightStart - 196.0f;
    const float ideal = std::round(width * 0.5f);
    if (ideal <= maxCenter && ideal >= leftSafe) return ideal;
    const float flexibleWidth = (std::max)(0.0f, width - 40.0f - playerBarRightClusterWidth(state));
    return 20.0f + flexibleWidth * (13.0f / 18.0f);
}

float playerBarSeekHalfWidth(const ShellState& state) {
    const float width = static_cast<float>(state.windowWidth);
    const float rightStart = width - 20.0f - playerBarRightClusterWidth(state);
    const float cx = playerBarCenterX(state);
    const float room = (std::min)(cx - 260.0f, rightStart - 20.0f - cx);
    const float seekGridWidth = (std::min)(560.0f, (std::max)(240.0f, room * 2.0f));
    return (std::max)(0.0f, (seekGridWidth - 104.0f) * 0.5f);
}

Rect playerBarSeekRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).seek;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    const float halfWidth = playerBarSeekHalfWidth(state);
    return {centerX - halfWidth, top + 63.0f, centerX + halfWidth, top + 79.0f};
}

Rect playerBarToggleRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).play;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX - 24.0f, top + 9.0f, centerX + 24.0f, top + 57.0f};
}

Rect playerBarShuffleRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).shuffle;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX - 116.0f, top + 15.0f, centerX - 80.0f, top + 51.0f};
}

Rect playerBarPreviousRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).previous;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX - 70.0f, top + 15.0f, centerX - 34.0f, top + 51.0f};
}

Rect playerBarNextRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).next;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX + 34.0f, top + 15.0f, centerX + 70.0f, top + 51.0f};
}

Rect playerBarRepeatRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).repeat;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX + 80.0f, top + 15.0f, centerX + 116.0f, top + 51.0f};
}

float playerBarLeftClusterLimit(const ShellState& state) {
    const float flexibleWidth =
        (std::max)(0.0f, static_cast<float>(state.windowWidth) - 40.0f - playerBarRightClusterWidth(state));
    return (std::min)(352.0f, (std::max)(150.0f, 20.0f + flexibleWidth * (4.0f / 9.0f) - 10.0f));
}

Rect playerBarLikeRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).like;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float limit = playerBarLeftClusterLimit(state);
    return {limit - 32.0f, top + 28.0f, limit, top + 60.0f};
}

Rect playerBarTrackRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).track;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float limit = playerBarLeftClusterLimit(state);
    return {20.0f, top + 16.0f, (std::max)(92.0f, limit - 40.0f), top + 72.0f};
}

Rect playerBarExpandRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).expand;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 52.0f, top + 28.0f, w - 20.0f, top + 60.0f};
}

Rect playerBarMiniPlayerRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).mini;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 88.0f, top + 28.0f, w - 56.0f, top + 60.0f};
}

Rect playerBarVolumeRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).volume;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 236.0f, top + 28.0f, w - 96.0f, top + 60.0f};
}

Rect playerBarVisualizerRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth))) return {};
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 276.0f, top + 28.0f, w - 244.0f, top + 60.0f};
}

Rect playerBarQueueRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).queue;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 312.0f, top + 28.0f, w - 280.0f, top + 60.0f};
}

std::string dropTargetAtWindowPointImpl(const ShellState& state, float x, float y) {
    const Rect queueBtn = playerBarQueueRect(state);
    if (queueBtn.contains(x, y)) return "queue";
    if (state.queueDrawerOpen) {
        const auto qLayout = detail::queuePanelLayout(state);
        if (qLayout.panel.contains(x, y)) return "queue";
    }
    if (state.windowWidth >= 600) {
        const SidebarGeometry g(state);
        const Rect viewport = g.viewport();
        if (viewport.contains(x, y)) {
            auto screen = [&](Rect r) {
                return Rect{r.left, r.top - state.sidebarScrollOffset, r.right, r.bottom - state.sidebarScrollOffset};
            };
            if (screen(g.liked()).contains(x, y)) return "liked";
            for (std::size_t i = 0; i < state.localPlaylists.size(); ++i) {
                if (screen(g.playlist(i)).contains(x, y)) return state.localPlaylists[i].id;
            }
        }
    }
    return {};
}

Rect playerBarLyricsRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).lyrics;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 348.0f, top + 28.0f, w - 316.0f, top + 60.0f};
}

Rect playerBarVideoRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth))) return {};
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 384.0f, top + 28.0f, w - 352.0f, top + 60.0f};
}

Rect playerBarCastRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)))
        return PlayerBarLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).cast;
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    const float shift = playerBarVideoVisible(state) ? 36.0f : 0.0f;
    return {w - 384.0f - shift, top + 28.0f, w - 352.0f - shift, top + 60.0f};
}

Rect playerBarSocialRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth))) return {};
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    const float shift = playerBarVideoVisible(state) ? 36.0f : 0.0f;
    return {w - 420.0f - shift, top + 28.0f, w - 388.0f - shift, top + 60.0f};
}

Rect playerBarSleepRect(const ShellState& state) {
    if (!playerBarSleepVisible(state)) return {};
    const Rect social = playerBarSocialRect(state);
    const float sw = playerBarSleepWidth(state);
    return {social.left - 4.0f - sw, social.top, social.left - 4.0f, social.bottom};
}

Rect playerBarSpeedRect(const ShellState& state) {
    if (PlayerBarLayout::narrow(static_cast<float>(state.windowWidth)) || !playerBarSpeedVisible(state)) return {};
    const Rect sleep = playerBarSleepRect(state);
    const float spw = playerBarSpeedWidth(state);
    return {sleep.left - 4.0f - spw, sleep.top + 3.0f, sleep.left - 4.0f, sleep.bottom - 3.0f};
}

Rect playerBarCodecRectImpl(const ShellState& state) {
    if (!playerBarCodecVisible(state)) return {};
    const Rect anchor = playerBarSpeedRect(state).width() > 0.0f ? playerBarSpeedRect(state) : playerBarSleepRect(state);
    const float cw = playerBarCodecWidth(state);
    return {anchor.left - 6.0f - cw, anchor.top, anchor.left - 6.0f, anchor.bottom};
}

Rect castPickerPanelRect(int windowWidth, int windowHeight) {
    const float w = static_cast<float>(windowWidth);
    const float h = static_cast<float>(windowHeight);
    const float pw = (std::min)(500.0f, (std::max)(340.0f, w - 80.0f));
    const float ph = (std::min)(470.0f, (std::max)(320.0f, h - 80.0f));
    const float left = (w - pw) * 0.5f;
    const float top = (h - ph) * 0.5f;
    return {left, top, left + pw, top + ph};
}

Rect castPickerScanRect(const Rect& panel) {
    return {panel.right - 202.0f, panel.top + 18.0f, panel.right - 98.0f, panel.top + 48.0f};
}

Rect castPickerCloseRect(const Rect& panel) {
    return {panel.right - 90.0f, panel.top + 18.0f, panel.right - 18.0f, panel.top + 48.0f};
}

Rect castPickerDeviceRowRect(const Rect& panel, int idx) {
    const float top = panel.top + 88.0f + static_cast<float>(idx) * 64.0f;
    return {panel.left + 18.0f, top, panel.right - 18.0f, top + 56.0f};
}

Rect castPickerPlayPauseRect(const Rect& panel) {
    return {panel.left + 18.0f, panel.bottom - 52.0f, panel.left + 108.0f, panel.bottom - 18.0f};
}

Rect castPickerVolDownRect(const Rect& panel) {
    return {panel.left + 116.0f, panel.bottom - 52.0f, panel.left + 178.0f, panel.bottom - 18.0f};
}

Rect castPickerVolUpRect(const Rect& panel) {
    return {panel.left + 186.0f, panel.bottom - 52.0f, panel.left + 248.0f, panel.bottom - 18.0f};
}

Rect castPickerDisconnectRect(const Rect& panel) {
    return {panel.right - 122.0f, panel.bottom - 52.0f, panel.right - 18.0f, panel.bottom - 18.0f};
}







const std::vector<ShellState::PodcastShowUiState>& visiblePodcastShows(const ShellState& state) {
    return state.podcastTab == 1 ? state.podcastDiscoverShows : state.podcastShows;
}



Rect podcastEpisodesViewport(const ShellState& state, const Rect& content) {
    const float top = content.top + 158.0f;
    const float reserveChapters = state.expandedChaptersEpisodeId.empty() ? 0.0f : 142.0f;
    const float bottom = (std::max)(top + 92.0f, content.bottom - reserveChapters);
    return {content.left + 294.0f, top, content.right, bottom};
}









Rect socialRightPanelRect(const Rect& content) {
    const float split = content.left + (content.width() - 18.0f) * 0.48f;
    return {split + 18.0f, content.top + 66.0f, content.right, content.bottom};
}










bool socialCompactRightPanel(const Rect& rightPanel) { return rightPanel.width() < 440.0f; }








Rect blendTracksViewport(const Rect& rightPanel) {
    const float yShift = socialCompactRightPanel(rightPanel) ? 44.0f : 0.0f;
    return {rightPanel.left + 16.0f, rightPanel.top + 190.0f + yShift, rightPanel.right - 10.0f, rightPanel.bottom - 14.0f};
}


const ShellState::BlendRecordUiState* activeBlendRecord(const ShellState& state) {
    if (state.blendRecords.empty()) return nullptr;
    for (const auto& b : state.blendRecords) {
        if (b.id == state.selectedBlendId) return &b;
    }
    return &state.blendRecords.front();
}

QueuePanelLayout queuePanelLayout(const ShellState& s) {
    return {static_cast<float>(s.windowWidth), static_cast<float>(s.windowHeight), s.route == Route::NowPlaying};
}
int queueCurrentIndex(const ShellState& s) {
    if (!s.playbackActive && !s.playbackConnecting) return -1;
    for (int i = 0; i < static_cast<int>(s.queueRows.size()); ++i)
        if (s.queueRows[static_cast<std::size_t>(i)].current) return i;
    return -1;
}
int queueFirstUpcoming(const ShellState& s) { return queueCurrentIndex(s) + 1; }
Rect queueDrawerPanelRect(const ShellState& s) { return queuePanelLayout(s).panel; }
Rect queueDrawerCloseRect(const Rect& p) { return {p.right - 48, p.top + 12, p.right - 16, p.top + 44}; }
Rect queueDrawerHistoryRect(const Rect& p) { return {p.right - 112, p.top + 12, p.right - 54, p.top + 44}; }
Rect queueDrawerAddButtonRect(const Rect& p) { return {p.right - 60, p.top + 52, p.right - 16, p.top + 80}; }
Rect queueDrawerTabRect(const Rect& p, std::size_t index) {
    const float x = p.left + 16 + static_cast<float>(index) * 80;
    return {x, p.top + 52, x + 76, p.top + 80};
}
Rect queueDrawerSmartOrderRect(const Rect& p) { return {p.left + 16, p.top + 86, p.left + 122, p.top + 114}; }
Rect queueDrawerClearRect(const Rect& p) { return {p.left + 128, p.top + 86, p.left + 190, p.top + 114}; }
Rect queueDrawerNowRect(const Rect& p) { return {p.left + 12, p.top + 132, p.right - 12, p.top + 188}; }
Rect queueDrawerRowUpRect(const Rect& r) { return {r.right - 88, r.top + 12, r.right - 62, r.bottom - 12}; }
Rect queueDrawerRowDownRect(const Rect& r) { return {r.right - 60, r.top + 12, r.right - 34, r.bottom - 12}; }
Rect queueDrawerRowRemoveRect(const Rect& r) { return {r.right - 32, r.top + 12, r.right - 6, r.bottom - 12}; }

void paintLikeButton(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, bool inPlayerBar) {
    const float cx = (bounds.left + bounds.right) * 0.5f;
    const float cy = (bounds.top + bounds.bottom) * 0.5f;
    const bool saved = s.playbackIsRadio ? s.radioCurrentFavorite : s.currentTrackLiked;
    const ot::ui::HeartPop& pop = inPlayerBar ? g_heartPlayerBar : g_heartNowPlaying;
    const float iconSize = inPlayerBar ? 15.0f : 18.0f;
    const float half = iconSize * 0.5f;
    const Rect iconBox{cx - half, cy - half, cx + half, cy + half};
    if (pop.running()) ot::ui::frame::requestNext();
    pop.draw(r, iconBox, saved, L"icons/16/heart.svg", L"icons/16/heart-filled.svg", s.theme.fgSecondary,
             s.theme.accent);
}

PageHostLayout pageHostLayout(const ShellState& state) {
    const SidebarLayout layout = sidebarLayout(state);
    const float width = static_cast<float>(state.windowWidth);
    if (state.route == Route::NowPlaying) {
        const NowPlayingLayout full(width, static_cast<float>(state.windowHeight));
        PageHostLayout result(width, static_cast<float>(state.windowHeight), 0, false);
        result.host = result.content = full.host;
        return result;
    }
    const bool dock = state.route != Route::NowPlaying && QueuePanelLayout::docked(width, layout.width, state.queueDrawerOpen);
    return {width, static_cast<float>(state.windowHeight), layout.width, layout.compact,
            dock ? QueuePanelLayout::width : 0.0f};
}

Rect shellPageHostRect(const ShellState& state) { return pageHostLayout(state).host; }
Rect shellContentRect(const ShellState& state) { return pageHostLayout(state).content; }

struct ScrollMetrics {
    Rect viewport;
    Rect track;
    Rect thumb;
    Rect hitBounds;
    float rowHeight = 0.0f;
    float rowGap = 0.0f;
    float contentHeight = 0.0f;
    float maxOffset = 0.0f;
    int itemCount = 0;
    bool scrollable() const { return viewport.height() > 1.0f && maxOffset > 0.5f; }
};

struct VisibleRows {
    int first = 0;
    int count = 0;
};

constexpr std::size_t scrollIndex(ScrollSurface surface) {
    return static_cast<std::size_t>(surface);
}

struct LibraryUnifiedTrack {
    std::string id;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring coverSource;
    std::wstring localPath;
    int64_t durationMs = 0;
    double bpm = 0.0;
    std::wstring camelotKey;
    std::wstring musicalKey;
    int playCount = 0;

    bool isLocal() const { return !localPath.empty(); }
};

struct LibraryGroupSummary {
    std::wstring name;
    std::wstring subtitle;
    std::wstring coverSource;
    int trackCount = 0;
};

std::vector<LibraryUnifiedTrack> buildLibraryTracks(const ShellState& state) {
    std::vector<LibraryUnifiedTrack> rows;
    rows.reserve(state.likedTracks.size() + state.libraryHistory.size());
    for (const auto& t : state.likedTracks) {
        if (!libraryFilterMatches(state, t.title, t.artist, t.album)) continue;
        rows.push_back({t.id, t.title, t.artist, t.album, t.coverSource, t.localPath, t.durationMs,
                        t.bpm, t.camelotKey, t.musicalKey, t.playCount});
    }
    for (const auto& h : state.libraryHistory) {
        if (!libraryFilterMatches(state, h.track, h.artist, h.album)) continue;
        const bool exists = std::any_of(rows.begin(), rows.end(), [&](const LibraryUnifiedTrack& existing) {
            return existing.title == h.track && existing.artist == h.artist;
        });
        if (exists) continue;
        rows.push_back({h.id, h.track, h.artist, h.album, h.coverSource, h.localPath, h.durationMs,
                        h.bpm, h.camelotKey, h.musicalKey, h.playCount});
    }
    return rows;
}

std::vector<LibraryGroupSummary> buildLibraryGroups(const ShellState& state, bool byAlbum) {
    std::vector<LibraryGroupSummary> groups;
    auto pushTrack = [&](const std::wstring& key, const std::wstring& secondary, const std::wstring& cover) {
        if (!libraryFilterMatches(state, key, secondary)) return;
        const std::wstring groupName = key.empty() ? (byAlbum ? L"Unknown Album" : L"Unknown Artist") : key;
        auto found = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.name == groupName; });
        if (found == groups.end()) {
            groups.push_back({groupName, secondary, cover, 1});
        } else {
            ++found->trackCount;
            if (found->coverSource.empty() && !cover.empty()) found->coverSource = cover;
        }
    };
    for (const auto& t : state.likedTracks) {
        pushTrack(byAlbum ? t.album : t.artist, byAlbum ? t.artist : t.album, t.coverSource);
    }
    for (const auto& h : state.libraryHistory) {
        pushTrack(byAlbum ? h.album : h.artist, byAlbum ? h.artist : h.album, h.coverSource);
    }
    std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](wchar_t c1, wchar_t c2) { return std::towlower(c1) < std::towlower(c2); });
    });
    return groups;
}

constexpr std::size_t kLikedPlaylistEntry = (std::numeric_limits<std::size_t>::max)();

std::vector<std::size_t> libraryPlaylistEntries(const ShellState& state) {
    std::vector<std::size_t> entries;
    if (libraryFilterMatches(state, L"Liked Songs", L"Liked Songs · Local"))
        entries.push_back(kLikedPlaylistEntry);
    for (std::size_t i = 0; i < state.localPlaylists.size(); ++i) {
        const auto& playlist = state.localPlaylists[i];
        if (libraryFilterMatches(state, playlist.name, playlist.description)) entries.push_back(i);
    }
    return entries;
}

struct LocalFileGroupSummary {
    std::wstring name;
    std::wstring subtitle;
    std::wstring coverSource;
    int trackCount = 0;
};

bool localFilesFilterMatches(const ShellState& state, std::wstring_view first,
                             std::wstring_view second = {}, std::wstring_view third = {}) {
    return state.localFilesFilter.empty() || containsInsensitive(first, state.localFilesFilter) ||
           containsInsensitive(second, state.localFilesFilter) || containsInsensitive(third, state.localFilesFilter);
}

bool equalInsensitive(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (std::towlower(left[i]) != std::towlower(right[i])) return false;
    return true;
}

std::wstring localPathKey(std::wstring path) {
    for (wchar_t& ch : path) {
        if (ch == L'/') ch = L'\\';
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (path.size() > 3 && !path.empty() && path.back() == L'\\') path.pop_back();
    return path;
}

std::wstring localTrackParent(const LocalFileTrackState& track) {
    return std::filesystem::path(track.path).parent_path().wstring();
}

std::vector<LocalFileGroupSummary> buildLocalFileGroups(const ShellState& state, bool byAlbum) {
    std::vector<LocalFileGroupSummary> groups;
    for (const auto& track : state.localFileTracks) {
        if (!localFilesFilterMatches(state, track.title, track.artist, track.album)) continue;
        const std::wstring name = (byAlbum ? track.album : track.artist).empty()
                                      ? (byAlbum ? L"Unknown Album" : L"Unknown Artist")
                                      : (byAlbum ? track.album : track.artist);
        auto found = std::find_if(groups.begin(), groups.end(), [&](const auto& item) {
            return equalInsensitive(item.name, name);
        });
        if (found == groups.end()) {
            groups.push_back({name, byAlbum ? track.artist : track.album, track.coverSource, 1});
        } else {
            ++found->trackCount;
            if (found->coverSource.empty() && !track.coverSource.empty()) found->coverSource = track.coverSource;
        }
    }
    std::stable_sort(groups.begin(), groups.end(), [](const auto& left, const auto& right) {
        return std::lexicographical_compare(left.name.begin(), left.name.end(), right.name.begin(), right.name.end(),
            [](wchar_t a, wchar_t b) { return std::towlower(a) < std::towlower(b); });
    });
    return groups;
}

std::vector<std::wstring> localFileChildFolders(const ShellState& state) {
    if (state.localFilesCurrentFolder.empty()) return state.localFilesFolders;
    const std::wstring parent = localPathKey(state.localFilesCurrentFolder);
    std::vector<std::wstring> children;
    for (const auto& track : state.localFileTracks) {
        const std::wstring trackParent = localPathKey(localTrackParent(track));
        if (trackParent.size() <= parent.size() || trackParent.compare(0, parent.size(), parent) != 0 ||
            trackParent[parent.size()] != L'\\') continue;
        const std::wstring relative = trackParent.substr(parent.size() + 1);
        const std::size_t slash = relative.find(L'\\');
        const std::wstring name = relative.substr(0, slash);
        if (name.empty()) continue;
        const std::wstring path = (std::filesystem::path(state.localFilesCurrentFolder) / name).wstring();
        if (std::none_of(children.begin(), children.end(), [&](const auto& item) {
                return localPathKey(item) == localPathKey(path);
            })) children.push_back(path);
    }
    std::stable_sort(children.begin(), children.end(), [](const auto& left, const auto& right) {
        return std::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end(),
            [](wchar_t a, wchar_t b) { return std::towlower(a) < std::towlower(b); });
    });
    return children;
}

std::vector<std::size_t> visibleLocalFileTrackIndices(const ShellState& state) {
    std::vector<std::size_t> result;
    const std::wstring folder = localPathKey(state.localFilesCurrentFolder);
    for (std::size_t index = 0; index < state.localFileTracks.size(); ++index) {
        const auto& track = state.localFileTracks[index];
        if (!localFilesFilterMatches(state, track.title, track.artist, track.album)) continue;
        if (state.localFilesTab == LocalFilesTab::Folders) {
            if (folder.empty() || localPathKey(localTrackParent(track)) != folder) continue;
        }
        if (!state.localFilesSelectedGroup.empty()) {
            const std::wstring_view value = state.localFilesTab == LocalFilesTab::Albums
                                                ? std::wstring_view(track.album)
                                                : std::wstring_view(track.artist);
            if (!equalInsensitive(value, state.localFilesSelectedGroup)) continue;
        }
        result.push_back(index);
    }
    return result;
}

ScrollMetrics scrollMetrics(const ShellState& state, ScrollSurface surface) {
    const Rect content = shellContentRect(state);
    ScrollMetrics metrics;
    switch (surface) {
        case ScrollSurface::Home:
            metrics.viewport = {content.left, content.top + 92.0f, content.right, content.bottom};
            metrics.contentHeight = homeContentHeight(state, content);
            break;
        case ScrollSurface::Search: {
            metrics.viewport = {content.left, content.top + searchRowsTop(content), content.right, content.bottom};
            if (state.searchMoodPageActive) {
                if (state.searchMoodLoading && state.searchMoodShelves.empty()) {
                    metrics.contentHeight = 370.0f;
                } else if (!state.searchMoodShelves.empty()) {
                    const float lastShelfEnd = searchMoodShelfTitleTop(content, state.searchMoodShelves.size() - 1) +
                                               41.0f + kHomeMediaCardHeight;
                    metrics.contentHeight = (std::max)(0.0f, lastShelfEnd - metrics.viewport.top + 24.0f);
                } else if (!state.searchMoodError.empty()) {
                    metrics.contentHeight = 190.0f;
                } else {
                    metrics.contentHeight = 170.0f;
                }
            } else if (state.query.empty()) {
                const int columns = searchMoodColumnCount(content);
                const std::size_t moodCount = (!state.searchMoodsLoaded || state.searchMoodsLoading) &&
                                                      state.searchMoods.empty()
                                                  ? 8u : state.searchMoods.size();
                const std::size_t rows = (moodCount + static_cast<std::size_t>(columns) - 1) /
                                         static_cast<std::size_t>(columns);
                float end = state.recentSearches.empty()
                                ? searchMoodsHeadingTop(content, state) + 24.0f
                                : searchMoodsHeadingTop(content, state) + 24.0f;
                if (moodCount > 0) end = searchMoodTilesTop(content, state) + static_cast<float>(rows) * 68.0f;
                if (!state.searchMoodsError.empty()) end = searchMoodRetryRect(content, state).bottom + 8.0f;
                metrics.contentHeight = (std::max)(0.0f, end - metrics.viewport.top + 24.0f);
            } else {
                metrics.rowHeight = kSearchRowHeight;
                metrics.rowGap = kSearchRowGap;
                const auto vis = visibleSearchIndices(state);
                metrics.itemCount = state.searchInProgress
                                        ? 0
                                        : static_cast<int>(vis.size() + (state.searchHasMore ? 1 : 0));
            }
            break;
        }
        case ScrollSurface::Library: {
            const float itemsTop = libraryItemsTop(state.libraryTab);
            metrics.viewport = {content.left, content.top + itemsTop, content.right, content.bottom};
            if (state.libraryTab == LibraryTab::Playlists) {
                const auto playlistEntries = libraryPlaylistEntries(state);
                const int collectionCount = static_cast<int>(playlistEntries.size());
                const float ruleTop = libraryRulePlaylistsTop(content, static_cast<std::size_t>(collectionCount));
                const std::size_t ruleRows = (std::max)(1u, static_cast<unsigned>((state.smartRuleLists.size() + 3) / 4));
                const int columns = libraryPlaylistColumns(content);
                const std::size_t collectionRows = (static_cast<std::size_t>(collectionCount) +
                    static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns);
                const bool compact = !state.libraryFilter.empty();
                const float collectionTop = content.top + 258.0f + (compact ? 0.0f : 30.0f +
                    static_cast<float>(ruleRows) * 64.0f + 15.0f);
                const float ruleEnd = ruleTop + 34.0f + static_cast<float>(ruleRows) * 64.0f;
                const float collectionEnd = collectionTop + static_cast<float>(collectionRows) *
                    (kLibraryPlaylistCardHeight + kLibraryPlaylistRowGap);
                const float contentHeight = (std::max)(0.0f,
                    ((compact ? collectionEnd : (std::max)(ruleEnd, collectionEnd)) - metrics.viewport.top));
                metrics.rowHeight = kLibraryPlaylistCardHeight;
                metrics.rowGap = kLibraryPlaylistRowGap;
                metrics.itemCount = collectionCount > 0 || !compact
                    ? (std::max)(1, static_cast<int>(std::ceil(contentHeight / (metrics.rowHeight + metrics.rowGap))))
                    : 0;
                break;
            }
            int count = static_cast<int>(libraryHistoryOrder(state).size());
            if (state.libraryTab == LibraryTab::History) {
                count = static_cast<int>(libraryHistoryOrder(state).size());
            }
            if (state.libraryTab == LibraryTab::Tracks) {
                count = static_cast<int>(buildLibraryTracks(state).size());
            } else if (state.libraryTab == LibraryTab::Albums) {
                count = static_cast<int>(buildLibraryGroups(state, true).size());
            } else if (state.libraryTab == LibraryTab::Artists) {
                count = static_cast<int>(buildLibraryGroups(state, false).size());
            }
            if (state.libraryViewMode == LibraryViewMode::Grid) {
                metrics.rowHeight = 132.0f;
                metrics.rowGap = 12.0f;
                metrics.itemCount = (count + 2) / 3;
            } else {
                metrics.rowHeight = 54.0f;
                metrics.rowGap = 8.0f;
                metrics.itemCount = count;
            }
            break;
        }
        case ScrollSurface::Album:
            metrics.viewport = {content.left, content.top + 310.0f, content.right, content.bottom};
            metrics.rowHeight = 52.0f;
            metrics.rowGap = 4.0f;
            metrics.itemCount = static_cast<int>(state.albumTracks.size());
            break;
        case ScrollSurface::LocalFiles: {
            metrics.viewport = {content.left, content.top + 250.0f, content.right, content.bottom};
            if (state.localFilesTab == LocalFilesTab::Albums || state.localFilesTab == LocalFilesTab::Artists) {
                const int count = state.localFilesSelectedGroup.empty()
                    ? static_cast<int>(buildLocalFileGroups(state, state.localFilesTab == LocalFilesTab::Albums).size())
                    : static_cast<int>(visibleLocalFileTrackIndices(state).size());
                metrics.rowHeight = state.localFilesSelectedGroup.empty() ? 136.0f : 54.0f;
                metrics.rowGap = state.localFilesSelectedGroup.empty() ? 12.0f : 8.0f;
                metrics.itemCount = state.localFilesSelectedGroup.empty() ? (count + 2) / 3 : count;
            } else {
                metrics.rowHeight = 54.0f;
                metrics.rowGap = 8.0f;
                metrics.itemCount = static_cast<int>(visibleLocalFileTrackIndices(state).size());
                if (state.localFilesTab == LocalFilesTab::Folders)
                    metrics.itemCount += static_cast<int>(localFileChildFolders(state).size());
            }
            break;
        }
        case ScrollSurface::Stats:
            metrics.viewport = {content.left, content.top + 162.0f, content.right, content.bottom};
            metrics.contentHeight = 540.0f;
            break;
        case ScrollSurface::NewReleases: {
            metrics.viewport = {content.left, content.top + 122.0f, content.right, content.bottom};
            metrics.rowHeight = 276.0f;
            metrics.rowGap = 18.0f;
            const int columns = newReleaseColumnCount(content);
            metrics.itemCount = static_cast<int>((state.newReleases.size() + static_cast<std::size_t>(columns) - 1) /
                                                 static_cast<std::size_t>(columns));
            break;
        }
        case ScrollSurface::Radio: {
            metrics.viewport = {content.left, radioGridTop(state, content), content.right, content.bottom};
            const auto& stations = state.radioTab == RadioTab::Favorites ? state.radioFavorites
                                   : state.radioTab == RadioTab::Recent ? state.radioRecent : state.radioStations;
            const int columns = (std::max)(1, static_cast<int>((content.width() + 12.0f) / 272.0f));
            metrics.rowHeight = 158.0f;
            metrics.rowGap = 12.0f;
            metrics.itemCount = static_cast<int>((stations.size() + static_cast<std::size_t>(columns) - 1) /
                                                 static_cast<std::size_t>(columns));
            break;
        }
        case ScrollSurface::LikedSongs:
            metrics.viewport = {content.left, content.top + 136.0f, content.right, content.bottom};
            metrics.rowHeight = 58.0f;
            metrics.rowGap = 8.0f;
            metrics.itemCount = static_cast<int>(visibleLikedTrackIndices(state).size());
            break;
        case ScrollSurface::Playlists:
            metrics.viewport = {content.left, content.top + 182.0f, content.right, content.bottom};
            metrics.rowHeight = 66.0f;
            metrics.rowGap = 8.0f;
            metrics.itemCount = state.selectedPlaylistId.empty() ? static_cast<int>(state.localPlaylists.size()) : 0;
            break;
        case ScrollSurface::PlaylistTracks: {
            metrics.viewport = {content.left, content.top + 270.0f, content.right, content.bottom};
            metrics.rowHeight = 54.0f;
            metrics.rowGap = 8.0f;
            const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                               [&](const auto& item) { return item.id == state.selectedPlaylistId; });
            metrics.itemCount = playlist == state.localPlaylists.end() ? 0 : static_cast<int>(playlist->tracks.size());
            break;
        }
        case ScrollSurface::Downloads:
            metrics.viewport = {content.left, content.top + kDownloadRowsTop, content.right, content.bottom};
            metrics.rowHeight = kDownloadRowHeight;
            metrics.rowGap = kDownloadRowGap;
            metrics.itemCount = static_cast<int>(state.downloads.size());
            break;
        case ScrollSurface::Settings:
            metrics.viewport = {content.left, content.top + 132.0f, content.right, content.bottom};
            metrics.contentHeight = settingsContentHeight(state);
            break;
        case ScrollSurface::Equalizer:
            metrics.viewport = shellPageHostRect(state);
            metrics.contentHeight = 1200.0f;
            break;
        case ScrollSurface::ThemeStudio:
            metrics.viewport = shellPageHostRect(state);
            metrics.contentHeight = 900.0f;
            break;
        case ScrollSurface::SyncStudio:
            metrics.viewport = shellPageHostRect(state);
            metrics.contentHeight = 720.0f + static_cast<float>(state.lyricsEditor.lines().size()) * 56.0f;
            break;
        case ScrollSurface::Queue: {
            metrics.viewport = queuePanelLayout(state).viewport;
            metrics.rowHeight = QueuePanelLayout::rowHeight;
            metrics.rowGap = 0;
            metrics.itemCount = state.queueHistoryView ? static_cast<int>(state.libraryHistory.size())
                : (std::max)(0, static_cast<int>(state.queueRows.size()) - queueFirstUpcoming(state));
            break;
        }
        case ScrollSurface::Podcasts:
            metrics.viewport = podcastEpisodesViewport(state, content);
            metrics.rowHeight = 92.0f;
            metrics.rowGap = 10.0f;
            metrics.itemCount = static_cast<int>(state.podcastEpisodes.size());
            break;
        case ScrollSurface::Social: {
            const Rect rightPanel = socialRightPanelRect(content);
            const auto* active = activeBlendRecord(state);
            metrics.viewport = blendTracksViewport(rightPanel);
            metrics.rowHeight = 50.0f;
            metrics.rowGap = 8.0f;
            metrics.itemCount = active ? static_cast<int>(active->rows.size()) : 0;
            break;
        }
        case ScrollSurface::Profile:
            metrics.viewport = shellPageHostRect(state);
            metrics.contentHeight = 250.0f +
                static_cast<float>((std::min<std::size_t>)(6, state.profilePlaylists.size())) * 92.0f;
            break;
        case ScrollSurface::Artist: {
            const Rect host = shellPageHostRect(state);
            const auto margins = PageMargins::forWidth(static_cast<float>(state.windowWidth));
            metrics.viewport = {host.left + margins.x,
                                (std::min)(host.bottom, host.top + margins.top + 52.0f),
                                host.right - margins.x,
                                (std::max)(host.top + margins.top + 52.0f, host.bottom - PageHostLayout::bottomMargin)};
            metrics.contentHeight = 380.0f + static_cast<float>((std::max<std::size_t>)(state.artistTopTracks.size(),
                state.artistLoading ? 5u : 0u)) * 56.0f +
                static_cast<float>(state.artistAlbums.size() + state.artistSingles.size()) * 224.0f +
                (state.artistBio.empty() ? 0.0f : 120.0f) +
                (state.artistSimilar.empty() ? 0.0f : 224.0f) +
                static_cast<float>(state.artistEvents.size()) * 48.0f;
            break;
        }
        case ScrollSurface::TrackInfo:
            metrics.viewport = shellPageHostRect(state);
            metrics.contentHeight = 220.0f + static_cast<float>((std::min<std::size_t>)(13, state.trackCredits.size())) * 72.0f +
                static_cast<float>((std::min<std::size_t>)(4, state.geniusFacts.size())) * 150.0f;
            break;
        case ScrollSurface::SmartLists:
        case ScrollSurface::StationMix:
            metrics.viewport = shellPageHostRect(state);
            metrics.contentHeight = 640.0f;
            break;
        case ScrollSurface::Count:
            return metrics;
    }
    if (surface != ScrollSurface::Queue && surface != ScrollSurface::Count) {
        const Rect host = shellPageHostRect(state);
        metrics.viewport.top = (std::clamp)(metrics.viewport.top, host.top, host.bottom);
        metrics.viewport.bottom = (std::clamp)(metrics.viewport.bottom, metrics.viewport.top, host.bottom);
    }
    if (metrics.itemCount > 0) {
        metrics.contentHeight = metrics.itemCount * (metrics.rowHeight + metrics.rowGap) - metrics.rowGap;
    }
    metrics.maxOffset = (std::max)(0.0f, metrics.contentHeight - (std::max)(0.0f, metrics.viewport.height()));
    if (metrics.scrollable()) {
        const float gutterLeft = (surface == ScrollSurface::Queue || surface == ScrollSurface::Social)
                                     ? metrics.viewport.right - 6.0f
                                     : metrics.viewport.right + 14.0f;
        metrics.track = {gutterLeft, metrics.viewport.top,
                         gutterLeft + 4.0f, metrics.viewport.bottom};
        const float thumbHeight = (std::min)(metrics.track.height(),
            (std::max)(26.0f, metrics.track.height() * metrics.track.height() / metrics.contentHeight));
        const float offset = std::clamp(state.scrolls[scrollIndex(surface)].offset, 0.0f, metrics.maxOffset);
        const float travel = (std::max)(0.0f, metrics.track.height() - thumbHeight);
        const float ratio = metrics.maxOffset > 0.0f ? offset / metrics.maxOffset : 0.0f;
        const float thumbTop = metrics.track.top + travel * ratio;
        metrics.thumb = {metrics.track.left - 2.0f, thumbTop, metrics.track.right + 2.0f, thumbTop + thumbHeight};
        metrics.hitBounds = {metrics.track.left - 10.0f, metrics.track.top,
                             metrics.track.right + 10.0f, metrics.track.bottom};
    }
    return metrics;
}

VisibleRows visibleRows(const ShellState& state, ScrollSurface surface) {
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    if (metrics.itemCount <= 0 || metrics.rowHeight <= 0.0f || metrics.viewport.height() <= 0.0f) return {};
    const float offset = std::clamp(state.scrolls[scrollIndex(surface)].offset, 0.0f, metrics.maxOffset);
    const float stride = metrics.rowHeight + metrics.rowGap;
    const int first = std::clamp(static_cast<int>(std::floor(offset / stride)), 0, metrics.itemCount - 1);
    const int end = std::clamp(static_cast<int>(std::ceil((offset + metrics.viewport.height()) / stride)),
                               first + 1, metrics.itemCount);
    return {first, end - first};
}

int visibleSearchResultCount(const Rect&, const ShellState& state) {
    return visibleRows(state, ScrollSurface::Search).count;
}

int firstVisibleSearchResult(const ShellState& state) {
    return visibleRows(state, ScrollSurface::Search).first;
}

int visibleDownloadCount(const Rect&, const ShellState& state) {
    return visibleRows(state, ScrollSurface::Downloads).count;
}

int firstVisibleDownload(const ShellState& state) {
    return visibleRows(state, ScrollSurface::Downloads).first;
}

ScrollSurface scrollSurfaceForRoute(const ShellState& state, Route route) {
    switch (route) {
        case Route::Home: return ScrollSurface::Home;
        case Route::Search: return ScrollSurface::Search;
        case Route::Library: return ScrollSurface::Library;
        case Route::Album: return ScrollSurface::Album;
        case Route::LocalFiles: return ScrollSurface::LocalFiles;
        case Route::Stats: return ScrollSurface::Stats;
        case Route::NewReleases: return ScrollSurface::NewReleases;
        case Route::Radio: return ScrollSurface::Radio;
        case Route::YearReview: return ScrollSurface::Count;
        case Route::Artist: return ScrollSurface::Artist;
        case Route::TrackInfo: return ScrollSurface::TrackInfo;
        case Route::SmartLists: return ScrollSurface::SmartLists;
        case Route::StationMix: return ScrollSurface::StationMix;
        case Route::LikedSongs: return ScrollSurface::LikedSongs;
        case Route::Playlists:
            return state.selectedPlaylistId.empty() ? ScrollSurface::Playlists : ScrollSurface::PlaylistTracks;
        case Route::Downloads: return ScrollSurface::Downloads;
        case Route::Settings: return ScrollSurface::Settings;
        case Route::Equalizer: return ScrollSurface::Equalizer;
        case Route::ThemeStudio: return ScrollSurface::ThemeStudio;
        case Route::SyncStudio: return ScrollSurface::SyncStudio;
        case Route::Podcasts: return ScrollSurface::Podcasts;
        case Route::Audiobooks: return ScrollSurface::Audiobooks;
        case Route::Social: return ScrollSurface::Social;
        case Route::Profile: return ScrollSurface::Profile;
        default: return ScrollSurface::Count;
    }
}

void setScrollTarget(ShellState& state, ScrollSurface surface, float target) {
    if (surface == ScrollSurface::Count) return;
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    auto& scroll = state.scrolls[scrollIndex(surface)];
    scroll.pendingRestore = -1.0f;
    const float clamped = std::clamp(target, 0.0f, metrics.maxOffset);
    const double nowMs = g_shellWindow ? ot::ui::frame::realNow() : static_cast<double>(state.animationTimeMs);
    scroll.physics.setBounds(0.0f, metrics.maxOffset, nowMs);
    if (state.reduceMotion || !ot::ui::motion::micro()) {
        scroll.physics.snap(clamped);
    } else {
        scroll.physics.glideTo(clamped, ScrollFeel::Glide, nowMs);
    }
    scroll.offset = scroll.physics.position();
    scroll.targetOffset = clamped;
    scroll.velocity = scroll.physics.velocity();
}

void setScrollOffset(ShellState& state, ScrollSurface surface, float offset) {
    if (surface == ScrollSurface::Count) return;
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    auto& scroll = state.scrolls[scrollIndex(surface)];
    scroll.pendingRestore = -1.0f;
    const float clamped = std::clamp(offset, 0.0f, metrics.maxOffset);
    const double nowMs = g_shellWindow ? ot::ui::frame::realNow() : static_cast<double>(state.animationTimeMs);
    scroll.physics.setBounds(0.0f, metrics.maxOffset, nowMs);
    scroll.physics.snap(clamped);
    scroll.offset = clamped;
    scroll.targetOffset = clamped;
    scroll.velocity = 0.0f;
}

void moveScrollThumb(ShellState& state, float y) {
    if (!state.scrollThumbDragging || state.scrollDragSurface == ScrollSurface::Count) return;
    const ScrollMetrics metrics = scrollMetrics(state, state.scrollDragSurface);
    const float travel = metrics.track.height() - metrics.thumb.height();
    if (travel <= 0.0f) {
        setScrollOffset(state, state.scrollDragSurface, 0.0f);
        return;
    }
    const float thumbTop = std::clamp(y - state.scrollDragGrabOffset,
                                      metrics.track.top, metrics.track.bottom - metrics.thumb.height());
    const float ratio = (thumbTop - metrics.track.top) / travel;
    setScrollOffset(state, state.scrollDragSurface, ratio * metrics.maxOffset);
}

std::wstring formatPlaybackTime(int64_t milliseconds) {
    const int64_t seconds = (std::max<int64_t>)(0, milliseconds) / 1000;
    return std::to_wstring(seconds / 60) + (seconds % 60 < 10 ? L":0" : L":") +
           std::to_wstring(seconds % 60);
}

std::wstring chapterTitleAt(const ShellState& state, int64_t positionMs) {
    const PlaybackChapterState* current = nullptr;
    for (const auto& chapter : state.playbackChapters) {
        if (chapter.startMs <= positionMs && (!current || chapter.startMs > current->startMs)) current = &chapter;
    }
    return current ? current->title : std::wstring{};
}

void paintWaveSeekBar(ot::gfx::Renderer& r, const ShellState& state, const Rect& track, bool playerBar) {
    const float centerY = (track.top + track.bottom) * 0.5f;
    const bool hovered = track.contains(state.pointerX, state.pointerY) ||
                         (state.seekHoverActive && state.seekHoverInPlayerBar == playerBar);
    const bool focused = state.seekFocused && state.seekFocusedInPlayerBar == playerBar;
    const float halfTrack = (hovered || focused) ? 2.0f : 1.0f; // 2px rest, 4px hover/focus
    const Rect rail{track.left, centerY - halfTrack, track.right, centerY + halfTrack};
    r.fillRect(rail, state.theme.hairlineStrong, halfTrack);
    const float buffered = state.playbackDurationMs > 0
                               ? std::clamp(static_cast<float>(state.playbackBufferedMs) /
                                                static_cast<float>(state.playbackDurationMs),
                                            0.0f, 1.0f)
                               : 0.0f;
    const float progress = state.playbackDurationMs > 0
                               ? std::clamp(static_cast<float>(state.playbackPositionMs) /
                                                static_cast<float>(state.playbackDurationMs),
                                            0.0f, 1.0f)
                               : 0.0f;
    if (buffered > 0.0f)
        r.fillRect({track.left, rail.top, track.left + track.width() * buffered, rail.bottom},
                   state.theme.fgTertiary.withAlpha(0.45f), halfTrack);
    if (playerBar && state.sponsorBlockEnabled && state.playbackDurationMs > 0) {
        for (const auto& seg : state.sponsorBlockSegments) {
            if (seg.endMs <= seg.startMs) continue;
            const float s0 = std::clamp(static_cast<float>(seg.startMs) / static_cast<float>(state.playbackDurationMs),
                                        0.0f, 1.0f);
            const float s1 = std::clamp(static_cast<float>(seg.endMs) / static_cast<float>(state.playbackDurationMs),
                                        0.0f, 1.0f);
            const float x0 = track.left + track.width() * s0;
            const float x1 = (std::max)(x0 + 2.0f, track.left + track.width() * s1);
            r.fillRect({x0, centerY - 2.5f, x1, centerY + 2.5f}, state.theme.statusWarning.withAlpha(0.75f), 1.0f);
        }
    }
    if (progress > 0.0f) {
        const float fillEnd = track.left + track.width() * progress;
        if (state.seekWaveEnabled && state.playbackPlaying && !state.reduceMotion && fillEnd - track.left > 8.0f) {
            constexpr float kStep = 4.0f;
            constexpr float kAmp = 2.1f;
            constexpr float kFreq = 0.22f;
            const float phase = static_cast<float>(state.animationTimeMs) * 0.008f;
            float px = track.left;
            float py = centerY + kAmp * std::sin(phase);
            while (px < fillEnd) {
                const float nx = (std::min)(px + kStep, fillEnd);
                const float ny = centerY + kAmp * std::sin((nx - track.left) * kFreq - phase);
                r.drawLine(px, py, nx, ny, state.theme.accent, (hovered || focused) ? 2.6f : 2.0f);
                px = nx;
                py = ny;
            }
        } else {
            r.fillRect({track.left, rail.top, fillEnd, rail.bottom}, state.theme.accent, halfTrack);
        }
    }

    for (const auto& chapter : state.playbackChapters) {
        if (chapter.startMs <= 0 || chapter.startMs >= state.playbackDurationMs) continue;
        const float ratio = static_cast<float>(chapter.startMs) / static_cast<float>(state.playbackDurationMs);
        const float x = track.left + track.width() * ratio;
        r.fillRect({x - 0.5f, centerY - 4.0f, x + 0.5f, centerY + 4.0f}, state.theme.fgTertiary);
    }

    if (state.playbackActive && state.playbackDurationMs > 0) {
        const float knobX = track.left + track.width() * progress;
        if (focused) r.fillCircle(knobX, centerY, 8.0f, state.theme.accent.withAlpha(0.20f));
        r.fillCircle(knobX, centerY, (hovered || focused) ? 4.5f : 4.0f, state.theme.accent);
    }

    if (!state.seekHoverActive || state.seekHoverInPlayerBar != playerBar) return;
    std::wstring tooltip = formatPlaybackTime(state.seekPreviewMs);
    if (!state.seekHoverChapter.empty()) tooltip += L"  \u00B7  " + state.seekHoverChapter;
    const float tooltipWidth = (std::min)(240.0f, track.width());
    const float tooltipLeft = std::clamp(state.seekHoverX - tooltipWidth * 0.5f, track.left,
                                         track.right - tooltipWidth);
    const Rect pill{tooltipLeft, track.top - 34.0f, tooltipLeft + tooltipWidth, track.top - 6.0f};
    r.fillRect(pill, state.theme.bgElevated, radii().tooltip);
    r.strokeRect(pill, state.theme.hairlineStrong, 1.0f, radii().tooltip);
    const float tipTop = pill.top + (pill.height() - 11.0f * 1.32f) * 0.5f;
    r.drawTextStyled(tooltip, {pill.left + 8.0f, tipTop, pill.right - 8.0f, pill.bottom}, 11.0f,
                     state.theme.fgPrimary, TextAlign::Center, 500, 0.0f, 0.04f, false, TextFont::Monospace);
}

std::wstring formatDb(float value) {
    const int halfSteps = static_cast<int>(std::lround(value * 2.0f));
    const int absolute = std::abs(halfSteps);
    std::wstring result = halfSteps > 0 ? L"+" : halfSteps < 0 ? L"-" : L"";
    result += std::to_wstring(absolute / 2);
    if (absolute % 2 != 0) result += L".5";
    return result + L" dB";
}

Rect nowPlayingLyricRow(const NowPlayingLayout& layout, int slot, int count) {
    const float h = (std::min)(68.0f, layout.stage.height() / (std::max)(1, count));
    const float totalH = h * (std::max)(1, count);
    const float top = layout.stage.top + (std::max)(0.0f, (layout.stage.height() - totalH) * 0.5f);
    return {layout.stage.left + 16, top + slot * h, layout.stage.right - 16, top + (slot + 1) * h};
}

void paintNowPlayingRetainedSurface(ot::gfx::Renderer& r, const ShellState& s) {
    const NowPlayingLayout l(static_cast<float>(s.windowWidth), static_cast<float>(s.windowHeight));
    const float rad = radii().surface;
    const float artRad = radii().art;
    r.fillVerticalGradient(l.host, mixColor(s.theme.bgRaised, s.theme.bgBase, .55f), s.theme.bgBase);
    if (s.playbackActive && !s.nowPlayingCoverSource.empty()) {
        g_nowPlayingBackdropActive = true;
        g_nowPlayingBackdrop.paint(r, g_shellWindow, l.host, s.nowPlayingCoverSource,
                                   s.playbackPlaying && !s.reduceMotion, s.grainEnabled, s.theme);
        r.fillRect(l.host, s.theme.bgBase.withAlpha(.92f));
    }
    paintControlSurface(r, s, l.close, l.close.height() * 0.5f, false, false, false);
    paintIcon(r, ShellIcon::ChevronDown, {l.close.left + 6, l.close.top + 4, l.close.left + 28, l.close.bottom - 4},
              s.theme.fgSecondary, 1.4f, 14);
    paintButtonLabel(r, ot::core::trW(L"Now Playing"), {l.close.left + 26, l.close.top, l.close.right - 6, l.close.bottom},
                     11.5f, s.theme.fgPrimary, true);
    if (!s.playbackActive && !s.playbackConnecting) {
        r.drawText(ot::core::trW(L"Nothing playing"), l.title, 24, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(s.playbackError.empty() ? ot::core::trW(L"Choose a track from your library to start listening.") : s.playbackError,
                   l.artist, 13, s.playbackError.empty() ? s.theme.fgSecondary : s.theme.statusError);
        paintCoverArt(r, s, l.cover, {}, artRad);
        return;
    }
    r.fillElevationShadow(l.cover, artRad, s.theme.surfaceShadow, 24, 12);
    paintCoverArt(r, s, l.cover, s.nowPlayingCoverSource, artRad);
    r.drawText(s.nowPlayingTitle.empty() ? (s.playbackConnecting ? L"Connecting..." : L"Unknown track") : s.nowPlayingTitle,
               l.title, l.wide ? 26.0f : 20.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(s.nowPlayingArtist, l.artist, 14, s.theme.accent);
    r.drawText(s.playbackIsRadio ? ot::core::trW(L"LIVE RADIO") : s.nowPlayingAlbum, l.album, 12, s.theme.fgTertiary);
    if (s.playbackIsRadio) {
        r.drawText(L"LIVE", l.seek, 12, s.theme.accent, TextAlign::Left, true);
    } else {
        paintWaveSeekBar(r, s, l.seek, false);
        r.drawText(formatPlaybackTime(s.playbackPositionMs), l.timeLeft, 11, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
        r.drawText(s.playbackDurationMs > 0 ? formatPlaybackTime(s.playbackDurationMs) : L"--:--",
                   l.timeRight, 11, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
    }
    const std::array<ShellIcon, 6> icons{{ShellIcon::Shuffle, ShellIcon::Previous,
        s.playbackPlaying ? ShellIcon::Pause : ShellIcon::Play, ShellIcon::Next,
        s.queueRepeat == "One" ? ShellIcon::RepeatOne : ShellIcon::Repeat, ShellIcon::Close}};
    for (std::size_t i = 0; i < icons.size(); ++i) {
        const bool active = (i == 0 && s.queueShuffle) || (i == 4 && s.queueRepeat != "Off");
        paintControlSurface(r, s, l.transport[i], l.transport[i].height() * 0.5f, active, i == 2, false);
        paintIcon(r, icons[i], l.transport[i], i == 2 ? s.theme.onAccent : active ? s.theme.accent : s.theme.fgSecondary,
                  1.5f, 16);
    }
    const bool liked = s.playbackIsRadio ? s.radioCurrentFavorite : s.currentTrackLiked;
    const std::array<ShellIcon, 4> tools{{liked ? ShellIcon::HeartFilled : ShellIcon::Heart,
                                        ShellIcon::Queue, ShellIcon::Cast, ShellIcon::MiniPlayer}};
    for (std::size_t i = 0; i < tools.size(); ++i) {
        paintHoverFill(r, s, l.tools[i], s.theme.bgElevated, 1, l.tools[i].height() * 0.5f);
        paintIcon(r, tools[i], l.tools[i], i == 0 && liked ? s.theme.accent : s.theme.fgSecondary, 1.4f, 15);
    }
    const float vy = (l.volume.top + l.volume.bottom) * .5f;
    const Rect volIcon{l.volume.left, l.volume.top, l.volume.left + 28, l.volume.bottom};
    paintIcon(r, s.volumePercent ? ShellIcon::Volume : ShellIcon::VolumeMute, volIcon, s.theme.fgSecondary, 1.4f, 15);
    const float vl = l.volume.left + 30, vr = l.volume.right - 6;
    const float vx = vl + (vr - vl) * s.volumePercent / 100.0f;
    r.fillRect({vl, vy - 1, vr, vy + 1}, s.theme.hairlineDefault, 1);
    r.fillRect({vl, vy - 1, vx, vy + 1}, s.theme.accent, 1);
    r.fillCircle(vx, vy, 4, s.theme.fgPrimary);
    const bool isPodcastNow = s.currentTrackId.starts_with("pod:") || s.currentTrackId.starts_with("podcast:");
    const bool hasPodcastTranscript = !s.podcastTranscriptCues.empty();
    const bool showTranscript = hasPodcastTranscript && (s.nowPlayingShowTranscript || isPodcastNow);
    std::array<const wchar_t*, 10> labels{{hasPodcastTranscript ? L"Transcript" : L"Lyrics", L"Match", L"Romanize",
        L"-0.25", L"+0.25", L"Reset", L"Video", L"Pop-out", L"Video match", L"Credits"}};
    if (!s.playbackIsRadio) {
        for (std::size_t i = 0; i < labels.size(); ++i) {
            const bool active = (i == 0 && showTranscript) || (i == 2 && s.lyricsRomanize) ||
                                (i == 6 && s.videoModeActive) || (i == 7 && s.videoWindowOpen);
            paintControlSurface(r, s, l.actions[i], l.actions[i].height() * 0.5f, active, false, false);
            paintButtonLabel(r, labels[i], l.actions[i], 10.5f, active ? s.theme.accent : s.theme.fgSecondary, true);
        }
    }
    if (l.stage.height() < 1) return;
    paintSurfaceCard(r, s, l.stage, rad);
    r.pushClip(l.stage);
    if (showTranscript) {
        const int count = static_cast<int>(s.podcastTranscriptCues.size());
        int active = -1;
        for (int i = 0; i < count; ++i) {
            if (s.podcastTranscriptCues[static_cast<std::size_t>(i)].first <= s.playbackPositionMs) active = i;
            else break;
        }
        const int shown = (std::min)({7, count, (std::max)(1, static_cast<int>(l.stage.height() / 56.0f))});
        const int first = (std::clamp)((active >= 0 ? active : 0) - shown / 2, 0, count - shown);
        for (int slot = 0; slot < shown; ++slot) {
            const int idx = first + slot;
            const auto& [cueMs, cueText] = s.podcastTranscriptCues[static_cast<std::size_t>(idx)];
            const bool isActive = idx == active;
            const Rect rr = nowPlayingLyricRow(l, slot, shown);
            if (isActive) r.fillRect(rr.inset(8.0f, 4.0f), s.theme.accent.withAlpha(0.14f), radii().surface);
            r.drawText(formatPlaybackTime(cueMs), {rr.left + 16.0f, rr.top + 8.0f, rr.left + 72.0f, rr.bottom - 8.0f},
                       11.0f, isActive ? s.theme.accent : s.theme.fgTertiary, TextAlign::Left, isActive, false,
                       TextFont::Monospace);
            r.drawText(cueText, {rr.left + 78.0f, rr.top + 4.0f, rr.right - 16.0f, rr.bottom - 4.0f},
                       l.wide ? 18.0f : 14.0f, isActive ? s.theme.fgPrimary : s.theme.fgSecondary,
                       TextAlign::Left, isActive, true);
        }
    } else if (s.videoModeActive && !s.videoWindowOpen) {
        r.fillRect(l.stage, s.theme.bgSunken, rad);
        if (s.videoBitmap) r.drawBitmapRect(s.videoBitmap, l.stage, s.videoBitmapSrc, true, 1, rad);
        else r.drawText(s.videoStatusText.empty() ? ot::core::trW(L"Preparing video...") : s.videoStatusText,
                        l.stage, 14, s.theme.fgSecondary, TextAlign::Center);
        const int64_t pos = s.playbackPositionMs - static_cast<int64_t>(s.lyricsOffsetMs);
        const int active = ot::lyrics::activeRichLineIndex(s.activeRichLyrics, pos);
        if (s.lyricsEnabled && !s.lyricsNoneChosen && s.activeRichLyrics.synced && active >= 0 &&
            static_cast<std::size_t>(active) < s.activeRichLyrics.lines.size()) {
            const Rect caption{l.stage.left + 8, (std::max)(l.stage.top, l.stage.bottom - 44),
                               l.stage.right - 8, l.stage.bottom - 4};
            r.fillRect(caption, s.theme.bgSunken.withAlpha(0.84f), radii().tooltip);
            paintRichLyricLine(r, caption, s.activeRichLyrics, static_cast<std::size_t>(active), pos,
                               s.lyricsRomanize, !s.reduceMotion, s.theme, 15, true);
        }
    } else if (!s.lyricsEnabled || s.lyricsLoading || s.lyricsNoneChosen ||
               s.activeRichLyrics.instrumental || s.activeRichLyrics.lines.empty()) {
        const wchar_t* message = !s.lyricsEnabled ? L"Lyrics disabled" : s.lyricsLoading ? L"Fetching lyrics..." :
            s.activeRichLyrics.instrumental ? L"Instrumental track" : L"No lyrics available";
        r.drawText(message, l.stage, 14, s.theme.fgSecondary, TextAlign::Center);
    } else {
        const int64_t pos = s.playbackPositionMs - static_cast<int64_t>(s.lyricsOffsetMs);
        const int active = s.activeRichLyrics.synced ? ot::lyrics::activeRichLineIndex(s.activeRichLyrics, pos) : -1;
        const int count = static_cast<int>(s.activeRichLyrics.lines.size());
        const int shown = (std::min)({7, count, (std::max)(1, static_cast<int>(l.stage.height() / 68.0f))});
        const int first = (std::clamp)(active - shown / 2, 0, count - shown);
        const float lyricSize = l.wide ? 32.0f : 22.0f;
        for (int slot = 0; slot < shown; ++slot)
            paintRichLyricLine(r, nowPlayingLyricRow(l, slot, shown), s.activeRichLyrics,
                               static_cast<std::size_t>(first + slot), pos, s.lyricsRomanize, !s.reduceMotion,
                               s.theme, lyricSize, first + slot == active);
    }
    r.popClip();
}

std::wstring bpmFilterLabel(BpmPresetFilter filter) {
    switch (filter) {
        case BpmPresetFilter::Calm: return L"BPM: Calm 60-90";
        case BpmPresetFilter::Walk: return L"BPM: Walk 100-125";
        case BpmPresetFilter::Upbeat: return L"BPM: Upbeat 125-145";
        case BpmPresetFilter::Run: return L"BPM: Run 150-175";
        default: return L"BPM: All";
    }
}

std::wstring keyNotationLabel(std::string_view mode) {
    if (mode == "musical") return L"Key: Musical";
    if (mode == "openkey") return L"Key: Open Key";
    if (mode == "both") return L"Key: Both";
    return L"Key: Camelot";
}

std::wstring formatShortDate(int64_t unixSec) {
    if (unixSec <= 0) return L"-";
    const __time64_t t = static_cast<__time64_t>(unixSec);
    std::tm utc{};
    if (_gmtime64_s(&utc, &t) != 0) return L"-";
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"%04d-%02d-%02d", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
    return buf;
}

void paintPlayerBar(ot::gfx::Renderer& r, const ShellState& s) {
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float top = playerBarTop(s);
    const bool narrow = PlayerBarLayout::narrow(w);
    const bool compact = w < SidebarLayout::compactBreakpoint;
    const bool showTimes = !narrow || (!compact && w >= 800);
    const auto layout = narrowPlayerBar(s);
    // Flat opaque ShadeTube player bar with 1px hairlineSubtle top border (zero gradient / zero glossy highlight).
    r.fillRect({0.0f, top, w, top + PlayerBarLayout::height(w)}, s.theme.bgBase);
    r.fillRect({0.0f, top, w, top + 1.0f}, s.theme.hairlineSubtle);

    if (s.playbackActive || s.playbackConnecting) {
        const Rect trackBox = playerBarTrackRect(s);
        const Rect coverRect = narrow ? layout.art : Rect{20.0f, top + 16.0f, 76.0f, top + 72.0f};
        float swapAlpha = 1.0f;
        if (!s.reduceMotion && s.trackSwapStartMs > 0 && s.animationTimeMs >= s.trackSwapStartMs) {
            const float elapsed = static_cast<float>(s.animationTimeMs - s.trackSwapStartMs);
            if (elapsed < 150.0f) {
                swapAlpha = std::clamp(elapsed / 150.0f, 0.0f, 1.0f);
                if (!s.trackSwapPrevCover.empty())
                    paintCoverArt(r, s, coverRect, s.trackSwapPrevCover, radii().art, L"\u266A", 1.0f - swapAlpha);
            }
        }
        r.fillElevationShadow(coverRect, radii().art, s.theme.accent.withAlpha(0.16f), 20.0f, 0.0f);
        paintCoverArt(r, s, coverRect, s.nowPlayingCoverSource, radii().art, L"\u266A", swapAlpha);
        const std::wstring playerTitle = s.playbackConnecting
            ? (s.playbackIsRadio ? L"Connecting to radio\u2026"
                                 : (s.nowPlayingTitle.empty() ? L"Loading track\u2026" : s.nowPlayingTitle))
            : (s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle);
        const std::wstring playerArtist = s.playbackConnecting
            ? (s.playbackIsRadio ? s.nowPlayingTitle
                                 : (s.nowPlayingArtist.empty() ? L"Loading stream\u2026" : s.nowPlayingArtist))
            : s.nowPlayingArtist;
        const float textX = coverRect.right + (narrow ? 12.0f : 14.0f);
        const float textRight = (std::max)(textX, trackBox.right - 2.0f);
        const float textTop = narrow ? (coverRect.top + coverRect.bottom) * 0.5f - 20.0f : top + 24.0f;
        r.drawTextStyled(playerTitle, {textX, textTop, textRight, textTop + 20.0f}, 14.0f,
                         s.theme.fgPrimary.withAlpha(0.35f + 0.65f * swapAlpha), TextAlign::Left, 600, 0.0f);
        const std::wstring subLine =
            (!playerBarCodecVisible(s) && !s.audioBadgeText.empty() && !s.playbackIsRadio && w >= 900.0f && !playerArtist.empty())
                ? (playerArtist + L"  \u00B7  " + s.audioBadgeText)
                : playerArtist;
        r.drawText(subLine, {textX, textTop + 20.0f, textRight, textTop + 38.0f}, 12.0f, s.theme.fgSecondary);
        if (!compact) paintLikeButton(r, s, playerBarLikeRect(s), true);
    } else {
        const Rect trackBox = playerBarTrackRect(s);
        const Rect coverRect = narrow ? layout.art : Rect{20.0f, top + 16.0f, 76.0f, top + 72.0f};
        r.fillRect(coverRect, s.theme.light ? s.theme.bgSunken : s.theme.bgOverlay, radii().art);
        paintIcon(r, ShellIcon::MusicNote,
                  {coverRect.left + 16.0f, coverRect.top + 16.0f, coverRect.right - 16.0f, coverRect.bottom - 16.0f},
                  s.theme.fgTertiary, 1.4f, 18.0f);
        const float textX = coverRect.right + (narrow ? 12.0f : 14.0f);
        const float textRight = (std::max)(textX, trackBox.right - 2.0f);
        const float textTop = narrow ? (coverRect.top + coverRect.bottom) * 0.5f - 16.0f : top + 25.0f;
        r.drawTextStyled(ot::core::trW(L"Nothing playing"), {textX, textTop, textRight, textTop + 20.0f}, 14.0f,
                         s.theme.fgPrimary, TextAlign::Left, 600, 0.0f);
        if (!narrow)
            r.drawText(ot::core::trW(L"Choose a track to start"), {textX, textTop + 20.0f, textRight, textTop + 38.0f},
                       12.0f, s.theme.fgSecondary, TextAlign::Left);
    }

    const auto paintPlayerControl = [&](const Rect& bounds, ShellIcon icon, bool active = false) {
        if (bounds.width() <= 0 || bounds.height() <= 0) return;
        paintHoverFill(r, s, bounds, s.theme.overlayHover, 1.0f, 999.0f);
        const float hover = pointerHoverOpacity(s, bounds);
        const Color color = active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover);
        paintIcon(r, icon, bounds, color, 1.5f, 18.0f);
        if (active) r.fillCircle((bounds.left + bounds.right) * 0.5f, bounds.bottom - 2.0f, 1.75f, s.theme.accent);
    };
    paintPlayerControl(playerBarShuffleRect(s), ShellIcon::Shuffle, s.queueShuffle);
    paintPlayerControl(playerBarPreviousRect(s), ShellIcon::Previous);
    paintPlayerControl(playerBarNextRect(s), ShellIcon::Next);
    paintPlayerControl(playerBarRepeatRect(s),
                       s.queueRepeat == "One" ? ShellIcon::RepeatOne : ShellIcon::Repeat,
                       s.queueRepeat != "Off");

    // 48px ShadeTube PlayerBar PlayButton (Outline look matching ShadeTube Shell.cpp:967).
    const Rect playBounds = playerBarToggleRect(s);
    const float playHover = pointerHoverOpacity(s, playBounds);
    const float playCx = (playBounds.left + playBounds.right) * 0.5f;
    const float playCy = (playBounds.top + playBounds.bottom) * 0.5f;
    const float playRadius = (std::min)(playBounds.width(), playBounds.height()) * 0.5f - 1.0f;
    if (playHover > 0.001f) {
        r.fillCircle(playCx, playCy, playRadius, s.theme.accent.withAlpha(0.12f * playHover));
    }
    const Color ringFg = mixColor(s.theme.fgPrimary, s.theme.accent, playHover);
    if (s.playbackConnecting) {
        r.strokeCircle(playCx, playCy, playRadius, s.theme.hairlineControl, 1.25f);
        const float angle = s.reduceMotion ? 0.0f : static_cast<float>(std::fmod(s.animationTimeMs, 1100.0) / 1100.0) * 360.0f;
        r.drawArc({playCx, playCy}, playRadius, angle, 100.0f, s.theme.accent, 1.75f);
        paintIcon(r, s.playbackPlaying ? ShellIcon::Pause : ShellIcon::Play, playBounds,
                  ringFg.withAlpha(0.45f), 1.6f, 20.0f);
    } else {
        r.strokeCircle(playCx, playCy, playRadius, ringFg, 1.25f);
        paintIcon(r, s.playbackPlaying ? ShellIcon::Pause : ShellIcon::Play, playBounds,
                  ringFg, 1.6f, 20.0f);
    }

    const Rect seek = playerBarSeekRect(s);
    const float timeTop = seek.top + (seek.height() - 11.0f * 1.2f) * 0.5f;
    if (s.playbackIsRadio) {
        if (showTimes)
            r.drawTextStyled(L"LIVE", {seek.left - 50.0f, timeTop, seek.left - 10.0f, seek.bottom},
                             10.5f, s.theme.accent, TextAlign::Right, 700, 0.0f, 0.08f, false, TextFont::Monospace);
        const std::wstring radioTag = s.radioStreamTitle.empty() ? L"RADIO" : L"ICY";
        if (showTimes)
            r.drawTextStyled(radioTag, {seek.right + 10.0f, timeTop, seek.right + 52.0f, seek.bottom},
                             10.5f, s.theme.fgTertiary, TextAlign::Left, 500, 0.0f, 0.08f, false, TextFont::Monospace);
        const float cy = (seek.top + seek.bottom) * 0.5f;
        r.fillRect({seek.left, cy - 1.0f, seek.right, cy + 1.0f}, s.theme.hairlineStrong, 1.0f);
        const float liveX = seek.left + 4.0f + std::fmod(static_cast<float>(s.animationTimeMs) * 0.08f,
                                                        (std::max)(1.0f, seek.width() - 8.0f));
        r.fillCircle(liveX, cy, 3.5f,
                     s.theme.accent.withAlpha(s.reduceMotion ? 0.85f
                                                             : 0.60f + 0.35f * std::sin(
                                                                   static_cast<float>(s.animationTimeMs) * 0.004f)));
    } else {
        if (showTimes)
            r.drawTextStyled(formatPlaybackTime(s.playbackPositionMs),
                             {seek.left - 52.0f, timeTop, seek.left - 10.0f, seek.bottom},
                             11.0f, s.theme.fgSecondary, TextAlign::Right, 400, 0.0f, 0.04f, false, TextFont::Monospace);
        if (showTimes)
            r.drawTextStyled(s.playbackDurationMs > 0 ? formatPlaybackTime(s.playbackDurationMs) : L"00:00",
                             {seek.right + 10.0f, timeTop, seek.right + 52.0f, seek.bottom},
                             11.0f, s.theme.fgTertiary, TextAlign::Left, 400, 0.0f, 0.04f, false, TextFont::Monospace);
        paintWaveSeekBar(r, s, seek, true);
    }

    const auto paintTool = [&](const Rect& bounds, ShellIcon icon, bool active = false, float iconDip = 16.0f) {
        if (bounds.width() <= 0 || bounds.height() <= 0) return;
        paintHoverFill(r, s, bounds, s.theme.overlayHover, 1.0f, 999.0f);
        const float hover = pointerHoverOpacity(s, bounds);
        const Color color = active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover);
        paintIcon(r, icon, bounds, color, 1.5f, iconDip);
    };
    const auto centerTextInPill = [](const Rect& pill, float fontSize) {
        const float boxH = fontSize * 1.32f;
        const float textTop = (pill.top + pill.bottom - boxH) * 0.5f;
        return Rect{pill.left, textTop, pill.right, pill.bottom};
    };
    const auto formatSpeedLabel = [](float spd) {
        wchar_t buf[16]{};
        if (std::fabs(spd - std::round(spd)) < 0.01f) std::swprintf(buf, 16, L"%.0fx", spd);
        else if (std::fabs(spd * 10.0f - std::round(spd * 10.0f)) < 0.01f) std::swprintf(buf, 16, L"%.1fx", spd);
        else std::swprintf(buf, 16, L"%.2fx", spd);
        return std::wstring(buf);
    };
    const Rect codecBtn = playerBarCodecRectImpl(s);
    if (codecBtn.width() > 0.0f) {
        const bool isMax = s.audioBitrateKbps >= 220 || s.audioBadgeText.find(L"FLAC") != std::wstring::npos;
        r.fillRect(codecBtn, isMax ? s.theme.accent.withAlpha(0.10f) : Color{0, 0, 0, 0}, 999.0f);
        r.strokeRect(codecBtn, isMax ? s.theme.accent.withAlpha(0.55f) : s.theme.hairlineDefault, 1.0f, 999.0f);
        r.drawTextStyled(s.audioBadgeText, centerTextInPill(codecBtn, 9.0f), 9.0f,
                         isMax ? s.theme.accent : s.theme.fgSecondary,
                         TextAlign::Center, 700, 0.0f, 0.08f, false, TextFont::Monospace);
    }
    const Rect speedBtn = playerBarSpeedRect(s);
    if (speedBtn.width() > 0.0f) {
        const float activeSpd = s.playbackIsRadio ? 1.0f : s.musicSpeed;
        const bool modified = std::fabs(activeSpd - 1.0f) >= 0.01f;
        if (modified) r.fillRect(speedBtn, s.theme.accent.withAlpha(0.10f), 999.0f);
        r.strokeRect(speedBtn, modified ? s.theme.accent.withAlpha(0.55f) : s.theme.hairlineDefault, 1.0f, 999.0f);
        r.drawTextStyled(formatSpeedLabel(activeSpd), centerTextInPill(speedBtn, 10.0f), 10.0f,
                         modified ? s.theme.accent : s.theme.fgSecondary,
                         TextAlign::Center, modified ? 700 : 500, 0.0f, 0.04f, false, TextFont::Monospace);
    }
    const Rect sleepBtn = playerBarSleepRect(s);
    if (sleepBtn.width() > 0.0f) {
        if (s.sleepTimerActive) {
            r.fillRect(sleepBtn, s.theme.accent.withAlpha(0.10f), 999.0f);
            r.strokeRect(sleepBtn, s.theme.accent.withAlpha(0.55f), 1.0f, 999.0f);
            r.drawTextStyled(s.sleepTimerLabel.empty() ? ot::core::trW(L"Timer") : s.sleepTimerLabel,
                             centerTextInPill(sleepBtn, 10.0f), 10.0f,
                             s.theme.accent, TextAlign::Center, 700, 0.0f, 0.04f, false, TextFont::Monospace);
        } else {
            paintTool(sleepBtn, ShellIcon::Clock, false);
        }
    }
    if (s.autoMixActive && showTimes && w >= 1220.0f) {
        const Rect repeatBtn = playerBarRepeatRect(s);
        const Rect mixBadge{repeatBtn.right + 12.0f, repeatBtn.top + 9.0f, repeatBtn.right + 68.0f, repeatBtn.bottom - 9.0f};
        r.fillRect(mixBadge, s.theme.accent.withAlpha(0.08f), radii().badge);
        r.strokeRect(mixBadge, s.theme.accent.withAlpha(0.55f), 1.0f, radii().badge);
        r.drawTextStyled(L"AUTOMIX", centerTextInPill(mixBadge, 8.5f), 8.5f, s.theme.accent,
                         TextAlign::Center, 700, 0.0f, 0.10f, false, TextFont::Monospace);
    }
    paintTool(playerBarSocialRect(s), ShellIcon::Social, s.route == Route::Social || s.jamActive);
    paintTool(playerBarCastRect(s), ShellIcon::Cast,
              s.castConnected || shellOverlayOpen(s, ShellOverlayId::CastPicker));
    if (playerBarVideoVisible(s)) paintTool(playerBarVideoRect(s), ShellIcon::Video, s.videoModeActive);
    paintTool(playerBarLyricsRect(s), ShellIcon::Lyrics,
              shellOverlayOpen(s, ShellOverlayId::LyricsFullscreen));
    const Rect queueBtn = playerBarQueueRect(s);
    paintTool(queueBtn, ShellIcon::Queue, s.queueDrawerOpen);
    if (!s.queueRows.empty() && !compact) {
        const std::wstring countLabel =
            s.queueRows.size() > 99 ? L"99+" : std::to_wstring(s.queueRows.size());
        const float badgeW = countLabel.size() >= 3 ? 20.0f : (countLabel.size() == 2 ? 16.0f : 13.0f);
        const Rect badge{queueBtn.right - badgeW, queueBtn.top, queueBtn.right, queueBtn.top + 12.0f};
        r.fillRect(badge, s.theme.accent, 999.0f);
        r.drawText(countLabel, badge, 7.5f, s.theme.onAccent, TextAlign::Center, true, false, TextFont::Monospace);
    }
    paintTool(playerBarVisualizerRect(s), ShellIcon::Visualizer, shellOverlayOpen(s, ShellOverlayId::Visualizer));

    const Rect volume = playerBarVolumeRect(s);
    if (volume.width() > 0 && volume.height() > 0) {
        recordHoverTarget(volume);
        const Rect volumeIcon{volume.left, volume.top + 2.0f, volume.left + 28.0f, volume.bottom - 2.0f};
        const ShellIcon volIcon = s.volumePercent <= 0 ? ShellIcon::VolumeMute
                                : s.volumePercent < 34 ? ShellIcon::VolumeLow
                                : s.volumePercent < 67 ? ShellIcon::VolumeMid
                                                       : ShellIcon::Volume;
        paintHoverFill(r, s, volumeIcon, s.theme.overlayHover, 1.0f, 999.0f);
        paintIcon(r, volIcon, volumeIcon, s.volumePercent == 0 ? s.theme.fgTertiary : s.theme.fgSecondary, 1.45f, 16.0f);
        const float sliderLeft = volume.left + 30.0f;
        const float sliderRight = narrow ? volume.right - 6.0f : volume.left + 108.0f;
        const float sliderY = (volume.top + volume.bottom) * 0.5f;
        const bool volHovered = volume.contains(s.pointerX, s.pointerY) || s.volumeDragging;
        const float halfH = volHovered ? 2.0f : 1.0f;
        r.fillRect({sliderLeft, sliderY - halfH, sliderRight, sliderY + halfH}, s.theme.hairlineStrong, halfH);
        const float volumeRatio = std::clamp(static_cast<float>(s.volumePercent) / 100.0f, 0.0f, 1.0f);
        const float thumbX = sliderLeft + (sliderRight - sliderLeft) * volumeRatio;
        if (volumeRatio > 0.0f)
            r.fillRect({sliderLeft, sliderY - halfH, thumbX, sliderY + halfH},
                       volHovered ? s.theme.accent : s.theme.fgPrimary, halfH);
        r.fillCircle(thumbX, sliderY, volHovered ? 5.0f : 4.0f, volHovered ? s.theme.accent : s.theme.fgPrimary);
        if (!narrow) {
            const float volTextTop = volume.top + (volume.height() - 10.5f * 1.2f) * 0.5f;
            r.drawTextStyled(std::to_wstring(s.volumePercent) + L"%",
                             {sliderRight + 4.0f, volTextTop, volume.right, volume.bottom}, 10.5f,
                             volHovered ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Right, 400, 0.0f, 0.04f,
                             false, TextFont::Monospace);
        }
    }

    paintTool(playerBarMiniPlayerRect(s), ShellIcon::MiniPlayer);
    paintTool(playerBarExpandRect(s), ShellIcon::Expand, s.route == Route::NowPlaying, 16.0f);
}

void paintQueueDrawer(ot::gfx::Renderer& r, const ShellState& s) {
    const Rect panel = queueDrawerPanelRect(s);
    const float rad = radii().surface;
    const float artRad = radii().art;
    r.fillRect(panel, s.theme.bgRaised);
    r.fillRect({panel.left, panel.top, panel.left + 1, panel.bottom}, s.theme.hairlineDefault);
    r.drawText(ot::core::trW(L"Queue"), {panel.left + 16, panel.top + 12, panel.right - 126, panel.top + 44},
               18, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect history = queueDrawerHistoryRect(panel);
    paintControlSurface(r, s, history, history.height() * 0.5f, s.queueHistoryView, false, false);
    paintButtonLabel(r, ot::core::trW(L"History"), history, 10.5f,
                     s.queueHistoryView ? s.theme.accent : s.theme.fgSecondary, s.queueHistoryView);
    const Rect close = queueDrawerCloseRect(panel);
    paintControlSurface(r, s, close, close.height() * 0.5f, false, false, false);
    paintButtonLabel(r, L"\u00D7", close, 16, s.theme.fgSecondary, true);
    const auto tabs = (std::min<std::size_t>)(3, s.queueNames.size());
    for (std::size_t i = 0; i < tabs; ++i) {
        const Rect tab = queueDrawerTabRect(panel, i);
        const bool active = !s.queueHistoryView && static_cast<int>(i) == s.activeQueueIndex;
        const auto& name = s.queueNames[i];
        paintControlSurface(r, s, tab, tab.height() * 0.5f, active, false, false);
        paintButtonLabel(r, std::wstring(name.begin(), name.end()), tab, 10.5f,
                         active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }
    const Rect add = queueDrawerAddButtonRect(panel), smart = queueDrawerSmartOrderRect(panel),
               clear = queueDrawerClearRect(panel);
    paintControlSurface(r, s, add, add.height() * 0.5f, false, false, false);
    paintButtonLabel(r, L"+", add, 13, s.theme.accent, true);
    paintControlSurface(r, s, smart, smart.height() * 0.5f, false, false, false);
    paintButtonLabel(r, ot::core::trW(L"Smart Order"), smart, 10.5f, s.theme.fgPrimary, true);
    paintControlSurface(r, s, clear, clear.height() * 0.5f, false, false, false);
    paintButtonLabel(r, ot::core::trW(L"Clear"), clear, 10.5f, s.theme.fgSecondary, false);
    // Preserve the OT Energy Arc in the queue header.
    const float arcLeft = panel.right - 116, arcRight = panel.right - 18;
    r.drawText(ot::core::trW(L"ENERGY ARC"), {arcLeft, panel.top + 82, arcRight, panel.top + 98},
               8.5f, s.theme.fgTertiary, TextAlign::Center, true, false, TextFont::Monospace);
    for (int i = 0; i < 7; ++i) {
        const float t = static_cast<float>(i) / 6;
        constexpr float halfPi = 1.57079632679f;
        const float energy = t <= 0.62f ? 0.15f + 0.85f * std::sin(t / 0.62f * halfPi)
                                       : 1 - 0.5f * std::sin((t - 0.62f) / 0.38f * halfPi);
        r.fillCircle(arcLeft + (arcRight - arcLeft) * t, panel.top + 111 - energy * 11,
                     2.3f, s.theme.accent.withAlpha(0.55f + energy * 0.45f));
    }
    if (s.queueHistoryView) {
        const auto range = visibleRows(s, ScrollSurface::Queue);
        const auto layout = queuePanelLayout(s);
        const float offset = s.scrolls[scrollIndex(ScrollSurface::Queue)].offset;
        r.pushClip(layout.viewport);
        if (s.libraryHistory.empty())
            r.drawText(ot::core::trW(L"No listening history yet."), layout.viewport, 12, s.theme.fgSecondary);
        for (int k=range.first; k<range.first+range.count && k<static_cast<int>(s.libraryHistory.size()); ++k) {
            const auto& item = s.libraryHistory[k];
            const Rect row=layout.row(k, offset);
            paintRowSurface(r, s, row, rad, false, true);
            paintCoverArt(r, s, {row.left+4,row.top+8,row.left+40,row.top+44}, item.coverSource, artRad);
            r.drawText(item.track, {row.left+48,row.top+5,row.right-8,row.top+26}, 12, s.theme.fgPrimary);
            r.drawText(item.artist, {row.left+48,row.top+27,row.right-8,row.bottom-5}, 10, s.theme.fgSecondary);
        }
        r.popClip();
        return;
    }
    const int current = queueCurrentIndex(s);
    if (current >= 0) {
        const auto& item = s.queueRows[static_cast<std::size_t>(current)];
        const Rect now = queueDrawerNowRect(panel);
        r.drawText(ot::core::trW(L"NOW PLAYING"), {panel.left + 16, panel.top + 116, panel.right - 16, panel.top + 132},
                   9, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
        r.fillRect(now, s.theme.bgOverlay, rad);
        r.strokeRect(now, s.theme.hairlineDefault, 1.0f, rad);
        paintCoverArt(r, s, {now.left + 8, now.top + 6, now.left + 52, now.top + 50}, item.coverSource, artRad);
        r.drawText(item.title, {now.left + 60, now.top + 4, now.right - 8, now.top + 26}, 12, s.theme.accent, TextAlign::Left, true);
        r.drawText(item.artist, {now.left + 60, now.top + 27, now.right - 8, now.bottom - 6}, 10, s.theme.fgSecondary);
        if (s.playbackDurationMs > 0 && !s.playbackIsRadio) {
            const float f = std::clamp(static_cast<float>(s.playbackPositionMs) / static_cast<float>(s.playbackDurationMs), 0.0f, 1.0f);
            r.fillRect({now.left + 8, now.bottom - 4, now.right - 8, now.bottom - 2}, s.theme.hairlineSubtle);
            r.fillRect({now.left + 8, now.bottom - 4, now.left + 8 + (now.width() - 16) * f, now.bottom - 2}, s.theme.accent);
        }
    }
    const int first = current + 1;
    if (static_cast<int>(s.queueRows.size()) <= first) {
        r.drawText(s.queueRows.empty() ? ot::core::trW(L"Queue is empty. Add songs from Search, Liked Songs, or Downloads.")
                                      : ot::core::trW(L"No more songs in the queue."),
                   {panel.left + 16, panel.top + 196, panel.right - 16, panel.top + 252},
                   12, s.theme.fgTertiary, TextAlign::Left, false, true);
        return;
    }
    const VisibleRows range = visibleRows(s, ScrollSurface::Queue);
    const float offset = s.scrolls[scrollIndex(ScrollSurface::Queue)].offset;
    const auto layout = queuePanelLayout(s);
    r.pushClip(layout.viewport);
    for (int k = range.first; k < range.first + range.count; ++k) {
        const auto& item = s.queueRows[static_cast<std::size_t>(first + k)];
        const Rect row = layout.row(k, offset);
        paintRowSurface(r, s, row, rad, false, true);
        paintCoverArt(r, s, {row.left + 4, row.top + 8, row.left + 40, row.top + 44}, item.coverSource, artRad);
        r.drawText(item.title, {row.left + 48, row.top + 6, row.right - 92, row.top + 26}, 12, s.theme.fgPrimary, TextAlign::Left);
        std::wstring artistLine = item.artist;
        if (!s.jamQueueAttributions.empty()) {
            for (const auto& [tid, addedBy, seq] : s.jamQueueAttributions) {
                if (!addedBy.empty() && ((!item.id.empty() && tid == item.id) || (!item.videoId.empty() && tid == item.videoId))) {
                    if (!artistLine.empty()) artistLine += L" \u00B7 ";
                    artistLine += L"Added by " + addedBy;
                    break;
                }
            }
        }
        r.drawText(artistLine, {row.left + 48, row.top + 27, row.right - 92, row.bottom - 5}, 10, s.theme.fgTertiary);
        for (const auto& [rect, label] : std::array<std::pair<Rect, const wchar_t*>, 3>{{
                 {queueDrawerRowUpRect(row), L"\u2191"}, {queueDrawerRowDownRect(row), L"\u2193"},
                 {queueDrawerRowRemoveRect(row), L"\u00D7"}}}) {
            r.fillRect(rect, s.theme.bgOverlay, rad);
            r.drawText(label, rect, 11, s.theme.fgTertiary, TextAlign::Center, false);
        }
    }
    if (s.queueDragging && layout.viewport.height() > 2) {
        const float y = std::clamp(s.queueDragY, layout.viewport.top, layout.viewport.bottom - 2);
        r.fillRect({layout.viewport.left + 2, y, layout.viewport.right - 2, y + 2}, s.theme.accent);
    }
    r.popClip();
}

struct DetailBridge {
    static const std::array<std::pair<std::string_view, std::wstring_view>, 8>& radioCountries() {
        return kRadioCountries;
    }
    static Rect shellContentRect(const ShellState& s) { return ::ot::ui::shellContentRect(s); }
    static std::size_t scrollIndex(ScrollSurface s) { return ::ot::ui::scrollIndex(s); }
    static ScrollSurface scrollSurfaceForRoute(const ShellState& s, Route r) {
        return ::ot::ui::scrollSurfaceForRoute(s, r);
    }
    static ScrollMetrics scrollMetrics(const ShellState& s, ScrollSurface surface) {
        return ::ot::ui::scrollMetrics(s, surface);
    }
    static void paintElevatedPanel(ot::gfx::Renderer& r, const ShellState& s, const Rect& b, float radius) {
        ::ot::ui::paintElevatedPanel(r, s, b, radius);
    }
    static void paintControlSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& b, float radius,
                                    bool active, bool primary, bool disabled) {
        ::ot::ui::paintControlSurface(r, s, b, radius, active, primary, disabled);
    }
    static void paintButtonLabel(ot::gfx::Renderer& r, std::wstring_view text, const Rect& b, float fs,
                                 Color c, bool bold, TextFont font) {
        ::ot::ui::paintButtonLabel(r, text, b, fs, c, bold, font);
    }
    static void paintCoverArt(ot::gfx::Renderer& r, const ShellState& s, const Rect& b, std::wstring_view src,
                              float radius, std::wstring_view glyph, float opacity) {
        ::ot::ui::paintCoverArt(r, s, b, src, radius, glyph, opacity);
    }
    static void paintRichLyricLine(ot::gfx::Renderer& r, const Rect& b, const ot::lyrics::RichLyrics& doc,
                                   std::size_t index, int64_t adjPos, bool romanize, bool smooth,
                                   const ot::gfx::Theme& theme, float fs, bool active) {
        ::ot::ui::paintRichLyricLine(r, b, doc, index, adjPos, romanize, smooth, theme, fs, active);
    }
    static std::wstring lyricsSourceUpperBadge(std::string_view src) {
        return ::ot::ui::lyricsSourceUpperBadge(src);
    }
    static std::wstring formatPlaybackTime(int64_t ms) { return ::ot::ui::formatPlaybackTime(ms); }
    static std::wstring formatLyricsOffsetShort(int ms) { return ::ot::ui::formatLyricsOffsetShort(ms); }
    static void ensureRemoteQrMatrix(ShellState& s) { ::ot::ui::ensureRemoteQrMatrix(s); }
    static Rect radioCountryRect(const ShellState& s, const Rect& c) { return ::ot::ui::radioCountryRect(s, c); }
    static Rect radioCountryOptionRect(const ShellState& s, const Rect& c, std::size_t i) {
        return ::ot::ui::radioCountryOptionRect(s, c, i);
    }
    static Rect radioCustomPanelRect(const Rect& c) { return ::ot::ui::radioCustomPanelRect(c); }
    static Rect radioCustomNameRect(const Rect& p) { return ::ot::ui::radioCustomNameRect(p); }
    static Rect radioCustomUrlRect(const Rect& p) { return ::ot::ui::radioCustomUrlRect(p); }
    static Rect radioCustomSaveRect(const Rect& p) { return ::ot::ui::radioCustomSaveRect(p); }
    static Rect radioCustomCancelRect(const Rect& p) { return ::ot::ui::radioCustomCancelRect(p); }
    static Rect lyricsPickerPanelRect(int w, int h) { return ::ot::ui::lyricsPickerPanelRect(w, h); }
    static Rect lyricsPickerRowRect(const Rect& p, int i) { return ::ot::ui::lyricsPickerRowRect(p, i); }
    static Rect lyricsPickerAutoRect(const Rect& p) { return ::ot::ui::lyricsPickerAutoRect(p); }
    static Rect lyricsPickerNoneRect(const Rect& p) { return ::ot::ui::lyricsPickerNoneRect(p); }
    static Rect lyricsPickerCloseRect(const Rect& p) { return ::ot::ui::lyricsPickerCloseRect(p); }
    static Rect remoteQrPanelRect(int w, int h) { return ::ot::ui::remoteQrPanelRect(w, h); }
    static Rect remoteQrRotateRect(const Rect& p) { return ::ot::ui::remoteQrRotateRect(p); }
    static Rect remoteQrCloseRect(const Rect& p) { return ::ot::ui::remoteQrCloseRect(p); }
    static Rect videoPickerPanelRect(int w, int h) { return ::ot::ui::videoPickerPanelRect(w, h); }
    static Rect videoPickerRowRect(const Rect& p, int i) { return ::ot::ui::videoPickerRowRect(p, i); }
    static Rect videoPickerOriginalRect(const Rect& p) { return ::ot::ui::videoPickerOriginalRect(p); }
    static Rect videoPickerDisableRect(const Rect& p) { return ::ot::ui::videoPickerDisableRect(p); }
    static Rect videoPickerCloseRect(const Rect& p) { return ::ot::ui::videoPickerCloseRect(p); }
    static Rect castPickerPanelRect(int w, int h) { return ::ot::ui::castPickerPanelRect(w, h); }
    static Rect castPickerScanRect(const Rect& p) { return ::ot::ui::castPickerScanRect(p); }
    static Rect castPickerCloseRect(const Rect& p) { return ::ot::ui::castPickerCloseRect(p); }
    static Rect castPickerDeviceRowRect(const Rect& p, int i) { return ::ot::ui::castPickerDeviceRowRect(p, i); }
    static Rect castPickerPlayPauseRect(const Rect& p) { return ::ot::ui::castPickerPlayPauseRect(p); }
    static Rect castPickerVolDownRect(const Rect& p) { return ::ot::ui::castPickerVolDownRect(p); }
    static Rect castPickerVolUpRect(const Rect& p) { return ::ot::ui::castPickerVolUpRect(p); }
    static Rect castPickerDisconnectRect(const Rect& p) { return ::ot::ui::castPickerDisconnectRect(p); }
    static Rect lyricsFullscreenCloseRect(int w) { return ::ot::ui::lyricsFullscreenCloseRect(w); }
    static Rect lyricsFullscreenPickerRect(int w) { return ::ot::ui::lyricsFullscreenPickerRect(w); }
    static Rect lyricsFullscreenRomanizeRect(int w) { return ::ot::ui::lyricsFullscreenRomanizeRect(w); }
    static Rect lyricsFullscreenSyncRect(int w) { return ::ot::ui::lyricsFullscreenSyncRect(w); }
    static Rect lyricsFullscreenPlusRect(int w) { return ::ot::ui::lyricsFullscreenPlusRect(w); }
    static Rect lyricsFullscreenResetRect(int w) { return ::ot::ui::lyricsFullscreenResetRect(w); }
    static Rect lyricsFullscreenMinusRect(int w) { return ::ot::ui::lyricsFullscreenMinusRect(w); }
    static Rect lyricsFullscreenToggleRect(int h) { return ::ot::ui::lyricsFullscreenToggleRect(h); }
    static Rect lyricsFullscreenSeekRect(int w, int h) { return ::ot::ui::lyricsFullscreenSeekRect(w, h); }
    static Rect lyricsFullscreenLineRect(int w, int h, std::size_t slot, std::size_t shown) {
        return ::ot::ui::lyricsFullscreenLineRect(w, h, slot, shown);
    }
};

} // namespace

bool isTrackSnoozed(const ShellState& state, std::string_view trackId) {
    if (trackId.empty()) return false;
    return std::find(state.snoozedTrackIds.begin(), state.snoozedTrackIds.end(), trackId) !=
           state.snoozedTrackIds.end();
}

bool isSupportCardVisible(const ShellState& state) {
    if (state.supportCardHiddenAt <= 0) return true;
    if (state.nowUnixSeconds <= 0 || state.nowUnixSeconds < state.supportCardHiddenAt) return false;
    return (state.nowUnixSeconds - state.supportCardHiddenAt) >= 60LL * 86'400LL;
}

std::vector<std::size_t> visibleSearchIndices(const ShellState& state) {
    std::vector<std::size_t> indices;
    indices.reserve(state.searchResults.size());
    const bool hideAi = state.aiFilter == "hide";
    for (std::size_t i = 0; i < state.searchResults.size(); ++i) {
        if (hideAi && state.searchResults[i].isAiMarked) continue;
        indices.push_back(i);
    }
    return indices;
}

std::pair<double, double> bpmFilterBounds(BpmPresetFilter filter) {
    switch (filter) {
        case BpmPresetFilter::Calm: return {60.0, 90.0};
        case BpmPresetFilter::Walk: return {100.0, 125.0};
        case BpmPresetFilter::Upbeat: return {125.0, 145.0};
        case BpmPresetFilter::Run: return {150.0, 175.0};
        default: return {0.0, 0.0};
    }
}

std::vector<std::size_t> visibleLikedTrackIndices(const ShellState& state) {
    std::vector<std::size_t> indices;
    indices.reserve(state.likedTracks.size());
    const auto [minBpm, maxBpm] = bpmFilterBounds(state.bpmPresetFilter);
    for (std::size_t i = 0; i < state.likedTracks.size(); ++i) {
        if (state.bpmPresetFilter != BpmPresetFilter::All) {
            const double bpm = state.likedTracks[i].bpm;
            if (bpm <= 0.0 || bpm < minBpm || bpm > maxBpm) continue;
        }
        indices.push_back(i);
    }
    if (state.trackSortColumn == TrackSortColumn::None) return indices;

    const auto lessInsensitive = [](std::wstring_view left, std::wstring_view right) {
        return std::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end(),
            [](wchar_t a, wchar_t b) { return std::towlower(a) < std::towlower(b); });
    };
    const auto equalInsensitive = [](std::wstring_view left, std::wstring_view right) {
        return left.size() == right.size() &&
               std::equal(left.begin(), left.end(), right.begin(),
                          [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); });
    };
    std::stable_sort(indices.begin(), indices.end(), [&](std::size_t leftIdx, std::size_t rightIdx) {
        const auto& a = state.likedTracks[state.trackSortAscending ? leftIdx : rightIdx];
        const auto& b = state.likedTracks[state.trackSortAscending ? rightIdx : leftIdx];
        switch (state.trackSortColumn) {
            case TrackSortColumn::Title:
                if (!equalInsensitive(a.title, b.title)) return lessInsensitive(a.title, b.title);
                return lessInsensitive(a.artist, b.artist);
            case TrackSortColumn::Album:
                if (!equalInsensitive(a.album, b.album)) return lessInsensitive(a.album, b.album);
                return lessInsensitive(a.title, b.title);
            case TrackSortColumn::Added:
                if (a.addedAtUnix != b.addedAtUnix) return a.addedAtUnix < b.addedAtUnix;
                return lessInsensitive(a.title, b.title);
            case TrackSortColumn::Year:
                if (a.releaseYear != b.releaseYear) return a.releaseYear < b.releaseYear;
                return lessInsensitive(a.title, b.title);
            case TrackSortColumn::Plays:
                if (a.playCount != b.playCount) return a.playCount < b.playCount;
                return lessInsensitive(a.title, b.title);
            case TrackSortColumn::Bpm:
                if (a.bpm != b.bpm) return a.bpm < b.bpm;
                return lessInsensitive(a.title, b.title);
            case TrackSortColumn::Key: {
                const std::wstring ak = ot::core::toWide(ot::audio::key::formatForNotation(
                    ot::core::toUtf8(a.camelotKey), ot::core::toUtf8(a.musicalKey), state.keyNotation));
                const std::wstring bk = ot::core::toWide(ot::audio::key::formatForNotation(
                    ot::core::toUtf8(b.camelotKey), ot::core::toUtf8(b.musicalKey), state.keyNotation));
                if (!equalInsensitive(ak, bk)) return lessInsensitive(ak, bk);
                return lessInsensitive(a.title, b.title);
            }
            case TrackSortColumn::Duration:
                if (a.durationMs != b.durationMs) return a.durationMs < b.durationMs;
                return lessInsensitive(a.title, b.title);
            default:
                return leftIdx < rightIdx;
        }
    });
    return indices;
}

bool scrollAnimationActive(const ShellState& state) {
    if (state.scrollThumbDragging) return false;
    for (std::size_t i = 0; i < static_cast<std::size_t>(ScrollSurface::Count); ++i) {
        const auto& scroll = state.scrolls[i];
        if (scroll.physics.moving() || std::abs(scroll.targetOffset - scroll.offset) > 0.25f ||
            std::abs(scroll.velocity) > 0.5f)
            return true;
    }
    return false;
}

bool advanceScrollAnimations(ShellState& state, float deltaSeconds) {
    if (state.retained.ptr && state.retained.ptr->root) {
        const float dt = std::clamp(deltaSeconds, 0.0f, 0.05f);
        if (dt <= 0.0f) return false;
        const std::array<float, static_cast<std::size_t>(ScrollSurface::Count)> before = {
            state.scrolls[0].offset, state.scrolls[1].offset, state.scrolls[2].offset, state.scrolls[3].offset,
            state.scrolls[4].offset, state.scrolls[5].offset, state.scrolls[6].offset, state.scrolls[7].offset,
            state.scrolls[8].offset, state.scrolls[9].offset, state.scrolls[10].offset, state.scrolls[11].offset,
            state.scrolls[12].offset, state.scrolls[13].offset};
        detail::syncScrollStateFromPhysics(state, dt);
        for (std::size_t i = 0; i < before.size(); ++i) {
            if (std::abs(before[i] - state.scrolls[i].offset) > 0.01f) return true;
        }
        return false;
    }
    const float dt = std::clamp(deltaSeconds, 0.0f, 0.05f);
    if (dt <= 0.0f) return false;
    bool changed = false;
    for (std::size_t i = 0; i < static_cast<std::size_t>(ScrollSurface::Count); ++i) {
        const auto surface = static_cast<ScrollSurface>(i);
        const ScrollMetrics metrics = scrollMetrics(state, surface);
        auto& scroll = state.scrolls[i];
        scroll.targetOffset = std::clamp(scroll.targetOffset, 0.0f, metrics.maxOffset);
        const float previous = scroll.offset;
        const double nextMs = scroll.physics.baseMs() + static_cast<double>(dt) * 1000.0;
        scroll.physics.setInstant(state.reduceMotion || !ot::ui::motion::micro());
        scroll.physics.setBounds(0.0f, metrics.maxOffset, scroll.physics.baseMs());
        if (state.scrollThumbDragging && state.scrollDragSurface == surface) {
            scroll.physics.snap(std::clamp(scroll.offset, 0.0f, metrics.maxOffset));
            scroll.offset = scroll.physics.position();
            scroll.targetOffset = scroll.offset;
            scroll.velocity = 0.0f;
            changed = changed || std::abs(previous - scroll.offset) > 0.01f;
            continue;
        }
        if (std::abs(scroll.targetOffset - scroll.physics.target()) > 0.01f) {
            if (state.reduceMotion) scroll.physics.snap(scroll.targetOffset);
            else scroll.physics.glideTo(scroll.targetOffset, ScrollFeel::Glide, scroll.physics.baseMs());
        } else if (std::abs(scroll.offset - scroll.physics.position()) > 0.01f && !scroll.physics.moving()) {
            scroll.physics.snap(std::clamp(scroll.offset, 0.0f, metrics.maxOffset));
        }
        if (state.reduceMotion) {
            scroll.physics.snap(scroll.targetOffset);
        } else {
            scroll.physics.advance(nextMs);
        }
        scroll.offset = scroll.physics.position();
        scroll.targetOffset = scroll.physics.target();
        scroll.velocity = scroll.physics.velocity();
        changed = changed || std::abs(previous - scroll.offset) > 0.01f;
    }
    return changed;
}

void advanceScrollAnimationsForFrame(ShellState& state) {
    const double nowMs = ot::ui::frame::now();
    bool anyMoving = false;
    for (std::size_t i = 0; i < static_cast<std::size_t>(ScrollSurface::Count); ++i) {
        const auto surface = static_cast<ScrollSurface>(i);
        const ScrollMetrics metrics = scrollMetrics(state, surface);
        auto& scroll = state.scrolls[i];
        scroll.physics.setInstant(state.reduceMotion || !ot::ui::motion::micro());
        scroll.physics.setBounds(0.0f, metrics.maxOffset, nowMs);
        if (state.scrollThumbDragging && state.scrollDragSurface == surface) {
            scroll.physics.snap(std::clamp(scroll.offset, 0.0f, metrics.maxOffset));
        } else {
            scroll.targetOffset = std::clamp(scroll.targetOffset, 0.0f, metrics.maxOffset);
            if (std::abs(scroll.targetOffset - scroll.physics.target()) > 0.01f) {
                if (scroll.physics.instant()) scroll.physics.snap(scroll.targetOffset);
                else scroll.physics.glideTo(scroll.targetOffset, ScrollFeel::Glide, nowMs);
            }
            scroll.physics.advance(nowMs);
        }
        scroll.offset = scroll.physics.position();
        scroll.targetOffset = scroll.physics.target();
        scroll.velocity = scroll.physics.velocity();
        if (scroll.physics.moving()) anyMoving = true;
    }
    if (anyMoving) ot::ui::frame::requestNext();
}

std::vector<std::size_t> libraryHistoryOrder(const ShellState& state) {
    std::vector<std::size_t> order;
    order.reserve(state.libraryHistory.size());
    for (std::size_t i = 0; i < state.libraryHistory.size(); ++i) {
        const auto& item = state.libraryHistory[i];
        if (libraryFilterMatches(state, item.track, item.artist, item.album)) order.push_back(i);
    }
    if (state.librarySortMode == LibrarySortMode::Recent) {
        std::reverse(order.begin(), order.end());
        return order;
    }
    const auto lessInsensitive = [](std::wstring_view left, std::wstring_view right) {
        return std::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end(),
            [](wchar_t a, wchar_t b) { return std::towlower(a) < std::towlower(b); });
    };
    std::stable_sort(order.begin(), order.end(), [&](std::size_t first, std::size_t second) {
        const auto& a = state.libraryHistory[first];
        const auto& b = state.libraryHistory[second];
        if (state.librarySortMode == LibrarySortMode::Track) return lessInsensitive(a.track, b.track);
        if (lessInsensitive(a.artist, b.artist)) return true;
        if (lessInsensitive(b.artist, a.artist)) return false;
        return lessInsensitive(a.track, b.track);
    });
    return order;
}

LibraryPreferences loadLibraryPreferences(const nlohmann::json& viewMap, const nlohmann::json& sortMap) {
    constexpr const char* kNativeHistoryKey = "native-history";
    LibraryPreferences result;
    if (viewMap.is_object()) {
        const auto found = viewMap.find(kNativeHistoryKey);
        if (found != viewMap.end() && found->is_string()) {
            const std::string value = found->get<std::string>();
            if (value == "list") result.view = LibraryViewMode::List;
            else if (value == "grid") result.view = LibraryViewMode::Grid;
        }
    }
    if (sortMap.is_object()) {
        const auto found = sortMap.find(kNativeHistoryKey);
        if (found != sortMap.end() && found->is_string()) {
            const std::string value = found->get<std::string>();
            if (value == "recently-added") result.sort = LibrarySortMode::RecentlyAdded;
            else if (value == "track-az") result.sort = LibrarySortMode::Track;
            else if (value == "artist-az") result.sort = LibrarySortMode::Artist;
        }
    }
    return result;
}

void storeLibraryPreferences(nlohmann::json& viewMap, nlohmann::json& sortMap,
                             const LibraryPreferences& preferences) {
    constexpr const char* kNativeHistoryKey = "native-history";
    if (!viewMap.is_object()) viewMap = nlohmann::json::object();
    if (!sortMap.is_object()) sortMap = nlohmann::json::object();

    viewMap[kNativeHistoryKey] = preferences.view == LibraryViewMode::Grid ? "grid" : "list";
    switch (preferences.sort) {
        case LibrarySortMode::RecentlyAdded: sortMap[kNativeHistoryKey] = "recently-added"; break;
        case LibrarySortMode::Track: sortMap[kNativeHistoryKey] = "track-az"; break;
        case LibrarySortMode::Artist: sortMap[kNativeHistoryKey] = "artist-az"; break;
        default: sortMap[kNativeHistoryKey] = "recent"; break;
    }
}

std::optional<int> parseProxyPort(std::wstring_view text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) text.remove_suffix(1);
    if (text.empty()) return 0;
    if (text.size() > 5) return std::nullopt;
    int port = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return std::nullopt;
        port = port * 10 + (ch - L'0');
    }
    if (port <= 0 || port > 65535) return std::nullopt;
    return port;
}

std::wstring formatSavedTimeLabel(int64_t savedMs) {
    const int64_t clamped = (std::max<int64_t>)(0, savedMs);
    std::wostringstream out;
    out << std::fixed << std::setprecision(1);
    if (clamped >= 60'000) out << (static_cast<double>(clamped) / 60'000.0) << L" min saved so far";
    else out << (static_cast<double>(clamped) / 1'000.0) << L" sec saved so far";
    return out.str();
}

bool scrollSettingsToCard(ShellState& state, std::string_view card) {
    std::size_t index = 0;
    if (card == "general" || card == "startup") index = 10;
    else if (card == "appearance" || card == "motion") index = 11;
    else if (card == "library" || card == "local") index = 12;
    else if (card == "shortcuts" || card == "keybindings") index = 13;
    else if (card == "privacy" || card == "diagnostics") index = 3;
    else if (card == "account") index = 0;
    else if (card == "downloads") index = 1;
    else if (card == "playback" || card == "audio") index = 2;
    else if (card == "proxy" || card == "connections") index = 3;
    else if (card == "podcasts" || card == "sync" || card == "offline" || card == "notifications" || card == "catalog") index = 4;
    else if (card == "filters" || card == "ai") index = 5;
    else if (card == "video") index = 6;
    else if (card == "lyrics" || card == "lyrics-settings" || card == "lyrics-panel") index = 7;
    else if (card == "remote" || card == "remote-server" || card == "remote-pairing" || card == "remote-qr" || card == "phone-remote") index = 8;
    else if (card == "integrations" || card == "scrobbling" || card == "discord") index = 14;
    else if (card == "storage" || card == "cache" || card == "crash") index = 15;
    else if (card == "updates" || card == "about") index = 9;
    else return false;

    state.route = Route::Settings;
    state.settingsSearchQuery.clear();
    state.settingsExpandedCards |= (1u << index);
    Window* window = shellUiWindow(state);
    if (!window) return false;
    syncShellWindow(*window, state);
    window->runLayout();
    const std::wstring wanted = L"settings.card." + std::to_wstring(index);
    Widget* header = nullptr;
    std::function<void(Widget*)> visit = [&](Widget* parent) {
        if (!parent || header) return;
        if (parent->tooltip() == wanted && parent->focusable) { header = parent; return; }
        for (const auto& child : parent->children()) visit(child.get());
    };
    visit(window->root());
    if (!header) return false;
    header->scrollIntoView();
    window->runLayout();
    syncShellWindow(*window, state);
    return true;
}

ScrollSurface pageScrollSurface(const ShellState& state, Route route) {
    return scrollSurfaceForRoute(state, route);
}

Route routeFromName(std::string_view name, bool* recognized) {
    if (recognized) *recognized = true;
    std::string normalized(name);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    name = normalized;
    if (name == "home") return Route::Home;
    if (name == "search") return Route::Search;
    if (name == "library") return Route::Library;
    if (name == "album") return Route::Album;
    if (name == "newreleases" || name == "new-releases" || name == "releases") return Route::NewReleases;
    if (name == "localfiles" || name == "local-files") return Route::LocalFiles;
    if (name == "stats" || name == "listening-stats") return Route::Stats;
    if (name == "year-review" || name == "yearreview" || name == "wrapped") return Route::YearReview;
    if (name == "artist") return Route::Artist;
    if (name == "credits" || name == "track-info" || name == "facts") return Route::TrackInfo;
    if (name == "profile" || name == "my-profile") return Route::Profile;
    if (name == "smart-lists" || name == "smartlists" || name == "rule-lists" || name == "rulelists")
        return Route::SmartLists;
    if (name == "radio") return Route::Radio;
    if (name == "station-mix" || name == "listenbrainz-radio" || name == "lb-radio")
        return Route::StationMix;
    if (name == "liked" || name == "liked-songs") return Route::LikedSongs;
    if (name == "blend") return Route::Social;
    if (name == "playlists" || name == "playlist") return Route::Playlists;
    if (name == "downloads" || name == "download") return Route::Downloads;
    if (name == "settings") return Route::Settings;
    if (name == "nowplaying" || name == "now-playing") return Route::NowPlaying;
    if (name == "equalizer" || name == "eq") return Route::Equalizer;
    if (name == "theme-studio" || name == "theme") return Route::ThemeStudio;
    if (name == "sync-studio" || name == "lyrics") return Route::SyncStudio;
    if (name == "podcasts" || name == "podcast") return Route::Podcasts;
    if (name == "audiobooks" || name == "audiobook") return Route::Audiobooks;
    if (name == "social" || name == "jam" || name == "listen-together" || name == "blend") return Route::Social;
    if (recognized) *recognized = false;
    return Route::Home;
}

std::string_view routeName(Route route) {
    switch (route) {
        case Route::Search: return "search";
        case Route::Library: return "library";
        case Route::Album: return "album";
        case Route::LocalFiles: return "local-files";
        case Route::Stats: return "stats";
        case Route::NewReleases: return "new-releases";
        case Route::YearReview: return "year-review";
        case Route::Artist: return "artist";
        case Route::TrackInfo: return "track-info";
        case Route::Profile: return "profile";
        case Route::SmartLists: return "smart-lists";
        case Route::StationMix: return "station-mix";
        case Route::Radio: return "radio";
        case Route::LikedSongs: return "liked-songs";
        case Route::Playlists: return "playlists";
        case Route::Downloads: return "downloads";
        case Route::Settings: return "settings";
        case Route::NowPlaying: return "now-playing";
        case Route::Equalizer: return "equalizer";
        case Route::ThemeStudio: return "theme-studio";
        case Route::SyncStudio: return "sync-studio";
        case Route::Podcasts: return "podcasts";
        case Route::Audiobooks: return "audiobooks";
        case Route::Social: return "social";
        default: return "home";
    }
}

void setRetainedToastHost(Window* host) { g_retainedToastHost = host; }

void pushToast(ShellState& state, ToastKind kind, std::wstring message, int64_t nowMs, int64_t durationMs) {
    (void)nowMs;
    (void)durationMs;
    if (message.empty()) return;
    Window* host = g_retainedToastHost ? g_retainedToastHost : detail::ensureShellWindowImpl(state);
    if (!host) return;
    const ToastSeverity hostKind = kind == ToastKind::Error ? ToastSeverity::Error
                                   : kind == ToastKind::Success ? ToastSeverity::Success
                                   : ToastSeverity::Info;
    Toasts::show(host, std::move(message), hostKind);
}

void setShellWindow(ot::gfx::Window* window) { g_shellWindow = window; }

ot::gfx::Window* shellWindow() { return g_shellWindow; }

void releaseShellResources() {
    g_nowPlayingBackdrop.release();
    g_nowPlayingBackdropActive = false;
    acrylicPanelCache().reset();
}

ot::gfx::Rect albumCoverRectForWindow(const ShellState& state) {
    const Rect content = shellContentRect(state);
    return albumCoverRect(content);
}

void triggerHeartPop(bool liked, bool inPlayerBar) {
    (inPlayerBar ? g_heartPlayerBar : g_heartNowPlaying).start(liked);
    if (g_shellWindow) g_shellWindow->invalidate();
}

void beginShellPageTransition(bool hasOutgoing, Route fromRoute, Route toRoute, bool isBack,
                              bool isForwardHistory, const ShellState& state,
                              std::optional<ot::gfx::Rect> outgoingSlot) {
    const Rect content = shellContentRect(state);
    const ot::ui::PageNav nav = isBack ? ot::ui::PageNav::Back
                                       : (hasOutgoing ? ot::ui::PageNav::Push : ot::ui::PageNav::Replace);
    std::optional<ot::app::SharedCover> outCover;
    if (outgoingSlot && !outgoingSlot->empty()) {
        std::wstring src = fromRoute == Route::Album ? state.albumCover : state.coverFlightSource;
        if (!src.empty()) {
            const float radius = fromRoute == Route::Album ? 10.0f : 8.0f;
            outCover = ot::app::pagetx::imageCover(kTargetCoverOwnerId, *outgoingSlot, radius, src,
                                                   ot::core::toUtf8(src), true);
        }
    }
    g_pageTransition.begin(
        hasOutgoing, nav, isForwardHistory, static_cast<int>(fromRoute), static_cast<int>(toRoute), content,
        std::move(outCover),
        [&](const std::string&, const ot::gfx::Rect&, ot::app::SharedCover& out) -> bool {
            if (!state.coverFlightArmed || state.coverFlightSource.empty()) return false;
            out = ot::app::pagetx::imageCover(
                kOriginCoverOwnerId, state.coverFlightOriginRect, state.coverFlightOriginRadius,
                state.coverFlightSource, ot::core::toUtf8(state.coverFlightSource), true);
            return true;
        },
        state.pageTransitionsEnabled);
}

void markRouteBackNavigation(ShellState& state) {
    state.routeTransitionDirection = -1;
    state.routeTransitionDirectionExplicit = true;
}

void exitNowPlaying(ShellState& state) {
    if (!state.routeBackStack.empty()) {
        state.routeForwardStack.push_back(state.route);
        state.route = state.routeBackStack.back();
        state.routeBackStack.pop_back();
        state.routeNavigatingFromHistory = true;
    } else state.route = Route::Home;
    markRouteBackNavigation(state);
}

namespace {

} // namespace

void mountShellWindow(Window& window, ShellState& state,
                      const ShellState* (*transitionSource)(void*), void* user) {
    detail::mountShellWindowImpl(window, state, transitionSource, user);
}

void syncShellWindow(Window& window, ShellState& state) {
    detail::syncShellWindowImpl(window, state);
}

Window* shellUiWindow(ShellState& state) {
    return detail::ensureShellWindowImpl(state);
}

bool shellOverlayOpen(const ShellState& state, ShellOverlayId overlay) {
    if (!state.retained.ptr || !state.retained.ptr->window || state.retained.ptr->windowLifetime.expired()) return false;
    return detail::shellOverlayOpenImpl(*state.retained.ptr->window, overlay);
}

void openShellOverlay(ShellState& state, ShellOverlayId overlay) {
    Window* window = shellUiWindow(state);
    if (window) detail::openShellOverlayImpl(*window, state, overlay);
}

void closeShellOverlay(ShellState& state, ShellOverlayId overlay) {
    if (!state.retained.ptr || !state.retained.ptr->window || state.retained.ptr->windowLifetime.expired()) return;
    detail::closeShellOverlayImpl(*state.retained.ptr->window, state, overlay);
}

void toggleShellOverlay(ShellState& state, ShellOverlayId overlay) {
    if (shellOverlayOpen(state, overlay)) closeShellOverlay(state, overlay);
    else openShellOverlay(state, overlay);
}

bool handleInput(ShellState& state, const ShellInput& input) {
    return detail::dispatchShellInputImpl(state, input);
}

namespace detail {

namespace {
void activateNavRoute(ShellState& state, Route route);
}

bool isRetainedShellPageRoute(Route route) {
    switch (route) {
        case Route::Home:
        case Route::Search:
        case Route::Library:
        case Route::Album:
        case Route::LocalFiles:
        case Route::Stats:
        case Route::NewReleases:
        case Route::YearReview:
        case Route::Artist:
        case Route::TrackInfo:
        case Route::SmartLists:
        case Route::StationMix:
        case Route::Radio:
        case Route::LikedSongs:
        case Route::Playlists:
        case Route::Downloads:
        case Route::Settings:
        case Route::NowPlaying:
        case Route::Equalizer:
        case Route::ThemeStudio:
        case Route::SyncStudio:
        case Route::Podcasts:
        case Route::Audiobooks:
        case Route::Social:
        case Route::Profile:
            return true;
        default:
            return false;
    }
}

void advanceRetainedShellTransitions(const ShellState& state) {
    const Rect content = shellContentRect(state);
    const double nowMs = g_shellWindow ? ot::ui::frame::now() : static_cast<double>(state.animationTimeMs);
    if ((g_pageTransition.flightActive() || g_pageTransition.pagesRunning(nowMs)) &&
        (state.reduceMotion || !ot::app::pagetx::enabled(state.pageTransitionsEnabled)))
        g_pageTransition.clear();

    if (g_pageTransition.flightActive()) {
        g_pageTransition.update(
            nowMs, content,
            [&](ot::app::SharedCover& out) -> bool {
                if (state.route == Route::Album) {
                    const Rect targetCover = albumCoverRect(content);
                    const bool ready = !state.albumCover.empty() &&
                                       ot::gfx::CoverImageCache::get().request(state.albumCover, 256) != nullptr;
                    out = ot::app::pagetx::imageCover(kTargetCoverOwnerId, targetCover, 10.0f, state.albumCover,
                                                      ot::core::toUtf8(state.albumCover), ready);
                    return true;
                }
                if (state.route == Route::Playlists && !state.selectedPlaylistId.empty()) {
                    const Rect targetCover = playlistDetailCoverRect(content);
                    const std::wstring src = state.coverFlightSource;
                    const bool ready = !src.empty() && ot::gfx::CoverImageCache::get().request(src, 128) != nullptr;
                    out = ot::app::pagetx::imageCover(kTargetCoverOwnerId, targetCover, 8.0f, src,
                                                      ot::core::toUtf8(src), ready);
                    return true;
                }
                return false;
            },
            [&](const std::string&, const ot::gfx::Rect&, ot::app::SharedCover& out) -> bool {
                if (!state.coverFlightArmed || state.coverFlightSource.empty()) return false;
                out = ot::app::pagetx::imageCover(
                    kOriginCoverOwnerId, state.coverFlightOriginRect, state.coverFlightOriginRadius,
                    state.coverFlightSource, ot::core::toUtf8(state.coverFlightSource), true);
                return true;
            });
    }

    if (g_pageTransition.pagesRunning(nowMs) || g_pageTransition.flightAnimating()) {
        ot::ui::frame::requestNext();
    } else if (g_pageTransition.flightPhase() == ot::ui::CoverFlight::Phase::Hold && g_shellWindow) {
        g_shellWindow->invalidateAfter(
            (std::max)(1.0, g_pageTransition.flightWakeAt() - ot::ui::frame::realNow() + 1.0));
    } else {
        g_pageTransition.finishIfIdle();
    }
}

const std::array<std::pair<std::string_view, std::wstring_view>, 8>& radioCountries() {
    return DetailBridge::radioCountries();
}
void paintNowPlayingSurface(ot::gfx::Renderer& r, const ShellState& state) {
    paintNowPlayingRetainedSurface(r, state);
}
void paintRetainedShellChrome(ot::gfx::Renderer& r, const ShellState& state) {
    r.setInterfaceFont(state.uiFont);
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();
    g_hoverTracker.rects.clear();
    g_hoverTracker.hasFrame = true;
    g_hoverTracker.recording = true;
    g_hoverAnyRunning = false;
    if (state.route != Route::NowPlaying) paintSidebar(r, state);
    if (state.route != Route::NowPlaying) paintPlayerBar(r, state);
    if (state.queueDrawerOpen) paintQueueDrawer(r, state);
    paintTitleBar(r, state);
    if (g_shellWindow) {
        const bool edgeEnabled = state.edgeLightEnabled && !state.reduceMotion && ot::ui::motion::micro();
        g_edgeLight.paint(r, *g_shellWindow, state.theme, edgeEnabled, state.playbackPlaying,
                          g_shellWindow->cornerRadius());
    }
    g_hoverTracker.recording = false;
    // Keep solid obsidian/paper chrome true to token hex (straight-alpha D2D noise lifts #0F0D0B; cap subtly).
    if (state.grainEnabled && state.route == Route::NowPlaying)
        r.drawEmbeddedTiledImage(L"textures/noise-tile.png", {0.0f, 0.0f, w, h}, 0.015f);
}
void paintNowPlayingTransition(ot::gfx::Renderer& r, const ShellState& state, const ShellState* transitionFrom) {
    if (!transitionFrom || transitionFrom->route != Route::NowPlaying || state.route == Route::NowPlaying ||
        state.reduceMotion || !ot::app::pagetx::enabled(state.pageTransitionsEnabled)) return;
    const double nowMs = g_shellWindow ? ot::ui::frame::now() : static_cast<double>(state.animationTimeMs);
    if (!g_pageTransition.pagesRunning(nowMs)) return;
    const PageLayer outgoing = g_pageTransition.outgoing(nowMs);
    const float alpha = outgoing.alpha * g_pageTransition.outAlpha();
    if (alpha <= 0.004f) return;
    const Rect previousHost = shellPageHostRect(*transitionFrom);
    r.pushClip(previousHost);
    r.pushTranslation(outgoing.dx, outgoing.dy);
    r.pushOpacityLayer(previousHost, alpha);
    paintNowPlayingRetainedSurface(r, *transitionFrom);
    r.popOpacityLayer();
    r.popTransform();
    r.popClip();
}
void activateNavigationRoute(ShellState& state, Route route) { activateNavRoute(state, route); }
void activateNowPlayingBack(ShellState& state) { exitNowPlaying(state); }
Rect playerBarTrackRect(const ShellState& state) { return ::ot::ui::playerBarTrackRect(state); }
Rect playerBarSeekRect(const ShellState& state) { return ::ot::ui::playerBarSeekRect(state); }
Rect playerBarToggleRect(const ShellState& state) { return ::ot::ui::playerBarToggleRect(state); }
Rect playerBarShuffleRect(const ShellState& state) { return ::ot::ui::playerBarShuffleRect(state); }
Rect playerBarPreviousRect(const ShellState& state) { return ::ot::ui::playerBarPreviousRect(state); }
Rect playerBarNextRect(const ShellState& state) { return ::ot::ui::playerBarNextRect(state); }
Rect playerBarRepeatRect(const ShellState& state) { return ::ot::ui::playerBarRepeatRect(state); }
Rect playerBarLikeRect(const ShellState& state) { return ::ot::ui::playerBarLikeRect(state); }
Rect playerBarExpandRect(const ShellState& state) { return ::ot::ui::playerBarExpandRect(state); }
Rect playerBarMiniPlayerRect(const ShellState& state) { return ::ot::ui::playerBarMiniPlayerRect(state); }
Rect playerBarVolumeRect(const ShellState& state) { return ::ot::ui::playerBarVolumeRect(state); }
Rect playerBarVisualizerRect(const ShellState& state) { return ::ot::ui::playerBarVisualizerRect(state); }
Rect playerBarQueueRect(const ShellState& state) { return ::ot::ui::playerBarQueueRect(state); }
Rect playerBarLyricsRect(const ShellState& state) { return ::ot::ui::playerBarLyricsRect(state); }
Rect playerBarVideoRect(const ShellState& state) { return ::ot::ui::playerBarVideoRect(state); }
Rect playerBarCastRect(const ShellState& state) { return ::ot::ui::playerBarCastRect(state); }
Rect playerBarSocialRect(const ShellState& state) { return ::ot::ui::playerBarSocialRect(state); }
Rect queueDrawerPanelRect(const ShellState& state) { return ::ot::ui::queueDrawerPanelRect(state); }
Rect queueDrawerCloseRect(const Rect& panel) { return ::ot::ui::queueDrawerCloseRect(panel); }
Rect queueDrawerHistoryRect(const Rect& panel) { return ::ot::ui::queueDrawerHistoryRect(panel); }
Rect queueDrawerAddButtonRect(const Rect& panel) { return ::ot::ui::queueDrawerAddButtonRect(panel); }
Rect queueDrawerTabRect(const Rect& panel, std::size_t index) { return ::ot::ui::queueDrawerTabRect(panel, index); }
Rect queueDrawerSmartOrderRect(const Rect& panel) { return ::ot::ui::queueDrawerSmartOrderRect(panel); }
Rect queueDrawerClearRect(const Rect& panel) { return ::ot::ui::queueDrawerClearRect(panel); }
Rect queueDrawerRowUpRect(const Rect& row) { return ::ot::ui::queueDrawerRowUpRect(row); }
Rect queueDrawerRowDownRect(const Rect& row) { return ::ot::ui::queueDrawerRowDownRect(row); }
Rect queueDrawerRowRemoveRect(const Rect& row) { return ::ot::ui::queueDrawerRowRemoveRect(row); }
int queueFirstUpcoming(const ShellState& state) { return ::ot::ui::queueFirstUpcoming(state); }
QueuePanelLayout queuePanelLayout(const ShellState& state) { return ::ot::ui::queuePanelLayout(state); }
Rect shellContentRect(const ShellState& state) { return DetailBridge::shellContentRect(state); }
Rect shellPageHostRect(const ShellState& state) { return ::ot::ui::shellPageHostRect(state); }
std::size_t scrollIndexFor(ScrollSurface surface) { return DetailBridge::scrollIndex(surface); }
ScrollSurface scrollSurfaceForRouteImpl(const ShellState& state, Route route) {
    return DetailBridge::scrollSurfaceForRoute(state, route);
}
ScrollLayoutInfo scrollLayoutInfo(const ShellState& state, ScrollSurface surface) {
    const ScrollMetrics m = DetailBridge::scrollMetrics(state, surface);
    ScrollLayoutInfo info;
    info.viewport = m.viewport;
    info.contentHeight = m.contentHeight;
    info.maxOffset = m.maxOffset;
    info.wheelStep = m.rowHeight > 0.0f ? (m.rowHeight + m.rowGap) * 3.0f : 144.0f;
    return info;
}

void paintElevatedPanel(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius) {
    DetailBridge::paintElevatedPanel(r, s, bounds, radius);
}
void paintControlSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius,
                         bool active, bool primary, bool disabled) {
    DetailBridge::paintControlSurface(r, s, bounds, radius, active, primary, disabled);
}
void paintButtonLabel(ot::gfx::Renderer& r, std::wstring_view text, const Rect& bounds, float fontSize,
                      Color color, bool bold, TextFont font) {
    DetailBridge::paintButtonLabel(r, text, bounds, fontSize, color, bold, font);
}
void paintCoverArt(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, std::wstring_view coverSource,
                   float radius, std::wstring_view glyph, float opacity) {
    DetailBridge::paintCoverArt(r, s, bounds, coverSource, radius, glyph, opacity);
}
void paintRichLyricLine(ot::gfx::Renderer& r, const Rect& bounds, const ot::lyrics::RichLyrics& doc,
                        std::size_t index, int64_t adjustedPosMs, bool showRomanize, bool smooth,
                        const ot::gfx::Theme& theme, float fontSize, bool active) {
    DetailBridge::paintRichLyricLine(r, bounds, doc, index, adjustedPosMs, showRomanize, smooth, theme, fontSize, active);
}
std::wstring lyricsSourceUpperBadge(std::string_view source) { return DetailBridge::lyricsSourceUpperBadge(source); }
std::wstring formatPlaybackTime(int64_t ms) { return DetailBridge::formatPlaybackTime(ms); }
std::wstring formatLyricsOffsetShort(int ms) { return DetailBridge::formatLyricsOffsetShort(ms); }
void ensureRemoteQrMatrix(ShellState& state) { DetailBridge::ensureRemoteQrMatrix(state); }

Rect radioCountryRect(const ShellState& s, const Rect& c) { return DetailBridge::radioCountryRect(s, c); }
Rect radioCountryOptionRect(const ShellState& s, const Rect& c, std::size_t i) {
    return DetailBridge::radioCountryOptionRect(s, c, i);
}
Rect radioCustomPanelRect(const Rect& c) { return DetailBridge::radioCustomPanelRect(c); }
Rect radioCustomNameRect(const Rect& p) { return DetailBridge::radioCustomNameRect(p); }
Rect radioCustomUrlRect(const Rect& p) { return DetailBridge::radioCustomUrlRect(p); }
Rect radioCustomSaveRect(const Rect& p) { return DetailBridge::radioCustomSaveRect(p); }
Rect radioCustomCancelRect(const Rect& p) { return DetailBridge::radioCustomCancelRect(p); }
Rect lyricsPickerPanelRect(int w, int h) { return DetailBridge::lyricsPickerPanelRect(w, h); }
Rect lyricsPickerRowRect(const Rect& p, int i) { return DetailBridge::lyricsPickerRowRect(p, i); }
Rect lyricsPickerAutoRect(const Rect& p) { return DetailBridge::lyricsPickerAutoRect(p); }
Rect lyricsPickerNoneRect(const Rect& p) { return DetailBridge::lyricsPickerNoneRect(p); }
Rect lyricsPickerCloseRect(const Rect& p) { return DetailBridge::lyricsPickerCloseRect(p); }
Rect remoteQrPanelRect(int w, int h) { return DetailBridge::remoteQrPanelRect(w, h); }
Rect remoteQrRotateRect(const Rect& p) { return DetailBridge::remoteQrRotateRect(p); }
Rect remoteQrCloseRect(const Rect& p) { return DetailBridge::remoteQrCloseRect(p); }
Rect videoPickerPanelRect(int w, int h) { return DetailBridge::videoPickerPanelRect(w, h); }
Rect videoPickerRowRect(const Rect& p, int i) { return DetailBridge::videoPickerRowRect(p, i); }
Rect videoPickerOriginalRect(const Rect& p) { return DetailBridge::videoPickerOriginalRect(p); }
Rect videoPickerDisableRect(const Rect& p) { return DetailBridge::videoPickerDisableRect(p); }
Rect videoPickerCloseRect(const Rect& p) { return DetailBridge::videoPickerCloseRect(p); }
Rect castPickerPanelRect(int w, int h) { return DetailBridge::castPickerPanelRect(w, h); }
Rect castPickerScanRect(const Rect& p) { return DetailBridge::castPickerScanRect(p); }
Rect castPickerCloseRect(const Rect& p) { return DetailBridge::castPickerCloseRect(p); }
Rect castPickerDeviceRowRect(const Rect& p, int i) { return DetailBridge::castPickerDeviceRowRect(p, i); }
Rect castPickerPlayPauseRect(const Rect& p) { return DetailBridge::castPickerPlayPauseRect(p); }
Rect castPickerVolDownRect(const Rect& p) { return DetailBridge::castPickerVolDownRect(p); }
Rect castPickerVolUpRect(const Rect& p) { return DetailBridge::castPickerVolUpRect(p); }
Rect castPickerDisconnectRect(const Rect& p) { return DetailBridge::castPickerDisconnectRect(p); }
Rect lyricsFullscreenCloseRect(int w) { return DetailBridge::lyricsFullscreenCloseRect(w); }
Rect lyricsFullscreenPickerRect(int w) { return DetailBridge::lyricsFullscreenPickerRect(w); }
Rect lyricsFullscreenRomanizeRect(int w) { return DetailBridge::lyricsFullscreenRomanizeRect(w); }
Rect lyricsFullscreenSyncRect(int w) { return DetailBridge::lyricsFullscreenSyncRect(w); }
Rect lyricsFullscreenPlusRect(int w) { return DetailBridge::lyricsFullscreenPlusRect(w); }
Rect lyricsFullscreenResetRect(int w) { return DetailBridge::lyricsFullscreenResetRect(w); }
Rect lyricsFullscreenMinusRect(int w) { return DetailBridge::lyricsFullscreenMinusRect(w); }
Rect lyricsFullscreenToggleRect(int h) { return DetailBridge::lyricsFullscreenToggleRect(h); }
Rect lyricsFullscreenSeekRect(int w, int h) { return DetailBridge::lyricsFullscreenSeekRect(w, h); }
Rect lyricsFullscreenLineRect(int w, int h, std::size_t slot, std::size_t shown) {
    return DetailBridge::lyricsFullscreenLineRect(w, h, slot, shown);
}

void clearProxyInputFocusState(ShellState& state, bool blurAll) {
    clearProxyInputFocus(state, blurAll);
}
bool isCustomProxyModeState(std::string_view mode) {
    return isCustomProxyMode(mode);
}

namespace {

template <typename Fn>
ControlSlotDesc makeButtonSlot(const Rect& rect, Fn&& onClick, FocusShape shape = FocusShape::Rect,
                               bool focusable = true) {
    ControlSlotDesc d;
    d.rect = rect;
    d.focusShape = shape;
    d.focusable = focusable;
    d.onClick = std::forward<Fn>(onClick);
    return d;
}

void activateNavRoute(ShellState& state, Route route) {
    state.route = route;
    if (route == Route::StationMix) state.stationMixBackRoute = Route::Radio;
    if (state.route == Route::Profile && state.profileName.empty() && !state.profileLoading)
        state.requestLoadProfile = true;
    state.searchFocused = state.route == Route::Search;
    state.searchSuggestionsOpen = state.searchFocused && !state.query.empty() && state.query.size() <= 3;
    state.searchSuggestionIndex = 0;
    state.libraryFilterFocused = false;
    state.localFilesFilterFocused = false;
    state.youtubeUrlFocused = false;
    state.lyricsTextFocused = false;
    state.autoEqSearchFocused = false;
    state.autoEqSuggestionsOpen = false;
    state.podcastQueryFocused = false;
    state.jamInviteFocused = false;
    state.blendInviteFocused = false;
    state.listenBrainzUsernameFocused = false;
    state.radioSearchFocused = false;
    state.smartListNameFocused = false;
    state.smartListValueFocused = false;
    state.stationMixNameFocused = false;
    state.stationMixArtistFocused = false;
    state.stationMixTagsFocused = false;
    state.stationMixEraFromFocused = false;
    state.stationMixEraToFocused = false;
    state.playlistNameFocused = false;
    state.playlistDescriptionFocused = false;
    state.playlistImportUrlFocused = false;
    clearProxyInputFocus(state, true);
}

void playCardItem(ShellState& state, const HomeShelfCard& cardItem, Route backRoute) {
    if (cardItem.isLocal()) {
        state.requestPlaybackPath = cardItem.localPath;
        state.requestPlaybackTitle = cardItem.title;
        state.requestPlaybackArtist = cardItem.subtitle;
        state.requestPlaybackDurationMs = cardItem.durationMs;
    } else if (cardItem.kind == "song" || cardItem.kind == "video") {
        const std::string vid = !cardItem.id.empty() ? cardItem.id : cardItem.browseId;
        state.requestPlayTrack = {};
        state.requestPlayTrack.active = true;
        state.requestPlayTrack.videoId = vid;
        state.requestPlayTrack.trackId = !vid.empty() ? ("yt:" + vid) : std::string();
        state.requestPlayTrack.title = cardItem.title;
        state.requestPlayTrack.artist = cardItem.subtitle;
        state.requestPlayTrack.coverSource = cardItem.coverSource;
        state.requestPlayTrack.durationMs = cardItem.durationMs;
    } else if (cardItem.kind == "artist") {
        state.requestOpenArtistId = !cardItem.browseId.empty() ? cardItem.browseId : cardItem.id;
        state.artistBackRoute = backRoute;
        state.artistLoading = true;
        state.artistStatus = L"Loading artist details…";
        state.route = Route::Artist;
    } else {
        state.requestOpenShelfCardId = cardItem.id;
        state.requestOpenShelfCardBrowseId = cardItem.browseId;
        state.requestOpenShelfCardKind = cardItem.kind;
    }
}

} // namespace

void setSearchFilter(ShellState& state, SearchFilterMode mode) {
    if (state.searchFilter == mode) return;
    state.searchFilter = mode;
    state.searchFocused = false;
    state.searchSuggestionsOpen = false;
    state.searchResults.clear();
    state.searchError.clear();
    state.searchInProgress = false;
    state.searchLoadingMore = false;
    state.searchContinuation.clear();
    state.searchHasMore = false;
    state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
    if (!state.query.empty()) state.requestSearchRefresh = true;
}

void applyTextFieldChange(ShellState& state, FieldId id) {
    switch (id) {
        case FieldId::SearchQuery:
            state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
            state.searchMoodPageActive = false;
            state.searchMoodShelves.clear();
            state.searchMoodError.clear();
            state.searchSuggestionsOpen = state.searchFocused && !state.query.empty() && state.query.size() <= 3;
            state.searchSuggestionIndex = 0;
            break;
        case FieldId::LibraryFilter:
            state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Library)] = {};
            break;
        case FieldId::LocalFilesFilter:
            state.scrolls[DetailBridge::scrollIndex(ScrollSurface::LocalFiles)] = {};
            break;
        case FieldId::DownloadsUrl:
            state.downloadInputError.clear();
            break;
        case FieldId::AutoEqSearch:
            state.autoEqResults.clear();
            state.autoEqSelection = 0;
            state.autoEqSuggestionsOpen = true;
            state.autoEqSearching = state.autoEqSearchQuery.size() >= 2;
            state.autoEqStatus = state.autoEqSearching ? L"Searching AutoEq…" : L"Type at least two characters to search.";
            state.requestAutoEqSearch = true;
            break;
        case FieldId::ProxyHost:
        case FieldId::ProxyPort:
        case FieldId::ProxyUser:
        case FieldId::ProxyPassword:
            state.proxyInputsDirty = true;
            state.proxyError.clear();
            break;
        case FieldId::StationMixArtist:
            state.stationMixDraftSeedsDirty = true;
            state.stationMixSearchResults.clear();
            break;
        case FieldId::StationMixTags:
            state.stationMixDraftSeedsDirty = true;
            break;
        default:
            break;
    }
}

bool submitTextField(ShellState& state, FieldId id, bool shiftPressed) {
    switch (id) {
        case FieldId::SearchQuery:
            if (state.searchSuggestionsOpen) {
                const std::size_t recentCount = (std::min<std::size_t>)(3, state.recentSearches.size());
                if (state.searchSuggestionIndex < recentCount) {
                    state.query = state.recentSearches[state.searchSuggestionIndex].title;
                    state.searchFilter = SearchFilterMode::YouTubeSongs;
                    state.searchResults.clear();
                    state.searchError.clear();
                    state.searchContinuation.clear();
                    state.searchHasMore = false;
                }
                state.searchSuggestionsOpen = false;
                state.requestSearchRefresh = true;
                return true;
            }
            if (shiftPressed && !state.searchResults.empty()) {
                queueSearchResult(state, 0);
                return false;
            }
            return true;
        case FieldId::LibraryFilter:
            return true;
        case FieldId::ListenBrainzUsername:
            if (!state.analyticsImportBusy) state.requestImportListenBrainzUsername = true;
            return true;
        case FieldId::DownloadsUrl:
            state.requestYouTubeDownload = true;
            return true;
        case FieldId::PlaylistImportUrl:
            if (!state.playlistImportBusy) {
                if (state.playlistImportUrl.empty()) state.playlistStatus = L"Paste a service playlist link first.";
                else state.requestImportPlaylistLink = true;
            }
            return true;
        case FieldId::PlaylistName:
            state.playlistNameFocused = false;
            state.playlistDescriptionFocused = true;
            return false;
        case FieldId::PlaylistDescription:
            state.requestSavePlaylistDetails = true;
            return true;
        case FieldId::AutoEqSearch:
            if (!state.autoEqResults.empty()) {
                const int selected = std::clamp(
                    state.autoEqSelection, 0,
                    static_cast<int>((std::min<std::size_t>)(3, state.autoEqResults.size())) - 1);
                requestAutoEqProfile(state, static_cast<std::size_t>(selected));
                return true;
            }
            state.requestAutoEqSearch = true;
            return false;
        case FieldId::ProxyHost:
        case FieldId::ProxyPort:
        case FieldId::ProxyUser:
        case FieldId::ProxyPassword:
            clearProxyInputFocus(state, false);
            state.proxyInputsDirty = false;
            state.requestProxySettingsChange = true;
            return true;
        case FieldId::PodcastQuery:
            state.requestPodcastSearch = true;
            return true;
        case FieldId::RadioSearch:
            if (!state.radioLoading) {
                state.radioSearchOffset = 0;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Radio)] = {};
                state.requestRadioSearch = true;
            }
            return true;
        case FieldId::SmartListValue:
            state.requestSmartListAddRule = true;
            return true;
        case FieldId::StationMixName:
            state.stationMixNameFocused = false;
            state.stationMixArtistFocused = true;
            return false;
        case FieldId::StationMixArtist:
            state.requestStationMixSearch = true;
            return true;
        case FieldId::StationMixTags:
            state.requestStationMixGenerate = true;
            return true;
        case FieldId::StationMixEraFrom:
            state.stationMixEraFromFocused = false;
            state.stationMixEraToFocused = true;
            return false;
        case FieldId::StationMixEraTo:
            state.requestStationMixGenerate = true;
            return true;
        case FieldId::JamInvite:
            state.requestJamJoin = true;
            return true;
        case FieldId::BlendInvite:
            state.requestBlendJoin = true;
            return true;
        default:
            return false;
    }
}

void collectSidebarControls(ShellState& state, std::vector<ControlSlotDesc>& out) {
    const SidebarGeometry g(state);
    auto button = [&](Rect rect, std::string key, auto action, bool scroll = true, std::wstring tip = {}) {
        auto slot = makeButtonSlot(rect, action);
        slot.focusKey = std::move(key);
        slot.inSidebarScroll = scroll;
        slot.tooltip = std::move(tip);
        out.push_back(std::move(slot));
    };
    if (g.layout.compact) {
        for (std::size_t i = 0; i < kPrimaryNav.size(); ++i)
            button(compactNavRect(state, i), "compact-" + std::to_string(i),
                   [&state, i](const ShellInput&, const Rect&) { activateNavRoute(state, kPrimaryNav[i].route); }, false);
        button(compactNavRect(state, 3), "compact-more", [&state](const ShellInput&, const Rect& rect) {
            std::vector<MenuItem> items;
            for (const auto& item : kMoreNav)
                items.push_back({item.label, "", L"", [&state, route = item.route] { activateNavRoute(state, route); }});
            items.push_back(MenuItem::sep());
            items.push_back({L"Liked Songs", "", L"", [&state] { activateNavRoute(state, Route::LikedSongs); }});
            items.push_back({L"Playlists", "", L"", [&state] { activateNavRoute(state, Route::Playlists); }});
            items.push_back({L"Settings", "", L"", [&state] { activateNavRoute(state, Route::Settings); }});
            Menu::open(shellUiWindow(state), {rect.left, rect.top}, std::move(items), true);
        }, false);
        return;
    }
    for (std::size_t i = 0; i < kPrimaryNav.size(); ++i)
        button(g.primary(i), "sidebar-primary-" + std::to_string(i),
               [&state, i](const ShellInput&, const Rect&) { activateNavRoute(state, kPrimaryNav[i].route); },
               true, kPrimaryNav[i].label);
    button(g.moreToggle(), "sidebar-more", [&state](const ShellInput&, const Rect&) {
        state.moreNavExpanded = !state.moreNavExpanded;
    }, true, L"More");
    button(g.moreAction(), "sidebar-collapse", [&state](const ShellInput&, const Rect&) {
        state.sidebarCollapsed = !state.sidebarCollapsed;
        state.requestSidebarPreferencesChange = true;
    }, true, g.layout.collapsed ? L"Expand sidebar" : L"Collapse sidebar");
    if (g.showMore) {
        for (std::size_t i = 0; i < kMoreNav.size(); ++i)
            button(g.extra(i), "sidebar-more-" + std::to_string(i),
                   [&state, i](const ShellInput&, const Rect&) { activateNavRoute(state, kMoreNav[i].route); },
                   true, kMoreNav[i].label);
    }
    button(g.add(), "sidebar-add", [&state](const ShellInput&, const Rect& bounds) {
        Menu::open(shellUiWindow(state), {bounds.left, bounds.bottom + 4.0f}, buildSidebarPlusMenuItems(state));
    }, true, L"Create or import playlist");
    button(g.liked(), "sidebar-liked", [&state](const ShellInput&, const Rect&) {
        activateNavRoute(state, Route::LikedSongs);
    }, true, L"Liked Songs");
    for (std::size_t i = 0; i < state.localPlaylists.size(); ++i) {
        const std::string pid = state.localPlaylists[i].id;
        auto slot = makeButtonSlot(g.playlist(i), [&state, pid](const ShellInput&, const Rect&) {
            const auto it = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                         [&pid](const auto& pl) { return pl.id == pid; });
            if (it == state.localPlaylists.end()) return;
            const std::size_t idx = static_cast<std::size_t>(it - state.localPlaylists.begin());
            state.selectedPlaylistId = it->id;
            state.selectedPlaylistIndex = idx;
            state.playlistNameInput = it->name;
            state.playlistDescriptionInput = it->description;
            state.selectedPlaylistTrack = 0;
            state.playlistStatus.clear();
            state.scrolls[DetailBridge::scrollIndex(ScrollSurface::PlaylistTracks)] = {};
            activateNavRoute(state, Route::Playlists);
        });
        slot.focusKey = "sidebar-playlist-" + pid;
        slot.inSidebarScroll = true;
        slot.tooltip = state.localPlaylists[i].name;
        slot.onRightClick = [&state, pid](const ShellInput& in, const Rect&) {
            const auto it = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                         [&pid](const auto& pl) { return pl.id == pid; });
            if (it == state.localPlaylists.end()) return;
            const std::size_t idx = static_cast<std::size_t>(it - state.localPlaylists.begin());
            Menu::open(shellUiWindow(state), {in.x, in.y}, buildSidebarPlaylistMenuItems(state, idx));
        };
        out.push_back(std::move(slot));
    }
    for (std::size_t i = 0; i < state.sidebarSmartLists.size(); ++i) {
        button(g.smartList(i, state.localPlaylists.size()), "sidebar-smart-" + state.sidebarSmartLists[i].first,
               [&state, id = state.sidebarSmartLists[i].first](const ShellInput&, const Rect&) {
                   state.activePlaylistContextId = id;
                   activateNavRoute(state, Route::SmartLists);
               }, true, state.sidebarSmartLists[i].second);
    }
    button(g.settings(), "sidebar-settings", [&state](const ShellInput&, const Rect&) {
        activateNavRoute(state, Route::Settings);
    }, false, L"Settings");
}

void collectTitleBarControls(ShellState& state, std::vector<ControlSlotDesc>& out) {
    const TitleBarLayout layout(static_cast<float>(state.windowWidth), state.systemCaptionWidthDip,
                                state.route == Route::NowPlaying, state.castConnected);
    if (state.offlineBannerActive || state.sessionExpiredBanner) {
        const float width = static_cast<float>(state.windowWidth);
        const Rect retry{width - 96.0f, kTitleBarHeight + 4.0f, width - 14.0f, kTitleBarHeight + 26.0f};
        auto retrySlot = makeButtonSlot(retry, [&state](const ShellInput&, const Rect&) {
            state.requestRetryConnection = true;
        }, FocusShape::Rect);
        retrySlot.focusKey = "offline-banner-retry";
        retrySlot.tooltip = ot::core::trW(L"Retry connection");
        out.push_back(std::move(retrySlot));
    }
    if (!layout.nowPlayingCollapse.empty()) {
        auto np = makeButtonSlot(layout.nowPlayingCollapse, [&state](const ShellInput&, const Rect&) {
            exitNowPlaying(state);
        }, FocusShape::Rect);
        np.tooltip = ot::core::trW(L"Collapse Now Playing");
        out.push_back(std::move(np));
    }
    if (!layout.back.empty()) out.push_back(makeButtonSlot(layout.back, [&state](const ShellInput&, const Rect&) {
        if (!state.routeBackStack.empty()) {
            const auto curSurf = scrollSurfaceForRoute(state, state.route);
            state.routeForwardStack.push_back(state.route);
            state.routeForwardScrolls.push_back(curSurf != ScrollSurface::Count ? state.scrolls[scrollIndexFor(curSurf)].offset : 0.0f);
            state.route = state.routeBackStack.back();
            state.routeBackStack.pop_back();
            if (!state.routeBackScrolls.empty()) {
                const float saved = state.routeBackScrolls.back();
                state.routeBackScrolls.pop_back();
                const auto dstSurf = scrollSurfaceForRoute(state, state.route);
                if (dstSurf != ScrollSurface::Count) state.scrolls[scrollIndexFor(dstSurf)].offset = saved;
            }
            state.routeNavigatingFromHistory = true;
            markRouteBackNavigation(state);
        }
    }, FocusShape::Rect, !state.routeBackStack.empty()));
    if (!layout.forward.empty()) out.push_back(makeButtonSlot(layout.forward, [&state](const ShellInput&, const Rect&) {
        if (!state.routeForwardStack.empty()) {
            const auto curSurf = scrollSurfaceForRoute(state, state.route);
            state.routeBackStack.push_back(state.route);
            state.routeBackScrolls.push_back(curSurf != ScrollSurface::Count ? state.scrolls[scrollIndexFor(curSurf)].offset : 0.0f);
            state.route = state.routeForwardStack.back();
            state.routeForwardStack.pop_back();
            if (!state.routeForwardScrolls.empty()) {
                const float saved = state.routeForwardScrolls.back();
                state.routeForwardScrolls.pop_back();
                const auto dstSurf = scrollSurfaceForRoute(state, state.route);
                if (dstSurf != ScrollSurface::Count) state.scrolls[scrollIndexFor(dstSurf)].offset = saved;
            }
            state.routeNavigatingFromHistory = true;
        }
    }, FocusShape::Rect, !state.routeForwardStack.empty()));
    if (!layout.account.empty()) out.push_back(makeButtonSlot(layout.account, [&state](const ShellInput&, const Rect& bounds) {
        Menu::open(shellUiWindow(state), {bounds.left, bounds.bottom + 4.0f}, buildCatalogMenuItems(state));
    }, FocusShape::Pill));
    if (state.privateSessionActive && state.windowWidth >= 760) {
        const Rect chip{layout.account.right + 10.0f, 9.0f, layout.account.right + 102.0f, 31.0f};
        const float rightGuard = !layout.castPill.empty() ? layout.castPill.left : layout.minimize.left;
        if (chip.right + 12.0f < rightGuard) {
            auto ps = makeButtonSlot(chip, [&state](const ShellInput&, const Rect&) {
                state.requestTogglePrivateSession = true;
            }, FocusShape::Pill);
            ps.tooltip = ot::core::trW(L"Private session active — click to end");
            out.push_back(std::move(ps));
        }
    }
    if (!layout.castPill.empty()) {
        auto cp = makeButtonSlot(layout.castPill, [&state](const ShellInput&, const Rect&) {
            openShellOverlay(state, ShellOverlayId::CastPicker);
        }, FocusShape::Pill);
        cp.tooltip = ot::core::trW(L"Active cast session — click to manage");
        out.push_back(std::move(cp));
    }
    out.push_back(makeButtonSlot(layout.minimize,
                                 [&state](const ShellInput&, const Rect&) {
                                     state.requestWindowAction = WindowAction::Minimize;
                                 }, FocusShape::Rect));
    out.push_back(makeButtonSlot(layout.maximize,
                                 [&state](const ShellInput&, const Rect&) {
                                     state.requestWindowAction = WindowAction::MaximizeRestore;
                                 }, FocusShape::Rect));
    out.push_back(makeButtonSlot(layout.close,
                                 [&state](const ShellInput&, const Rect&) {
                                     state.requestWindowAction = WindowAction::Close;
                                 }, FocusShape::Rect));
}

void collectPlayerBarControls(ShellState& state, std::vector<ControlSlotDesc>& out) {
    const auto first = out.size();
    out.push_back(makeButtonSlot(playerBarTrackRect(state), [&state](const ShellInput&, const Rect&) {
        if (state.windowWidth >= 600 || state.playbackActive || state.playbackConnecting)
            state.route = Route::NowPlaying;
    }));
    out.push_back(makeButtonSlot(playerBarShuffleRect(state), [&state](const ShellInput&, const Rect&) {
        state.requestShuffleToggle = true;
    }));
    out.push_back(makeButtonSlot(playerBarPreviousRect(state), [&state](const ShellInput&, const Rect&) {
        state.requestPreviousTrack = true;
    }));
    out.push_back(makeButtonSlot(playerBarToggleRect(state), [&state](const ShellInput&, const Rect&) {
        if (state.playbackActive || state.playbackConnecting || !state.queueRows.empty() ||
            !state.libraryHistory.empty() || !state.likedTracks.empty()) {
            state.requestTogglePlayback = true;
            return;
        }
        for (const auto& shelf : state.homeShelves) {
            for (const auto& card : shelf.items) {
                if (card.isLocal() || card.kind == "song" || card.kind == "video") {
                    state.requestTogglePlayback = true;
                    return;
                }
            }
        }
    }, FocusShape::Circle));
    out.push_back(makeButtonSlot(playerBarNextRect(state), [&state](const ShellInput&, const Rect&) {
        state.requestNextTrack = true;
    }));
    out.push_back(makeButtonSlot(playerBarRepeatRect(state), [&state](const ShellInput&, const Rect&) {
        state.requestRepeatCycle = true;
    }));
    if (state.playbackActive && !state.playbackIsRadio && state.playbackDurationMs > 0) {
        ControlSlotDesc seek;
        seek.rect = playerBarSeekRect(state);
        seek.focusShape = FocusShape::Pill;
        seek.draggable = true;
        const auto applySeek = [&state](const ShellInput& in, const Rect& wb) {
            if (state.playbackDurationMs <= 0 || wb.width() <= 0.0f) return;
            const float ratio = std::clamp((in.x - wb.left) / wb.width(), 0.0f, 1.0f);
            state.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
            state.seekFocused = true;
            state.seekFocusedInPlayerBar = true;
        };
        seek.onClick = applySeek;
        seek.onDragStart = applySeek;
        seek.onDragMove = applySeek;
        seek.onDragEnd = applySeek;
        seek.onKey = [&state](const KeyEvent& e, Window&, Widget*) -> bool {
            if (e.ctrl || e.alt) return false;
            if (e.vk == VK_RETURN) {
                state.seekFocused = true;
                state.seekFocusedInPlayerBar = true;
                return true;
            }
            if (state.playbackDurationMs <= 0) return false;
            int64_t targetMs = state.playbackPositionMs;
            switch (e.vk) {
                case VK_LEFT: targetMs -= 5'000; break;
                case VK_RIGHT: targetMs += 5'000; break;
                case VK_PRIOR: targetMs -= 30'000; break;
                case VK_NEXT: targetMs += 30'000; break;
                case VK_HOME: targetMs = 0; break;
                case VK_END: targetMs = state.playbackDurationMs; break;
                default: return false;
            }
            state.seekFocused = true;
            state.seekFocusedInPlayerBar = true;
            state.requestSeekMs = std::clamp<int64_t>(targetMs, 0, state.playbackDurationMs);
            return true;
        };
        out.push_back(std::move(seek));
    }
    if (state.playbackActive) {
        out.push_back(makeButtonSlot(playerBarLikeRect(state), [&state](const ShellInput&, const Rect&) {
            state.requestToggleLike = true;
            state.requestLikeFromPlayerBar = true;
        }));
    }
    out.push_back(makeButtonSlot(playerBarQueueRect(state), [&state](const ShellInput&, const Rect&) {
        state.queueDrawerOpen = !state.queueDrawerOpen;
    }));
    out.push_back(makeButtonSlot(playerBarCastRect(state), [&state](const ShellInput&, const Rect&) {
        openShellOverlay(state, ShellOverlayId::CastPicker);
        state.requestCastDiscover = true;
    }));
    if (const Rect codecBtn = playerBarCodecRectImpl(state); codecBtn.width() > 0.0f) {
        auto slot = makeButtonSlot(codecBtn, [&state](const ShellInput&, const Rect& bounds) {
            Menu::open(shellUiWindow(state), {bounds.left, bounds.top - 160.0f}, buildQualityMenuItems(state));
        }, FocusShape::Pill);
        slot.tooltip = ot::core::trW(L"Audio quality & codec — click to switch tier");
        slot.focusKey = "player.codec";
        out.push_back(std::move(slot));
    }
    if (const Rect speedBtn = playerBarSpeedRect(state); speedBtn.width() > 0.0f) {
        out.push_back(makeButtonSlot(speedBtn, [&state](const ShellInput&, const Rect&) {
            state.requestCyclePlaybackSpeed = true;
        }));
    }
    if (const Rect sleepBtn = playerBarSleepRect(state); sleepBtn.width() > 0.0f) {
        out.push_back(makeButtonSlot(sleepBtn, [&state](const ShellInput&, const Rect&) {
            state.requestOpenSleepTimerMenu = true;
        }));
    }
    out.push_back(makeButtonSlot(playerBarSocialRect(state), [&state](const ShellInput&, const Rect&) {
        state.route = Route::Social;
    }));
    if (playerBarVideoVisible(state)) {
        out.push_back(makeButtonSlot(playerBarVideoRect(state), [&state](const ShellInput&, const Rect&) {
            state.requestToggleVideoMode = true;
        }));
    }
    out.push_back(makeButtonSlot(playerBarLyricsRect(state), [&state](const ShellInput&, const Rect&) {
        toggleShellOverlay(state, ShellOverlayId::LyricsFullscreen);
        state.lyricsFullscreenScrollOffset = 0;
        state.requestToggleLyricsFullscreen = true;
    }));
    out.push_back(makeButtonSlot(playerBarVisualizerRect(state), [&state](const ShellInput&, const Rect&) {
        state.requestToggleVisualizer = true;
    }));
    out.push_back(makeButtonSlot(playerBarExpandRect(state), [&state](const ShellInput&, const Rect&) {
        if (state.route == Route::NowPlaying) {
            if (!state.routeBackStack.empty()) {
                state.routeForwardStack.push_back(state.route);
                state.route = state.routeBackStack.back();
                state.routeBackStack.pop_back();
                state.routeNavigatingFromHistory = true;
                markRouteBackNavigation(state);
            } else {
                markRouteBackNavigation(state);
                state.route = Route::Home;
            }
        } else {
            state.route = Route::NowPlaying;
        }
    }));
    out.push_back(makeButtonSlot(playerBarMiniPlayerRect(state), [&state](const ShellInput&, const Rect&) {
        state.requestMiniPlayer = true;
    }));
    {
        ControlSlotDesc vol;
        vol.rect = playerBarVolumeRect(state);
        vol.focusShape = FocusShape::Pill;
        vol.draggable = true;
        vol.onCancel = [&state] { state.volumeDragging = false; };
        const auto applyVolumeX = [&state](float x, const Rect& wb, bool allowMuteIcon) {
            const float sliderLeft = wb.left + 30.0f;
            const float sliderRight = wb.width() < 120.0f ? wb.right - 6.0f : wb.left + 108.0f;
            if (allowMuteIcon && x < sliderLeft) {
                if (state.volumePercent > 0) {
                    state.volumeBeforeMute = state.volumePercent;
                    state.volumePercent = 0;
                } else {
                    state.volumePercent = (std::max)(1, state.volumeBeforeMute);
                }
            } else {
                state.volumePercent = std::clamp(
                    static_cast<int>(std::lround(((x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
                if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
            }
            state.requestAudioSettingsChange = true;
        };
        vol.onDragStart = [&state, applyVolumeX](const ShellInput& in, const Rect& wb) {
            if (in.x >= wb.left + 30.0f) state.volumeDragging = true;
            applyVolumeX(in.x, wb, true);
        };
        vol.onDragMove = [&state, applyVolumeX](const ShellInput& in, const Rect& wb) {
            if (!state.volumeDragging) return;
            applyVolumeX(in.x, wb, false);
        };
        vol.onDragEnd = [&state, applyVolumeX](const ShellInput& in, const Rect& wb) {
            if (state.volumeDragging) {
                state.volumeDragging = false;
                applyVolumeX(in.x, wb, false);
            } else {
                applyVolumeX(in.x, wb, true);
            }
        };
        vol.onClick = [&state, applyVolumeX](const ShellInput&, const Rect& wb) {
            applyVolumeX(wb.left, wb, true);
            state.volumeDragging = false;
        };
        vol.onKey = [&state](const KeyEvent& e, Window&, Widget*) -> bool {
            if (e.ctrl || e.alt) return false;
            int value = state.volumePercent;
            if (e.vk == VK_HOME) value = 0;
            else if (e.vk == VK_END) value = 100;
            else if (e.vk == VK_LEFT || e.vk == VK_DOWN) value -= 5;
            else if (e.vk == VK_RIGHT || e.vk == VK_UP) value += 5;
            else return false;
            state.volumePercent = std::clamp(value, 0, 100);
            if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
            state.requestAudioSettingsChange = true;
            return true;
        };
        out.push_back(std::move(vol));
    }
    out.erase(std::remove_if(out.begin() + first, out.end(), [](const ControlSlotDesc& d) {
        return d.rect.width() <= 0 || d.rect.height() <= 0;
    }), out.end());
    const std::array<std::tuple<Rect, const char*, const wchar_t*>, 18> keys{{
        {playerBarTrackRect(state), "player.track", L"Open Now Playing"},
        {playerBarShuffleRect(state), "player.shuffle", L"Shuffle (S)"},
        {playerBarPreviousRect(state), "player.previous", L"Previous track"},
        {playerBarToggleRect(state), "player.play", L"Play / Pause (Space)"},
        {playerBarNextRect(state), "player.next", L"Next track"},
        {playerBarRepeatRect(state), "player.repeat", L"Repeat (R)"},
        {playerBarSeekRect(state), "player.seek", L"Seek position"},
        {playerBarLikeRect(state), "player.like", L"Save to Liked Songs (L)"},
        {playerBarQueueRect(state), "player.queue", L"Toggle Queue"},
        {playerBarCastRect(state), "player.cast", L"Cast to device"},
        {playerBarSocialRect(state), "player.social", L"Listen together"},
        {playerBarVideoRect(state), "player.video", L"Toggle Video mode"},
        {playerBarLyricsRect(state), "player.lyrics", L"Fullscreen Lyrics"},
        {playerBarVisualizerRect(state), "player.visualizer", L"Audio Visualizer (V)"},
        {playerBarExpandRect(state), "player.expand", L"Expand Now Playing"},
        {playerBarMiniPlayerRect(state), "player.mini", L"Mini-player"},
        {playerBarSpeedRect(state), "player.speed", L"Playback speed"},
        {playerBarSleepRect(state), "player.sleep", L"Sleep timer"}
    }};
    for (auto i = first; i < out.size(); ++i) {
        auto& d = out[i];
        for (const auto& [rect, key, tip] : keys)
            if (d.rect.left == rect.left && d.rect.top == rect.top &&
                d.rect.right == rect.right && d.rect.bottom == rect.bottom) {
                d.focusKey = key;
                if (d.tooltip.empty()) d.tooltip = tip;
                break;
            }
        const Rect volume = playerBarVolumeRect(state);
        if (d.rect.left == volume.left && d.rect.top == volume.top &&
            d.rect.right == volume.right && d.rect.bottom == volume.bottom) {
            d.focusKey = "player.volume";
            if (d.tooltip.empty()) d.tooltip = ot::core::trW(L"Volume (click icon to mute)");
        }
    }
}

void collectQueueDrawerControls(ShellState& state, std::vector<ControlSlotDesc>& out) {
    if (!state.queueDrawerOpen) return;
    const Rect panel = queueDrawerPanelRect(state);
    const Rect header{panel.left, panel.top, panel.right, queuePanelLayout(state).viewport.top};
    auto blocker = makeButtonSlot(header, [](const ShellInput&, const Rect&) {}, FocusShape::None, false);
    out.push_back(std::move(blocker));
    out.push_back(makeButtonSlot(queueDrawerCloseRect(panel), [&state](const ShellInput&, const Rect&) {
        state.queueDrawerOpen = false;
        state.queueDragging = false;
        state.queueDragSource = -1;
    }));
    out.push_back(makeButtonSlot(queueDrawerHistoryRect(panel), [&state](const ShellInput&, const Rect&) {
        state.queueHistoryView = !state.queueHistoryView;
        state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Queue)] = {};
    }));
    const bool jamGuestLocked = state.jamActive && !state.jamIsHost;
    auto openQueueSwitcherMenu = [&state](const Rect& anchor) {
        std::vector<MenuItem> items;
        for (std::size_t qi = 0; qi < state.queueNames.size(); ++qi) {
            MenuItem mi;
            mi.label = ot::core::toWide(state.queueNames[qi]);
            mi.checked = (static_cast<int>(qi) == state.activeQueueIndex);
            mi.action = [&state, qi] {
                state.requestSwitchQueueIndex = static_cast<int>(qi);
                state.queueHistoryView = false;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Queue)] = {};
            };
            items.push_back(std::move(mi));
        }
        items.push_back(MenuItem::sep());
        {
            MenuItem mi;
            mi.label = ot::core::trW(L"New queue");
            mi.action = [&state] { state.requestCreateQueue = true; };
            items.push_back(std::move(mi));
        }
        const bool hasUpcoming = queueFirstUpcoming(state) < static_cast<int>(state.queueRows.size());
        if (hasUpcoming) {
            MenuItem mi;
            mi.label = ot::core::trW(L"Move upcoming to new queue");
            mi.action = [&state] { state.requestMoveUpcomingToNewQueue = true; };
            items.push_back(std::move(mi));
        }
        {
            MenuItem mi;
            mi.label = ot::core::trW(L"Rename current queue");
            mi.action = [&state] { state.requestRenameQueue = true; };
            items.push_back(std::move(mi));
        }
        if (state.queueNames.size() > 1) {
            MenuItem mi;
            mi.label = ot::core::trW(L"Delete current queue");
            mi.destructive = true;
            mi.action = [&state] { state.requestDeleteQueueIndex = state.activeQueueIndex; };
            items.push_back(std::move(mi));
        }
        Menu::open(shellUiWindow(state), {anchor.left, anchor.bottom + 4.0f}, std::move(items));
    };
    const auto tabs = (std::min<std::size_t>)(3, state.queueNames.size());
    if (!jamGuestLocked) {
        for (std::size_t q=0; q<tabs; ++q) {
            auto tabSlot = makeButtonSlot(queueDrawerTabRect(panel, q), [&state,q](const ShellInput&, const Rect&) {
                state.requestSwitchQueueIndex = static_cast<int>(q);
                state.queueHistoryView = false;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Queue)] = {};
            });
            tabSlot.onRightClick = [openQueueSwitcherMenu](const ShellInput&, const Rect& bounds) {
                openQueueSwitcherMenu(bounds);
            };
            out.push_back(std::move(tabSlot));
        }
    }
    if (state.queueHistoryView) {
        const auto layout=queuePanelLayout(state);
        const float offset=state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Queue)].offset;
        for (std::size_t i=0; i<state.libraryHistory.size(); ++i) {
            auto slot=makeButtonSlot(layout.row(static_cast<int>(i),offset), [&state,i](const ShellInput&,const Rect&) {
                if (i>=state.libraryHistory.size()) return;
                const auto& row=state.libraryHistory[i];
                if (row.isLocal()) {
                    state.requestPlaybackPath=row.localPath; state.requestPlaybackTitle=row.track;
                    state.requestPlaybackArtist=row.artist; state.requestPlaybackDurationMs=row.durationMs;
                } else {
                    state.requestPlayTrack={}; state.requestPlayTrack.active=true; state.requestPlayTrack.trackId=row.id;
                    state.requestPlayTrack.title=row.track; state.requestPlayTrack.artist=row.artist;
                    state.requestPlayTrack.album=row.album; state.requestPlayTrack.coverSource=row.coverSource;
                    state.requestPlayTrack.durationMs=row.durationMs;
                }
            }, FocusShape::Rect, true);
            slot.inQueueScroll=true; out.push_back(std::move(slot));
        }
        return;
    }
    if (!jamGuestLocked) {
        auto addSlot = makeButtonSlot(queueDrawerAddButtonRect(panel), [openQueueSwitcherMenu](const ShellInput&, const Rect& bounds) {
            openQueueSwitcherMenu(bounds);
        });
        addSlot.tooltip = ot::core::trW(L"Queue switcher (new, move upcoming, rename, delete)");
        out.push_back(std::move(addSlot));
    }
    out.push_back(makeButtonSlot(queueDrawerSmartOrderRect(panel), [&state](const ShellInput&, const Rect&) {
        if (queueFirstUpcoming(state) < static_cast<int>(state.queueRows.size())) state.requestSmartOrderQueue = true;
    }));
    out.push_back(makeButtonSlot(queueDrawerClearRect(panel), [&state](const ShellInput&, const Rect&) {
        if (queueFirstUpcoming(state) < static_cast<int>(state.queueRows.size())) state.requestClearQueue = true;
    }));
    const int first = queueFirstUpcoming(state);
    const auto layout = queuePanelLayout(state);
    const float offset = state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Queue)].offset;
    for (int i = first; i < static_cast<int>(state.queueRows.size()); ++i) {
        const Rect row = layout.row(i - first, offset);
        auto slot = makeButtonSlot(row, [&state, i](const ShellInput&, const Rect&) {
            state.requestPlayQueueIndex = i;
        }, FocusShape::Rect, true);
        slot.inQueueScroll = true;
        slot.focusKey = "queue.row." + std::to_string(i);
        slot.draggable = true;
        slot.onRightClick = [&state, i](const ShellInput& in, const Rect&) {
            if (i < 0 || i >= static_cast<int>(state.queueRows.size())) return;
            Menu::open(shellUiWindow(state), {in.x, in.y}, buildQueueItemMenuItems(state, i));
        };
        slot.onDragStart = [&state, i](const ShellInput& in, const Rect&) {
            state.queueDragSource = i;
            state.queueDragStartY = state.queueDragY = in.y;
            state.queueDragging = false;
        };
        slot.onDragMove = [&state](const ShellInput& in, const Rect&) {
            if (state.queueDragSource < 0) return;
            state.queueDragY = in.y;
            if (std::abs(in.y - state.queueDragStartY) >= 6) state.queueDragging = true;
        };
        slot.onDragEnd = [&state](const ShellInput& in, const Rect&) {
            const int source = state.queueDragSource;
            if (source >= 0 && state.queueDragging) {
                const auto layout = queuePanelLayout(state);
                const int first = queueFirstUpcoming(state);
                if (layout.viewport.contains(in.x, in.y)) {
                    const float offset = state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Queue)].offset;
                    const int target = first + static_cast<int>(std::floor((in.y - layout.viewport.top + offset) / QueuePanelLayout::rowHeight));
                    const int last = static_cast<int>(state.queueRows.size()) - 1;
                    if (first <= last && source >= first && source <= last) {
                        const int to = std::clamp(target, first, last);
                        if (source != to) { state.requestMoveQueueFrom = source; state.requestMoveQueueTo = to; }
                    }
                }
            } else if (source >= 0 && queuePanelLayout(state).viewport.contains(in.x, in.y) &&
                       std::abs(in.y - state.queueDragStartY) < 6) {
                state.requestPlayQueueIndex = source;
            }
            state.queueDragSource = -1;
            state.queueDragging = false;
        };
        slot.onCancel = [&state] { state.queueDragSource = -1; state.queueDragging = false; };
        slot.onKey = [&state, i, first](const KeyEvent& e, Window&, Widget*) {
            if (e.ctrl) return false;
            if (e.vk == VK_DELETE && !e.alt) { if (!e.repeat) state.requestRemoveQueueIndex = i; return true; }
            if (e.alt && (e.vk == VK_UP || e.vk == VK_DOWN)) {
                const int to = i + (e.vk == VK_UP ? -1 : 1);
                if (to >= first && to < static_cast<int>(state.queueRows.size())) {
                    state.requestMoveQueueFrom = i;
                    state.requestMoveQueueTo = to;
                }
                return true;
            }
            return false;
        };
        out.push_back(std::move(slot));
        auto addAction = [&](Rect rect, auto action) {
            auto d = makeButtonSlot(rect, action, FocusShape::Rect, false);
            d.inQueueScroll = true;
            out.push_back(std::move(d));
        };
        if (i > first) addAction(queueDrawerRowUpRect(row), [&state, i](const ShellInput&, const Rect&) {
            state.requestMoveQueueFrom = i; state.requestMoveQueueTo = i - 1;
        });
        if (i + 1 < static_cast<int>(state.queueRows.size())) addAction(queueDrawerRowDownRect(row), [&state, i](const ShellInput&, const Rect&) {
            state.requestMoveQueueFrom = i; state.requestMoveQueueTo = i + 1;
        });
        addAction(queueDrawerRowRemoveRect(row), [&state, i](const ShellInput&, const Rect&) { state.requestRemoveQueueIndex = i; });
    }
}

bool handleShellFallbackPointerMove(ShellState& state, const ShellInput& input) {
    const uint64_t nowInputMs =
        g_shellWindow ? static_cast<uint64_t>(std::llround(ot::ui::frame::realNow())) : state.animationTimeMs;
    const bool pointerStateChanged = g_hoverTracker.hasFrame
        ? ((state.pointerInside ? hoverHitSignature(state.pointerX, state.pointerY) : 0) !=
           hoverHitSignature(input.x, input.y))
        : (!state.pointerInside || state.pointerX != input.x || state.pointerY != input.y);
    state.pointerInside = true;
    state.pointerX = input.x;
    state.pointerY = input.y;
    if (pointerStateChanged && !state.reduceMotion)
        state.pointerHoverAnimationUntilMs = nowInputMs + kHoverAnimationDurationMs;

    const bool wasActive = state.seekHoverActive;
    const bool wasPlayerBar = state.seekHoverInPlayerBar;
    const float oldX = state.seekHoverX;
    const int64_t oldPreview = state.seekPreviewMs;
    const std::wstring oldChapter = state.seekHoverChapter;
    state.seekHoverActive = false;
    state.seekHoverChapter.clear();
    if (state.playbackActive && !state.playbackIsRadio && state.playbackDurationMs > 0) {
        const Rect content = detail::shellContentRect(state);
        const Rect nowPlayingSeek = NowPlayingLayout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)).seek;
        const Rect playerSeek = playerBarSeekRect(state);
        const Rect* track = nullptr;
        bool inPlayerBar = false;
        if (state.route == Route::NowPlaying && nowPlayingSeek.contains(input.x, input.y)) {
            track = &nowPlayingSeek;
        } else if (state.route != Route::NowPlaying && playerSeek.contains(input.x, input.y)) {
            track = &playerSeek;
            inPlayerBar = true;
        }
        if (track && track->width() > 0.0f) {
            const float ratio = std::clamp((input.x - track->left) / track->width(), 0.0f, 1.0f);
            state.seekHoverActive = true;
            state.seekHoverInPlayerBar = inPlayerBar;
            state.seekHoverX = input.x;
            state.seekPreviewMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
            state.seekHoverChapter = chapterTitleAt(state, state.seekPreviewMs);
        }
    }
    return pointerStateChanged || wasActive != state.seekHoverActive || wasPlayerBar != state.seekHoverInPlayerBar ||
           (state.seekHoverActive && (oldX != state.seekHoverX || oldPreview != state.seekPreviewMs ||
                                      oldChapter != state.seekHoverChapter));
}

void handleShellFallbackPointerLeave(ShellState& state) {
    state.pointerInside = false;
    state.seekHoverActive = false;
    state.seekHoverChapter.clear();
}

bool handleShellFallbackRouteKey(ShellState& state, const ShellInput& input) {
    if (input.repeat && (input.virtualKey == VK_RETURN || input.virtualKey == VK_ESCAPE ||
                         input.virtualKey == 'Z')) {
        return false;
    }
    if (state.route == Route::StationMix && input.virtualKey == VK_ESCAPE &&
        !state.stationMixSearchResults.empty()) {
        state.stationMixSearchResults.clear();
        state.stationMixStatus.clear();
        return true;
    }
    if (state.route == Route::Stats && !input.controlPressed && !input.altPressed &&
        (input.virtualKey == VK_LEFT || input.virtualKey == VK_RIGHT)) {
        state.listeningStatsRange =
            std::clamp(state.listeningStatsRange + (input.virtualKey == VK_RIGHT ? 1 : -1), 0, 3);
        return true;
    }
    if (state.route == Route::YearReview && !input.controlPressed && !input.altPressed) {
        if (input.virtualKey == VK_ESCAPE) {
            state.routeTransitionDirection = -1;
            state.routeTransitionDirectionExplicit = true;
            state.route = Route::Library;
            return true;
        }
        if (!state.yearReviewSlides.empty() &&
            (input.virtualKey == VK_LEFT || input.virtualKey == VK_RIGHT || input.virtualKey == VK_PRIOR ||
             input.virtualKey == VK_NEXT || input.virtualKey == VK_HOME || input.virtualKey == VK_END)) {
            const int last = static_cast<int>(state.yearReviewSlides.size()) - 1;
            if (input.virtualKey == VK_HOME) state.yearReviewSlide = 0;
            else if (input.virtualKey == VK_END) state.yearReviewSlide = last;
            else {
                const int delta = input.virtualKey == VK_LEFT || input.virtualKey == VK_PRIOR ? -1 : 1;
                state.yearReviewSlide = std::clamp(state.yearReviewSlide + delta, 0, last);
            }
            state.yearReviewSlideStartedAtMs = state.animationTimeMs;
            return true;
        }
    }
    if (state.route == Route::Playlists) {
        if (input.virtualKey == VK_ESCAPE && !state.selectedPlaylistId.empty()) {
            state.selectedPlaylistId.clear();
            state.selectedPlaylistIndex = 0;
            state.playlistNameFocused = false;
            state.playlistDescriptionFocused = false;
            state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Playlists)] = {};
            return true;
        }
        if (input.virtualKey == 'Z' && input.controlPressed && !input.altPressed && !input.shiftPressed &&
            state.playlistUndoAvailable && !state.selectedPlaylistId.empty()) {
            state.requestUndoPlaylistEdit = true;
            return true;
        }
    }
    if (state.route == Route::SyncStudio && input.virtualKey == 'Z' && input.controlPressed &&
        !input.altPressed && !input.shiftPressed) {
        if (!state.lyricsEditor.undo()) return false;
        state.lyricsDirty = true;
        state.lyricsStatus = L"Undid the last lyric edit. Save to update the local sidecar.";
        if (!state.lyricsEditor.lines().empty()) {
            state.lyricsSelectedLine = std::min(state.lyricsSelectedLine, state.lyricsEditor.lines().size() - 1);
            state.lyricsTextEntry = state.lyricsEditor.lines()[state.lyricsSelectedLine].text;
        }
        return true;
    }
    if (state.route == Route::SyncStudio && !input.controlPressed && !input.altPressed &&
        (input.virtualKey == VK_UP || input.virtualKey == VK_DOWN)) {
        const auto& lines = state.lyricsEditor.lines();
        if (lines.empty()) return false;
        if (input.virtualKey == VK_UP && state.lyricsSelectedLine > 0) --state.lyricsSelectedLine;
        if (input.virtualKey == VK_DOWN && state.lyricsSelectedLine + 1 < lines.size()) ++state.lyricsSelectedLine;
        state.lyricsTextEntry = lines[state.lyricsSelectedLine].text;
        state.lyricsTextFocused = false;
        return true;
    }
    if (state.seekFocused && !input.controlPressed && !input.altPressed) {
        if (input.virtualKey == VK_ESCAPE) {
            state.seekFocused = false;
            state.seekFocusedInPlayerBar = false;
            return true;
        }
        if (state.playbackActive && state.playbackDurationMs > 0) {
            int64_t target = state.playbackPositionMs;
            switch (input.virtualKey) {
                case VK_LEFT: target -= 5'000; break;
                case VK_RIGHT: target += 5'000; break;
                case VK_PRIOR: target -= 30'000; break;
                case VK_NEXT: target += 30'000; break;
                case VK_HOME: target = 0; break;
                case VK_END: target = state.playbackDurationMs; break;
                default: return false;
            }
            state.requestSeekMs = std::clamp<int64_t>(target, 0, state.playbackDurationMs);
            return true;
        }
    }
    if (input.virtualKey == VK_ESCAPE && state.queueDrawerOpen) {
        state.queueDrawerOpen = false;
        return true;
    }
    if (input.virtualKey == VK_ESCAPE && state.route == Route::NowPlaying) {
        exitNowPlaying(state);
        return true;
    }
    return false;
}

bool handleShellFallbackCharacter(ShellState& state, wchar_t ch) {
    if (ch == L'[' || ch == L']') {
        state.requestLyricsOffsetDeltaMs += (ch == L'[' ? -250 : 250);
        return true;
    }
    return false;
}

void paintRetainedCoverFlight(ot::gfx::Renderer& renderer, const ShellState& state) {
    if (detail::isRetainedShellPageRoute(state.route) && g_pageTransition.flightActive()) {
        const Rect content = shellContentRect(state);
        g_pageTransition.drawFlight(renderer, {0, kTitleBarHeight, content.right, content.bottom}, state.theme);
    }
}

PageLayer retainedPageLayer(const ShellState& state) {
    if (!detail::isRetainedShellPageRoute(state.route) || state.reduceMotion ||
        !ot::app::pagetx::enabled(state.pageTransitionsEnabled)) return {};
    const double now = g_shellWindow ? frame::now() : static_cast<double>(state.animationTimeMs);
    return g_pageTransition.pagesRunning(now) ? g_pageTransition.incoming(now) : PageLayer{};
}

void armCollectionCoverFlight(ShellState& state, Route targetRoute, Rect coverOrigin,
                              std::wstring coverSource, float originRadius, bool reverse) {
    armSharedCoverFlight(state, targetRoute, coverOrigin, std::move(coverSource), originRadius, reverse);
}

std::vector<std::function<void()>> makeHomeSearchActions(ShellState& state) {
    std::vector<std::function<void()>> actions;
    const auto add = [&](std::function<void()> action) { actions.push_back(std::move(action)); };
    if (state.route == Route::Home) {
        add([&state] {
            const auto playTrack = [&state](const std::string& id, std::wstring_view title,
                                            std::wstring_view artist, std::wstring_view album,
                                            std::wstring_view localPath, std::wstring_view coverSource,
                                            int64_t durationMs) {
                if (!localPath.empty()) {
                    state.requestPlaybackPath = std::wstring(localPath);
                    state.requestPlaybackTitle = std::wstring(title);
                    state.requestPlaybackArtist = std::wstring(artist);
                    state.requestPlaybackDurationMs = durationMs;
                    return;
                }
                state.requestPlayTrack = {};
                state.requestPlayTrack.active = true;
                state.requestPlayTrack.trackId = id;
                if (id.rfind("yt:", 0) == 0) state.requestPlayTrack.videoId = id.substr(3);
                state.requestPlayTrack.title = std::wstring(title);
                state.requestPlayTrack.artist = std::wstring(artist);
                state.requestPlayTrack.album = std::wstring(album);
                state.requestPlayTrack.coverSource = std::wstring(coverSource);
                state.requestPlayTrack.durationMs = durationMs;
            };
            if (state.playbackActive) state.requestTogglePlayback = true;
            else if (!state.libraryHistory.empty()) {
                const auto& row = state.libraryHistory.front();
                playTrack(row.id, row.track, row.artist, row.album, row.localPath, row.coverSource, row.durationMs);
            } else if (!state.likedTracks.empty()) {
                const auto& row = state.likedTracks.front();
                playTrack(row.id, row.title, row.artist, row.album, row.localPath, row.coverSource, row.durationMs);
            } else if (!state.queueRows.empty()) state.requestTogglePlayback = true;
            else {
                for (const auto& shelf : state.homeShelves) {
                    for (const auto& card : shelf.items) {
                        if (card.isLocal() || card.kind == "song" || card.kind == "video") {
                            state.requestTogglePlayback = true;
                            return;
                        }
                    }
                }
                state.route = Route::Search;
                state.searchFocused = true;
            }
        });
        for (const auto& shortcut : homeShortcuts(state)) {
            add([&state, shortcut] {
                state.route = shortcut.route;
                if (!shortcut.playlistId.empty()) {
                    const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                        [&](const LocalPlaylistRowState& row) { return row.id == shortcut.playlistId; });
                    if (playlist != state.localPlaylists.end()) {
                        state.selectedPlaylistId = playlist->id;
                        state.selectedPlaylistIndex = static_cast<std::size_t>(
                            playlist - state.localPlaylists.begin());
                        state.playlistNameInput = playlist->name;
                        state.playlistDescriptionInput = playlist->description;
                        state.selectedPlaylistTrack = 0;
                        state.playlistStatus.clear();
                        state.scrolls[DetailBridge::scrollIndex(ScrollSurface::PlaylistTracks)] = {};
                    }
                } else if (shortcut.route == Route::Library) {
                    state.libraryTab = LibraryTab::Tracks;
                    state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Library)] = {};
                } else if (shortcut.route == Route::Search) state.searchFocused = true;
            });
        }
        for (std::size_t ci = 0; ci < state.homeUpcomingReleases.size(); ++ci) {
            add([&state, ci] {
                if (ci < state.homeUpcomingReleases.size())
                    playCardItem(state, state.homeUpcomingReleases[ci], Route::Home);
            });
        }
        if (!state.libraryHistory.empty()) {
            add([&state] {
                state.route = Route::Library;
                state.libraryTab = LibraryTab::History;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Library)] = {};
            });
            for (std::size_t i = 0; i < state.libraryHistory.size(); ++i) {
                add([&state, i] {
                    if (i >= state.libraryHistory.size()) return;
                    const auto& row = state.libraryHistory[i];
                    if (row.isLocal()) {
                        state.requestPlaybackPath = row.localPath;
                        state.requestPlaybackTitle = row.track;
                        state.requestPlaybackArtist = row.artist;
                        state.requestPlaybackDurationMs = row.durationMs;
                    } else {
                        state.requestPlayTrack = {};
                        state.requestPlayTrack.active = true;
                        state.requestPlayTrack.trackId = row.id;
                        state.requestPlayTrack.title = row.track;
                        state.requestPlayTrack.artist = row.artist;
                        state.requestPlayTrack.album = row.album;
                        state.requestPlayTrack.coverSource = row.coverSource;
                        state.requestPlayTrack.durationMs = row.durationMs;
                    }
                });
            }
        }
        for (std::size_t si = 0; si < state.homeShelves.size(); ++si) {
            for (std::size_t ci = 0; ci < state.homeShelves[si].items.size(); ++ci) {
                add([&state, si, ci] {
                    if (si < state.homeShelves.size() && ci < state.homeShelves[si].items.size())
                        playCardItem(state, state.homeShelves[si].items[ci], Route::Home);
                });
            }
        }
        const std::size_t playlistCards = homePlaylistCardCount(state);
        if (playlistCards > 0) {
            add([&state] {
                state.route = Route::Library;
                state.libraryTab = LibraryTab::Playlists;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Library)] = {};
            });
            for (std::size_t i = 0; i < playlistCards; ++i) {
                const bool hasLikedCard = !state.likedTracks.empty() || state.localPlaylists.empty();
                if (hasLikedCard && i == 0) {
                    add([&state] { state.route = Route::LikedSongs; });
                    continue;
                }
                const std::size_t playlistIndex = i - (hasLikedCard ? 1u : 0u);
                if (playlistIndex >= state.localPlaylists.size()) {
                    add([] {});
                    continue;
                }
                const std::string playlistId = state.localPlaylists[playlistIndex].id;
                add([&state, playlistId] {
                    const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                        [&](const LocalPlaylistRowState& row) { return row.id == playlistId; });
                    if (playlist == state.localPlaylists.end()) return;
                    state.route = Route::Playlists;
                    state.selectedPlaylistId = playlist->id;
                    state.selectedPlaylistIndex = static_cast<std::size_t>(
                        playlist - state.localPlaylists.begin());
                    state.playlistNameInput = playlist->name;
                    state.playlistDescriptionInput = playlist->description;
                    state.selectedPlaylistTrack = 0;
                    state.playlistStatus.clear();
                    state.scrolls[DetailBridge::scrollIndex(ScrollSurface::PlaylistTracks)] = {};
                });
            }
        }
        add([&state] { state.route = Route::SmartLists; });
        add([&state] { state.route = Route::Social; });
        if (state.route == Route::Home && false) {
            add([&state] { state.requestOpenGitHub = true; });
            add([&state] {
                state.requestDismissSupportCard = true;
                state.supportCardHiddenAt = state.nowUnixSeconds > 0 ? state.nowUnixSeconds : 1;
            });
        }
        return actions;
    }
    if (state.route != Route::Search) return actions;

    add([] {}); // SearchQuery is represented by the retained TextBox.
    for (const auto& filter : kSearchFilterModes)
        add([&state, mode = filter.first] { setSearchFilter(state, mode); });
    if (state.searchMoodPageActive) {
        add([&state] {
            state.searchMoodPageActive = false;
            state.searchMoodLoading = false;
            state.searchMoodShelves.clear();
            state.searchMoodError.clear();
            state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
        });
        if (!state.searchMoodError.empty()) {
            add([&state] {
                state.requestSearchMoodParams = state.searchMoodParams;
                state.requestSearchMoodTitle = state.searchMoodTitle;
                state.requestOpenSearchMood = true;
            });
        } else if (!state.searchMoodLoading) {
            for (std::size_t si = 0; si < state.searchMoodShelves.size(); ++si) {
                for (std::size_t ci = 0; ci < state.searchMoodShelves[si].items.size(); ++ci) {
                    add([&state, si, ci] {
                        if (si < state.searchMoodShelves.size() && ci < state.searchMoodShelves[si].items.size())
                            playCardItem(state, state.searchMoodShelves[si].items[ci], Route::Search);
                    });
                }
            }
        }
        return actions;
    }
    if (state.query.empty()) {
        if (!state.recentSearches.empty()) {
            add([&state] {
                state.recentSearches.clear();
                state.requestSaveRecentSearches = true;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
            });
            for (std::size_t i = 0; i < state.recentSearches.size(); ++i) {
                const std::wstring query = state.recentSearches[i].title;
                add([&state, query] {
                    state.query = query;
                    state.searchMoodPageActive = false;
                    state.searchMoodShelves.clear();
                    state.searchMoodError.clear();
                    state.searchFilter = SearchFilterMode::YouTubeSongs;
                    state.searchResults.clear();
                    state.searchError.clear();
                    state.searchContinuation.clear();
                    state.searchHasMore = false;
                    state.searchFocused = true;
                    state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
                    state.requestSearchRefresh = true;
                });
                add([&state, i] {
                    if (i >= state.recentSearches.size()) return;
                    state.recentSearches.erase(state.recentSearches.begin() + static_cast<std::ptrdiff_t>(i));
                    state.requestSaveRecentSearches = true;
                    state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
                });
            }
        }
        if (!state.searchMoodsError.empty()) {
            add([&state] { state.searchMoodsLoaded = false; state.requestLoadSearchMoods = true; });
        } else if (!state.searchMoodsLoading) {
            for (std::size_t i = 0; i < state.searchMoods.size(); ++i) {
                add([&state, i] {
                    if (i >= state.searchMoods.size()) return;
                    state.searchMoodPageActive = true;
                    state.searchMoodTitle = state.searchMoods[i].title;
                    state.searchMoodParams = state.searchMoods[i].params;
                    state.requestSearchMoodTitle = state.searchMoodTitle;
                    state.requestSearchMoodParams = state.searchMoodParams;
                    state.searchMoodLoading = true;
                    state.searchMoodShelves.clear();
                    state.searchMoodError.clear();
                    state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
                    state.requestOpenSearchMood = true;
                });
            }
        }
        return actions;
    }
    if (state.searchInProgress) return actions;
    if (!state.searchError.empty()) {
        add([&state] {
            state.searchError.clear();
            state.searchResults.clear();
            state.searchHasMore = false;
            state.requestSearchRefresh = true;
        });
        return actions;
    }

    const auto indices = visibleSearchIndices(state);
    for (const std::size_t i : indices) {
        add([&state, i] {
            if (i >= state.searchResults.size()) return;
            const auto& result = state.searchResults[i];
            if (result.kind == "album") openAlbumRoute(state, result.browseId, Route::Search, {}, result.coverSource);
            else if (result.kind == "artist") {
                state.requestOpenArtistId = result.artistId.empty() ? result.browseId : result.artistId;
                state.artistBackRoute = Route::Search;
                state.artistLoading = true;
                state.artistStatus = L"Loading artist details…";
                state.route = Route::Artist;
            } else if (result.kind == "user") {
                state.profileId = result.browseId;
                state.profileName.clear();
                state.profileUsername.clear();
                state.profileImage.clear();
                state.profilePlaylists.clear();
                state.profileLoading = true;
                state.profileStatus = L"Loading Spotify profile…";
                state.requestLoadProfile = true;
                state.route = Route::Profile;
            } else if (result.kind == "playlist") {
                state.requestOpenSearchBrowseId = result.browseId;
                state.requestOpenSearchBrowseKind = result.kind;
            } else if (result.kind == "podcast") {
                state.requestPodcastOpenFeedUrl = result.browseId;
                state.route = Route::Podcasts;
                state.podcastTab = 1;
            } else if (result.kind == "audiobook") {
                state.requestOpenAudiobookId = result.browseId;
                state.route = Route::Audiobooks;
            } else if (!result.localPath.empty()) {
                state.requestPlaybackPath = result.localPath;
                state.requestPlaybackTitle = result.title;
                state.requestPlaybackArtist = result.artist;
                state.requestPlaybackDurationMs = result.durationMs;
            } else if (!result.videoId.empty()) {
                state.requestPlayTrack = {};
                state.requestPlayTrack.active = true;
                state.requestPlayTrack.videoId = result.videoId;
                state.requestPlayTrack.trackId = "yt:" + result.videoId;
                state.requestPlayTrack.title = result.title;
                state.requestPlayTrack.artist = result.artist;
                state.requestPlayTrack.album = result.album;
                state.requestPlayTrack.coverSource = result.coverSource;
                state.requestPlayTrack.durationMs = result.durationMs;
            }
        });
        add([&state, i] {
            if (i >= state.searchResults.size()) return;
            const auto& result = state.searchResults[i];
            if (result.kind == "album" || result.kind == "playlist") {
                state.requestOpenSearchBrowseId = result.browseId;
                state.requestOpenSearchBrowseKind = result.kind;
            } else if (result.kind == "podcast") {
                state.requestPodcastOpenFeedUrl = result.browseId;
                state.route = Route::Podcasts;
                state.podcastTab = 1;
            } else if (result.kind == "audiobook") {
                state.requestOpenAudiobookId = result.browseId;
                state.route = Route::Audiobooks;
            } else if (!result.localPath.empty()) {
                state.requestPlaybackPath = result.localPath;
                state.requestPlaybackTitle = result.title;
                state.requestPlaybackArtist = result.artist;
                state.requestPlaybackDurationMs = result.durationMs;
            } else if (result.kind == "artist") {
                state.requestOpenArtistId = result.artistId.empty() ? result.browseId : result.artistId;
                state.artistBackRoute = Route::Search;
                state.artistLoading = true;
                state.artistStatus = L"Loading artist details…";
                state.route = Route::Artist;
            } else if (result.kind == "user") {
                state.profileId = result.browseId;
                state.profileName.clear();
                state.profileUsername.clear();
                state.profileImage.clear();
                state.profilePlaylists.clear();
                state.profileLoading = true;
                state.profileStatus = L"Loading Spotify profile…";
                state.requestLoadProfile = true;
                state.route = Route::Profile;
            } else if (result.kind == "musicbrainz" || result.kind == "lyrics") {
                state.query = result.kind == "lyrics" && !result.artist.empty()
                                  ? result.title + L" " + result.artist
                                  : result.title;
                state.searchFilter = SearchFilterMode::YouTubeAll;
                state.searchContinuation.clear();
                state.searchHasMore = false;
                state.scrolls[DetailBridge::scrollIndex(ScrollSurface::Search)] = {};
                state.requestSearchRefresh = true;
            } else queueSearchResult(state, i);
        });
    }
    if (state.searchHasMore)
        add([&state] { if (!state.searchLoadingMore) state.requestSearchMore = true; });
    return actions;
}

HomeSearchModel makeHomeSearchModel(ShellState& s) {
    const auto actions = makeHomeSearchActions(s);
    HomeSearchModel model;
    auto action = [&](size_t i) -> std::function<void()> {
        return i < actions.size() ? actions[i] : std::function<void()>{};
    };
    using Kind = HomeSearchSection::Kind;
    auto section = [&](Kind kind, std::wstring title, std::wstring subtitle = {}) -> HomeSearchSection& {
        model.sections.push_back({kind, std::move(title), std::move(subtitle), {}, {}, {}});
        return model.sections.back();
    };
    auto item = [](std::wstring title, std::wstring sub, std::wstring cover, std::string icon,
                   std::function<void()> open, std::function<void()> play = {}) {
        PageAction a;
        a.cell.title = std::move(title);
        a.cell.gridSubtitle = a.cell.listSubtitle = std::move(sub);
        a.cell.cover = std::move(cover);
        a.cell.icon = std::move(icon);
        a.open = std::move(open);
        a.play = std::move(play);
        a.cell.playable = static_cast<bool>(a.play);
        return a;
    };
    size_t n = 0;
    if (s.route == Route::Home) {
        std::time_t now = s.nowUnixSeconds > 0 ? static_cast<std::time_t>(s.nowUnixSeconds) : std::time(nullptr);
        std::tm local{};
        if (now > 0 && localtime_s(&local, &now) == 0) {
            model.greeting = local.tm_hour < 12 ? L"Good morning," : local.tm_hour < 18 ? L"Good afternoon," : L"Good evening,";
            static constexpr std::array<const wchar_t*, 7> weekdays{
                L"SUNDAY", L"MONDAY", L"TUESDAY", L"WEDNESDAY", L"THURSDAY", L"FRIDAY", L"SATURDAY"};
            static constexpr std::array<const wchar_t*, 12> months{
                L"JAN", L"FEB", L"MAR", L"APR", L"MAY", L"JUN", L"JUL", L"AUG", L"SEP", L"OCT", L"NOV", L"DEC"};
            if (local.tm_wday >= 0 && local.tm_wday < static_cast<int>(weekdays.size()) &&
                local.tm_mon >= 0 && local.tm_mon < static_cast<int>(months.size()))
                model.telemetryDate = std::wstring(weekdays[local.tm_wday]) + L" · " + months[local.tm_mon] + L" " +
                                     std::to_wstring(local.tm_mday);
        } else model.greeting = L"Welcome home,";
        model.prompt = L"what should we play?";
        model.librarySummary = std::to_wstring(s.localPlaylists.size()) + (s.localPlaylists.size() == 1 ? L" PLAYLIST · " : L" PLAYLISTS · ") +
                               std::to_wstring(s.likedTracks.size()) + (s.likedTracks.size() == 1 ? L" LIKED SONG" : L" LIKED SONGS");
        const bool current = s.playbackActive && !s.nowPlayingTitle.empty();
        std::wstring title = ot::core::trW(L"Explore YouTube Music"), sub = L"Discover trending releases, artists, radio & local lossless files.", cover;
        if (current) { title = s.nowPlayingTitle; sub = s.nowPlayingArtist; cover = s.nowPlayingCoverSource; }
        else if (!s.libraryHistory.empty()) { const auto& r = s.libraryHistory.front(); title = r.track; sub = r.artist; cover = r.coverSource; }
        else if (!s.likedTracks.empty()) { const auto& r = s.likedTracks.front(); title = r.title; sub = r.artist; cover = r.coverSource; }
        else if (!s.queueRows.empty()) { const auto& r = s.queueRows.front(); title = r.title; sub = r.artist; cover = r.coverSource; }
        auto& hero = section(Kind::Hero, std::move(title), current ? ot::core::trW(L"Now playing") : std::move(sub));
        hero.eyebrow = ot::core::trW(L"CONTINUE WHERE YOU LEFT OFF");
        hero.currentPlayback = current;
        hero.playbackPlaying = current && s.playbackPlaying;
        hero.items.push_back(item({}, {}, std::move(cover), "album", action(n++)));
        const auto shortcuts = homeShortcuts(s);
        auto& tiles = section(Kind::Tiles, L"");
        for (const auto& shortcut : shortcuts) {
            const std::string icon = shortcut.route == Route::LikedSongs ? "heart-filled"
                : shortcut.route == Route::Playlists ? "playlist" : shortcut.route == Route::Radio ? "radio"
                : shortcut.route == Route::Podcasts ? "podcast" : shortcut.route == Route::Search ? "search"
                : shortcut.route == Route::Downloads ? "download" : shortcut.route == Route::Stats ? "stats" : "music-note";
            auto scFn = action(n++); tiles.items.push_back(item(shortcut.label, {}, shortcut.coverSource, icon, scFn, shortcut.coverSource.empty() ? std::function<void()>{} : scFn));
        }
        const auto shelfVisible = [&](std::string_view id) {
            return std::find(s.homeHiddenShelves.begin(), s.homeHiddenShelves.end(), id) == s.homeHiddenShelves.end();
        };
        // Pre-bind action(n++) slots in exact makeHomeSearchActions(s) order so shelf visibility/reordering never drifts indices.
        std::vector<std::function<void()>> upcomingActions;
        upcomingActions.reserve(s.homeUpcomingReleases.size());
        for (size_t i = 0; i < s.homeUpcomingReleases.size(); ++i) upcomingActions.push_back(action(n++));

        std::function<void()> recentShowAllAction;
        std::vector<std::function<void()>> recentItemActions;
        if (!s.libraryHistory.empty()) {
            recentShowAllAction = action(n++);
            recentItemActions.reserve(s.libraryHistory.size());
            for (size_t i = 0; i < s.libraryHistory.size(); ++i) recentItemActions.push_back(action(n++));
        }

        std::vector<std::vector<std::function<void()>>> discoverActions(s.homeShelves.size());
        for (size_t si = 0; si < s.homeShelves.size(); ++si) {
            discoverActions[si].reserve(s.homeShelves[si].items.size());
            for (size_t ci = 0; ci < s.homeShelves[si].items.size(); ++ci) discoverActions[si].push_back(action(n++));
        }

        const size_t playlistCount = homePlaylistCardCount(s);
        std::function<void()> playlistShowAllAction;
        std::vector<std::function<void()>> playlistItemActions;
        if (playlistCount) {
            playlistShowAllAction = action(n++);
            playlistItemActions.reserve(playlistCount);
            for (size_t i = 0; i < playlistCount; ++i) playlistItemActions.push_back(action(n++));
        }
        (void)action(n++); // SmartLists
        auto blendAction = action(n++);

        std::vector<std::string> order = s.homeShelfOrder;
        static constexpr std::array<const char*, 6> kDefaultOrder{
            "pins", "coming-soon", "recent", "discover", "playlists", "daylist"};
        for (const char* def : kDefaultOrder) {
            if (std::find(order.begin(), order.end(), def) == order.end()) order.emplace_back(def);
        }

        auto emitShelf = [&](std::string_view id) {
            if (id == "pins") {
                if (!s.homePins.empty() && shelfVisible("pins")) {
                    auto& pinned = section(Kind::Shelf, ot::core::trW(L"Pinned"), ot::core::trW(L"YOUR SHORTCUTS"));
                    for (const auto& p : s.homePins) {
                        auto openPin = [&s, p] {
                            if (p.kind == "playlist") {
                                s.selectedPlaylistId = p.id;
                                s.route = Route::Playlists;
                            } else if (p.kind == "album") {
                                s.albumId = p.id;
                                s.albumName = p.title;
                                s.requestOpenAlbumId = p.id;
                                s.route = Route::Album;
                            } else if (p.kind == "artist") {
                                s.artistId = p.id;
                                s.artistName = p.title;
                                s.requestOpenArtistId = p.id;
                                s.route = Route::Artist;
                            } else if (p.kind == "station") {
                                s.route = Route::Radio;
                            } else {
                                s.route = Route::LikedSongs;
                            }
                        };
                        pinned.items.push_back(item(p.title, p.subtitle, p.cover,
                                                    p.kind == "artist" ? "user" : (p.kind == "playlist" ? "playlist" : "album"),
                                                    openPin, openPin));
                        pinned.items.back().cell.circle = (p.kind == "artist");
                        pinned.items.back().cell.badge = L"PIN";
                        CardMenuTarget tgt{p.id, p.kind, p.title, p.subtitle, p.cover, {}, 0, true};
                        pinned.items.back().context = [&s, tgt](ot::gfx::Point pt) { openCardContextMenu(s, pt.x, pt.y, tgt); };
                    }
                }
            } else if (id == "daylist") {
                auto& made = section(Kind::Shelf, ot::core::trW(L"Made for you"), ot::core::trW(L"REFRESHED DAILY"));
                made.action = [&s] { openHomeCustomizeMenu(s); };
                made.actionLabel = L"Customize Home";
                if (shelfVisible("daylist") && !s.daylistTitle.empty()) {
                    auto playDl = [&s] { s.requestPlayDaylist = true; };
                    made.items.push_back(item(s.daylistTitle, s.daylistSubtitle, {}, "sparkle", playDl, playDl));
                    made.items.back().cell.badge = L"DAYLIST";
                    made.items.back().context = [&s](ot::gfx::Point pt) {
                        std::vector<MenuItem> items;
                        items.push_back({L"Play Daylist", "play", L"", [&s] { s.requestPlayDaylist = true; }});
                        items.push_back({L"Save as playlist", "plus", L"", [&s] { s.requestSaveDaylistPlaylist = true; }});
                        Menu::open(shellUiWindow(s), pt, std::move(items));
                    };
                }
                made.items.push_back(item(L"Create a Blend", L"A shared list with a friend", {}, "plus", blendAction));
                made.items.back().cell.context = "create-blend";
            } else if (id == "coming-soon") {
                if (!s.homeUpcomingReleases.empty() && shelfVisible("coming-soon")) {
                    auto& sec = section(Kind::Shelf, ot::core::trW(L"Coming soon"), ot::core::trW(L"ANNOUNCED RELEASES"));
                    for (size_t i = 0; i < s.homeUpcomingReleases.size(); ++i) {
                        const auto& r = s.homeUpcomingReleases[i];
                        auto fn = upcomingActions[i];
                        sec.items.push_back(item(r.title, r.subtitle, r.coverSource, "album", fn, fn));
                        sec.items.back().cell.badge = r.badge;
                    }
                }
            } else if (id == "recent") {
                if (!s.libraryHistory.empty() && shelfVisible("recent")) {
                    auto& sec = section(Kind::Shelf, ot::core::trW(L"Recently played"));
                    sec.action = recentShowAllAction; sec.actionLabel = L"Show all";
                    for (size_t i = 0; i < s.libraryHistory.size(); ++i) {
                        const auto& r = s.libraryHistory[i];
                        auto fn = recentItemActions[i];
                        sec.items.push_back(item(r.track, r.artist, r.coverSource, "album", fn, fn));
                    }
                }
            } else if (id == "discover") {
                if (shelfVisible("discover")) {
                    if (s.homeShelves.empty() && s.homeShelvesLoading) {
                        auto& loading = section(Kind::Loading, ot::core::trW(L"Discover"),
                                                (s.openCatalog == "mb" || s.openCatalog == "musicbrainz") ? L"MUSICBRAINZ" : ot::core::trW(L"YOUTUBE MUSIC"));
                        (void)loading;
                    }
                    for (size_t si = 0; si < s.homeShelves.size(); ++si) {
                        const auto& shelf = s.homeShelves[si];
                        auto& sec = section(Kind::Shelf, shelf.title, shelf.eyebrow);
                        for (size_t ci = 0; ci < shelf.items.size(); ++ci) {
                            const auto& r = shelf.items[ci];
                            auto fn = discoverActions[si][ci];
                            sec.items.push_back(item(r.title, r.subtitle, r.coverSource, r.kind == "artist" ? "user" : "album", fn, fn));
                            sec.items.back().cell.circle = r.kind == "artist";
                            sec.items.back().cell.badge = r.badge;
                            CardMenuTarget tgt;
                            tgt.id = r.id.empty() ? r.browseId : r.id;
                            tgt.kind = r.kind.empty() ? "song" : r.kind;
                            tgt.title = r.title;
                            tgt.subtitle = r.subtitle;
                            tgt.coverSource = r.coverSource;
                            tgt.localPath = r.localPath;
                            tgt.durationMs = r.durationMs;
                            tgt.playable = r.isLocal() || r.kind == "song" || r.kind == "video" || r.kind == "album" || r.kind == "playlist";
                            sec.items.back().context = [&s, tgt](ot::gfx::Point p) {
                                openCardContextMenu(s, p.x, p.y, tgt);
                            };
                        }
                    }
                }
            } else if (id == "playlists") {
                if (playlistCount && shelfVisible("playlists")) {
                    auto& sec = section(Kind::Shelf, ot::core::trW(L"Your playlists"));
                    sec.action = playlistShowAllAction; sec.actionLabel = L"Show all";
                    const bool liked = !s.likedTracks.empty() || s.localPlaylists.empty();
                    for (size_t i = 0; i < playlistCount; ++i) {
                        if (liked && i == 0) {
                            sec.items.push_back(item(L"Liked Songs",
                                std::to_wstring(s.likedTracks.size()) + (s.likedTracks.size() == 1 ? L" song" : L" songs"),
                                s.likedTracks.empty() ? L"" : s.likedTracks.front().coverSource, "heart-filled", playlistItemActions[i]));
                        } else {
                            const auto& p = s.localPlaylists[i - (liked ? 1 : 0)];
                            sec.items.push_back(item(p.name,
                                std::to_wstring(p.tracks.size()) + (p.tracks.size() == 1 ? L" song" : L" songs"),
                                playlistCoverSource(p), "playlist", playlistItemActions[i]));
                            auto& card = sec.items.back();
                            const auto open = card.open;
                            const auto cardCover = card.cell.cover;
                            card.openAt = [&s, open, cardCover](Rect art) {
                                if (open) open();
                                if (s.route == Route::Playlists) armSharedCoverFlight(s, Route::Playlists, art, cardCover);
                            };
                        }
                    }
                }
            }
        };
        for (const auto& sid : order) emitShelf(sid);
        if (s.route == Route::Home && false) {
            auto& sec = section(Kind::Message, ot::core::trW(L"OmniTune is free & open source"),
                                ot::core::trW(L"Star the project on GitHub or dismiss this reminder for 30 days."));
            sec.action = action(n++); sec.actionLabel = L"View on GitHub";
            sec.items.push_back(item(L"Remind me later", {}, {}, {}, action(n++)));
        }
        return model;
    }
    if (s.route != Route::Search) return model;
    ++n; // SearchQuery is attached as a persistent TextBox by ShellRoot.
    for (const auto& filter : kSearchFilterModes) {
        auto a = item(filter.second, {}, {}, {}, action(n++));
        a.cell.context = s.searchFilter == filter.first ? "active" : "";
        model.filters.push_back(std::move(a));
    }
    if (s.searchMoodPageActive) {
        auto& back = section(Kind::Message, s.searchMoodTitle);
        back.action = action(n++); back.actionLabel = L"All moods & genres";
        if (!s.searchMoodError.empty()) {
            auto& error = section(Kind::Message, ot::core::trW(L"Could not load mood"), s.searchMoodError);
            error.action = action(n++); error.actionLabel = L"Try again";
        } else if (s.searchMoodLoading) section(Kind::Message, ot::core::trW(L"Finding music for this mood…"));
        else {
            for (const auto& shelf : s.searchMoodShelves) {
                auto& sec = section(Kind::Shelf, shelf.title);
                for (const auto& r : shelf.items)
                    sec.items.push_back(item(r.title, r.subtitle, r.coverSource, "playlist", action(n++)));
            }
            if (s.searchMoodShelves.empty()) section(Kind::Message, ot::core::trW(L"No music was returned for this mood."));
        }
        return model;
    }
    if (s.query.empty()) {
        if (!s.recentSearches.empty()) {
            auto& sec = section(Kind::Tiles, ot::core::trW(L"Recent searches"));
            sec.action = action(n++); sec.actionLabel = L"Clear recent";
            for (const auto& r : s.recentSearches) {
                auto open = action(n++); auto remove = action(n++);
                sec.items.push_back(item(r.title, r.subtitle, {}, "search", std::move(open), std::move(remove)));
            }
        }
        auto& moods = section(Kind::Tiles, ot::core::trW(L"Moods & moments"), ot::core::trW(L"YOUTUBE MUSIC"));
        if (!s.searchMoodsError.empty()) {
            moods.subtitle = s.searchMoodsError; moods.action = action(n++); moods.actionLabel = L"Try again";
        } else if (s.searchMoods.empty() && (s.searchMoodsLoading || !s.searchMoodsLoaded)) {
            moods.kind = Kind::Loading;
            moods.subtitle = ot::core::trW(L"Loading moods\u2026");
        } else if (s.searchMoods.empty()) moods.subtitle = ot::core::trW(L"No moods or genres are available right now.");
        else for (const auto& r : s.searchMoods) {
            moods.items.push_back(item(r.title, r.section, {}, "music-note", action(n++)));
            moods.items.back().tintRgb = r.color;
        }
        return model;
    }
    if (s.searchInProgress) { section(Kind::Loading, ot::core::trW(L"Searching…")); return model; }
    if (!s.searchError.empty()) {
        auto& error = section(Kind::Message, ot::core::trW(L"Search failed"), s.searchError);
        error.action = action(n++); error.actionLabel = L"Retry search";
        return model;
    }
    const auto indices = visibleSearchIndices(s);
    if (indices.empty() && !s.searchHasMore) {
        section(Kind::Message, ot::core::trW(L"No matching results"), ot::core::trW(L"Check the spelling or try another search."));
        return model;
    }
    // Retain source order within each kind; each legacy result supplies open and queue actions.
    std::vector<std::string> kinds;
    for (const auto i : indices) {
        const auto& r = s.searchResults[i];
        if (std::find(kinds.begin(), kinds.end(), r.kind) == kinds.end()) kinds.push_back(r.kind);
    }
    std::vector<std::pair<std::string, PageAction>> entries;
    for (const auto i : indices) {
        const auto& r = s.searchResults[i];
        auto open = action(n++); auto play = action(n++);
        auto a = item(r.title, r.artist.empty() ? r.album : r.artist, r.coverSource,
                      r.kind == "artist" ? "user" : r.kind == "podcast" ? "podcast" : "album",
                      std::move(open), std::move(play));
        if (!r.localPath.empty()) a.play = a.open;
        if (r.kind == "lyrics" || r.kind == "musicbrainz") a.open = a.play;
        a.artist = r.artist;
        a.album = r.album;
        a.durationMs = r.durationMs;
        if (s.aiFilter == "mark" && r.isAiMarked) {
            a.cell.gridSubtitle = L"AI - " + a.cell.gridSubtitle;
            a.cell.listSubtitle = a.cell.gridSubtitle;
        }
        if (r.kind == "lyrics" || r.kind == "musicbrainz" || r.kind == "user") {
            a.provider = r.kind == "lyrics" ? (r.snippetSource == "lrclib" ? L"LRCLIB" : L"LYRICS")
                       : r.kind == "user" ? L"PROFILE" : L"CATALOG";
            a.highlights = r.subtitleHighlights;
        }
        if (r.kind == "album") {
            const auto albumOpen = a.open;
            const auto albumCover = r.coverSource;
            a.openAt = [&s, albumOpen, albumCover](Rect art) {
                if (albumOpen) albumOpen();
                if (s.route == Route::Album) armSharedCoverFlight(s, Route::Album, art, albumCover);
            };
        }
        a.cell.key = std::to_string(i);
        a.cell.circle = r.kind == "artist";
        entries.emplace_back(r.kind, std::move(a));
    }
    for (const auto& kind : kinds) {
        const bool tracks = kind == "song" || kind == "video";
        const std::wstring title = kind == "song" ? L"Songs" : kind == "video" ? L"Videos"
            : kind == "artist" ? L"Artists" : kind == "album" ? L"Albums" : kind == "playlist" ? L"Playlists"
            : kind == "podcast" ? L"Podcasts" : kind == "user" ? L"Profiles"
            : kind == "lyrics" ? L"Lyric matches" : L"Catalog results";
        const bool otherRows = kind == "lyrics" || kind == "musicbrainz" || kind == "user";
        auto& sec = section(tracks ? Kind::Tracks : otherRows ? Kind::Results : Kind::Shelf, title);
        for (auto& entry : entries) if (entry.first == kind) sec.items.push_back(std::move(entry.second));
    }
    if (s.searchFilter == SearchFilterMode::YouTubeAll) {
        auto tracks = std::find_if(model.sections.begin(), model.sections.end(),
            [](const auto& sec) { return sec.kind == Kind::Tracks && !sec.items.empty(); });
        auto best = std::find_if(model.sections.begin(), model.sections.end(),
            [](const auto& sec) { return sec.title == L"Artists" && !sec.items.empty(); });
        if (best == model.sections.end() && tracks != model.sections.end()) best = tracks;
        if (best == model.sections.end() && !model.sections.empty()) best = model.sections.begin();
        if (best != model.sections.end() && !best->items.empty()) {
            HomeSearchSection top;
            top.kind = Kind::Top;
            top.title = ot::core::trW(L"Top result");
            if (tracks != model.sections.end() && tracks->items.size() > 4) {
                top.action = action(2); // Songs filter
                top.actionLabel = L"Show all";
            }
            top.items.push_back(best->items.front());
            if (tracks != model.sections.end()) {
                for (size_t i = 0; i < (std::min<size_t>)(4, tracks->items.size()); ++i)
                    top.items.push_back(tracks->items[i]);
                model.sections.erase(tracks);
            }
            model.sections.insert(model.sections.begin(), std::move(top));
        }
    }
    if (s.searchHasMore) {
        auto& more = section(Kind::Message, s.searchLoadingMore ? ot::core::trW(L"Loading more results…") : ot::core::trW(L"More results"));
        more.action = action(n++); more.actionLabel = L"Load more";
    }
    return model;
}

} // namespace detail

void paint(ot::gfx::Renderer& r, ShellState& state, const ShellState* transitionFrom) {
    detail::paintShellRootImpl(r, state, transitionFrom);
}

std::string dropTargetAtWindowPoint(const ShellState& state, float x, float y) {
    return dropTargetAtWindowPointImpl(state, x, y);
}

MiniPlayerSize miniPlayerSize(std::string_view mode) {
    if (mode == "square") return {288, 288};
    if (mode == "wide") return {520, 168};
    return {380, 56};
}

MiniPlayerAction miniPlayerActionAt(float x, float y, std::string_view mode, float width, float height) {
    if (mode == "wide" && y >= 150.0f && y <= 166.0f && x >= 16.0f && x <= 504.0f)
        return MiniPlayerAction::Seek;
    if (miniPlayerPlayRect(mode, width, height).contains(x, y)) return MiniPlayerAction::TogglePlayback;
    if (miniPlayerLikeRect(mode, width, height).contains(x, y)) return MiniPlayerAction::ToggleLike;
    if (miniPlayerCloseRect(mode, width, height).contains(x, y)) return MiniPlayerAction::Close;
    return MiniPlayerAction::None;
}

bool adjustMiniPlayerVolume(ShellState& state, int wheelDelta) {
    if (wheelDelta == 0) return false;
    int notches = wheelDelta / 120;
    if (notches == 0) notches = wheelDelta > 0 ? 1 : -1;
    const int nextVolume = std::clamp(state.volumePercent + notches * 5, 0, 100);
    if (nextVolume != state.volumePercent) {
        state.volumePercent = nextVolume;
        state.requestAudioSettingsChange = true;
    }
    state.miniPlayerVolumeHudVisible = true;
    return true;
}

void paintMiniPlayer(ot::gfx::Renderer& r, const ShellState& state) {
    r.setInterfaceFont(state.uiFont);
    const float scale = r.dpiScale();
    const float width = static_cast<float>(r.width()) / scale;
    const float height = static_cast<float>(r.height()) / scale;
    const float rad = radii().surface;
    const float artRad = radii().art;
    r.fillRect({0.0f, 0.0f, width, height}, state.theme.bgBase, rad);
    r.strokeRect({0.5f, 0.5f, width - 0.5f, height - 0.5f}, state.theme.hairlineDefault, 1.0f, rad);

    const std::wstring title = state.playbackConnecting
                                     ? (state.playbackIsRadio
                                            ? L"Connecting to radio…"
                                            : (state.nowPlayingTitle.empty() ? L"Loading track…" : state.nowPlayingTitle))
                                     : state.playbackActive
                                           ? (state.nowPlayingTitle.empty() ? L"Unknown track" : state.nowPlayingTitle)
                                           : L"Nothing playing";
    const std::wstring artist = state.playbackConnecting
                                      ? (state.playbackIsRadio
                                             ? state.nowPlayingTitle
                                             : (state.nowPlayingArtist.empty() ? L"Loading stream…" : state.nowPlayingArtist))
                                      : state.playbackActive && !state.nowPlayingArtist.empty()
                                            ? state.nowPlayingArtist : L"OmniTune";
    const bool savedCurrent = state.playbackIsRadio ? state.radioCurrentFavorite : state.currentTrackLiked;
    if (state.miniPlayerMode == "square") {
        const float center = width * 0.5f;
        const bool compactSq = height < 220.0f;
        const float progressY = height - (compactSq ? 50.0f : 58.0f);
        const float artistTop = progressY - (compactSq ? 24.0f : 29.0f);
        const float titleTop = artistTop - (compactSq ? 24.0f : 27.0f);
        const float coverMax = (std::min)(width - (compactSq ? 44.0f : 64.0f), titleTop - 16.0f);
        const float coverSide = std::clamp(coverMax, 44.0f, 240.0f);
        const float coverTop = (std::max)(12.0f, (titleTop - 8.0f - coverSide) * 0.5f);
        const Rect cover{center - coverSide * 0.5f, coverTop, center + coverSide * 0.5f, coverTop + coverSide};
        r.fillRect(cover, state.theme.accent.withAlpha(0.18f), artRad);
        if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, artRad)) {
            const float cy = (cover.top + cover.bottom) * 0.5f;
            r.fillCircle(center, cy, coverSide * 0.26f, state.theme.accent.withAlpha(0.8f));
            r.fillCircle(center, cy, (std::max)(4.0f, coverSide * 0.075f), state.theme.bgSunken);
        }
        r.drawText(title, {16.0f, titleTop, width - 16.0f, titleTop + (compactSq ? 22.0f : 28.0f)},
                   compactSq ? 12.5f : 14.0f,
                   state.playbackActive ? state.theme.fgPrimary : state.theme.fgTertiary,
                   TextAlign::Center, true);
        r.drawText(artist, {16.0f, artistTop, width - 16.0f, artistTop + 21.0f}, compactSq ? 10.5f : 11.0f,
                   state.theme.fgTertiary, TextAlign::Center, true);
        r.fillRect({20.0f, progressY, width - 20.0f, progressY + 2.0f}, state.theme.hairlineDefault, 1.0f);
        if (state.playbackDurationMs > 0) {
            const float progress = std::clamp(static_cast<float>(state.playbackPositionMs) /
                                                  static_cast<float>(state.playbackDurationMs), 0.0f, 1.0f);
            r.fillRect({20.0f, progressY, 20.0f + (width - 40.0f) * progress, progressY + 2.0f}, state.theme.accent, 1.0f);
        }
        if (state.miniPlayerHovered) {
            const Rect play = miniPlayerPlayRect("square", width, height);
            r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, play.height() * 0.5f);
            paintButtonLabel(r, state.playbackConnecting ? ot::core::trW(L"Cancel") : state.playbackPlaying ? ot::core::trW(L"Pause") : ot::core::trW(L"Play"), play,
                             compactSq ? 10.0f : 11.0f,
                             state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, true);
            const Rect like = miniPlayerLikeRect("square", width, height);
            r.fillRect(like, state.theme.bgRaised, like.height() * 0.5f);
            r.drawText(savedCurrent ? L"\u2665" : L"\u2661", like, compactSq ? 16.0f : 19.0f,
                       savedCurrent ? state.theme.accent : state.theme.fgSecondary,
                       TextAlign::Center, true);
            const Rect close = miniPlayerCloseRect("square", width, height);
            r.fillRect(close, state.theme.bgRaised, close.height() * 0.5f);
            r.drawText(L"\u00d7", close, 16.0f, state.theme.fgTertiary, TextAlign::Center, true);
        }
        if (state.miniPlayerVolumeHudVisible) {
            const float hw = (std::min)(128.0f, width - 32.0f);
            const Rect hud{center - hw * 0.5f, height * 0.5f - 23.0f, center + hw * 0.5f, height * 0.5f + 23.0f};
            r.fillRect(hud, state.theme.bgElevated, radii().tooltip);
            r.strokeRect(hud, state.theme.hairlineDefault, 1.0f, radii().tooltip);
            r.drawText(L"Volume  " + std::to_wstring(state.volumePercent) + L"%", hud, 12.0f,
                       state.theme.fgPrimary, TextAlign::Center, true);
        }
        return;
    }

    if (state.miniPlayerMode == "wide") {
        const Rect cover{16.0f, 16.0f, 62.0f, 62.0f};
        r.fillRect(cover, state.theme.accent.withAlpha(0.18f), artRad);
        if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, artRad)) {
            r.fillCircle(cover.left + 23.0f, cover.top + 23.0f, 12.0f, state.theme.accent);
            r.fillCircle(cover.left + 23.0f, cover.top + 23.0f, 4.0f, state.theme.bgSunken);
        }
        r.drawText(title, {76.0f, 18.0f, 398.0f, 42.0f}, 13.0f,
                   state.playbackActive ? state.theme.fgPrimary : state.theme.fgTertiary, TextAlign::Left, true);
        r.drawText(artist, {76.0f, 42.0f, 398.0f, 62.0f}, 11.0f, state.theme.fgTertiary);
        const Rect play = miniPlayerPlayRect("wide");
        r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, play.height() * 0.5f);
        paintButtonLabel(r, state.playbackConnecting ? ot::core::trW(L"Cancel") : state.playbackPlaying ? ot::core::trW(L"Pause") : ot::core::trW(L"Play"), play,
                         10.0f, state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, true);
        const Rect like = miniPlayerLikeRect("wide");
        r.fillRect(like, state.theme.bgRaised, like.height() * 0.5f);
            r.drawText(savedCurrent ? L"\u2665" : L"\u2661", like, 18.0f,
                       savedCurrent ? state.theme.accent : state.theme.fgSecondary,
                   TextAlign::Center, true);
        const Rect close = miniPlayerCloseRect("wide");
        r.fillRect(close, state.theme.bgRaised, close.height() * 0.5f);
        r.drawText(L"\u00d7", close, 16.0f, state.theme.fgTertiary, TextAlign::Center, true);
        const std::wstring firstLyric = state.miniPlayerLyrics[0].empty() ? L"Lyrics not loaded"
                                                                          : state.miniPlayerLyrics[0];
        r.drawText(firstLyric, {18.0f, 82.0f, width - 18.0f, 108.0f}, 13.0f,
                   state.theme.fgSecondary, TextAlign::Left, true);
        if (!state.miniPlayerLyrics[1].empty())
            r.drawText(state.miniPlayerLyrics[1], {18.0f, 108.0f, width - 18.0f, 132.0f}, 12.0f,
                       state.theme.fgTertiary, TextAlign::Left, true);
        r.fillRect({16.0f, 155.0f, width - 16.0f, 159.0f}, state.theme.hairlineDefault, 2.0f);
        if (state.playbackBufferedMs > 0 && state.playbackDurationMs > 0) {
            const float buffered = std::clamp(static_cast<float>(state.playbackBufferedMs) /
                                                  static_cast<float>(state.playbackDurationMs), 0.0f, 1.0f);
            r.fillRect({16.0f, 155.0f, 16.0f + (width - 32.0f) * buffered, 159.0f},
                       state.theme.fgTertiary.withAlpha(0.45f), 2.0f);
        }
        if (state.playbackDurationMs > 0) {
            const float progress = std::clamp(static_cast<float>(state.playbackPositionMs) /
                                                  static_cast<float>(state.playbackDurationMs), 0.0f, 1.0f);
            r.fillRect({16.0f, 155.0f, 16.0f + (width - 32.0f) * progress, 159.0f}, state.theme.accent, 2.0f);
        }
        if (state.miniPlayerVolumeHudVisible) {
            const Rect hud{192.0f, 62.0f, 328.0f, 102.0f};
            r.fillRect(hud, state.theme.bgElevated, radii().tooltip);
            r.strokeRect(hud, state.theme.hairlineDefault, 1.0f, radii().tooltip);
            r.drawText(L"Volume  " + std::to_wstring(state.volumePercent) + L"%", hud, 12.0f,
                       state.theme.fgPrimary, TextAlign::Center, true);
        }
        return;
    }

    const Rect cover{10.0f, 10.0f, 46.0f, 46.0f};
    r.fillRect(cover, state.theme.accent.withAlpha(0.18f), artRad);
    if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, artRad)) {
        r.fillCircle(cover.left + 18.0f, cover.top + 18.0f, 4.0f, state.theme.accent);
        r.fillCircle(cover.left + 18.0f, cover.top + 18.0f, 1.6f, state.theme.bgSunken);
    }
    r.drawText(title,
               {56.0f, 8.0f, 254.0f, 29.0f}, 12.0f,
               state.playbackActive ? state.theme.fgPrimary : state.theme.fgTertiary, TextAlign::Left, true);
    r.drawText(artist, {56.0f, 29.0f, 254.0f, 47.0f}, 10.5f, state.theme.fgTertiary);

    const Rect play = miniPlayerPlayRect();
    r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, play.height() * 0.5f);
    r.drawText(state.playbackConnecting ? ot::core::trW(L"Cancel") : state.playbackPlaying ? ot::core::trW(L"Pause") : ot::core::trW(L"Play"),
               {play.left + 2.0f, play.top + 13.0f,
                   play.right - 2.0f, play.bottom - 10.0f}, 10.0f,
               state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, TextAlign::Center, true);
    const Rect like = miniPlayerLikeRect();
    r.fillRect(like, state.theme.bgRaised, like.height() * 0.5f);
    r.drawText(savedCurrent ? L"\u2665" : L"\u2661", like, 18.0f,
               savedCurrent ? state.theme.accent : state.theme.fgSecondary, TextAlign::Center, true);
    const Rect close = miniPlayerCloseRect();
    r.fillRect(close, state.theme.bgRaised, close.height() * 0.5f);
    r.drawText(L"\u00d7", close, 16.0f, state.theme.fgTertiary, TextAlign::Center, true);

    r.fillRect({0.0f, height - 2.0f, width, height}, state.theme.hairlineDefault);
    if (state.playbackDurationMs > 0) {
        const float progress = std::clamp(static_cast<float>(state.playbackPositionMs) /
                                              static_cast<float>(state.playbackDurationMs),
                                          0.0f, 1.0f);
        r.fillRect({0.0f, height - 2.0f, width * progress, height}, state.theme.accent);
    }
    if (state.miniPlayerVolumeHudVisible) {
        const Rect hud{140.0f, 8.0f, 252.0f, 48.0f};
        r.fillRect(hud, state.theme.bgElevated, radii().tooltip);
        r.strokeRect(hud, state.theme.hairlineDefault, 1.0f, radii().tooltip);
        r.drawText(L"Volume  " + std::to_wstring(state.volumePercent) + L"%",
                   {hud.left + 4.0f, hud.top + 11.0f, hud.right - 4.0f, hud.bottom - 7.0f}, 11.0f,
                   state.theme.fgPrimary, TextAlign::Center, true);
    }
}

void paintVideoWindow(ot::gfx::Renderer& r, const ShellState& state) {
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();
    const Rect frame{0.0f, 0.0f, w, h};
    r.fillRect(frame, Color{0.02f, 0.02f, 0.03f, 1.0f});
    if (state.videoBitmap) {
        r.drawBitmapRect(state.videoBitmap, frame, state.videoBitmapSrc, true, 1.0f, 0.0f);
        if (state.videoUsingOfficial) {
            const Rect pill{14.0f, 14.0f, 112.0f, 36.0f};
            r.fillRect(pill, Color{0.04f, 0.04f, 0.05f, 0.78f}, radii().badge);
            r.drawText(L"OFFICIAL", {pill.left + 6.0f, pill.top + 5.0f, pill.right - 6.0f, pill.bottom - 4.0f},
                       10.0f, state.theme.fgPrimary, TextAlign::Center, true, false, TextFont::Monospace);
        }
    } else {
        const float artSide = (std::min)(w * 0.42f, h * 0.56f);
        const Rect art{(w - artSide) * 0.5f, (h - artSide) * 0.42f, (w + artSide) * 0.5f, (h + artSide) * 0.42f};
        paintCoverArt(r, state, art, state.nowPlayingCoverSource, radii().art);
        const std::wstring msg = state.videoStatusText.empty()
                                     ? (state.playbackActive ? L"No video picture for this track" : L"Nothing playing")
                                     : state.videoStatusText;
        r.drawText(msg, {24.0f, art.bottom + 18.0f, w - 24.0f, art.bottom + 46.0f}, 13.0f, state.theme.fgSecondary,
                   TextAlign::Center);
    }
}

struct DetailBridge {
    static const std::array<std::pair<std::string_view, std::wstring_view>, 8>& radioCountries() {
        return kRadioCountries;
    }
    static Rect shellContentRect(const ShellState& s) { return ::ot::ui::shellContentRect(s); }
    static std::size_t scrollIndex(ScrollSurface s) { return ::ot::ui::scrollIndex(s); }
    static ScrollSurface scrollSurfaceForRoute(const ShellState& s, Route r) {
        return ::ot::ui::scrollSurfaceForRoute(s, r);
    }
    static ScrollMetrics scrollMetrics(const ShellState& s, ScrollSurface surface) {
        return ::ot::ui::scrollMetrics(s, surface);
    }
    static void paintElevatedPanel(ot::gfx::Renderer& r, const ShellState& s, const Rect& b, float radius) {
        ::ot::ui::paintElevatedPanel(r, s, b, radius);
    }
    static void paintControlSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& b, float radius,
                                    bool active, bool primary, bool disabled) {
        ::ot::ui::paintControlSurface(r, s, b, radius, active, primary, disabled);
    }
    static void paintButtonLabel(ot::gfx::Renderer& r, std::wstring_view text, const Rect& b, float fs,
                                 Color c, bool bold, TextFont font) {
        ::ot::ui::paintButtonLabel(r, text, b, fs, c, bold, font);
    }
    static void paintCoverArt(ot::gfx::Renderer& r, const ShellState& s, const Rect& b, std::wstring_view src,
                              float radius, std::wstring_view glyph, float opacity) {
        ::ot::ui::paintCoverArt(r, s, b, src, radius, glyph, opacity);
    }
    static void paintRichLyricLine(ot::gfx::Renderer& r, const Rect& b, const ot::lyrics::RichLyrics& doc,
                                   std::size_t index, int64_t adjPos, bool romanize, bool smooth,
                                   const ot::gfx::Theme& theme, float fs, bool active) {
        ::ot::ui::paintRichLyricLine(r, b, doc, index, adjPos, romanize, smooth, theme, fs, active);
    }
    static std::wstring lyricsSourceUpperBadge(std::string_view src) {
        return ::ot::ui::lyricsSourceUpperBadge(src);
    }
    static std::wstring formatPlaybackTime(int64_t ms) { return ::ot::ui::formatPlaybackTime(ms); }
    static std::wstring formatLyricsOffsetShort(int ms) { return ::ot::ui::formatLyricsOffsetShort(ms); }
    static void ensureRemoteQrMatrix(ShellState& s) { ::ot::ui::ensureRemoteQrMatrix(s); }
    static Rect radioCountryRect(const ShellState& s, const Rect& c) { return ::ot::ui::radioCountryRect(s, c); }
    static Rect radioCountryOptionRect(const ShellState& s, const Rect& c, std::size_t i) {
        return ::ot::ui::radioCountryOptionRect(s, c, i);
    }
    static Rect radioCustomPanelRect(const Rect& c) { return ::ot::ui::radioCustomPanelRect(c); }
    static Rect radioCustomNameRect(const Rect& p) { return ::ot::ui::radioCustomNameRect(p); }
    static Rect radioCustomUrlRect(const Rect& p) { return ::ot::ui::radioCustomUrlRect(p); }
    static Rect radioCustomSaveRect(const Rect& p) { return ::ot::ui::radioCustomSaveRect(p); }
    static Rect radioCustomCancelRect(const Rect& p) { return ::ot::ui::radioCustomCancelRect(p); }
    static Rect lyricsPickerPanelRect(int w, int h) { return ::ot::ui::lyricsPickerPanelRect(w, h); }
    static Rect lyricsPickerRowRect(const Rect& p, int i) { return ::ot::ui::lyricsPickerRowRect(p, i); }
    static Rect lyricsPickerAutoRect(const Rect& p) { return ::ot::ui::lyricsPickerAutoRect(p); }
    static Rect lyricsPickerNoneRect(const Rect& p) { return ::ot::ui::lyricsPickerNoneRect(p); }
    static Rect lyricsPickerCloseRect(const Rect& p) { return ::ot::ui::lyricsPickerCloseRect(p); }
    static Rect remoteQrPanelRect(int w, int h) { return ::ot::ui::remoteQrPanelRect(w, h); }
    static Rect remoteQrRotateRect(const Rect& p) { return ::ot::ui::remoteQrRotateRect(p); }
    static Rect remoteQrCloseRect(const Rect& p) { return ::ot::ui::remoteQrCloseRect(p); }
    static Rect videoPickerPanelRect(int w, int h) { return ::ot::ui::videoPickerPanelRect(w, h); }
    static Rect videoPickerRowRect(const Rect& p, int i) { return ::ot::ui::videoPickerRowRect(p, i); }
    static Rect videoPickerOriginalRect(const Rect& p) { return ::ot::ui::videoPickerOriginalRect(p); }
    static Rect videoPickerDisableRect(const Rect& p) { return ::ot::ui::videoPickerDisableRect(p); }
    static Rect videoPickerCloseRect(const Rect& p) { return ::ot::ui::videoPickerCloseRect(p); }
    static Rect castPickerPanelRect(int w, int h) { return ::ot::ui::castPickerPanelRect(w, h); }
    static Rect castPickerScanRect(const Rect& p) { return ::ot::ui::castPickerScanRect(p); }
    static Rect castPickerCloseRect(const Rect& p) { return ::ot::ui::castPickerCloseRect(p); }
    static Rect castPickerDeviceRowRect(const Rect& p, int i) { return ::ot::ui::castPickerDeviceRowRect(p, i); }
    static Rect castPickerPlayPauseRect(const Rect& p) { return ::ot::ui::castPickerPlayPauseRect(p); }
    static Rect castPickerVolDownRect(const Rect& p) { return ::ot::ui::castPickerVolDownRect(p); }
    static Rect castPickerVolUpRect(const Rect& p) { return ::ot::ui::castPickerVolUpRect(p); }
    static Rect castPickerDisconnectRect(const Rect& p) { return ::ot::ui::castPickerDisconnectRect(p); }
    static Rect lyricsFullscreenCloseRect(int w) { return ::ot::ui::lyricsFullscreenCloseRect(w); }
    static Rect lyricsFullscreenPickerRect(int w) { return ::ot::ui::lyricsFullscreenPickerRect(w); }
    static Rect lyricsFullscreenRomanizeRect(int w) { return ::ot::ui::lyricsFullscreenRomanizeRect(w); }
    static Rect lyricsFullscreenSyncRect(int w) { return ::ot::ui::lyricsFullscreenSyncRect(w); }
    static Rect lyricsFullscreenPlusRect(int w) { return ::ot::ui::lyricsFullscreenPlusRect(w); }
    static Rect lyricsFullscreenResetRect(int w) { return ::ot::ui::lyricsFullscreenResetRect(w); }
    static Rect lyricsFullscreenMinusRect(int w) { return ::ot::ui::lyricsFullscreenMinusRect(w); }
    static Rect lyricsFullscreenToggleRect(int h) { return ::ot::ui::lyricsFullscreenToggleRect(h); }
    static Rect lyricsFullscreenSeekRect(int w, int h) { return ::ot::ui::lyricsFullscreenSeekRect(w, h); }
    static Rect lyricsFullscreenLineRect(int w, int h, std::size_t slot, std::size_t shown) {
        return ::ot::ui::lyricsFullscreenLineRect(w, h, slot, shown);
    }
};

// ---- Wave 2A: Reusable context-menu builders (single source of truth for UI + tests) ----

ot::gfx::Rect playerBarCodecRect(const ShellState& state) {
    return ::ot::ui::playerBarCodecRectImpl(state);
}

std::vector<MenuItem> buildCatalogMenuItems(ShellState& state) {
    auto navigate = [&state](Route route) {
        if (route == Route::Profile) {
            state.profileId.clear();
            state.profileName.clear();
            state.profileUsername.clear();
            state.profileImage.clear();
            state.profilePlaylists.clear();
            state.profileLoading = true;
            state.profileStatus = L"Loading Spotify profile…";
            state.requestLoadProfile = true;
        }
        if (state.route == route) return;
        state.route = route;
        if (route == Route::Profile) state.requestLoadProfile = true;
    };
    std::vector<MenuItem> items;
    if (!state.activeSpotifyAccountId.empty() || !state.spotifyAccountName.empty()) {
        items.push_back({L"Spotify profile", "user", L"", [navigate] { navigate(Route::Profile); }});
        for (const auto& account : state.spotifyAccounts) {
            if (account.id == state.activeSpotifyAccountId) continue;
            MenuItem item{L"Switch to " + account.displayName, "users", L"", [&state, id = account.id] {
                if (!state.spotifyLoginBusy && !state.spotifySwitchBusy) state.requestSpotifySwitchAccountId = id;
            }};
            item.enabled = !state.spotifyLoginBusy && !state.spotifySwitchBusy;
            items.push_back(std::move(item));
        }
    } else {
        MenuItem connect{L"Connect Spotify", "user", L"", [&state] {
            if (!state.spotifyLoginBusy && !state.spotifySwitchBusy) state.requestSpotifyLogin = true;
        }};
        connect.enabled = !state.spotifyLoginBusy && !state.spotifySwitchBusy;
        items.push_back(std::move(connect));
    }
    items.push_back(MenuItem::sep());
    {
        const bool isMb = state.openCatalog == "mb" || state.openCatalog == "musicbrainz";
        MenuItem ytm{L"Open Data \u00B7 YouTube Music", "music-note",
                     !isMb ? L"\u2713" : L"", [&state] {
                         state.requestSwitchCatalog = "ytm";
                     }};
        items.push_back(std::move(ytm));
        MenuItem mb{L"Open Data \u00B7 MusicBrainz", "radio",
                    isMb ? L"\u2713" : L"", [&state] {
                        state.requestSwitchCatalog = "mb";
                    }};
        items.push_back(std::move(mb));
    }
    items.push_back(MenuItem::sep());
    items.push_back({L"Import Spotify ZIP\u2026", "spotify-link", L"", [&state] {
        state.requestImportSpotifyZip = true;
    }});
    items.push_back({L"Import playlist file\u2026", "folder", L"", [&state] {
        state.requestImportPlaylistFile = true;
    }});
    {
        MenuItem priv{state.privateSessionActive ? L"End private session" : L"Private session",
                      "lock", L"", [&state] {
                          state.requestTogglePrivateSession = true;
                      }};
        priv.checked = state.privateSessionActive;
        items.push_back(std::move(priv));
    }
    items.push_back(MenuItem::sep());
    items.push_back({L"Account settings", "settings", L"", [navigate] { navigate(Route::Settings); }});
    return items;
}

std::vector<MenuItem> buildSidebarPlusMenuItems(ShellState& state) {
    std::vector<MenuItem> items;
    MenuItem np{L"New playlist", "playlist", L"", [&state] {
        if (!state.playlistStoreReady) state.playlistStatus = L"Playlist storage is read-only.";
        else {
            state.playlistNameInput = L"Playlist " + std::to_wstring(state.localPlaylists.size() + 1);
            state.playlistDescriptionInput.clear();
            state.requestCreatePlaylist = true;
            state.route = Route::Playlists;
        }
    }};
    np.enabled = state.playlistStoreReady;
    items.push_back(std::move(np));
    items.push_back({L"New smart / rule list", "sparkle", L"", [&state] {
        state.route = Route::SmartLists;
    }});
    items.push_back(MenuItem::sep());
    items.push_back({L"Import playlist file\u2026", "folder", L"", [&state] {
        state.requestImportPlaylistFile = true;
    }});
    items.push_back({L"Import Spotify ZIP\u2026", "spotify-link", L"", [&state] {
        state.requestImportSpotifyZip = true;
    }});
    return items;
}

std::vector<MenuItem> buildSidebarPlaylistMenuItems(ShellState& state, std::size_t index) {
    if (index >= state.localPlaylists.size()) return {};
    const std::string pid = state.localPlaylists[index].id;
    auto fire = [&state, pid](std::string action) {
        state.requestSidebarPlaylistId = pid;
        state.requestSidebarPlaylistAction = std::move(action);
        state.requestSidebarPlaylistMenuAction = true;
    };
    std::vector<MenuItem> items;
    items.push_back({L"Play", "play", L"", [fire] { fire("play"); }});
    items.push_back({L"Play next", "play", L"", [fire] { fire("play-next"); }});
    items.push_back({L"Add to queue", "queue", L"", [fire] { fire("queue"); }});
    items.push_back(MenuItem::sep());
    items.push_back({L"Rename", "edit", L"", [fire] { fire("rename"); }});
    items.push_back({L"Edit details", "settings", L"", [fire] { fire("edit"); }});
    items.push_back({L"Export playlist\u2026", "share", L"", [fire] { fire("export"); }});
    items.push_back({L"Download all offline", "download", L"", [fire] { fire("download"); }});
    items.push_back({L"Copy link", "link", L"", [fire] { fire("copy-link"); }});
    items.push_back(MenuItem::sep());
    MenuItem del{L"Delete playlist", "trash", L"", [fire] { fire("delete"); }};
    del.destructive = true;
    items.push_back(std::move(del));
    return items;
}

namespace {
int resolveLiveQueueIndex(const ShellState& state, const QueueDrawerRowState& key, int fallbackIndex) {
    auto matches = [&](const QueueDrawerRowState& row) {
        if (!key.id.empty() && row.id == key.id) return true;
        if (!key.videoId.empty() && row.videoId == key.videoId) return true;
        if (!key.localPath.empty() && row.localPath == key.localPath) return true;
        return row.title == key.title && row.artist == key.artist && row.durationMs == key.durationMs;
    };
    if (fallbackIndex >= 0 && static_cast<std::size_t>(fallbackIndex) < state.queueRows.size() &&
        matches(state.queueRows[static_cast<std::size_t>(fallbackIndex)])) {
        return fallbackIndex;
    }
    for (std::size_t i = 0; i < state.queueRows.size(); ++i) {
        if (matches(state.queueRows[i])) return static_cast<int>(i);
    }
    return -1;
}
} // namespace

std::vector<MenuItem> buildQueueItemMenuItems(ShellState& state, int index) {
    if (index < 0 || index >= static_cast<int>(state.queueRows.size())) return {};
    const QueueDrawerRowState key = state.queueRows[static_cast<std::size_t>(index)];
    const auto& qr = key;
    PlaylistTrackRowState tr;
    tr.id = !qr.id.empty() ? qr.id : qr.videoId;
    tr.localPath = qr.localPath;
    tr.title = qr.title;
    tr.artist = qr.artist;
    tr.album = qr.album;
    tr.durationMs = qr.durationMs;
    tr.cover = qr.coverSource;
    const bool isLiked = std::any_of(state.likedTracks.begin(), state.likedTracks.end(),
                                     [&](const auto& l) { return !tr.id.empty() && l.id == tr.id; });
    std::vector<MenuItem> items;
    items.push_back({L"Play now", "play", L"", [&state, key, index] {
        const int live = resolveLiveQueueIndex(state, key, index);
        if (live >= 0) state.requestPlayQueueIndex = live;
    }});
    items.push_back({L"Move to top", "arrow-up-right", L"", [&state, key, index] {
        const int live = resolveLiveQueueIndex(state, key, index);
        if (live >= 0) {
            state.requestQueueMoveToTopIndex = live;
            state.requestQueueMoveToTop = true;
        }
    }});
    items.push_back({L"Preview (20s)", "sparkle", L"P", [&state, tr] {
        state.requestMenuTrack = tr;
        state.requestMenuPreview = true;
    }});
    items.push_back(MenuItem::sep());
    MenuItem like{isLiked ? L"Remove from Liked Songs" : L"Save to Liked Songs", "heart", L"L",
                  [&state, tr] {
                      state.requestMenuTrack = tr;
                      state.requestMenuToggleLike = true;
                  }};
    like.checked = isLiked;
    items.push_back(std::move(like));
    items.push_back({L"Add to playlist", "playlist", L"", {}, false, false, true, false, {},
                     [&state, tr]() -> std::vector<MenuItem> {
                         std::vector<MenuItem> sub;
                         sub.push_back({L"New playlist\u2026", "plus", L"", [&state, tr] {
                             state.requestMenuTracks = {tr};
                             state.requestMenuCreatePlaylistAndAdd = true;
                         }});
                         if (!state.localPlaylists.empty()) sub.push_back(MenuItem::sep());
                         for (const auto& pl : state.localPlaylists) {
                             const std::string pid = pl.id;
                             sub.push_back({pl.name.empty() ? L"Untitled playlist" : pl.name, "playlist",
                                            std::to_wstring(pl.tracks.size()), [&state, pid, tr] {
                                                state.requestMenuTracks = {tr};
                                                state.requestMenuAddPlaylistId = pid;
                                            }});
                         }
                         return sub;
                     }});
    if (!qr.artist.empty()) {
        items.push_back({L"Go to artist", "artist", L"", [&state, tr] {
            state.requestMenuTrack = tr;
            state.requestMenuGoToArtist = true;
        }});
    }
    if (!qr.album.empty()) {
        items.push_back({L"Go to album", "album", L"", [&state, tr] {
            state.requestMenuTrack = tr;
            state.requestMenuGoToAlbum = true;
        }});
    }
    if (qr.localPath.empty()) {
        items.push_back({L"Change YouTube source", "swap-match", L"", [&state, tr] {
            state.requestMenuTrack = tr;
            state.requestMenuOpenMatchPicker = true;
        }});
    }
    items.push_back(MenuItem::sep());
    MenuItem rem{L"Remove from queue", "trash", L"Del", [&state, key, index] {
        const int live = resolveLiveQueueIndex(state, key, index);
        if (live >= 0) state.requestRemoveQueueIndex = live;
    }};
    rem.destructive = true;
    items.push_back(std::move(rem));
    return items;
}

std::vector<MenuItem> buildCardContextMenuItems(ShellState& state, const CardMenuTarget& target) {
    auto fire = [&state, target](std::string action) {
        state.requestCardAction = std::move(action);
        state.requestCardId = target.id;
        state.requestCardKind = target.kind;
        state.requestCardTitle = target.title;
        state.requestCardSubtitle = target.subtitle;
        state.requestCardCover = target.coverSource;
        state.requestCardLocalPath = target.localPath;
        state.requestCardDurationMs = target.durationMs;
        state.requestCardMenuAction = true;
    };
    const bool isArtist = target.kind == "artist";
    const bool isAlbum = target.kind == "album";
    const bool isPlaylist = target.kind == "playlist";
    std::vector<MenuItem> items;
    if (target.playable || isAlbum || isPlaylist) {
        items.push_back({L"Play", "play", L"", [fire] { fire("play"); }});
        items.push_back({L"Play next", "play", L"", [fire] { fire("play-next"); }});
        items.push_back({L"Add to queue", "queue", L"", [fire] { fire("queue"); }});
    }
    if (!isArtist && !isPlaylist) {
        items.push_back({L"Preview (20s)", "sparkle", L"P", [fire] { fire("preview"); }});
    }
    items.push_back(MenuItem::sep());
    items.push_back({isArtist ? L"Follow / Save" : L"Save to library", "heart", L"", [fire] { fire("save"); }});
    {
        const bool isPinned = std::any_of(state.homePins.begin(), state.homePins.end(),
                                          [&](const auto& p) { return p.kind == target.kind && p.id == target.id; });
        items.push_back({isPinned ? L"Unpin from Home" : L"Pin to Home", "pin", L"", [&state, target] {
            state.requestPinTarget = {target.kind, target.id, target.title, target.subtitle, target.coverSource};
            state.requestTogglePin = true;
        }});
    }
    if (isAlbum || isPlaylist) {
        items.push_back({L"Download all offline", "download", L"", [fire] { fire("download"); }});
        items.push_back({isPlaylist ? L"Export playlist\u2026" : L"Export album\u2026", "share", L"", [fire] { fire("export"); }});
    } else if (!isArtist && target.localPath.empty()) {
        items.push_back({L"Download offline", "download", L"", [fire] { fire("download"); }});
    }
    if (!isArtist && !isPlaylist) {
        items.push_back({L"Add to playlist", "playlist", L"", {}, false, false, true, false, {},
                         [&state, target]() -> std::vector<MenuItem> {
                             PlaylistTrackRowState tr;
                             tr.id = target.id;
                             tr.localPath = target.localPath;
                             tr.title = target.title;
                             tr.artist = target.subtitle;
                             tr.cover = target.coverSource;
                             tr.durationMs = target.durationMs;
                             std::vector<MenuItem> sub;
                             sub.push_back({L"New playlist\u2026", "plus", L"", [&state, tr] {
                                 state.requestMenuTracks = {tr};
                                 state.requestMenuCreatePlaylistAndAdd = true;
                             }});
                             if (!state.localPlaylists.empty()) sub.push_back(MenuItem::sep());
                             for (const auto& pl : state.localPlaylists) {
                                 const std::string pid = pl.id;
                                 sub.push_back({pl.name.empty() ? L"Untitled playlist" : pl.name, "playlist",
                                                std::to_wstring(pl.tracks.size()), [&state, pid, tr] {
                                                    state.requestMenuTracks = {tr};
                                                    state.requestMenuAddPlaylistId = pid;
                                                }});
                             }
                             return sub;
                         }});
    }
    if (!isArtist) {
        items.push_back({L"Go to artist", "artist", L"", [fire] { fire("go-artist"); }});
    }
    if (!isAlbum && !isPlaylist && !isArtist) {
        items.push_back({L"Go to album", "album", L"", [fire] { fire("go-album"); }});
    }
    items.push_back({L"Copy link", "link", L"", [fire] { fire("copy-link"); }});
    if (isArtist) {
        MenuItem blk{L"Block artist", "stop", L"", [fire] { fire("block-artist"); }};
        blk.destructive = true;
        items.push_back(std::move(blk));
    }
    return items;
}

std::vector<MenuItem> buildQualityMenuItems(ShellState& state) {
    std::vector<MenuItem> items;
    if (!state.audioBadgeText.empty()) {
        MenuItem info{L"Playing: " + state.audioBadgeText, "equalizer",
                      ot::core::toWide(state.audioSourceLabel), {}};
        info.enabled = false;
        items.push_back(std::move(info));
        items.push_back(MenuItem::sep());
    }
    auto tierItem = [&](int tier, std::wstring label, std::wstring hint) {
        MenuItem m{std::move(label), "", std::move(hint), [&state, tier] {
            state.audioQualityTier = tier;
            state.requestAudioSettingsChange = true;
        }};
        m.checked = state.audioQualityTier == tier;
        return m;
    };
    items.push_back(tierItem(2, L"Max (best available)", L"AAC / Opus 256"));
    items.push_back(tierItem(0, L"High", L"Opus 160 / AAC 128"));
    items.push_back(tierItem(1, L"Low / Data saver", L"AAC \u2264 128"));
    return items;
}

void openCardContextMenu(ShellState& state, float x, float y, const CardMenuTarget& target) {
    auto items = buildCardContextMenuItems(state, target);
    if (!items.empty()) Menu::open(shellUiWindow(state), {x, y}, std::move(items));
}

void openHomeCustomizeMenu(ShellState& s) {
    std::vector<MenuItem> items;
    static constexpr std::pair<const char*, const wchar_t*> kShelves[]{
        {"pins", L"Pinned shelf"}, {"daylist", L"Daylist"}, {"coming-soon", L"Coming soon"},
        {"recent", L"Recently played"}, {"discover", L"Discover shelves"}, {"playlists", L"Your playlists"}};
    for (const auto& [sid, label] : kShelves) {
        const bool vis = std::find(s.homeHiddenShelves.begin(), s.homeHiddenShelves.end(), sid) ==
                         s.homeHiddenShelves.end();
        MenuItem m{label, "", L"", [&s, sid, vis] {
            if (vis) s.homeHiddenShelves.emplace_back(sid);
            else s.homeHiddenShelves.erase(std::remove(s.homeHiddenShelves.begin(), s.homeHiddenShelves.end(), sid),
                                            s.homeHiddenShelves.end());
            s.requestHomeLayoutSave = true;
        }};
        m.checked = vis;
        m.keepOpen = true;
        items.push_back(std::move(m));
    }
    items.push_back(MenuItem::sep());
    items.push_back({L"Move Discover to top", "arrow-up", L"", [&s] {
        s.homeShelfOrder = {"discover", "pins", "daylist", "coming-soon", "recent", "playlists"};
        s.requestHomeLayoutSave = true;
    }});
    items.push_back({L"Reset Home order", "refresh", L"", [&s] {
        s.homeShelfOrder = {"pins", "daylist", "coming-soon", "recent", "discover", "playlists"};
        s.homeHiddenShelves.clear();
        s.requestHomeLayoutSave = true;
    }});
    Menu::open(shellUiWindow(s), {static_cast<float>(s.windowWidth) - 280.0f, 220.0f}, std::move(items));
}

} // namespace ot::ui
