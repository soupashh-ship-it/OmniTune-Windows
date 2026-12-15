#include "ui/Shell.h"

#include "audio/EqPresets.h"
#include "core/Util.h"
#include "lyrics/LyricsCache.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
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

constexpr float kSidebarWidth = 240.0f;
constexpr float kTitleBarHeight = 40.0f;
constexpr float kPlayerHeight = 88.0f;
constexpr float kContentLeft = kSidebarWidth + 48.0f;
constexpr float kContentRightInset = 48.0f;
constexpr Color kErrorColor{0.94f, 0.35f, 0.35f, 1.0f};

enum class ShellIcon {
    Home, Search, Library, Downloads, NowPlaying, Equalizer, Theme, Sync, Podcasts, Social,
    StationMix, Rules, Playlist, Settings, More, Add, Previous, Next, Shuffle, Repeat,
    RepeatOne, Cast, Queue, Video, Lyrics, Visualizer, MiniPlayer, Volume, VolumeMute, VolumeLow,
    VolumeMid, Close, Minimize, Maximize, Expand, Play, Pause, Heart, HeartFilled,
    MusicNote, Radio, Sparkle, Stats, ChevronLeft, ChevronRight, ChevronDown, ChevronUp
};

struct NavItem {
    Route route;
    const wchar_t* label;
    ShellIcon icon;
};

constexpr std::array<NavItem, 3> kPrimaryNav{{
    {Route::Home, L"Home", ShellIcon::Home},
    {Route::Search, L"Search", ShellIcon::Search},
    {Route::Library, L"Library", ShellIcon::Library},
}};

constexpr std::array<NavItem, 13> kMoreNav{{
    {Route::Downloads, L"Downloads", ShellIcon::Downloads},
    {Route::LocalFiles, L"Local Files", ShellIcon::MusicNote},
    {Route::NowPlaying, L"Now Playing", ShellIcon::NowPlaying},
    {Route::Equalizer, L"Equalizer", ShellIcon::Equalizer},
    {Route::ThemeStudio, L"Theme Studio", ShellIcon::Theme},
    {Route::SyncStudio, L"Sync Studio", ShellIcon::Sync},
    {Route::Podcasts, L"Podcasts", ShellIcon::Podcasts},
    {Route::Radio, L"Radio", ShellIcon::Radio},
    {Route::NewReleases, L"New Releases", ShellIcon::Sparkle},
    {Route::Stats, L"Stats", ShellIcon::Stats},
    {Route::Social, L"Social", ShellIcon::Social},
    {Route::StationMix, L"Station Mix", ShellIcon::StationMix},
    {Route::SmartLists, L"Smart Lists", ShellIcon::Rules},
}};

constexpr std::array<NavItem, 16> kNav{{
    kPrimaryNav[0], kPrimaryNav[1], kPrimaryNav[2],
    kMoreNav[0], kMoreNav[1], kMoreNav[2], kMoreNav[3], kMoreNav[4],
    kMoreNav[5], kMoreNav[6], kMoreNav[7], kMoreNav[8], kMoreNav[9], kMoreNav[10],
    kMoreNav[11], kMoreNav[12],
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

constexpr uint64_t kHoverAnimationDurationMs = 120;

struct HoverAnimationState {
    bool targetHovered = false;
    float fromOpacity = 0.0f;
    float opacity = 0.0f;
    uint64_t startedAtMs = 0;
    uint64_t lastSeenAtMs = 0;
};

struct HoverHitTracker {
    bool hasFrame = false;
    bool recording = false;
    std::vector<Rect> rects;
};

HoverHitTracker g_hoverTracker;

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
    if (state.reduceMotion || state.animationTimeMs == 0) return hovered ? 1.0f : 0.0f;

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
        animation.fromOpacity = animation.opacity;
        animation.targetHovered = hovered;
        animation.startedAtMs = state.animationTimeMs;
    }

    const float progress = animation.startedAtMs == 0 || state.animationTimeMs <= animation.startedAtMs
                               ? 0.0f
                               : std::clamp(static_cast<float>(state.animationTimeMs - animation.startedAtMs) /
                                                static_cast<float>(kHoverAnimationDurationMs),
                                            0.0f, 1.0f);
    const float eased = 1.0f - std::pow(1.0f - progress, 3.0f);
    const float target = animation.targetHovered ? 1.0f : 0.0f;
    animation.opacity = animation.fromOpacity + (target - animation.fromOpacity) * eased;
    if (progress >= 1.0f) animation.opacity = target;

    // Scrollable cards can have a new rectangle key for every fractional scroll offset. Keep
    // completed, inactive transitions from accumulating for the lifetime of the app.
    constexpr std::size_t kMaxHoverAnimationEntries = 512;
    constexpr uint64_t kHoverAnimationRetentionMs = 1'000;
    if (animations.size() > kMaxHoverAnimationEntries) {
        std::erase_if(animations, [&](const auto& entry) {
            const auto& cached = entry.second;
            return !cached.targetHovered && state.animationTimeMs >= cached.lastSeenAtMs &&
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
    return animation.opacity;
}

float pointerPressOpacity(const ShellState& state, const Rect& bounds) {
    const bool pressOrigin = state.pointerPressRoute == state.route &&
                             bounds.contains(state.pointerPressX, state.pointerPressY);
    if (!pressOrigin) return 0.0f;

    if (state.pointerPressActive) return 1.0f;
    if (state.reduceMotion || state.pointerPressReleasedAtMs == 0 ||
        state.animationTimeMs < state.pointerPressReleasedAtMs)
        return 0.0f;
    const float progress = std::clamp(
        static_cast<float>(state.animationTimeMs - state.pointerPressReleasedAtMs) / 140.0f, 0.0f, 1.0f);
    return std::pow(1.0f - progress, 3.0f);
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

// Shared layered visual primitives so surfaces rely on tonal elevation, restrained top sheen,
// and clear state contrast instead of heavy outlined boxes.
void paintSurfaceCard(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 12.0f,
                      bool interactive = false, bool highlighted = false) {
    const Color topTone = highlighted
                              ? mixColor(s.theme.bgRaised, s.theme.accent, s.theme.light ? 0.09f : 0.12f)
                              : mixColor(s.theme.bgRaised, s.theme.bgOverlay, s.theme.light ? 0.35f : 0.42f);
    const Color bottomTone = highlighted
                                 ? mixColor(s.theme.bgRaised, s.theme.accent, 0.04f)
                                 : s.theme.bgRaised;
    if (s.theme.light) r.fillElevationShadow(bounds, radius, s.theme.surfaceShadow.withAlpha(0.055f), 5.0f, 2.0f);
    r.fillVerticalGradient(bounds, topTone, bottomTone, radius);
    if (interactive) paintHoverFill(r, s, bounds, s.theme.bgElevated, s.theme.light ? 0.52f : 0.65f, radius);
    if (bounds.width() > radius * 2.0f + 8.0f && bounds.height() > 16.0f) {
        const float sheenInset = (std::min)(radius * 0.72f, 10.0f);
        r.fillRect({bounds.left + sheenInset, bounds.top, bounds.right - sheenInset, bounds.top + 1.0f},
                   s.theme.surfaceTopHighlight);
    }
    if (highlighted) {
        r.strokeRect(bounds, s.theme.accent.withAlpha(0.70f), 1.25f, radius);
    } else if (s.theme.light) {
        r.strokeRect(bounds, s.theme.hairlineSubtle.withAlpha(s.theme.hairlineSubtle.a * 0.85f), 0.75f, radius);
    }
}

void paintElevatedPanel(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 14.0f) {
    r.fillElevationShadow(bounds, radius, s.theme.surfaceShadow, 14.0f, 5.0f);
    r.fillVerticalGradient(bounds, mixColor(s.theme.bgOverlay, s.theme.bgElevated, 0.28f), s.theme.bgOverlay, radius);
    if (bounds.width() > radius * 2.0f + 10.0f) {
        const float sheenInset = (std::min)(radius * 0.75f, 12.0f);
        r.fillRect({bounds.left + sheenInset, bounds.top, bounds.right - sheenInset, bounds.top + 1.0f},
                   s.theme.surfaceTopHighlight);
    }
    r.strokeRect(bounds, s.theme.hairlineDefault, 1.0f, radius);
}

void paintControlSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 8.0f,
                         bool active = false, bool primary = false, bool disabled = false) {
    if (disabled) {
        r.fillRect(bounds, mixColor(s.theme.bgBase, s.theme.bgRaised, 0.55f), radius);
        r.strokeRect(bounds, s.theme.hairlineSubtle.withAlpha(s.theme.hairlineSubtle.a * 0.65f), 0.75f, radius);
        return;
    }
    const float hover = pointerHoverOpacity(s, bounds);
    const float press = pointerPressOpacity(s, bounds);
    if (primary) {
        Color fill = mixColor(s.theme.accent, s.theme.accentHover, hover);
        fill = mixColor(fill, s.theme.accentPressed, press);
        r.fillRect(bounds, fill, radius);
        if (bounds.width() > radius * 2.0f + 6.0f) {
            r.fillRect({bounds.left + radius * 0.6f, bounds.top, bounds.right - radius * 0.6f, bounds.top + 1.0f},
                       Color{1.0f, 1.0f, 1.0f, s.theme.light ? 0.24f : 0.28f});
        }
        return;
    }
    if (active) {
        const Color base = mixColor(s.theme.bgOverlay, s.theme.accent, s.theme.light ? 0.14f : 0.17f);
        const Color hovered = mixColor(s.theme.bgElevated, s.theme.accent, s.theme.light ? 0.20f : 0.24f);
        r.fillRect(bounds, mixColor(base, hovered, hover), radius);
        paintPressFill(r, s, bounds, radius);
        r.strokeRect(bounds, s.theme.accent.withAlpha(0.62f), 1.0f, radius);
        return;
    }
    const Color rest = s.theme.light ? s.theme.bgElevated : s.theme.bgOverlay;
    const Color target = s.theme.light ? mixColor(s.theme.bgElevated, s.theme.bgSunken, 0.45f) : s.theme.bgElevated;
    r.fillRect(bounds, mixColor(rest, target, hover), radius);
    paintPressFill(r, s, bounds, radius);
    r.strokeRect(bounds, mixColor(s.theme.hairlineSubtle, s.theme.hairlineDefault, hover), 0.85f, radius);
}

void paintInputSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, bool focused,
                       float radius = 9.0f) {
    const Color fill = s.theme.light ? s.theme.bgElevated : mixColor(s.theme.bgSunken, s.theme.bgBase, 0.45f);
    r.fillRect(bounds, fill, radius);
    const Color border = focused ? s.theme.focusRing
                                 : mixColor(s.theme.hairlineDefault, s.theme.hairlineStrong,
                                            pointerHoverOpacity(s, bounds));
    r.strokeRect(bounds, border, focused ? 1.5f : 1.0f, radius);
}

void paintRowSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 8.0f,
                     bool selected = false, bool interactive = true) {
    const float hover = interactive ? pointerHoverOpacity(s, bounds) : 0.0f;
    if (selected) {
        const Color base = mixColor(s.theme.bgRaised, s.theme.accent, s.theme.light ? 0.11f : 0.14f);
        r.fillRect(bounds, mixColor(base, s.theme.bgOverlay, hover * 0.45f), radius);
        if (interactive) paintPressFill(r, s, bounds, radius);
        r.fillRect({bounds.left + 2.0f, bounds.top + 8.0f, bounds.left + 5.0f, bounds.bottom - 8.0f},
                   s.theme.accent, 1.5f);
        return;
    }
    const Color rest = s.theme.bgRaised;
    const Color hovered = s.theme.light ? s.theme.bgElevated : s.theme.bgOverlay;
    r.fillRect(bounds, mixColor(rest, hovered, hover), radius);
    if (interactive) paintPressFill(r, s, bounds, radius);
    if (hover > 0.01f)
        r.strokeRect(bounds, s.theme.hairlineSubtle.withAlpha(s.theme.hairlineSubtle.a * hover * 0.9f), 0.8f, radius);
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

Rect primaryNavRow(std::size_t index) {
    const float top = kTitleBarHeight + 14.0f + static_cast<float>(index) * 38.0f;
    return {12.0f, top, kSidebarWidth - 12.0f, top + 36.0f};
}

Rect moreToggleRow() {
    const Rect last = primaryNavRow(kPrimaryNav.size() - 1);
    return {12.0f, last.bottom + 8.0f, kSidebarWidth - 12.0f, last.bottom + 34.0f};
}

float moreNavStride(float playerTop) {
    if (playerTop >= 680.0f) return 32.0f;
    const float available = playerTop - 52.0f - (moreToggleRow().bottom + 3.0f);
    return (std::min)(32.0f, (std::max)(17.5f, available / static_cast<float>(kMoreNav.size())));
}

Rect moreNavRow(std::size_t index, float playerTop = 712.0f) {
    const float stride = moreNavStride(playerTop);
    const float top = moreToggleRow().bottom + 3.0f + static_cast<float>(index) * stride;
    return {12.0f, top, kSidebarWidth - 12.0f, top + stride};
}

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

Rect sidebarSettingsRow(float playerTop) {
    return {12.0f, playerTop - 48.0f, kSidebarWidth - 12.0f, playerTop - 10.0f};
}

Rect sidebarPlaylistHeader(float top) { return {22.0f, top, kSidebarWidth - 20.0f, top + 28.0f}; }
Rect sidebarLikedRow(float top) { return {12.0f, top, kSidebarWidth - 12.0f, top + 34.0f}; }
Rect sidebarPlaylistRow(float top, std::size_t index) {
    const float y = top + 35.0f + static_cast<float>(index) * 34.0f;
    return {12.0f, y, kSidebarWidth - 12.0f, y + 32.0f};
}

void paintSidebarNavRow(ot::gfx::Renderer& r, const ShellState& s, const NavItem& item, const Rect& row) {
    const bool active = navItemActive(s, item.route);
    const bool compact = row.height() < 24.0f;
    const float radius = compact ? 7.0f : 10.0f;
    const float hover = pointerHoverOpacity(s, row);
    if (active) {
        const Color activeFill = mixColor(s.theme.bgOverlay, s.theme.accent, s.theme.light ? 0.10f : 0.08f);
        r.fillRect(row, activeFill, radius);
        r.fillRect({row.left + 2.0f, row.top + (compact ? 4.0f : 7.0f), row.left + 5.0f,
                    row.bottom - (compact ? 4.0f : 7.0f)},
                   s.theme.accent, 1.5f);
        paintPressFill(r, s, row, radius);
    } else {
        if (hover > 0.001f) {
            r.fillRect(row, s.theme.overlayHover.withAlpha(s.theme.overlayHover.a * 1.6f * hover), radius);
        }
        paintPressFill(r, s, row, radius);
    }
    const float iconSize = compact ? 13.0f : 18.0f;
    const float iconBox = compact ? 15.0f : 20.0f;
    const float iconTop = row.top + (row.height() - iconBox) * 0.5f;
    paintIcon(r, item.icon, {row.left + 12.0f, iconTop, row.left + 12.0f + iconBox, iconTop + iconBox},
              active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover),
              compact ? 1.35f : 1.5f, iconSize);
    const float vpad = compact ? 1.5f : 7.0f;
    r.drawText(item.label,
               {row.left + (compact ? 36.0f : 42.0f), row.top + vpad, row.right - 10.0f,
                row.bottom - (compact ? 1.5f : 6.0f)},
               compact ? 11.5f : 13.5f,
               active ? s.theme.fgPrimary : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover),
               TextAlign::Left, active);
}

void paintTitleBar(ot::gfx::Renderer& r, const ShellState& s) {
    const float width = static_cast<float>(r.width()) / r.dpiScale();
    const Color chromeTone = mixColor(s.theme.bgSunken, s.theme.bgBase, 0.45f);
    r.fillVerticalGradient({0, 0, width, kTitleBarHeight}, mixColor(chromeTone, s.theme.bgRaised, 0.25f), chromeTone);
    r.fillRect({0, kTitleBarHeight - 1.0f, width, kTitleBarHeight}, s.theme.hairlineSubtle);
    r.drawEmbeddedImage(L"logo/omnitune-logo.png", {16.0f, 10.0f, 36.0f, 30.0f});
    r.drawText(L"OmniTune", {45.0f, 8.0f, 128.0f, 33.0f}, 13.5f, s.theme.fgPrimary, TextAlign::Left, true);

    const Rect historyPrevious{142.0f, 7.0f, 168.0f, 33.0f};
    const Rect historyNext{170.0f, 7.0f, 196.0f, 33.0f};
    paintHoverFill(r, s, historyPrevious, s.theme.overlayHover, 1.5f, 7.0f);
    paintHoverFill(r, s, historyNext, s.theme.overlayHover, 1.5f, 7.0f);
    paintIcon(r, ShellIcon::ChevronLeft, historyPrevious,
              s.routeBackStack.empty() ? s.theme.fgDisabled : s.theme.fgSecondary, 1.4f, 14.0f);
    paintIcon(r, ShellIcon::ChevronRight, historyNext,
              s.routeForwardStack.empty() ? s.theme.fgDisabled : s.theme.fgSecondary, 1.4f, 14.0f);
    const Rect catalog{204.0f, 6.0f, 434.0f, 34.0f};
    const float catalogHover = pointerHoverOpacity(s, catalog);
    r.fillRect(catalog, mixColor(s.theme.bgRaised.withAlpha(0.65f), s.theme.bgOverlay, catalogHover), 8.0f);
    paintPressFill(r, s, catalog, 8.0f);
    const std::wstring account = s.spotifyAccountName.empty()
                                     ? L"OPEN CATALOG \u00B7 YOUTUBE MUSIC \u25BE"
                                     : L"SPOTIFY \u00B7 " + upper(s.spotifyAccountName) + L" \u25BE";
    r.drawText(account, {catalog.left + 10.0f, catalog.top + 7.0f, catalog.right - 8.0f, catalog.bottom - 5.0f},
               10.0f, mixColor(s.theme.fgTertiary, s.theme.fgPrimary, catalogHover),
               TextAlign::Left, false, false, TextFont::Monospace);

    const Rect minimize{width - 120.0f, 4.0f, width - 80.0f, 36.0f};
    const Rect maximize{width - 80.0f, 4.0f, width - 40.0f, 36.0f};
    const Rect close{width - 40.0f, 4.0f, width, 36.0f};
    paintHoverFill(r, s, minimize, s.theme.overlayHover, 1.7f, 4.0f);
    paintHoverFill(r, s, maximize, s.theme.overlayHover, 1.7f, 4.0f);
    paintHoverFill(r, s, close, Color{0.78f, 0.14f, 0.11f, 1.0f}, 1.0f, 4.0f);
    paintIcon(r, ShellIcon::Minimize, minimize, s.theme.fgSecondary, 1.25f, 12.0f);
    paintIcon(r, ShellIcon::Maximize, maximize, s.theme.fgSecondary, 1.25f, 12.0f);
    paintIcon(r, ShellIcon::Close, close,
              mixColor(s.theme.fgSecondary, Color{1.0f, 1.0f, 1.0f, 1.0f}, pointerHoverOpacity(s, close)),
              1.25f, 12.0f);
}

void paintSidebar(ot::gfx::Renderer& r, const ShellState& s) {
    const float height = static_cast<float>(r.height()) / r.dpiScale();
    const float playerTop = height - kPlayerHeight;
    const Color railTop = mixColor(s.theme.bgSunken, s.theme.bgBase, 0.40f);
    r.fillVerticalGradient({0, kTitleBarHeight, kSidebarWidth, playerTop}, railTop, s.theme.bgSunken);
    r.fillRect({kSidebarWidth - 1.0f, kTitleBarHeight, kSidebarWidth, playerTop}, s.theme.hairlineSubtle);

    for (std::size_t i = 0; i < kPrimaryNav.size(); ++i)
        paintSidebarNavRow(r, s, kPrimaryNav[i], primaryNavRow(i));

    const Rect more = moreToggleRow();
    const bool moreActive = moreNavActive(navigationContextRoute(s));
    const bool showMore = s.moreNavExpanded || moreActive;
    paintHoverFill(r, s, more, s.theme.overlayHover, 1.5f, 8.0f);
    r.drawText(L"MORE", {more.left + 12.0f, more.top + 5.0f, more.left + 48.0f, more.bottom - 4.0f},
               9.5f, moreActive ? s.theme.fgSecondary : s.theme.fgTertiary, TextAlign::Left, true, false,
               TextFont::Monospace);
    paintIcon(r, showMore ? ShellIcon::ChevronUp : ShellIcon::ChevronDown,
              {more.left + 46.0f, more.top + 6.0f, more.left + 60.0f, more.top + 20.0f},
              s.theme.fgTertiary, 1.3f, 12.0f);
    r.fillCircle(more.left + 68.0f, more.top + 13.0f, 2.5f, s.theme.accent);

    if (showMore) {
        for (std::size_t i = 0; i < kMoreNav.size(); ++i)
            paintSidebarNavRow(r, s, kMoreNav[i], moreNavRow(i, playerTop));
    }

    const Rect settings = sidebarSettingsRow(playerTop);
    const float playlistTop = (showMore ? moreNavRow(kMoreNav.size() - 1, playerTop).bottom : more.bottom) + 12.0f;
    if (playlistTop + 40.0f <= settings.top) {
        const Rect header = sidebarPlaylistHeader(playlistTop);
        r.drawText(L"PLAYLISTS", {header.left + 2.0f, header.top + 7.0f, header.right - 24.0f, header.bottom - 5.0f},
                   9.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        const Rect add{header.right - 26.0f, header.top + 2.0f, header.right, header.bottom - 2.0f};
        paintHoverFill(r, s, add, s.theme.overlayHover, 1.5f, 6.0f);
        paintIcon(r, ShellIcon::Add, add, s.theme.fgSecondary, 1.25f, 13.0f);

        const Rect listViewport{12.0f, header.bottom, kSidebarWidth - 12.0f, settings.top - 10.0f};
        r.pushClip(listViewport);
        const Rect liked = sidebarLikedRow(listViewport.top);
        const bool likedActive = s.route == Route::LikedSongs;
        if (likedActive) {
            r.fillRect(liked, s.theme.bgOverlay, 9.0f);
            r.fillRect({liked.left + 2.0f, liked.top + 7.0f, liked.left + 5.0f, liked.bottom - 7.0f},
                       s.theme.accent, 1.5f);
            paintPressFill(r, s, liked, 9.0f);
        } else {
            paintHoverFill(r, s, liked, s.theme.overlayHover, 1.5f, 9.0f);
        }
        r.drawText(L"Liked Songs", {liked.left + 12.0f, liked.top + 7.0f, liked.right - 34.0f, liked.bottom - 5.0f},
                   13.0f, likedActive ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Left, likedActive);
        r.drawText(std::to_wstring(s.likedTracks.size()), {liked.right - 30.0f, liked.top + 8.0f, liked.right - 8.0f,
                                                            liked.bottom - 5.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
        for (std::size_t i = 0; i < s.localPlaylists.size(); ++i) {
            const auto& playlist = s.localPlaylists[i];
            const Rect row = sidebarPlaylistRow(listViewport.top, i);
            if (row.top >= listViewport.bottom) break;
            const bool active = s.route == Route::Playlists && s.selectedPlaylistId == playlist.id;
            if (active) {
                r.fillRect(row, s.theme.bgOverlay, 9.0f);
                r.fillRect({row.left + 2.0f, row.top + 7.0f, row.left + 5.0f, row.bottom - 7.0f},
                           s.theme.accent, 1.5f);
                paintPressFill(r, s, row, 9.0f);
            } else {
                paintHoverFill(r, s, row, s.theme.overlayHover, 1.5f, 9.0f);
            }
            r.drawText(playlist.name, {row.left + 12.0f, row.top + 7.0f, row.right - 34.0f, row.bottom - 5.0f},
                       13.0f, active ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Left, active);
            r.drawText(std::to_wstring(playlist.tracks.size()), {row.right - 30.0f, row.top + 8.0f, row.right - 8.0f,
                                                                 row.bottom - 5.0f},
                       10.5f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
        }
        r.popClip();
    }

    const bool settingsActive = s.route == Route::Settings;
    if (settingsActive) {
        r.fillRect(settings, s.theme.bgOverlay, 10.0f);
        r.fillRect({settings.left + 2.0f, settings.top + 7.0f, settings.left + 5.0f, settings.bottom - 7.0f},
                   s.theme.accent, 1.5f);
        paintPressFill(r, s, settings, 10.0f);
    } else {
        paintHoverFill(r, s, settings, s.theme.overlayHover, 1.5f, 10.0f);
    }
    paintIcon(r, ShellIcon::Settings, {settings.left + 12.0f, settings.top + 8.0f,
                                       settings.left + 32.0f, settings.top + 28.0f},
              settingsActive ? s.theme.accent : s.theme.fgSecondary, 1.5f, 18.0f);
    r.drawText(L"Settings", {settings.left + 42.0f, settings.top + 7.0f,
                              settings.right - 10.0f, settings.bottom - 6.0f},
               13.5f, settingsActive ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Left, settingsActive);
}

void paintScrollBar(ot::gfx::Renderer& r, const ShellState& state, ScrollSurface surface);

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

Rect homeHeroRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.left, content.top + 92.0f - scrollOffset, content.right, content.top + 246.0f - scrollOffset};
}

Rect homeHeroActionRect(const Rect& content, float scrollOffset = 0.0f) {
    const Rect hero = homeHeroRect(content, scrollOffset);
    return {hero.right - 82.0f, hero.top + 49.0f, hero.right - 30.0f, hero.top + 101.0f};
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

    const std::size_t playlistCount = (std::min<std::size_t>)(state.localPlaylists.size(), 3);
    for (std::size_t i = 0; i < playlistCount; ++i) {
        const auto& playlist = state.localPlaylists[i];
        std::wstring cover = playlist.coverPath;
        if (cover.empty() && !playlist.tracks.empty()) cover = playlist.tracks.front().localPath;
        shortcuts.push_back({playlist.name, ShellIcon::Playlist, Route::Playlists, playlist.id, std::move(cover)});
    }

    shortcuts.push_back({L"Local files", ShellIcon::MusicNote, Route::LocalFiles, {}, {}});
    shortcuts.push_back({L"Radio", ShellIcon::Radio, Route::Radio, {}, {}});
    shortcuts.push_back({L"Podcasts", ShellIcon::Podcasts, Route::Podcasts, {}, {}});
    if (playlistCount < 3) shortcuts.push_back({L"Downloads", ShellIcon::Downloads, Route::Downloads, {}, {}});
    if (playlistCount < 2) shortcuts.push_back({L"Listening Stats", ShellIcon::Equalizer, Route::Stats, {}, {}});
    if (playlistCount < 1) shortcuts.push_back({L"Search", ShellIcon::Search, Route::Search, {}, {}});
    return shortcuts;
}

int homeShortcutColumns(const Rect& content) {
    return content.width() < 740.0f ? 3 : 4;
}

Rect homeShortcutRect(const Rect& content, std::size_t index, float scrollOffset = 0.0f) {
    constexpr float gap = 12.0f;
    const int columns = homeShortcutColumns(content);
    const float width = (content.width() - gap * (columns - 1)) / columns;
    const int row = static_cast<int>(index / columns);
    const int column = static_cast<int>(index % columns);
    const float left = content.left + column * (width + gap);
    const float top = content.top + 265.0f + row * 68.0f - scrollOffset;
    return {left, top, left + width, top + 56.0f};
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

Rect homeMediaCardRect(const Rect& content, float sectionTop, std::size_t cardIndex, float scrollOffset = 0.0f) {
    const float left = content.left + static_cast<float>(cardIndex) * (kHomeMediaCardWidth + kHomeMediaCardGap);
    const float top = sectionTop + 41.0f - scrollOffset;
    return {left, top, left + kHomeMediaCardWidth, top + kHomeMediaCardHeight};
}

Rect homeCardCoverRect(const Rect& card) {
    return {card.left + 10.0f, card.top + 10.0f, card.left + 166.0f, card.top + 166.0f};
}

std::wstring playlistCoverSource(const LocalPlaylistRowState& playlist) {
    if (!playlist.coverPath.empty()) return playlist.coverPath;
    return playlist.tracks.empty() ? std::wstring{} : playlist.tracks.front().localPath;
}

Rect homeHistoryCardRect(const ShellState& state, const Rect& content, std::size_t cardIndex, float scrollOffset = 0.0f) {
    return homeMediaCardRect(content, homeRecentTop(state, content), cardIndex, scrollOffset);
}

Rect homePlaylistCardRect(const ShellState& state, const Rect& content, std::size_t cardIndex,
                          float scrollOffset = 0.0f) {
    return homeMediaCardRect(content, homeYourPlaylistsTop(state, content), cardIndex, scrollOffset);
}

Rect homeCreateBlendCardRect(const ShellState& state, const Rect& content, float scrollOffset = 0.0f) {
    const float top = homeMadeForYouTop(state, content) + 41.0f - scrollOffset;
    return {content.left, top, content.left + kHomeMediaCardWidth, top + kHomeMediaCardHeight};
}

Rect homeSectionActionRect(const Rect& content, float top) {
    return {content.right - 152.0f, top, content.right, top + 30.0f};
}

Rect homeShelfCardRect(const ShellState& state, const Rect& content, std::size_t shelfIndex,
                       std::size_t cardIndex, float scrollOffset = 0.0f) {
    return homeMediaCardRect(content, homeCatalogShelvesTop(state, content) +
                             static_cast<float>(shelfIndex) * kHomeShelfStride, cardIndex, scrollOffset);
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

Rect homeSupportGitHubRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const Rect card = homeSupportCardRect(content, state, scrollOffset);
    return {card.right - 304.0f, card.top + 26.0f, card.right - 160.0f, card.top + 66.0f};
}

Rect homeSupportDismissRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const Rect card = homeSupportCardRect(content, state, scrollOffset);
    return {card.right - 148.0f, card.top + 26.0f, card.right - 16.0f, card.top + 66.0f};
}

float homeContentHeight(const ShellState& state, const Rect& content) {
    float bottom = homeShelvesBottom(state, content) + 16.0f;
    if (isSupportCardVisible(state)) bottom = homeSupportCardRect(content, state).bottom + 16.0f;
    return (std::max)(0.0f, bottom - (content.top + 92.0f));
}

void paintHome(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const bool compactGreeting = content.width() < 760.0f;
    const float greetingSize = compactGreeting ? 24.0f : 42.0f;
    const std::wstring greetingPrefix = s.greeting + L",";
    const float measuredPrefix = r.measureTextWidth(greetingPrefix, greetingSize, true);
    const float greetingWidth = (std::min)(content.width() - (compactGreeting ? 235.0f : 310.0f),
        (measuredPrefix > 0.0f ? measuredPrefix : static_cast<float>(s.greeting.size()) * (compactGreeting ? 13.2f : 23.0f)) +
            (compactGreeting ? 8.0f : 12.0f));
    r.drawText(greetingPrefix, {content.left, content.top + (compactGreeting ? 22.0f : 18.0f),
                                content.left + greetingWidth + 8.0f, content.top + 66.0f}, greetingSize,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"what should we play?", {content.left + greetingWidth, content.top + (compactGreeting ? 22.0f : 18.0f),
                                           content.right - (compactGreeting ? 185.0f : 250.0f),
                                           content.top + 66.0f}, greetingSize,
               s.theme.fgSecondary, TextAlign::Left, false, false, TextFont::Interface, true);

    std::tm dateParts{};
    const std::time_t now = static_cast<std::time_t>(s.nowUnixSeconds > 0 ? s.nowUnixSeconds : std::time(nullptr));
    localtime_s(&dateParts, &now);
    constexpr std::array<const wchar_t*, 7> weekdays{{L"SUNDAY", L"MONDAY", L"TUESDAY", L"WEDNESDAY",
                                                       L"THURSDAY", L"FRIDAY", L"SATURDAY"}};
    constexpr std::array<const wchar_t*, 12> months{{L"JAN", L"FEB", L"MAR", L"APR", L"MAY", L"JUN",
                                                    L"JUL", L"AUG", L"SEP", L"OCT", L"NOV", L"DEC"}};
    if (dateParts.tm_wday >= 0 && dateParts.tm_wday < static_cast<int>(weekdays.size()) &&
        dateParts.tm_mon >= 0 && dateParts.tm_mon < static_cast<int>(months.size())) {
        const std::wstring date = std::wstring(weekdays[static_cast<std::size_t>(dateParts.tm_wday)]) + L"   " +
                                  months[static_cast<std::size_t>(dateParts.tm_mon)] + L" " +
                                  std::to_wstring(dateParts.tm_mday);
        r.drawText(date, {content.right - 238.0f, content.top + 18.0f, content.right, content.top + 37.0f},
                   9.5f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
        r.drawText(std::to_wstring(s.localPlaylists.size()) + L" PLAYLISTS  ·  " +
                       std::to_wstring(s.likedTracks.size()) + L" LIKED SONGS",
                   {content.right - 290.0f, content.top + 39.0f, content.right, content.top + 56.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
    }

    const float scrollOffset = s.scrolls[static_cast<std::size_t>(ScrollSurface::Home)].offset;
    const Rect viewport{content.left, content.top + 92.0f, content.right, content.bottom};
    r.pushClip(viewport);

    const Rect hero = homeHeroRect(content, scrollOffset);
    const Color heroTint = (s.playbackActive && s.coverAccentAvailable) ? s.coverAccent : s.theme.accent;
    if (s.theme.light) r.fillElevationShadow(hero, 14.0f, s.theme.surfaceShadow.withAlpha(0.06f), 8.0f, 3.0f);
    r.fillVerticalGradient(hero, mixColor(s.theme.bgRaised, s.theme.bgOverlay, 0.45f), s.theme.bgRaised, 14.0f);
    r.fillHorizontalGradient({hero.left, hero.top, hero.left + hero.width() * 0.55f, hero.bottom},
                             heroTint.withAlpha(s.theme.light ? 0.06f : 0.08f), heroTint.withAlpha(0.0f), 14.0f);
    r.fillRect({hero.left + 12.0f, hero.top, hero.right - 12.0f, hero.top + 1.0f}, s.theme.surfaceTopHighlight);
    if (s.theme.light) r.strokeRect(hero, s.theme.hairlineSubtle.withAlpha(s.theme.hairlineSubtle.a * 0.85f), 0.75f, 14.0f);
    const bool showCurrent = s.playbackActive && !s.nowPlayingTitle.empty();
    const LibraryHistoryRowState* history = s.libraryHistory.empty() ? nullptr : &s.libraryHistory.front();
    const LikedTrackRowState* liked = s.likedTracks.empty() ? nullptr : &s.likedTracks.front();
    const QueueDrawerRowState* queued = nullptr;
    if (!s.queueRows.empty()) {
        queued = &s.queueRows.front();
        for (const auto& q : s.queueRows) {
            if (q.current) {
                queued = &q;
                break;
            }
        }
    }
    std::wstring title;
    std::wstring byline;
    std::wstring_view coverSource;
    bool hasFeatured = false;
    if (showCurrent) {
        title = s.nowPlayingTitle;
        byline = s.nowPlayingArtist;
        coverSource = s.nowPlayingCoverSource;
        hasFeatured = true;
    } else if (history) {
        title = history->track;
        byline = history->artist;
        coverSource = history->coverSource;
        hasFeatured = true;
    } else if (liked) {
        title = liked->title;
        byline = liked->artist;
        coverSource = liked->coverSource;
        hasFeatured = true;
    } else if (queued && !queued->title.empty()) {
        title = queued->title;
        byline = queued->artist;
        coverSource = queued->coverSource;
        hasFeatured = true;
    }
    const Rect art{hero.left + 18.0f, hero.top + 19.0f, hero.left + 132.0f, hero.bottom - 19.0f};
    r.fillElevationShadow(art, 10.0f, s.theme.surfaceShadow, 7.0f, 3.0f);
    if (!coverSource.empty()) {
        paintCoverArt(r, s, art, coverSource, 10.0f, L"\u266B");
    } else {
        r.fillVerticalGradient(art, mixColor(s.theme.bgOverlay, s.theme.bgElevated, 0.45f), s.theme.bgOverlay, 10.0f);
        if (!r.drawEmbeddedSvg(L"icons/24/album.svg",
                               {art.left + 37.0f, art.top + 37.0f, art.right - 37.0f, art.bottom - 37.0f},
                               s.theme.accent)) {
            paintCoverArt(r, s, art, {}, 10.0f, L"\u25C9");
        }
    }
    const float copyLeft = hero.left + 156.0f;
    r.drawText(showCurrent ? L"NOW PLAYING" : L"READY TO PLAY",
               {copyLeft, hero.top + 27.0f, hero.right - 112.0f, hero.top + 46.0f}, 9.5f,
               s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
    r.drawText(hasFeatured ? title : L"Explore YouTube Music",
               {copyLeft, hero.top + 51.0f, hero.right - 112.0f, hero.top + 88.0f}, 28.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(hasFeatured ? byline : L"Discover trending releases, artists, radio & local lossless files.",
               {copyLeft, hero.top + 92.0f, hero.right - 112.0f, hero.top + 118.0f}, 12.5f,
               s.theme.fgSecondary);
    const Rect heroAction = homeHeroActionRect(content, scrollOffset);
    const float heroHover = pointerHoverOpacity(s, heroAction);
    const float heroPress = pointerPressOpacity(s, heroAction);
    const Color heroBtnFill = mixColor(mixColor(s.theme.accent, s.theme.accentHover, heroHover),
                                       s.theme.accentPressed, heroPress);
    r.fillCircle((heroAction.left + heroAction.right) * 0.5f, (heroAction.top + heroAction.bottom) * 0.5f,
                 25.0f + 1.5f * heroHover - heroPress, heroBtnFill);
    paintIcon(r, (showCurrent && s.playbackPlaying) ? ShellIcon::Pause : ShellIcon::Play,
              heroAction, s.theme.onAccent, 1.6f, 18.0f);

    const auto shortcuts = homeShortcuts(s);
    for (std::size_t i = 0; i < shortcuts.size(); ++i) {
        const Rect card = homeShortcutRect(content, i, scrollOffset);
        paintSurfaceCard(r, s, card, 8.0f, true);
        const Rect iconTile{card.left + 6.0f, card.top + 6.0f, card.left + 50.0f, card.bottom - 6.0f};
        const bool hasCover = !shortcuts[i].coverSource.empty();
        if (i == 0) {
            r.fillVerticalGradient(iconTile, s.theme.accent.withAlpha(s.theme.light ? 0.20f : 0.24f),
                                   s.theme.accent.withAlpha(s.theme.light ? 0.09f : 0.11f), 6.0f);
        } else {
            r.fillRect(iconTile, s.theme.bgOverlay, 6.0f);
        }
        if (hasCover && r.drawCachedCover(shortcuts[i].coverSource, iconTile, 1.0f, 6.0f)) {
        } else if (shortcuts[i].icon == ShellIcon::Heart) {
            paintIcon(r, ShellIcon::HeartFilled, iconTile, s.theme.accent, 1.55f, 17.0f);
        } else {
            paintIcon(r, shortcuts[i].icon, {iconTile.left + 12.0f, iconTile.top + 12.0f,
                                             iconTile.right - 12.0f, iconTile.bottom - 12.0f},
                      s.theme.fgSecondary, 1.5f, 17.0f);
        }
        r.drawText(shortcuts[i].label, {card.left + 62.0f, card.top + 16.0f, card.right - 14.0f,
                                        card.bottom - 12.0f}, 13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    }

    const auto paintSectionHeader = [&](float sectionTop, std::wstring_view title, std::wstring_view meta,
                                        std::wstring_view action) {
        const float top = sectionTop - scrollOffset;
        r.drawText(title, {content.left, top, content.right - 164.0f, top + 28.0f}, 20.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        if (!meta.empty()) {
            const float titleWidth = title == L"Made for you" ? 128.0f
                : title == L"Your playlists" ? 124.0f
                : title == L"Recently played" ? 152.0f
                : static_cast<float>(title.size()) * 10.0f;
            r.drawText(upper(std::wstring(meta)), {content.left + titleWidth + 12.0f, top + 6.0f,
                                                    content.left + titleWidth + 252.0f, top + 26.0f},
                       9.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
        }
        const Rect actionRect = homeSectionActionRect(content, top);
        const Color actionColor = mixColor(s.theme.fgSecondary, s.theme.fgPrimary,
                                           pointerHoverOpacity(s, actionRect));
        if (!action.empty())
            r.drawText(action, {actionRect.left, actionRect.top + 4.0f, actionRect.right, actionRect.bottom - 2.0f},
                       11.0f, actionColor, TextAlign::Right);
        r.fillRect({content.left, top + 34.0f, content.right, top + 35.0f}, s.theme.hairlineSubtle);
    };
    const auto paintHomeCard = [&](const Rect& card, std::wstring_view title, std::wstring_view subtitle,
                                   std::wstring_view cover, bool isSpecial = false) {
        if (card.bottom <= viewport.top || card.top >= viewport.bottom) return;
        paintHoverFill(r, s, card, s.theme.bgRaised, 0.85f, 10.0f);
        const Rect art = homeCardCoverRect(card);
        r.fillElevationShadow(art, 8.0f, s.theme.surfaceShadow.withAlpha(0.18f), 5.0f, 2.0f);
        r.fillVerticalGradient(art, mixColor(s.theme.bgRaised, s.theme.bgOverlay, 0.45f), s.theme.bgRaised, 8.0f);
        if (isSpecial) {
            const float cx = (art.left + art.right) * 0.5f;
            const float cy = (art.top + art.bottom) * 0.5f;
            paintIcon(r, ShellIcon::Add, {cx - 20.0f, cy - 20.0f, cx + 20.0f, cy + 20.0f},
                      s.theme.fgTertiary, 1.4f);
        } else {
            paintCoverArt(r, s, art, cover, 8.0f, L"♫");
        }
        r.drawText(title, {card.left + 10.0f, card.top + 176.0f, card.right - 4.0f, card.top + 196.0f},
                   13.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(subtitle, {card.left + 10.0f, card.top + 198.0f, card.right - 4.0f, card.top + 216.0f},
                   11.0f, s.theme.fgSecondary);
    };

    if (!s.libraryHistory.empty()) {
        paintSectionHeader(homeRecentTop(s, content), L"Recently played",
                           std::to_wstring(s.libraryHistory.size()), L"Show all →");
        const std::size_t count = homeVisibleCardCount(content, s.libraryHistory.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto& item = s.libraryHistory[i];
            paintHomeCard(homeHistoryCardRect(s, content, i, scrollOffset), item.track, item.artist, item.coverSource);
        }
    }

    paintSectionHeader(homeMadeForYouTop(s, content), L"Made for you", L"REFRESHED DAILY", L"Show all →");
    paintHomeCard(homeCreateBlendCardRect(s, content, scrollOffset), L"Create a Blend",
                  L"A shared list with a friend", {}, true);
    if (s.homeShelvesLoading && s.homeShelves.empty()) {
        const float loadingTop = homeMadeForYouTop(s, content) + 42.0f - scrollOffset;
        r.drawText(L"Loading recommendations…", {content.left + kHomeMediaCardWidth + 28.0f, loadingTop + 20.0f,
                                                  content.right, loadingTop + 44.0f},
                   11.0f, s.theme.fgTertiary);
    }

    const std::size_t playlistCards = homePlaylistCardCount(s);
    paintSectionHeader(homeYourPlaylistsTop(s, content), L"Your playlists",
                       std::to_wstring(s.localPlaylists.size()), L"Show all →");
    for (std::size_t i = 0; i < homeVisibleCardCount(content, playlistCards); ++i) {
        const bool likedCard = (!s.likedTracks.empty() || s.localPlaylists.empty()) && i == 0;
        if (likedCard) {
            const std::wstring likedCoverSource = s.likedTracks.empty() ? std::wstring{} : s.likedTracks.front().coverSource;
            paintHomeCard(homePlaylistCardRect(s, content, i, scrollOffset), L"Liked Songs",
                          std::to_wstring(s.likedTracks.size()) + L" songs", likedCoverSource);
        } else {
            const std::size_t playlistIndex = i - ((!s.likedTracks.empty() || s.localPlaylists.empty()) ? 1u : 0u);
            const auto& playlist = s.localPlaylists[playlistIndex];
            const std::wstring playlistCoverSource = ot::ui::playlistCoverSource(playlist);
            paintHomeCard(homePlaylistCardRect(s, content, i, scrollOffset), playlist.name,
                          std::to_wstring(playlist.tracks.size()) + L" songs", playlistCoverSource);
        }
    }

    for (std::size_t si = 0; si < s.homeShelves.size(); ++si) {
        const auto& shelf = s.homeShelves[si];
        const float sectionTop = homeCatalogShelvesTop(s, content) + static_cast<float>(si) * kHomeShelfStride;
        paintSectionHeader(sectionTop, shelf.title, {}, {});
        const std::size_t count = homeVisibleCardCount(content, shelf.items.size());
        for (std::size_t ci = 0; ci < count; ++ci) {
            const Rect card = homeShelfCardRect(s, content, si, ci, scrollOffset);
            const auto& item = shelf.items[ci];
            paintHomeCard(card, item.title, item.subtitle, item.coverSource);
        }
    }
    if (isSupportCardVisible(s)) {
        const Rect card = homeSupportCardRect(content, s, scrollOffset);
        r.fillRect(card, s.theme.bgRaised, 14.0f);
        r.strokeRect(card, s.theme.accent.withAlpha(0.35f), 1.0f, 14.0f);
        r.drawText(L"OmniTune is free & open source",
                   {card.left + 18.0f, card.top + 18.0f, card.right - 320.0f, card.top + 42.0f}, 14.5f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Enjoying native playback? Star the project on GitHub or dismiss this reminder for 30 days.",
                   {card.left + 18.0f, card.top + 46.0f, card.right - 320.0f, card.bottom - 14.0f}, 11.5f,
                   s.theme.fgSecondary, TextAlign::Left, false, true);
        const Rect gh = homeSupportGitHubRect(content, s, scrollOffset);
        r.fillRect(gh, s.theme.accent, 8.0f);
        paintButtonLabel(r, L"View on GitHub", gh, 11.5f, s.theme.bgBase, true);
        const Rect dismiss = homeSupportDismissRect(content, s, scrollOffset);
        r.fillRect(dismiss, s.theme.bgElevated, 8.0f);
        r.strokeRect(dismiss, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Remind me later", dismiss, 11.5f, s.theme.fgSecondary, true);
    }

    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Home);
}

void paintPlaceholder(ot::gfx::Renderer& r, const ShellState& s, const Rect& content, const wchar_t* title,
                      const wchar_t* body) {
    r.drawText(title, {content.left, content.top + 26, content.right, content.top + 72}, 30.0f, s.theme.fgPrimary,
               TextAlign::Left, true);
    r.drawText(body, {content.left, content.top + 84, content.right, content.top + 200}, 14.0f, s.theme.fgSecondary,
               TextAlign::Left, false, true);
}

Rect searchBoxRect(const Rect& content) {
    return {content.left, content.top + 20.0f, content.right - 28.0f, content.top + 68.0f};
}

constexpr std::array<std::pair<SearchFilterMode, const wchar_t*>, 8> kSearchFilterModes{{
    {SearchFilterMode::YouTubeAll, L"All"},
    {SearchFilterMode::YouTubeSongs, L"Songs"},
    {SearchFilterMode::YouTubeArtists, L"Artists"},
    {SearchFilterMode::YouTubeAlbums, L"Albums"},
    {SearchFilterMode::YouTubePlaylists, L"Playlists"},
    {SearchFilterMode::SpotifyUsers, L"Users"},
    {SearchFilterMode::MusicBrainz, L"Catalog"},
    {SearchFilterMode::Lyrics, L"Find by Lyric Line"},
}};

Rect searchFilterPillRect(const Rect& content, std::size_t index) {
    const Rect box = searchBoxRect(content);
    constexpr std::array<float, 8> widths{{54.0f, 66.0f, 68.0f, 68.0f, 88.0f, 66.0f, 76.0f, 136.0f}};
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

Rect searchRecentClearRect(const Rect& content) {
    const float top = content.top + searchRowsTop(content);
    return {content.right - 154.0f, top + 2.0f, content.right - 28.0f, top + 30.0f};
}

Rect searchRecentRemoveRect(const Rect& chip) {
    return {chip.right - 28.0f, chip.top, chip.right, chip.bottom};
}

Rect searchRecentBodyRect(const Rect& chip) {
    return {chip.left, chip.top, chip.right - 28.0f, chip.bottom};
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

Rect searchMoodTileRect(const Rect& content, const ShellState& state, std::size_t index,
                        float scrollOffset = 0.0f) {
    constexpr float width = 196.0f;
    constexpr float height = 56.0f;
    constexpr float gap = 12.0f;
    const int columns = searchMoodColumnCount(content);
    const float itemWidth = (std::min)(width, (content.width() - 28.0f - gap * (columns - 1)) / columns);
    const int row = static_cast<int>(index) / columns;
    const int column = static_cast<int>(index) % columns;
    const float x = content.left + static_cast<float>(column) * (itemWidth + gap);
    const float y = searchMoodTilesTop(content, state, scrollOffset) + static_cast<float>(row) * 68.0f;
    return {x, y, x + itemWidth, y + height};
}

Rect searchMoodBackRect(const Rect& content) {
    const float top = content.top + searchRowsTop(content);
    return {content.left, top, content.left + 168.0f, top + 32.0f};
}

Rect searchMoodRetryRect(const Rect& content, const ShellState& state) {
    const float top = state.searchMoodPageActive
                          ? content.top + searchRowsTop(content) + 144.0f
                          : searchMoodsHeadingTop(content, state) + 72.0f;
    return {content.left, top, content.left + 140.0f, top + 32.0f};
}

Rect searchErrorCardRect(const Rect& content) {
    const float top = content.top + searchRowsTop(content) + 12.0f;
    return {content.left, top, (std::max)(content.left + 260.0f, content.right - 28.0f), top + 132.0f};
}

Rect searchErrorRetryRect(const Rect& content) {
    const Rect card = searchErrorCardRect(content);
    return {card.left + 16.0f, card.bottom - 44.0f, card.left + 148.0f, card.bottom - 12.0f};
}

float searchMoodShelfTitleTop(const Rect& content, std::size_t index) {
    return content.top + searchRowsTop(content) + 92.0f + static_cast<float>(index) * kHomeShelfStride;
}

Rect searchMoodShelfCardRect(const Rect& content, std::size_t shelfIndex, std::size_t cardIndex,
                             float scrollOffset = 0.0f) {
    return homeMediaCardRect(content, searchMoodShelfTitleTop(content, shelfIndex), cardIndex, scrollOffset);
}

Rect searchResultRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + searchRowsTop(content) + rowIndex * (kSearchRowHeight + kSearchRowGap) - scrollOffset;
    return {content.left, top, content.right, top + kSearchRowHeight};
}

Rect searchResultArtRect(const Rect& row) {
    return {row.left + 10.0f, row.top + 9.0f, row.left + 48.0f, row.top + 47.0f};
}

Rect searchResultQueueRect(const Rect& row) {
    return {row.right - 108.0f, row.top + 11.0f, row.right - 14.0f, row.bottom - 11.0f};
}

constexpr std::array<std::pair<LibraryTab, const wchar_t*>, 5> kLibraryTabs{{
    {LibraryTab::Playlists, L"Playlists"},
    {LibraryTab::Albums, L"Albums"},
    {LibraryTab::Artists, L"Artists"},
    {LibraryTab::History, L"History"},
    {LibraryTab::Tracks, L"Tracks"},
}};

Rect libraryTabButtonRect(const Rect& content, std::size_t index) {
    const float left = content.left + static_cast<float>(index) * 78.0f;
    return {left, content.top + 82.0f, left + 70.0f, content.top + 120.0f};
}

Rect libraryImportPlaylistRect(const Rect& content) {
    return {content.right - 260.0f, content.top + 24.0f, content.right - 132.0f, content.top + 64.0f};
}

Rect libraryNewPlaylistRect(const Rect& content) {
    return {content.right - 122.0f, content.top + 22.0f, content.right, content.top + 66.0f};
}

Rect librarySortButtonRect(const Rect& content) {
    return {content.right - 246.0f, content.top + 136.0f, content.right - 124.0f, content.top + 174.0f};
}

Rect libraryFilterRect(const Rect& content) {
    return {content.left, content.top + 136.0f, content.left + 260.0f, content.top + 172.0f};
}

Rect libraryViewButtonRect(const Rect& content) {
    return {content.right - 112.0f, content.top + 136.0f, content.right, content.top + 174.0f};
}

Rect localFilesAddFolderRect(const Rect& content) {
    return {content.right - 286.0f, content.top + 24.0f, content.right - 148.0f, content.top + 64.0f};
}

Rect localFilesRescanRect(const Rect& content) {
    return {content.right - 136.0f, content.top + 24.0f, content.right, content.top + 64.0f};
}

Rect localFilesTabRect(const Rect& content, std::size_t index) {
    const float left = content.left + static_cast<float>(index) * 92.0f;
    return {left, content.top + 82.0f, left + 84.0f, content.top + 120.0f};
}

Rect localFilesFilterRect(const Rect& content) {
    return {content.left, content.top + 136.0f, content.left + 280.0f, content.top + 174.0f};
}

Rect localFilesFolderChipRect(const Rect& content, std::size_t index) {
    constexpr float gap = 8.0f;
    const float width = (std::min)(226.0f, (content.width() - gap * 2.0f) / 3.0f);
    const float left = content.left + static_cast<float>(index) * (width + gap);
    return {left, content.top + 184.0f, left + width, content.top + 216.0f};
}

Rect localFilesRowRect(const Rect& content, int index, float scrollOffset) {
    const float top = content.top + 250.0f + static_cast<float>(index) * 62.0f - scrollOffset;
    return {content.left, top, content.right, top + 54.0f};
}

Rect localFilesCardRect(const Rect& content, int index, float scrollOffset) {
    constexpr int columns = 3;
    constexpr float gap = 14.0f;
    const float slotWidth = (content.width() - gap * (columns - 1)) / columns;
    const int row = index / columns;
    const int column = index % columns;
    const float left = content.left + static_cast<float>(column) * (slotWidth + gap);
    const float top = content.top + 250.0f + static_cast<float>(row) * 148.0f - scrollOffset;
    return {left, top, left + slotWidth, top + 136.0f};
}

Rect libraryLastfmImportRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.left, content.top + 176.0f, content.left + 106.0f, content.top + 212.0f};
    return {content.left, content.top + 176.0f, content.left + 150.0f, content.top + 212.0f};
}

Rect libraryLastfmClearRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.left + 112.0f, content.top + 176.0f, content.left + 220.0f, content.top + 212.0f};
    return {content.left + 158.0f, content.top + 176.0f, content.left + 290.0f, content.top + 212.0f};
}

Rect libraryListenBrainzImportRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.left + 226.0f, content.top + 176.0f, content.left + 344.0f, content.top + 212.0f};
    return {content.left + 298.0f, content.top + 176.0f, content.left + 486.0f, content.top + 212.0f};
}

Rect libraryListenBrainzClearRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.left + 350.0f, content.top + 176.0f, content.left + 462.0f, content.top + 212.0f};
    return {content.left + 494.0f, content.top + 176.0f, content.left + 652.0f, content.top + 212.0f};
}

Rect libraryListenBrainzUsernameRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.left, content.top + 220.0f, content.left + 164.0f, content.top + 256.0f};
    return {content.left, content.top + 220.0f, content.left + 270.0f, content.top + 256.0f};
}

Rect libraryListenBrainzUsernameImportRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.left + 170.0f, content.top + 220.0f, content.left + 308.0f, content.top + 256.0f};
    return {content.left + 278.0f, content.top + 220.0f, content.left + 464.0f, content.top + 256.0f};
}

Rect libraryYearReviewRect(const Rect& content) {
    const float width = content.width() < 860.0f ? 154.0f : 170.0f;
    return {content.right - width, content.top + 176.0f, content.right, content.top + 212.0f};
}

Rect librarySmartListsRect(const Rect& content) {
    const float width = content.width() < 860.0f ? 154.0f : 170.0f;
    return {content.right - width, content.top + 220.0f, content.right, content.top + 256.0f};
}

Rect librarySmartMixesRect(const Rect& content) {
    return {content.right - 174.0f, content.top + 188.0f, content.right, content.top + 216.0f};
}

Rect libraryAnalyseNowRect(const Rect& content) {
    if (content.width() < 860.0f) return {content.right - 304.0f, content.top + 220.0f, content.right - 160.0f, content.top + 256.0f};
    return {content.right - 340.0f, content.top + 220.0f, content.right - 180.0f, content.top + 256.0f};
}

float libraryItemsTop(LibraryTab tab) { return tab == LibraryTab::History ? 274.0f : 208.0f; }

constexpr float kLibraryPlaylistCardWidth = 176.0f;
constexpr float kLibraryPlaylistCardHeight = 220.0f;
constexpr float kLibraryPlaylistRowGap = 18.0f;

int libraryPlaylistColumns(const Rect& content) {
    constexpr float gap = 14.0f;
    return (std::clamp)(static_cast<int>((content.width() + gap) / (kLibraryPlaylistCardWidth + gap)), 1, 5);
}

Rect libraryPlaylistCardRect(const Rect& content, int itemIndex, float scrollOffset, std::size_t ruleCount,
                             bool compact = false) {
    constexpr float gap = 14.0f;
    const int columns = libraryPlaylistColumns(content);
    const float slotWidth = (content.width() - gap * (columns - 1)) / columns;
    const float cardWidth = (std::min)(kLibraryPlaylistCardWidth, slotWidth);
    const int row = itemIndex / columns;
    const int column = itemIndex % columns;
    const float left = content.left + static_cast<float>(column) * (cardWidth + gap);
    const float collectionTop = content.top + 258.0f + (compact ? 0.0f : 30.0f +
        static_cast<float>((std::max)(1u, static_cast<unsigned>((ruleCount + 3) / 4))) * 64.0f + 15.0f);
    const float top = collectionTop + static_cast<float>(row) *
                      (kLibraryPlaylistCardHeight + kLibraryPlaylistRowGap) - scrollOffset;
    return {left, top, left + cardWidth, top + kLibraryPlaylistCardHeight};
}

Rect libraryPlaylistCoverRect(const Rect& card) {
    return {card.left + 10.0f, card.top + 12.0f, card.left + 166.0f, card.top + 168.0f};
}

float libraryRulePlaylistsTop(const Rect& content, std::size_t, float scrollOffset = 0.0f) {
    return content.top + 258.0f - scrollOffset;
}

Rect libraryRulePlaylistRect(const Rect& content, std::size_t index, float sectionTop) {
    constexpr int columns = 4;
    constexpr float gap = 12.0f;
    const float width = (std::min)(220.0f, (content.width() - gap * (columns - 1)) / columns);
    const int row = static_cast<int>(index / columns);
    const int column = static_cast<int>(index % columns);
    const float left = content.left + static_cast<float>(column) * (width + gap);
    const float top = sectionTop + 30.0f + static_cast<float>(row) * 64.0f;
    return {left, top, left + width, top + 54.0f};
}

float smartListPaneWidth(const Rect& content) {
    return content.width() < 900.0f ? (std::max)(170.0f, content.width() * 0.28f) : 270.0f;
}
float smartListEditorLeft(const Rect& content) {
    return content.left + smartListPaneWidth(content) + 30.0f;
}
Rect smartListsBackRect(const Rect& content) { return {content.left, content.top + 14.0f, content.left + 126.0f, content.top + 52.0f}; }
Rect smartListsStationMixRect(const Rect& content) { return {content.right - 160.0f, content.top + 14.0f, content.right, content.top + 52.0f}; }
Rect smartListsCreateRect(const Rect& content) {
    const float w = smartListPaneWidth(content);
    return {content.left, content.top + 68.0f, content.left + w, content.top + 108.0f};
}
Rect smartListsNameRect(const Rect& content) {
    const float ed = smartListEditorLeft(content);
    if (content.width() < 900.0f) return {ed, content.top + 68.0f, content.right - 196.0f, content.top + 106.0f};
    return {content.left + 300.0f, content.top + 68.0f, content.left + 545.0f, content.top + 108.0f};
}
Rect smartListsImportRect(const Rect& content) {
    const float ed = smartListEditorLeft(content);
    if (content.width() < 900.0f) return {ed, content.top + 112.0f, ed + 94.0f, content.top + 148.0f};
    return {content.left + 556.0f, content.top + 68.0f, content.left + 652.0f, content.top + 108.0f};
}
Rect smartListsExportRect(const Rect& content) {
    const float ed = smartListEditorLeft(content);
    if (content.width() < 900.0f) return {ed + 100.0f, content.top + 112.0f, ed + 194.0f, content.top + 148.0f};
    return {content.left + 660.0f, content.top + 68.0f, content.left + 756.0f, content.top + 108.0f};
}
Rect smartListsAddGroupRect(const Rect& content) {
    if (content.width() < 900.0f) return {content.right - 190.0f, content.top + 68.0f, content.right - 92.0f, content.top + 106.0f};
    return {content.left + 764.0f, content.top + 68.0f, content.left + 862.0f, content.top + 108.0f};
}
Rect smartListsAddRuleRect(const Rect& content) {
    if (content.width() < 900.0f) return {content.right - 86.0f, content.top + 68.0f, content.right, content.top + 106.0f};
    return {content.left + 870.0f, content.top + 68.0f, content.right, content.top + 108.0f};
}
Rect smartListsFieldRect(const Rect& content) {
    const float ed = smartListEditorLeft(content);
    if (content.width() < 900.0f) return {ed, content.top + 154.0f, ed + 116.0f, content.top + 190.0f};
    return {content.left + 300.0f, content.top + 122.0f, content.left + 456.0f, content.top + 160.0f};
}
Rect smartListsOperatorRect(const Rect& content) {
    const float ed = smartListEditorLeft(content);
    if (content.width() < 900.0f) return {ed + 122.0f, content.top + 154.0f, ed + 238.0f, content.top + 190.0f};
    return {content.left + 468.0f, content.top + 122.0f, content.left + 624.0f, content.top + 160.0f};
}
Rect smartListsValueRect(const Rect& content) {
    const float ed = smartListEditorLeft(content);
    if (content.width() < 900.0f) return {ed + 244.0f, content.top + 154.0f, content.right, content.top + 190.0f};
    return {content.left + 636.0f, content.top + 122.0f, content.right - 164.0f, content.top + 160.0f};
}
Rect smartListsDeleteRect(const Rect& content) {
    if (content.width() < 900.0f) return {content.right - 108.0f, content.top + 112.0f, content.right, content.top + 148.0f};
    return {content.right - 154.0f, content.top + 122.0f, content.right, content.top + 160.0f};
}
bool stationMixCompact(const Rect& content) { return content.height() < 550.0f; }
Rect stationMixBackRect(const Rect& content) { return {content.left, content.top + 14.0f, content.left + 126.0f, content.top + 52.0f}; }
Rect stationMixNameRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 92.0f : 102.0f;
    return {content.left, content.top + top, (std::min)(content.left + 380.0f, content.right), content.top + top + 32.0f};
}
Rect stationMixArtistRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 142.0f : 158.0f;
    return {content.left, content.top + top, content.left + 308.0f, content.top + top + 32.0f};
}
Rect stationMixSearchButtonRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 142.0f : 158.0f;
    return {content.left + 316.0f, content.top + top, content.left + 380.0f, content.top + top + 32.0f};
}
Rect stationMixTagsRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 142.0f : 158.0f;
    return {content.left + 398.0f, content.top + top, (std::min)(content.left + 758.0f, content.right), content.top + top + 32.0f};
}
std::size_t stationMixSearchResultLimit(const Rect& content) { return content.width() >= 900.0f ? 8 : 4; }
Rect stationMixSearchResultRect(const Rect& content, std::size_t index) {
    const std::size_t columns = stationMixSearchResultLimit(content) == 8 ? 2 : 1;
    const float panelWidth = columns == 2 ? (std::min)(758.0f, content.width() - 398.0f) : content.width();
    const float slot = panelWidth / static_cast<float>(columns);
    const float left = content.left + static_cast<float>(index % columns) * slot + 3.0f;
    const float baseTop = stationMixCompact(content) ? 178.0f : 196.0f;
    const float top = content.top + baseTop + static_cast<float>(index / columns) * 30.0f;
    return {left, top, left + slot - 6.0f, top + 27.0f};
}
Rect stationMixSeedChipRect(const Rect& content, std::size_t index, std::size_t count) {
    const float leftInset = 154.0f;
    const float width = (std::max)(80.0f, content.width() - leftInset);
    const float slot = width / static_cast<float>((std::max<std::size_t>)(1, count));
    const float left = content.left + leftInset + static_cast<float>(index) * slot + 3.0f;
    const float top = stationMixCompact(content) ? 202.0f : 212.0f;
    return {left, content.top + top, left + slot - 6.0f, content.top + top + 20.0f};
}
Rect stationMixGenreRect(const Rect& content, std::size_t index) {
    constexpr std::size_t columns = 9;
    const float slot = content.width() / static_cast<float>(columns);
    const float left = content.left + static_cast<float>(index % columns) * slot + 3.0f;
    const float baseTop = stationMixCompact(content) ? 240.0f : 252.0f;
    const float stride = stationMixCompact(content) ? 25.0f : 27.0f;
    const float height = stationMixCompact(content) ? 22.0f : 24.0f;
    const float top = content.top + baseTop + static_cast<float>(index / columns) * stride;
    return {left, top, left + slot - 6.0f, top + height};
}
Rect stationMixMoodRect(const Rect& content, std::size_t index) {
    const float slot = content.width() / 9.0f;
    const float left = content.left + static_cast<float>(index) * slot + 3.0f;
    const float top = stationMixCompact(content) ? 300.0f : 323.0f;
    return {left, content.top + top, left + slot - 6.0f, content.top + top + (stationMixCompact(content) ? 26.0f : 28.0f)};
}
Rect stationMixDiscoveryRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 346.0f : 373.0f;
    return {content.left, content.top + top, (std::min)(content.left + 500.0f, content.right), content.top + top + 22.0f};
}
Rect stationMixEraFromRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 388.0f : 420.0f;
    return {content.left, content.top + top, content.left + 96.0f, content.top + top + 32.0f};
}
Rect stationMixEraToRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 388.0f : 420.0f;
    return {content.left + 112.0f, content.top + top, content.left + 208.0f, content.top + top + 32.0f};
}
Rect stationMixSaveRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 372.0f : 420.0f;
    return {content.right - 378.0f, content.top + top, content.right - 194.0f, content.top + top + 34.0f};
}
Rect stationMixGenerateRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 372.0f : 420.0f;
    return {content.right - 180.0f, content.top + top, content.right, content.top + top + 34.0f};
}
Rect stationMixDeleteRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 412.0f : 464.0f;
    return {content.right - 378.0f, content.top + top, content.right - 194.0f, content.top + top + 34.0f};
}
Rect stationMixQueueRect(const Rect& content) {
    const float top = stationMixCompact(content) ? 412.0f : 464.0f;
    return {content.right - 180.0f, content.top + top, content.right, content.top + top + 34.0f};
}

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
    state.keyboardFocusActive = false;
    state.keyboardFocusIndex = -1;
}

Rect yearReviewBackRect(const Rect& content) {
    return {content.left, content.bottom - 52.0f, content.left + 154.0f, content.bottom - 12.0f};
}

Rect yearReviewPreviousRect(const Rect& content) {
    return {content.right - 394.0f, content.bottom - 52.0f, content.right - 308.0f, content.bottom - 12.0f};
}

Rect yearReviewNextRect(const Rect& content) {
    return {content.right - 298.0f, content.bottom - 52.0f, content.right - 212.0f, content.bottom - 12.0f};
}

Rect yearReviewLocalExportRect(const Rect& content) {
    return {content.right - 198.0f, content.bottom - 52.0f, content.right - 104.0f, content.bottom - 12.0f};
}

Rect yearReviewSpotifyExportRect(const Rect& content) {
    return {content.right - 92.0f, content.bottom - 52.0f, content.right, content.bottom - 12.0f};
}

Rect listeningStatsRangeRect(const Rect& content, std::size_t index) {
    constexpr float width = 126.0f;
    constexpr float gap = 8.0f;
    const float left = content.left + static_cast<float>(index) * (width + gap);
    return {left, content.top + 72.0f, left + width, content.top + 108.0f};
}

Rect listeningStatsYearReviewRect(const Rect& content) {
    return {content.right - 170.0f, content.top + 72.0f, content.right, content.top + 108.0f};
}

Rect listeningStatsLastfmImportRect(const Rect& content) {
    return {content.left, content.top + 118.0f, content.left + 144.0f, content.top + 152.0f};
}

Rect listeningStatsLastfmClearRect(const Rect& content) {
    return {content.left + 152.0f, content.top + 118.0f, content.left + 284.0f, content.top + 152.0f};
}

Rect listeningStatsListenBrainzImportRect(const Rect& content) {
    return {content.left + 292.0f, content.top + 118.0f, content.left + 456.0f, content.top + 152.0f};
}

Rect listeningStatsListenBrainzClearRect(const Rect& content) {
    return {content.left + 464.0f, content.top + 118.0f, content.left + 620.0f, content.top + 152.0f};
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

Rect newReleaseCardRect(const Rect& content, std::size_t index, float scrollOffset = 0.0f) {
    constexpr float gap = 18.0f;
    constexpr float rowHeight = 276.0f;
    const int columns = newReleaseColumnCount(content);
    const float width = newReleaseCardWidth(content);
    const std::size_t row = index / static_cast<std::size_t>(columns);
    const std::size_t column = index % static_cast<std::size_t>(columns);
    const float left = content.left + static_cast<float>(column) * (width + gap);
    const float top = content.top + 122.0f + static_cast<float>(row) * (rowHeight + gap) - scrollOffset;
    return {left, top, left + width, top + rowHeight};
}

Rect newReleaseArtRect(const Rect& content, std::size_t index, float scrollOffset = 0.0f) {
    const Rect card = newReleaseCardRect(content, index, scrollOffset);
    const float artSide = (std::min)(190.0f, newReleaseCardWidth(content) - 28.0f);
    const float artLeft = card.left + (card.width() - artSide) * 0.5f;
    return {artLeft, card.top + 14.0f, artLeft + artSide, card.top + 14.0f + artSide};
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

Rect radioStationMixButtonRect(const Rect& content) {
    return {content.right - 184.0f, content.top, content.right, content.top + 32.0f};
}

float radioStationMixSectionHeight(const ShellState& state) {
    return state.savedStationMixes.empty() ? 128.0f : 282.0f;
}

int radioStationMixColumnCount(const Rect& content) {
    return (std::max)(1, static_cast<int>((content.width() + 8.0f) / 192.0f));
}

Rect radioStationMixCardRect(const Rect& content, std::size_t visibleIndex) {
    constexpr float width = 184.0f;
    constexpr float stride = 192.0f;
    const float left = content.left + static_cast<float>(visibleIndex) * stride;
    return {left, content.top + 42.0f, left + width, content.top + 250.0f};
}

Rect radioStationMixEditRect(const Rect& card) {
    return {card.right - 31.0f, card.top + 10.0f, card.right - 7.0f, card.top + 34.0f};
}

Rect radioStationMixPreviousRect(const Rect& content) {
    return {content.right - 58.0f, content.top + 254.0f, content.right - 34.0f, content.top + 276.0f};
}

Rect radioStationMixNextRect(const Rect& content) {
    return {content.right - 30.0f, content.top + 254.0f, content.right - 6.0f, content.top + 276.0f};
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

Rect radioSearchRect(const ShellState& state, const Rect& content) {
    const float width = (std::min)(440.0f, (std::max)(220.0f, content.width() - 192.0f - 88.0f - 26.0f));
    return {content.left, content.top + radioStationMixSectionHeight(state) + 94.0f,
            content.left + width, content.top + radioStationMixSectionHeight(state) + 134.0f};
}

Rect radioSearchButtonRect(const ShellState& state, const Rect& content) {
    const Rect search = radioSearchRect(state, content);
    return {search.right + 10.0f, search.top, search.right + 98.0f, search.bottom};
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

Rect radioCustomButtonRect(const ShellState& state, const Rect& content) {
    return {content.right - 218.0f, content.top + radioStationMixSectionHeight(state) + 15.0f,
            content.right, content.top + radioStationMixSectionHeight(state) + 55.0f};
}

Rect radioTabRect(const ShellState& state, const Rect& content, std::size_t index) {
    const float left = content.left + static_cast<float>(index) * 138.0f;
    return {left, content.top + radioStationMixSectionHeight(state) + 145.0f,
            left + 130.0f, content.top + radioStationMixSectionHeight(state) + 181.0f};
}

Rect radioGenreRect(const ShellState& state, const Rect& content, std::size_t index) {
    constexpr float width = 78.0f;
    constexpr float gap = 6.0f;
    const int columns = radioGenreColumnCount(content);
    const std::size_t row = index / static_cast<std::size_t>(columns);
    const std::size_t column = index % static_cast<std::size_t>(columns);
    const float left = content.left + static_cast<float>(column) * (width + gap);
    const float top = content.top + radioStationMixSectionHeight(state) + 193.0f + static_cast<float>(row) * 36.0f;
    return {left, top, left + width, top + 30.0f};
}

Rect radioStationCardRect(const ShellState& state, const Rect& content, std::size_t index, float scrollOffset = 0.0f) {
    constexpr float width = 260.0f;
    constexpr float gapX = 12.0f;
    constexpr float strideY = 170.0f;
    const int columns = radioColumnCount(content);
    const std::size_t row = index / static_cast<std::size_t>(columns);
    const std::size_t column = index % static_cast<std::size_t>(columns);
    const float left = content.left + static_cast<float>(column) * (width + gapX);
    const float y = radioGridTop(state, content) + static_cast<float>(row) * strideY - scrollOffset;
    return {left, y, left + width, y + 158.0f};
}

Rect radioStationFavoriteRect(const Rect& card) {
    return {card.right - 38.0f, card.top + 10.0f, card.right - 10.0f, card.top + 38.0f};
}

Rect radioLoadMoreRect(const ShellState& state, const Rect& content, std::size_t row, float scrollOffset = 0.0f) {
    const float y = radioGridTop(state, content) + static_cast<float>(row) * 170.0f - scrollOffset;
    return {content.left, y + 46.0f, content.left + 222.0f, y + 90.0f};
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

Rect artistBackRect(const Rect& content) {
    return {content.left, content.top + 20.0f, content.left + 142.0f, content.top + 58.0f};
}

Rect artistQueueTopTracksRect(const Rect& content) {
    return {content.right - 190.0f, content.top + 20.0f, content.right, content.top + 58.0f};
}

Rect artistReleaseRect(const Rect& content, std::size_t index, bool singles, std::size_t albumCount) {
    const float mid = content.left + (content.width() - 18.0f) * 0.52f;
    const Rect releases{mid + 18.0f, content.top + 260.0f, content.right, content.bottom - 108.0f};
    const std::size_t albums = std::min<std::size_t>(albumCount, 3);
    const float albumBase = releases.top + 132.0f;
    const float rowsY = singles ? albumBase + (albums > 0 ? 44.0f + albums * 22.0f : 0.0f)
                                : albumBase + 22.0f;
    const float top = rowsY + static_cast<float>(index) * 22.0f;
    return {releases.left + 12.0f, top, releases.right - 12.0f, top + 21.0f};
}

Rect artistReleaseCoverRect(const Rect& row) {
    return {row.left + 2.0f, row.top + 2.0f, row.left + 20.0f, row.bottom - 2.0f};
}

Rect albumBackRect(const Rect& content) {
    return {content.left, content.top + 14.0f, content.left + 142.0f, content.top + 52.0f};
}

Rect albumCoverRect(const Rect& content) {
    const Rect hero{content.left, content.top + 68.0f, content.right, content.top + 284.0f};
    return {hero.left + 20.0f, hero.top + 20.0f, hero.left + 196.0f, hero.top + 196.0f};
}

Rect albumQueueRect(const Rect& content, bool isPlaylist = false) {
    return isPlaylist
               ? Rect{content.right - 320.0f, content.top + 14.0f,
                      content.right - 164.0f, content.top + 52.0f}
               : Rect{content.right - 176.0f, content.top + 14.0f, content.right, content.top + 52.0f};
}

Rect albumSpotifyOpenRect(const Rect& content) {
    return {content.right - 152.0f, content.top + 14.0f, content.right, content.top + 52.0f};
}

Rect albumTrackRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + 310.0f + static_cast<float>(rowIndex) * 56.0f - scrollOffset;
    return {content.left, top, content.right, top + 52.0f};
}

Rect artistSimilarRect(const Rect& content, std::size_t index) {
    const float gap = 8.0f;
    const float mid = content.left + (content.width() - 18.0f) * 0.52f;
    const Rect releases{mid + 18.0f, content.top + 260.0f, content.right, content.bottom - 108.0f};
    const std::size_t count = 4;
    const float itemWidth = (releases.width() - 32.0f - gap * static_cast<float>(count - 1)) /
                            static_cast<float>(count);
    const float left = releases.left + 16.0f + static_cast<float>(index) * (itemWidth + gap);
    return {left, releases.bottom - 30.0f, left + itemWidth, releases.bottom - 8.0f};
}

Rect profilePlaylistRect(const Rect& content, std::size_t index) {
    const float top = content.top + 244.0f + static_cast<float>(index) * 64.0f;
    return {content.left, top, content.right, top + 56.0f};
}

Rect profilePlaylistCoverRect(const Rect& row) {
    return {row.left + 8.0f, row.top + 7.0f, row.left + 49.0f, row.bottom - 7.0f};
}

Rect libraryTrackRect(const Rect& content, int itemIndex, float scrollOffset, LibraryViewMode viewMode,
                      float topOffset = 274.0f) {
    if (viewMode == LibraryViewMode::Grid) {
        constexpr int columns = 3;
        constexpr float gap = 12.0f;
        constexpr float rowHeight = 132.0f;
        const float tileWidth = (content.width() - gap * (columns - 1)) / columns;
        const int row = itemIndex / columns;
        const int column = itemIndex % columns;
        const float left = content.left + column * (tileWidth + gap);
        const float top = content.top + topOffset + row * (rowHeight + gap) - scrollOffset;
        return {left, top, left + tileWidth, top + rowHeight};
    }
    const float top = content.top + topOffset + static_cast<float>(itemIndex) * 62.0f - scrollOffset;
    return {content.left, top, content.right, top + 54.0f};
}

Rect likedSongsBackRect(const Rect& content) {
    return {content.right - 140.0f, content.top + 24.0f, content.right, content.top + 58.0f};
}

Rect likedToolbarColsRect(const Rect& content) {
    return {content.left, content.top + 80.0f, content.left + 72.0f, content.top + 102.0f};
}

Rect likedToolbarBpmRect(const Rect& content) {
    return {content.left + 78.0f, content.top + 80.0f, content.left + 206.0f, content.top + 102.0f};
}

Rect likedToolbarKeyRect(const Rect& content) {
    return {content.left + 212.0f, content.top + 80.0f, content.left + 314.0f, content.top + 102.0f};
}

Rect likedBatchButtonRect(const Rect& content, std::size_t index) {
    const float left = content.left + 324.0f + static_cast<float>(index) * 74.0f;
    return {left, content.top + 80.0f, (std::min)(content.right - 178.0f, left + 70.0f), content.top + 102.0f};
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

Rect likedTrackRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + 136.0f + static_cast<float>(rowIndex) * 66.0f - scrollOffset;
    return {content.left, top, content.right, top + 58.0f};
}

Rect likedTrackSelectRect(const Rect& row) {
    return {row.left + 6.0f, row.top + 20.0f, row.left + 22.0f, row.top + 36.0f};
}

Rect playlistsBackRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 26.0f, content.right - 14.0f, content.top + 64.0f};
}

Rect playlistCreateRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 128.0f, content.right - 14.0f, content.top + 168.0f};
}

Rect playlistImportUrlRect(const Rect& content) {
    return {content.left, content.top + 128.0f, content.right - 368.0f, content.top + 168.0f};
}

Rect playlistImportLinkRect(const Rect& content) {
    return {content.right - 356.0f, content.top + 128.0f, content.right - 178.0f, content.top + 168.0f};
}

Rect playlistListRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + 182.0f + static_cast<float>(rowIndex) * 74.0f - scrollOffset;
    return {content.left, top, content.right, top + 66.0f};
}

Rect playlistListCoverRect(const Rect& row) {
    return {row.left + 8.0f, row.top + 7.0f, row.left + 60.0f, row.bottom - 7.0f};
}

Rect playlistDetailCoverRect(const Rect& content) {
    return {content.left, content.top + 23.0f, content.left + 50.0f, content.top + 73.0f};
}

float coverFlightProgress(const ShellState& state) {
    if (!state.coverFlightArmed || state.coverFlightStartedAtMs == 0 ||
        state.animationTimeMs < state.coverFlightStartedAtMs)
        return 0.0f;
    return std::clamp(static_cast<float>(state.animationTimeMs - state.coverFlightStartedAtMs) / 240.0f,
                      0.0f, 1.0f);
}

float coverFlightTargetOpacity(const ShellState& state, Route targetRoute) {
    if (!state.coverFlightArmed || state.coverFlightTargetRoute != targetRoute ||
        state.coverFlightStartedAtMs == 0)
        return 1.0f;
    const float progress = coverFlightProgress(state);
    if (state.coverFlightReverse) return 1.0f - std::clamp(progress / 0.12f, 0.0f, 1.0f);
    return std::clamp((progress - 0.68f) / 0.32f, 0.0f, 1.0f);
}

float coverFlightOriginOpacity(const ShellState& state, Route targetRoute, const Rect& originRect) {
    if (!state.coverFlightArmed || !state.coverFlightReverse ||
        state.coverFlightTargetRoute != targetRoute || state.coverFlightStartedAtMs == 0)
        return 1.0f;
    const Rect& expected = state.coverFlightOriginRect;
    constexpr float tolerance = 1.5f;
    if (std::abs(expected.left - originRect.left) > tolerance ||
        std::abs(expected.top - originRect.top) > tolerance ||
        std::abs(expected.right - originRect.right) > tolerance ||
        std::abs(expected.bottom - originRect.bottom) > tolerance)
        return 1.0f;
    return std::clamp((coverFlightProgress(state) - 0.68f) / 0.32f, 0.0f, 1.0f);
}

Rect playlistNameRect(const Rect& content) {
    return {content.left, content.top + 80.0f, content.right - 178.0f, content.top + 122.0f};
}

Rect playlistSaveRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 80.0f, content.right - 14.0f, content.top + 122.0f};
}

Rect playlistDescriptionRect(const Rect& content) {
    return {content.left, content.top + 132.0f, content.right, content.top + 178.0f};
}

Rect playlistToolbarRect(const Rect& content, std::size_t index, float wideLeft, float wideRight) {
    if (content.width() >= 780.0f) return {content.left + wideLeft, content.top + 190.0f, content.left + wideRight, content.top + 230.0f};
    constexpr float gap = 8.0f;
    const float w = (content.width() - gap * 4.0f) / 5.0f;
    const float left = content.left + static_cast<float>(index) * (w + gap);
    return {left, content.top + 190.0f, left + w, content.top + 230.0f};
}

Rect playlistDeleteRect(const Rect& content) { return playlistToolbarRect(content, 0, 0.0f, 132.0f); }
Rect playlistAddCurrentRect(const Rect& content) { return playlistToolbarRect(content, 1, 144.0f, 310.0f); }
Rect playlistUndoRect(const Rect& content) { return playlistToolbarRect(content, 2, 322.0f, 458.0f); }
Rect playlistChooseCoverRect(const Rect& content) { return playlistToolbarRect(content, 3, 470.0f, 610.0f); }
Rect playlistRemoveCoverRect(const Rect& content) { return playlistToolbarRect(content, 4, 622.0f, 762.0f); }

Rect playlistTrackRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + 270.0f + static_cast<float>(rowIndex) * 62.0f - scrollOffset;
    return {content.left, top, content.right, top + 54.0f};
}

Rect playlistTrackUpRect(const Rect& row) {
    return {row.right - 175.0f, row.top + 8.0f, row.right - 131.0f, row.bottom - 8.0f};
}

Rect playlistTrackDownRect(const Rect& row) {
    return {row.right - 124.0f, row.top + 8.0f, row.right - 80.0f, row.bottom - 8.0f};
}

Rect playlistTrackRemoveRect(const Rect& row) {
    return {row.right - 72.0f, row.top + 8.0f, row.right - 10.0f, row.bottom - 8.0f};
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

Rect settingsBitrateButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 238.0f, content.top + 152.0f - scrollOffset,
            content.right - 24.0f, content.top + 198.0f - scrollOffset};
}

Rect settingsSponsorButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 238.0f, content.top + 244.0f - scrollOffset,
            content.right - 24.0f, content.top + 290.0f - scrollOffset};
}

Rect settingsDownloadsDirectoryButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 430.0f, content.top + 314.0f - scrollOffset,
            content.right - 24.0f, content.top + 356.0f - scrollOffset};
}

Rect settingsOutputDeviceButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 340.0f, content.top + 378.0f - scrollOffset,
            content.right - 24.0f, content.top + 422.0f - scrollOffset};
}

Rect settingsVolumeSliderRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.left + 190.0f, content.top + 484.0f - scrollOffset,
            content.right - 24.0f, content.top + 496.0f - scrollOffset};
}

Rect settingsExclusiveButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 200.0f, content.top + 554.0f - scrollOffset,
            content.right - 24.0f, content.top + 598.0f - scrollOffset};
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

Rect settingsProxyModeButtonRect(const Rect& content, std::size_t index, float scrollOffset = 0.0f) {
    const float left = content.right - 370.0f + static_cast<float>(index) * 88.0f;
    return {left, content.top + 693.0f - scrollOffset, left + 82.0f, content.top + 737.0f - scrollOffset};
}

Rect settingsProxyHostRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 418.0f, content.top + 784.0f - scrollOffset,
            content.right - 156.0f, content.top + 830.0f - scrollOffset};
}

Rect settingsProxyPortRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 146.0f, content.top + 784.0f - scrollOffset,
            content.right - 24.0f, content.top + 830.0f - scrollOffset};
}

Rect settingsProxyUserRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 498.0f, content.top + 876.0f - scrollOffset,
            content.right - 294.0f, content.top + 922.0f - scrollOffset};
}

Rect settingsProxyPasswordRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 284.0f, content.top + 876.0f - scrollOffset,
            content.right - 98.0f, content.top + 922.0f - scrollOffset};
}

Rect settingsProxyClearPasswordRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 90.0f, content.top + 876.0f - scrollOffset,
            content.right - 24.0f, content.top + 922.0f - scrollOffset};
}

Rect settingsProxyApplyButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 216.0f, content.top + 970.0f - scrollOffset,
            content.right - 118.0f, content.top + 1014.0f - scrollOffset};
}

Rect settingsProxyBypassButtonRect(const Rect& content, float scrollOffset = 0.0f) {
    return {content.right - 106.0f, content.top + 970.0f - scrollOffset,
            content.right - 24.0f, content.top + 1014.0f - scrollOffset};
}

float settingsProxyTestTop(const ShellState& state) {
    return isCustomProxyMode(state.proxyMode) ? 1040.0f : 764.0f;
}

Rect settingsProxyTestButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsProxyTestTop(state) - scrollOffset;
    return {content.right - 184.0f, top + 21.0f, content.right - 24.0f, top + 65.0f};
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

Rect settingsRightToggleRect(const Rect& content, float rowTop, float scrollOffset = 0.0f) {
    return {content.right - 200.0f, content.top + rowTop + 14.0f - scrollOffset,
            content.right - 24.0f, content.top + rowTop + 58.0f - scrollOffset};
}

Rect settingsRemoteAdapterButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsRemoteAdapterTop(state) - scrollOffset;
    return {content.right - 380.0f, top + 21.0f, content.right - 24.0f, top + 65.0f};
}

constexpr std::array<std::pair<std::string_view, const wchar_t*>, 3> kAiFilterModes{{
    {"off", L"Off"},
    {"mark", L"Mark"},
    {"hide", L"Hide"},
}};

Rect settingsAiFilterButtonRect(const Rect& content, const ShellState& state, std::size_t index,
                                float scrollOffset = 0.0f) {
    const float top = content.top + settingsAiFilterTop(state) - scrollOffset;
    const float left = content.right - 282.0f + static_cast<float>(index) * 88.0f;
    return {left, top + 21.0f, left + 82.0f, top + 65.0f};
}

Rect settingsAiListRefreshButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsAiListTop(state) - scrollOffset;
    return {content.right - 184.0f, top + 21.0f, content.right - 24.0f, top + 65.0f};
}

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

Rect settingsUpdateToggleRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsUpdateTop(state) + 30.0f - scrollOffset;
    return {content.right - 184.0f, top + 16.0f, content.right - 24.0f, top + 58.0f};
}

Rect settingsUpdateActionRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsUpdateTop(state) + 30.0f - scrollOffset;
    return {content.right - 184.0f, top + 70.0f, content.right - 24.0f, top + 112.0f};
}

Rect settingsUpdateSkipRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsUpdateTop(state) + 30.0f - scrollOffset;
    return {content.right - 184.0f, top + 122.0f, content.right - 24.0f, top + 164.0f};
}

Rect settingsRemoteShowQrButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsRemotePairingTop(state) - scrollOffset;
    return {content.right - 260.0f, top + 20.0f, content.right - 134.0f, top + 66.0f};
}

Rect settingsRemoteNewCodeButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsRemotePairingTop(state) - scrollOffset;
    return {content.right - 122.0f, top + 20.0f, content.right - 24.0f, top + 66.0f};
}

Rect settingsRemoteDeviceRevokeRect(const Rect& content, const ShellState& state, std::size_t index,
                                    float scrollOffset = 0.0f) {
    const float top = content.top + settingsRemoteDeviceRowTop(state, index) - scrollOffset;
    return {content.right - 122.0f, top + 14.0f, content.right - 24.0f, top + 56.0f};
}

Rect settingsVideoQualityButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsVideoQualityTop(state) - scrollOffset;
    return {content.right - 200.0f, top + 14.0f, content.right - 24.0f, top + 58.0f};
}

Rect settingsLyricsSourcesButtonRect(const Rect& content, const ShellState& state, float scrollOffset = 0.0f) {
    const float top = content.top + settingsLyricsSourcesTop(state) - scrollOffset;
    return {content.right - 220.0f, top + 14.0f, content.right - 24.0f, top + 58.0f};
}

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

Rect settingsEqualizerButtonRect(const Rect& content) {
    if (settingsCompactHeader(content))
        return {content.right - 118.0f, content.top + 24.0f, content.right, content.top + 64.0f};
    return {content.right - 116.0f, content.top + 28.0f, content.right, content.top + 68.0f};
}

Rect settingsThemeButtonRect(const Rect& content) {
    if (settingsCompactHeader(content))
        return {content.right - 242.0f, content.top + 24.0f, content.right - 124.0f, content.top + 64.0f};
    return {content.right - 240.0f, content.top + 28.0f, content.right - 124.0f, content.top + 68.0f};
}

Rect settingsProfileButtonRect(const Rect& content) {
    if (settingsCompactHeader(content))
        return {content.right - 118.0f, content.top + 72.0f, content.right, content.top + 110.0f};
    return {content.right - 364.0f, content.top + 28.0f, content.right - 248.0f, content.top + 68.0f};
}

Rect settingsSpotifySwitchButtonRect(const Rect& content) {
    if (settingsCompactHeader(content))
        return {content.right - 242.0f, content.top + 72.0f, content.right - 124.0f, content.top + 110.0f};
    return {content.right - 494.0f, content.top + 28.0f, content.right - 372.0f, content.top + 68.0f};
}

Rect settingsSpotifyButtonRect(const Rect& content) {
    if (settingsCompactHeader(content))
        return {content.right - 368.0f, content.top + 24.0f, content.right - 248.0f, content.top + 64.0f};
    return {content.right - 630.0f, content.top + 28.0f, content.right - 502.0f, content.top + 68.0f};
}

Rect settingsMiniPlayerButtonRect(const Rect& content) {
    if (settingsCompactHeader(content))
        return {content.right - 368.0f, content.top + 72.0f, content.right - 248.0f, content.top + 110.0f};
    return {content.right - 754.0f, content.top + 28.0f, content.right - 638.0f, content.top + 68.0f};
}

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
    if (mode == "wide") return {406.0f, 34.0f, 452.0f, 78.0f};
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
    if (mode == "wide") return {460.0f, 34.0f, 506.0f, 78.0f};
    return miniPlayerLikeRect();
}
Rect miniPlayerCloseRect(std::string_view mode, float width = 288.0f, float /*height*/ = 288.0f) {
    if (mode == "square") return {(std::max)(8.0f, width - 40.0f), 8.0f, (std::max)(36.0f, width - 8.0f), 40.0f};
    if (mode == "wide") return {488.0f, 4.0f, 516.0f, 32.0f};
    return miniPlayerCloseRect();
}

Rect themeStudioPresetPanelRect(const Rect& content) {
    const float width = content.width() < 860.0f ? (std::max)(260.0f, content.width() * 0.46f) : 420.0f;
    return {content.left, content.top + 116.0f, content.left + width, content.bottom - 8.0f};
}

Rect themeStudioPresetRect(const Rect& content, std::size_t index) {
    const Rect panel = themeStudioPresetPanelRect(content);
    const bool compact = panel.height() < 510.0f;
    const float cardW = (panel.width() - 40.0f) * 0.5f;
    const float cardH = compact ? 40.0f : 70.0f;
    const float strideY = compact ? 44.0f : 82.0f;
    const float topBase = compact ? 54.0f : 76.0f;
    const float left = panel.left + 16.0f + static_cast<float>(index % 2) * (cardW + 8.0f);
    const float top = panel.top + topBase + static_cast<float>(index / 2) * strideY;
    return {left, top, left + cardW, top + cardH};
}

Rect themeStudioPickerPanelRect(const Rect& content) {
    const Rect leftPanel = themeStudioPresetPanelRect(content);
    return {leftPanel.right + 16.0f, content.top + 116.0f, content.right, content.bottom - 8.0f};
}

Rect themeStudioSvRect(const Rect& content) {
    const Rect panel = themeStudioPickerPanelRect(content);
    const bool compact = panel.height() < 510.0f;
    const float right = (content.width() < 860.0f) ? panel.right - 56.0f : (std::min)(panel.left + 348.0f, panel.right - 56.0f);
    const float top = compact ? panel.top + 56.0f : panel.top + 76.0f;
    const float bottom = compact ? (std::max)(top + 80.0f, panel.bottom - 110.0f) : panel.top + 320.0f;
    return {panel.left + 18.0f, top, right, bottom};
}

Rect themeStudioHueRect(const Rect& content) {
    const Rect panel = themeStudioPickerPanelRect(content);
    const Rect sv = themeStudioSvRect(content);
    if (content.width() < 860.0f)
        return {panel.right - 40.0f, sv.top, panel.right - 14.0f, sv.bottom};
    return {panel.left + 364.0f, sv.top, (std::min)(panel.left + 390.0f, panel.right - 14.0f), sv.bottom};
}

Rect themeStudioFontRect(const Rect& content, std::size_t index) {
    const Rect panel = themeStudioPresetPanelRect(content);
    const bool compact = panel.height() < 510.0f;
    if (compact) {
        const float top = panel.top + 206.0f + static_cast<float>(index) * 30.0f;
        return {panel.left + 16.0f, top, panel.right - 16.0f, top + 27.0f};
    }
    const float top = panel.top + 334.0f + static_cast<float>(index) * 48.0f;
    return {panel.left + 16.0f, top, panel.right - 16.0f, top + 45.0f};
}

Rect themeStudioGrainRect(const Rect& content) {
    const Rect panel = themeStudioPresetPanelRect(content);
    if (panel.height() < 510.0f)
        return {panel.left + 16.0f, panel.top + 268.0f, panel.right - 16.0f, panel.top + 294.0f};
    return {panel.left + 16.0f, panel.top + 434.0f, panel.right - 16.0f, panel.top + 474.0f};
}

Rect themeStudioReduceMotionRect(const Rect& content) {
    const Rect panel = themeStudioPresetPanelRect(content);
    if (panel.height() < 510.0f)
        return {panel.left + 16.0f, panel.top + 296.0f, panel.right - 16.0f, panel.top + 322.0f};
    return {panel.left + 16.0f, panel.top + 478.0f, panel.right - 16.0f, panel.top + 518.0f};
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

bool equalizerCompactHeight(const Rect& content) { return content.height() < 630.0f; }

Rect equalizerEnabledButtonRect(const Rect& content) {
    const float top = equalizerCompactHeight(content) ? content.top + 90.0f : content.top + 102.0f;
    const float bottom = equalizerCompactHeight(content) ? content.top + 128.0f : content.top + 144.0f;
    const float width = content.width() < 760.0f ? 84.0f : 146.0f;
    return {content.right - 24.0f - width, top, content.right - 24.0f, bottom};
}

Rect equalizerResetButtonRect(const Rect& content) {
    const Rect en = equalizerEnabledButtonRect(content);
    const float width = content.width() < 760.0f ? 58.0f : 66.0f;
    return {en.left - 8.0f - width, en.top, en.left - 8.0f, en.bottom};
}

Rect equalizerPresetButtonRect(const Rect& content) {
    const Rect rs = equalizerResetButtonRect(content);
    const float width = content.width() < 760.0f ? 124.0f : 170.0f;
    return {rs.left - 8.0f - width, rs.top, rs.left - 8.0f, rs.bottom};
}

Rect equalizerPreampSliderRect(const Rect& content) {
    const float top = equalizerCompactHeight(content) ? content.top + 196.0f : content.top + 230.0f;
    return {content.left + 190.0f, top, content.right - 24.0f, top + 12.0f};
}

Rect autoEqSearchRect(const Rect& content) {
    const float top = equalizerCompactHeight(content) ? content.top + 142.0f : content.top + 157.0f;
    return {content.left, top, content.left + content.width() * 0.48f, top + 34.0f};
}

Rect autoEqImportButtonRect(const Rect& content) {
    const float top = equalizerCompactHeight(content) ? content.top + 142.0f : content.top + 157.0f;
    return {content.right - 182.0f, top, content.right - 88.0f, top + 34.0f};
}

Rect autoEqClearButtonRect(const Rect& content) {
    const float top = equalizerCompactHeight(content) ? content.top + 142.0f : content.top + 157.0f;
    return {content.right - 80.0f, top, content.right, top + 34.0f};
}

Rect autoEqResultsPanelRect(const Rect& content) {
    const Rect search = autoEqSearchRect(content);
    return {content.left, search.bottom + 2.0f, content.right, search.bottom + 106.0f};
}

Rect autoEqResultRect(const Rect& content, std::size_t index) {
    const Rect panel = autoEqResultsPanelRect(content);
    const float top = panel.top + 4.0f + static_cast<float>(index) * 32.0f;
    return {panel.left + 5.0f, top, panel.right - 5.0f, top + 29.0f};
}

Rect equalizerPlotRect(const Rect& content) {
    if (equalizerCompactHeight(content))
        return {content.left, content.top + 230.0f, content.right, content.top + 292.0f};
    return {content.left, content.top + 278.0f, content.right, content.top + 386.0f};
}

Rect equalizerBandCardRect(const Rect& content, std::size_t index) {
    const float gap = 10.0f;
    const float cardWidth = (content.width() - gap * 4.0f) / 5.0f;
    const bool compact = equalizerCompactHeight(content);
    const float baseTop = compact ? 302.0f : 400.0f;
    const float stride = compact ? 74.0f : 116.0f;
    const float height = compact ? 68.0f : 106.0f;
    const float rowTop = content.top + baseTop + (index / 5) * stride;
    const float left = content.left + (index % 5) * (cardWidth + gap);
    return {left, rowTop, left + cardWidth, rowTop + height};
}

Rect equalizerBandSliderRect(const Rect& content, std::size_t index) {
    const Rect card = equalizerBandCardRect(content, index);
    return {card.left + card.width() * 0.5f - 16.0f, card.top + (equalizerCompactHeight(content) ? 20.0f : 28.0f),
            card.left + card.width() * 0.5f + 16.0f, card.bottom - (equalizerCompactHeight(content) ? 18.0f : 28.0f)};
}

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
    state.coverFlightSource = std::move(coverSource);
    state.coverFlightStartedAtMs = 0;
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
    state.autoEqSelection = static_cast<int>(index);
    state.autoEqStatus = L"Loading profile for this output…";
}

int fuzzyMatchScore(std::wstring_view query, std::wstring_view text) {
    if (query.empty()) return 0;
    size_t queryIndex = 0;
    size_t previousMatch = (std::numeric_limits<size_t>::max)();
    int score = 0;
    for (size_t i = 0; i < text.size() && queryIndex < query.size(); ++i) {
        if (std::towlower(text[i]) != std::towlower(query[queryIndex])) continue;
        score += 10;
        if (i == 0 || text[i - 1] == L' ' || text[i - 1] == L'-') score += 8;
        if (previousMatch != (std::numeric_limits<size_t>::max)() && i == previousMatch + 1) score += 6;
        else if (previousMatch != (std::numeric_limits<size_t>::max)()) score -= static_cast<int>((std::min)(i - previousMatch, size_t{8}));
        previousMatch = i;
        ++queryIndex;
    }
    return queryIndex == query.size() ? score : -1;
}

bool samePaletteEntry(const CommandPaletteEntry& left, const CommandPaletteEntry& right) {
    if (left.kind != right.kind) return false;
    switch (left.kind) {
        case CommandPaletteEntryKind::Route: return left.route == right.route;
        case CommandPaletteEntryKind::LibraryTrack: return left.title == right.title && left.detail == right.detail;
        case CommandPaletteEntryKind::Video: return left.videoId == right.videoId;
    }
    return false;
}

void rememberPaletteEntry(ShellState& state, const CommandPaletteEntry& entry) {
    std::erase_if(state.commandPaletteRecents, [&](const auto& recent) { return samePaletteEntry(recent, entry); });
    state.commandPaletteRecents.insert(state.commandPaletteRecents.begin(), entry);
    if (state.commandPaletteRecents.size() > 5) state.commandPaletteRecents.resize(5);
}

std::vector<CommandPaletteEntry> commandPaletteOptions(const ShellState& state) {
    constexpr size_t kOptionLimit = 8;
    constexpr size_t kVideoLimit = 4;
    std::vector<CommandPaletteEntry> result;
    result.reserve(kOptionLimit);
    const std::wstring_view query = state.commandPaletteQuery;
    const auto append = [&](const CommandPaletteEntry& entry) {
        if (result.size() >= kOptionLimit) return;
        if (std::none_of(result.begin(), result.end(), [&](const auto& existing) {
                return samePaletteEntry(existing, entry);
            })) result.push_back(entry);
    };

    if (query.empty()) {
        for (const auto& recent : state.commandPaletteRecents) append(recent);
    } else if (query.size() >= 2) {
        for (const auto& item : state.searchResults) {
            CommandPaletteEntry entry;
            entry.kind = CommandPaletteEntryKind::Video;
            entry.title = item.title;
            entry.artist = item.artist;
            entry.detail = item.artist;
            if (!item.duration.empty()) entry.detail += L"  ·  " + item.duration;
            entry.videoId = item.videoId;
            entry.durationMs = item.durationMs;
            append(entry);
            if (result.size() >= kVideoLimit) break;
        }
    }

    std::vector<std::pair<int, CommandPaletteEntry>> matches;
    const size_t availableSlots = kOptionLimit - result.size();
    if (availableSlots == 0) return result;
    matches.reserve((std::min)(availableSlots, kNav.size() + size_t{5}));
    const auto alreadyIncluded = [&](const CommandPaletteEntry& entry) {
        return std::any_of(result.begin(), result.end(), [&](const auto& existing) {
                   return samePaletteEntry(existing, entry);
               }) ||
               std::any_of(matches.begin(), matches.end(), [&](const auto& existing) {
                   return samePaletteEntry(existing.second, entry);
               });
    };
    const auto addMatch = [&](int score, CommandPaletteEntry entry) {
        if (alreadyIncluded(entry)) return;
        const auto position = std::find_if(matches.begin(), matches.end(), [score](const auto& existing) {
            return existing.first < score;
        });
        if (position == matches.end() && matches.size() >= availableSlots) return;
        matches.insert(position, {score, std::move(entry)});
        if (matches.size() > availableSlots) matches.pop_back();
    };
    for (const auto& item : kNav) {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::Route;
        entry.route = item.route;
        entry.title = L"Open " + std::wstring(item.label);
        entry.detail = item.route == Route::Search ? L"Search YouTube videos" : L"Go to " + std::wstring(item.label);
        if (query.empty()) addMatch(0, std::move(entry));
        else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::Route;
        entry.route = Route::Profile;
        entry.title = L"Open My Profile";
        entry.detail = L"View your Spotify profile";
        if (query.empty()) addMatch(0, std::move(entry));
        else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    for (const auto [route, title, detail] : {
             std::tuple{Route::SmartLists, L"Open Smart Lists", L"Build dynamic playlists and rule groups"},
             std::tuple{Route::StationMix, L"Open StationMix", L"Create a ListenBrainz radio station"}}) {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::Route;
        entry.route = route;
        entry.title = title;
        entry.detail = detail;
        if (query.empty()) addMatch(0, std::move(entry));
        else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::Route;
        entry.route = Route::LikedSongs;
        entry.title = L"Open Liked Songs";
        entry.detail = L"Saved local tracks";
        if (query.empty()) addMatch(0, std::move(entry));
        else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::Route;
        entry.route = Route::Playlists;
        entry.title = L"Open Playlists";
        entry.detail = L"Edit local playlists";
        if (query.empty()) addMatch(0, std::move(entry));
        else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    for (const auto& item : state.libraryHistory) {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::LibraryTrack;
        entry.route = Route::Library;
        entry.title = item.track;
        entry.detail = item.artist;
        if (!item.album.empty()) entry.detail += (entry.detail.empty() ? L"" : L"  ·  ") + item.album;
        if (query.empty()) {
            if (matches.size() < availableSlots && matches.size() < kNav.size() + 5) addMatch(0, std::move(entry));
        } else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    for (const auto& item : state.likedTracks) {
        CommandPaletteEntry entry;
        entry.kind = CommandPaletteEntryKind::LibraryTrack;
        entry.route = Route::LikedSongs;
        entry.title = item.title;
        entry.detail = item.artist;
        if (!item.album.empty()) entry.detail += (entry.detail.empty() ? L"" : L"  ·  ") + item.album;
        if (query.empty()) {
            if (matches.size() < availableSlots && matches.size() < kNav.size() + 5) addMatch(0, std::move(entry));
        } else {
            const int score = fuzzyMatchScore(query, entry.title + L" " + entry.detail);
            if (score >= 0) addMatch(score, std::move(entry));
        }
    }
    for (const auto& [score, entry] : matches) {
        (void)score;
        append(entry);
    }
    return result;
}

void choosePaletteEntry(ShellState& state, const CommandPaletteEntry& entry) {
    rememberPaletteEntry(state, entry);
    if (entry.kind == CommandPaletteEntryKind::Video) {
        state.requestQueueVideoId = entry.videoId;
        state.requestQueueVideoTitle = entry.title;
        state.requestQueueVideoArtist = entry.artist;
        state.requestQueueVideoDurationMs = entry.durationMs;
    } else if (entry.kind == CommandPaletteEntryKind::LibraryTrack) {
        state.route = entry.route;
        state.libraryHighlightTrack = entry.title;
        state.searchFocused = false;
    } else {
        state.route = entry.route;
        if (entry.route == Route::StationMix) state.stationMixBackRoute = Route::Radio;
        state.searchFocused = entry.route == Route::Search;
        if (entry.route == Route::Profile && state.profileName.empty() && !state.profileLoading)
            state.requestLoadProfile = true;
        if (entry.route == Route::Search) {
            state.query = state.commandPaletteQuery;
            state.scrolls[static_cast<std::size_t>(ScrollSurface::Search)] = {};
        }
    }
    state.youtubeUrlFocused = false;
    state.autoEqSearchFocused = false;
    clearProxyInputFocus(state, true);
    state.commandPaletteOpen = false;
    state.commandPaletteQuery.clear();
    state.commandPaletteSelection = 0;
    state.commandPaletteFocus = CommandPaletteFocus::Query;
    state.keyboardFocusActive = false;
    state.keyboardFocusIndex = -1;
}

Rect commandPalettePanelRect(int windowWidth, int windowHeight) {
    const float width = (std::min)(720.0f, static_cast<float>(windowWidth) - 48.0f);
    const float height = (std::min)(548.0f, static_cast<float>(windowHeight) - 64.0f);
    const float left = (static_cast<float>(windowWidth) - width) * 0.5f;
    const float top = (static_cast<float>(windowHeight) - height) * 0.32f;
    return {left, top, left + width, top + height};
}

Rect commandPaletteQueryRect(const Rect& panel) {
    return {panel.left + 24.0f, panel.top + 60.0f, panel.right - 24.0f, panel.top + 112.0f};
}

Rect commandPaletteRowRect(const Rect& panel, int index) {
    const float top = panel.top + 140.0f + static_cast<float>(index) * 46.0f;
    return {panel.left + 16.0f, top, panel.right - 16.0f, top + 42.0f};
}

Rect addDownloadButtonRect(const Rect& content) {
    const float width = (std::min)(174.0f, (std::max)(110.0f, content.width() * 0.20f));
    return {content.right - 14.0f - width, content.top + 132.0f, content.right - 14.0f, content.top + 176.0f};
}

Rect queueVideoButtonRect(const Rect& content) {
    const Rect local = addDownloadButtonRect(content);
    const float width = (std::min)(150.0f, (std::max)(100.0f, content.width() * 0.18f));
    return {local.left - 10.0f - width, content.top + 132.0f, local.left - 10.0f, content.top + 176.0f};
}

Rect youtubeUrlRect(const Rect& content) {
    const Rect queue = queueVideoButtonRect(content);
    return {content.left, content.top + 132.0f, queue.left - 10.0f, content.top + 176.0f};
}

Rect downloadRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + kDownloadRowsTop + rowIndex * (kDownloadRowHeight + kDownloadRowGap) - scrollOffset;
    return {content.left, top, content.right, top + kDownloadRowHeight};
}

Rect downloadCancelRect(const Rect& row) {
    return {row.right - 108.0f, row.top + 18.0f, row.right - 14.0f, row.top + 54.0f};
}

Rect downloadActionRect(const Rect& row) { return downloadCancelRect(row); }

Rect nowPlayingToggleRect(const Rect& content) {
    const float w = content.width() < 800.0f ? 92.0f : 126.0f;
    return {content.left, content.top + 176.0f, content.left + w, content.top + 224.0f};
}

Rect nowPlayingStopRect(const Rect& content) {
    const Rect prev = nowPlayingToggleRect(content);
    const float gap = content.width() < 800.0f ? 8.0f : 14.0f;
    const float w = content.width() < 800.0f ? 80.0f : 114.0f;
    return {prev.right + gap, content.top + 176.0f, prev.right + gap + w, content.top + 224.0f};
}

Rect nowPlayingLikeRect(const Rect& content) {
    const Rect prev = nowPlayingStopRect(content);
    const float gap = content.width() < 800.0f ? 8.0f : 22.0f;
    const float w = content.width() < 800.0f ? 40.0f : 54.0f;
    return {prev.right + gap, content.top + 176.0f, prev.right + gap + w, content.top + 224.0f};
}

Rect nowPlayingQueueRect(const Rect& content) {
    const Rect prev = nowPlayingLikeRect(content);
    const float gap = content.width() < 800.0f ? 8.0f : 14.0f;
    const float w = content.width() < 800.0f ? 102.0f : 118.0f;
    return {prev.right + gap, content.top + 176.0f, prev.right + gap + w, content.top + 224.0f};
}

Rect nowPlayingCreditsRect(const Rect& content) {
    const Rect prev = nowPlayingQueueRect(content);
    const float gap = content.width() < 800.0f ? 8.0f : 12.0f;
    const float maxRight = content.width() < 800.0f ? (content.right - 172.0f) : content.right;
    const float right = (std::min)(maxRight, prev.right + gap + (content.width() < 800.0f ? 112.0f : 160.0f));
    return {prev.right + gap, content.top + 176.0f, (std::max)(prev.right + gap + 84.0f, right),
            content.top + 224.0f};
}

Rect nowPlayingArtistRect(const Rect& content) {
    return {content.left + 16.0f, content.top + 136.0f, content.right - 178.0f, content.top + 156.0f};
}

Rect trackInfoBackRect(const Rect& content) {
    return {content.left, content.top + 18.0f, content.left + 138.0f, content.top + 56.0f};
}

Rect nowPlayingCoverRect(const Rect& content) {
    return {content.right - 162.0f, content.top + 92.0f, content.right - 22.0f, content.top + 232.0f};
}

Rect nowPlayingSeekRect(const Rect& content) {
    return {content.left, content.top + 264.0f, content.right, content.top + 282.0f};
}

Rect nowPlayingVideoToggleRect(const Rect& content) {
    return {content.left, content.top + 316.0f, content.left + 112.0f, content.top + 352.0f};
}

Rect nowPlayingVideoWindowRect(const Rect& content) {
    return {content.left + 120.0f, content.top + 316.0f, content.left + 232.0f, content.top + 352.0f};
}

Rect nowPlayingVideoPickerRect(const Rect& content) {
    return {content.left + 240.0f, content.top + 316.0f, content.left + 364.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsFullscreenRect(const Rect& content) {
    if (content.width() < 860.0f)
        return {content.left, content.top + 358.0f, content.left + 90.0f, content.top + 392.0f};
    return {content.left + 374.0f, content.top + 316.0f, content.left + 468.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsPickerRect(const Rect& content) {
    if (content.width() < 860.0f)
        return {content.left + 98.0f, content.top + 358.0f, content.left + 200.0f, content.top + 392.0f};
    return {content.left + 476.0f, content.top + 316.0f, content.left + 574.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsRomanizeRect(const Rect& content) {
    if (content.width() < 860.0f)
        return {content.left + 208.0f, content.top + 358.0f, content.left + 276.0f, content.top + 392.0f};
    return {content.left + 582.0f, content.top + 316.0f, content.left + 654.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsMinusRect(const Rect& content) {
    const float top = content.width() < 860.0f ? content.top + 358.0f : content.top + 316.0f;
    return {content.right - 134.0f, top, content.right - 92.0f, top + (content.width() < 860.0f ? 34.0f : 36.0f)};
}

Rect nowPlayingLyricsOffsetRect(const Rect& content) {
    const float top = content.width() < 860.0f ? content.top + 358.0f : content.top + 316.0f;
    return {content.right - 90.0f, top, content.right - 44.0f, top + (content.width() < 860.0f ? 34.0f : 36.0f)};
}

Rect nowPlayingLyricsPlusRect(const Rect& content) {
    const float top = content.width() < 860.0f ? content.top + 358.0f : content.top + 316.0f;
    return {content.right - 42.0f, top, content.right, top + (content.width() < 860.0f ? 34.0f : 36.0f)};
}

Rect nowPlayingVideoStageRect(const Rect& content) {
    const float top = content.top + (content.width() < 860.0f ? 404.0f : 366.0f);
    const float maxBottom = (std::max)(top + 140.0f, (std::min)(content.bottom - 8.0f, top + 340.0f));
    return {content.left, top, content.right, maxBottom};
}

Rect nowPlayingInlineLyricsLineRect(const Rect& stage, std::size_t slot, std::size_t slotCount) {
    const float innerTop = stage.top + 40.0f;
    const float innerHeight = (std::max)(60.0f, stage.height() - 50.0f);
    const float stride = innerHeight / static_cast<float>((std::max<std::size_t>)(1, slotCount));
    const float top = innerTop + static_cast<float>(slot) * stride;
    return {stage.left + 16.0f, top, stage.right - 16.0f, top + stride};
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

Rect lyricsStepRect(const Rect& content, std::size_t index) {
    constexpr float gap = 10.0f;
    const float width = (content.width() - gap * 2.0f) / 3.0f;
    const float left = content.left + static_cast<float>(index) * (width + gap);
    return {left, content.top + 126.0f, left + width, content.top + 164.0f};
}

Rect lyricsTextRect(const Rect& content) {
    return {content.left, content.top + 178.0f, content.right - 220.0f, content.top + 220.0f};
}

Rect lyricsApplyRect(const Rect& content) {
    return {content.right - 210.0f, content.top + 178.0f, content.right - 110.0f, content.top + 220.0f};
}

Rect lyricsAddRect(const Rect& content) {
    return {content.right - 100.0f, content.top + 178.0f, content.right, content.top + 220.0f};
}

Rect lyricsToolbarButtonRect(const Rect& content, std::size_t index, float wideLeft, float wideRight) {
    if (content.width() >= 760.0f)
        return {wideLeft < 0.0f ? content.right + wideLeft : content.left + wideLeft, content.top + 232.0f,
                wideRight <= 0.0f ? content.right + wideRight : content.left + wideRight, content.top + 270.0f};
    constexpr std::array<float, 5> weights{{148.0f, 134.0f, 114.0f, 72.0f, 72.0f}};
    constexpr float gap = 6.0f;
    float sum = 0.0f;
    for (float w : weights) sum += w;
    const float scale = (content.width() - gap * 4.0f) / sum;
    float left = content.left;
    for (std::size_t i = 0; i < index; ++i) left += weights[i] * scale + gap;
    const float right = (index == 4) ? content.right : (left + weights[index] * scale);
    return {left, content.top + 232.0f, right, content.top + 270.0f};
}

Rect lyricsActionRect(const Rect& content) { return lyricsToolbarButtonRect(content, 0, 0.0f, 180.0f); }
Rect lyricsAlignClipboardRect(const Rect& content) { return lyricsToolbarButtonRect(content, 1, 190.0f, 356.0f); }
Rect lyricsFetchOnlineRect(const Rect& content) { return lyricsToolbarButtonRect(content, 2, 366.0f, 518.0f); }
Rect lyricsUndoRect(const Rect& content) { return lyricsToolbarButtonRect(content, 3, -218.0f, -108.0f); }
Rect lyricsSaveRect(const Rect& content) { return lyricsToolbarButtonRect(content, 4, -100.0f, 0.0f); }

constexpr std::size_t kLyricsVisibleLines = 6;
constexpr float kLyricsLineTop = 280.0f;
constexpr float kLyricsLineStride = 54.0f;

std::size_t lyricsFirstVisibleIndex(const ShellState& state) {
    const std::size_t count = state.lyricsEditor.lines().size();
    if (count <= kLyricsVisibleLines || state.lyricsSelectedLine < kLyricsVisibleLines) return 0;
    return std::min(state.lyricsSelectedLine - kLyricsVisibleLines + 1, count - kLyricsVisibleLines);
}

Rect lyricsLineRect(const Rect& content, std::size_t visibleIndex) {
    const float top = content.top + kLyricsLineTop + static_cast<float>(visibleIndex) * kLyricsLineStride;
    return {content.left, top, content.right, top + 48.0f};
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

float playerBarRightClusterWidth(const ShellState& state) {
    return playerBarVideoVisible(state) ? 403.0f : 373.0f;
}

float playerBarCenterX(const ShellState& state) {
    const float width = static_cast<float>(state.windowWidth);
    const float flexibleWidth = (std::max)(0.0f, width - 40.0f - playerBarRightClusterWidth(state));
    return 20.0f + flexibleWidth * (13.0f / 18.0f);
}

float playerBarSeekHalfWidth(const ShellState& state) {
    const float flexibleWidth = (std::max)(0.0f, static_cast<float>(state.windowWidth) - 40.0f - playerBarRightClusterWidth(state));
    const float centerColumnWidth = flexibleWidth * (5.0f / 9.0f);
    const float seekGridWidth = (std::min)(540.0f, centerColumnWidth);
    return (std::max)(0.0f, (seekGridWidth - 92.0f) * 0.5f);
}

Rect playerBarSeekRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    const float halfWidth = playerBarSeekHalfWidth(state);
    return {centerX - halfWidth, top + 61.0f, centerX + halfWidth, top + 77.0f};
}

Rect playerBarToggleRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX - 22.0f, top + 11.0f, centerX + 22.0f, top + 55.0f};
}

Rect playerBarShuffleRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX - 114.0f, top + 16.0f, centerX - 80.0f, top + 50.0f};
}

Rect playerBarPreviousRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX - 66.0f, top + 16.0f, centerX - 32.0f, top + 50.0f};
}

Rect playerBarNextRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX + 32.0f, top + 16.0f, centerX + 66.0f, top + 50.0f};
}

Rect playerBarRepeatRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = playerBarCenterX(state);
    return {centerX + 80.0f, top + 16.0f, centerX + 114.0f, top + 50.0f};
}

float playerBarLeftClusterLimit(const ShellState& state) {
    const float flexibleWidth =
        (std::max)(0.0f, static_cast<float>(state.windowWidth) - 40.0f - playerBarRightClusterWidth(state));
    return (std::min)(352.0f, (std::max)(150.0f, 20.0f + flexibleWidth * (4.0f / 9.0f) - 10.0f));
}

Rect playerBarLikeRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float limit = playerBarLeftClusterLimit(state);
    return {limit - 32.0f, top + 28.0f, limit, top + 60.0f};
}

Rect playerBarTrackRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float limit = playerBarLeftClusterLimit(state);
    return {20.0f, top + 16.0f, (std::max)(92.0f, limit - 40.0f), top + 72.0f};
}

Rect playerBarExpandRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 48.0f, top + 30.0f, w - 20.0f, top + 58.0f};
}

Rect playerBarMiniPlayerRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 77.0f, top + 30.0f, w - 49.0f, top + 58.0f};
}

Rect playerBarVolumeRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 227.0f, top + 28.0f, w - 83.0f, top + 60.0f};
}

Rect playerBarVisualizerRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 261.0f, top + 30.0f, w - 233.0f, top + 58.0f};
}

Rect playerBarQueueRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 291.0f, top + 30.0f, w - 263.0f, top + 58.0f};
}

Rect playerBarLyricsRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 321.0f, top + 30.0f, w - 293.0f, top + 58.0f};
}

Rect playerBarVideoRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 351.0f, top + 30.0f, w - 323.0f, top + 58.0f};
}

Rect playerBarCastRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    const float shift = playerBarVideoVisible(state) ? 30.0f : 0.0f;
    return {w - 351.0f - shift, top + 30.0f, w - 323.0f - shift, top + 58.0f};
}

Rect playerBarSocialRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    const float shift = playerBarVideoVisible(state) ? 30.0f : 0.0f;
    return {w - 381.0f - shift, top + 30.0f, w - 353.0f - shift, top + 58.0f};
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

Rect podcastTabRect(const Rect& content, std::size_t idx) {
    const float top = content.top + 64.0f;
    const float left = content.left + static_cast<float>(idx) * 124.0f;
    return {left, top, left + 116.0f, top + 30.0f};
}

Rect podcastImportOpmlRect(const Rect& content) {
    return {content.right - 224.0f, content.top + 64.0f, content.right - 116.0f, content.top + 94.0f};
}

Rect podcastExportOpmlRect(const Rect& content) {
    return {content.right - 108.0f, content.top + 64.0f, content.right, content.top + 94.0f};
}

Rect podcastQueryRect(const Rect& content) {
    const float top = content.top + 106.0f;
    return {content.left, top, content.right - 216.0f, top + 38.0f};
}

Rect podcastSearchBtnRect(const Rect& content) {
    const float top = content.top + 106.0f;
    return {content.right - 208.0f, top, content.right - 116.0f, top + 38.0f};
}

Rect podcastChartsBtnRect(const Rect& content) {
    const float top = content.top + 106.0f;
    return {content.right - 108.0f, top, content.right, top + 38.0f};
}

const std::vector<ShellState::PodcastShowUiState>& visiblePodcastShows(const ShellState& state) {
    return state.podcastTab == 1 ? state.podcastDiscoverShows : state.podcastShows;
}

Rect podcastShowRowRect(const Rect& content, int idx) {
    const float top = content.top + 158.0f + static_cast<float>(idx) * 80.0f;
    return {content.left, top, content.left + 278.0f, top + 72.0f};
}

Rect podcastShowSubRect(const Rect& row) {
    return {row.right - 84.0f, row.top + 20.0f, row.right - 10.0f, row.top + 50.0f};
}

Rect podcastEpisodesViewport(const ShellState& state, const Rect& content) {
    const float top = content.top + 158.0f;
    const float reserveChapters = state.expandedChaptersEpisodeId.empty() ? 0.0f : 142.0f;
    const float bottom = (std::max)(top + 92.0f, content.bottom - reserveChapters);
    return {content.left + 294.0f, top, content.right, bottom};
}

Rect podcastEpisodeRowRect(const ShellState& state, const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const Rect vp = podcastEpisodesViewport(state, content);
    const float top = vp.top + static_cast<float>(rowIndex) * 102.0f - scrollOffset;
    return {vp.left, top, vp.right - 10.0f, top + 92.0f};
}

Rect podcastEpPlayRect(const Rect& row) {
    return {row.right - 246.0f, row.top + 52.0f, row.right - 188.0f, row.top + 80.0f};
}

Rect podcastEpDownloadRect(const Rect& row) {
    return {row.right - 182.0f, row.top + 52.0f, row.right - 106.0f, row.top + 80.0f};
}

Rect podcastEpPlayedRect(const Rect& row) {
    return {row.right - 100.0f, row.top + 52.0f, row.right - 12.0f, row.top + 80.0f};
}

Rect podcastEpChaptersRect(const Rect& row) {
    return {row.right - 100.0f, row.top + 14.0f, row.right - 12.0f, row.top + 42.0f};
}

Rect podcastChaptersPanelRect(const Rect& content) {
    return {content.left + 294.0f, content.bottom - 134.0f, content.right, content.bottom};
}

Rect podcastChapterRowRect(const Rect& panel, std::size_t idx) {
    const float top = panel.top + 32.0f + static_cast<float>(idx) * 24.0f;
    return {panel.left + 12.0f, top, panel.right - 12.0f, top + 22.0f};
}

Rect socialLeftPanelRect(const Rect& content) {
    const float split = content.left + (content.width() - 18.0f) * 0.48f;
    return {content.left, content.top + 66.0f, split, content.bottom};
}

Rect socialRightPanelRect(const Rect& content) {
    const float split = content.left + (content.width() - 18.0f) * 0.48f;
    return {split + 18.0f, content.top + 66.0f, content.right, content.bottom};
}

Rect jamStartHostBtnRect(const Rect& leftPanel) {
    return {leftPanel.left + 16.0f, leftPanel.top + 56.0f, leftPanel.left + 150.0f, leftPanel.top + 90.0f};
}

Rect jamInviteInputRect(const Rect& leftPanel) {
    return {leftPanel.left + 16.0f, leftPanel.top + 102.0f, leftPanel.right - 116.0f, leftPanel.top + 140.0f};
}

Rect jamJoinBtnRect(const Rect& leftPanel) {
    return {leftPanel.right - 108.0f, leftPanel.top + 102.0f, leftPanel.right - 16.0f, leftPanel.top + 140.0f};
}

Rect jamCopyInviteRect(const Rect& leftPanel) {
    return {leftPanel.left + 16.0f, leftPanel.top + 114.0f, leftPanel.left + 122.0f, leftPanel.top + 144.0f};
}

Rect jamRotateInviteRect(const Rect& leftPanel) {
    return {leftPanel.left + 128.0f, leftPanel.top + 114.0f, leftPanel.left + 216.0f, leftPanel.top + 144.0f};
}

Rect jamGuestsControlRect(const Rect& leftPanel) {
    return {leftPanel.left + 16.0f, leftPanel.top + 152.0f, leftPanel.left + 196.0f, leftPanel.top + 182.0f};
}

Rect jamLeaveBtnRect(const Rect& leftPanel) {
    return {leftPanel.right - 102.0f, leftPanel.top + 152.0f, leftPanel.right - 16.0f, leftPanel.top + 182.0f};
}

Rect jamMemberRowRect(const Rect& leftPanel, int idx) {
    const float top = leftPanel.top + 206.0f + static_cast<float>(idx) * 44.0f;
    return {leftPanel.left + 16.0f, top, leftPanel.right - 16.0f, top + 38.0f};
}

Rect jamMemberKickRect(const Rect& row) {
    return {row.right - 64.0f, row.top + 6.0f, row.right - 8.0f, row.bottom - 6.0f};
}

bool socialCompactRightPanel(const Rect& rightPanel) { return rightPanel.width() < 440.0f; }

Rect blendInviteInputRect(const Rect& rightPanel) {
    if (socialCompactRightPanel(rightPanel))
        return {rightPanel.left + 16.0f, rightPanel.top + 102.0f, rightPanel.right - 116.0f, rightPanel.top + 140.0f};
    return {rightPanel.left + 16.0f, rightPanel.top + 56.0f, rightPanel.right - 224.0f, rightPanel.top + 94.0f};
}

Rect blendCreateBtnRect(const Rect& rightPanel) {
    if (socialCompactRightPanel(rightPanel))
        return {rightPanel.left + 16.0f, rightPanel.top + 56.0f, rightPanel.left + 150.0f, rightPanel.top + 90.0f};
    return {rightPanel.right - 216.0f, rightPanel.top + 56.0f, rightPanel.right - 114.0f, rightPanel.top + 94.0f};
}

Rect blendJoinBtnRect(const Rect& rightPanel) {
    if (socialCompactRightPanel(rightPanel))
        return {rightPanel.right - 108.0f, rightPanel.top + 102.0f, rightPanel.right - 16.0f, rightPanel.top + 140.0f};
    return {rightPanel.right - 106.0f, rightPanel.top + 56.0f, rightPanel.right - 16.0f, rightPanel.top + 94.0f};
}

Rect blendRecordPillRect(const Rect& rightPanel, std::size_t idx) {
    const float yShift = socialCompactRightPanel(rightPanel) ? 44.0f : 0.0f;
    const float left = rightPanel.left + 16.0f + static_cast<float>(idx) * 116.0f;
    return {left, rightPanel.top + 104.0f + yShift, (std::min)(rightPanel.right - 16.0f, left + 110.0f),
            rightPanel.top + 132.0f + yShift};
}

Rect blendPlayMixBtnRect(const Rect& rightPanel) {
    const float yShift = socialCompactRightPanel(rightPanel) ? 44.0f : 0.0f;
    return {rightPanel.right - 248.0f, rightPanel.top + 144.0f + yShift, rightPanel.right - 162.0f, rightPanel.top + 174.0f + yShift};
}

Rect blendRefreshBtnRect(const Rect& rightPanel) {
    const float yShift = socialCompactRightPanel(rightPanel) ? 44.0f : 0.0f;
    return {rightPanel.right - 156.0f, rightPanel.top + 144.0f + yShift, rightPanel.right - 84.0f, rightPanel.top + 174.0f + yShift};
}

Rect blendLeaveBtnRect(const Rect& rightPanel) {
    const float yShift = socialCompactRightPanel(rightPanel) ? 44.0f : 0.0f;
    return {rightPanel.right - 78.0f, rightPanel.top + 144.0f + yShift, rightPanel.right - 16.0f, rightPanel.top + 174.0f + yShift};
}

Rect blendTracksViewport(const Rect& rightPanel) {
    const float yShift = socialCompactRightPanel(rightPanel) ? 44.0f : 0.0f;
    return {rightPanel.left + 16.0f, rightPanel.top + 190.0f + yShift, rightPanel.right - 10.0f, rightPanel.bottom - 14.0f};
}

Rect blendTrackRowRect(const Rect& rightPanel, int rowIndex, float scrollOffset = 0.0f) {
    const Rect vp = blendTracksViewport(rightPanel);
    const float top = vp.top + static_cast<float>(rowIndex) * 58.0f - scrollOffset;
    return {vp.left, top, vp.right - 8.0f, top + 50.0f};
}

const ShellState::BlendRecordUiState* activeBlendRecord(const ShellState& state) {
    if (state.blendRecords.empty()) return nullptr;
    for (const auto& b : state.blendRecords) {
        if (b.id == state.selectedBlendId) return &b;
    }
    return &state.blendRecords.front();
}

Rect queueDrawerPanelRect(const ShellState& state) {
    const float w = static_cast<float>(state.windowWidth);
    const float h = static_cast<float>(state.windowHeight);
    return {(std::max)(kSidebarWidth + 16.0f, w - 404.0f), kTitleBarHeight + 12.0f,
            w - 16.0f, h - kPlayerHeight - 12.0f};
}

Rect queueDrawerCloseRect(const Rect& panel) {
    return {panel.right - 78.0f, panel.top + 14.0f, panel.right - 16.0f, panel.top + 42.0f};
}

Rect queueDrawerAddButtonRect(const Rect& panel) {
    return {panel.right - 88.0f, panel.top + 52.0f, panel.right - 16.0f, panel.top + 78.0f};
}

Rect queueDrawerTabRect(const Rect& panel, std::size_t index) {
    const float left = panel.left + 16.0f + static_cast<float>(index) * 86.0f;
    return {left, panel.top + 52.0f, (std::min)(panel.right - 94.0f, left + 80.0f), panel.top + 78.0f};
}

Rect queueDrawerSmartOrderRect(const Rect& panel) {
    return {panel.left + 16.0f, panel.top + 86.0f, panel.left + 140.0f, panel.top + 114.0f};
}

Rect queueDrawerClearRect(const Rect& panel) {
    return {panel.left + 148.0f, panel.top + 86.0f, panel.left + 236.0f, panel.top + 114.0f};
}

Rect queueDrawerRowRect(const Rect& panel, int rowIndex, float scrollOffset = 0.0f) {
    const float top = panel.top + 124.0f + static_cast<float>(rowIndex) * 62.0f - scrollOffset;
    return {panel.left + 16.0f, top, panel.right - 20.0f, top + 54.0f};
}

Rect queueDrawerRowUpRect(const Rect& row) {
    return {row.right - 102.0f, row.top + 12.0f, row.right - 72.0f, row.bottom - 12.0f};
}

Rect queueDrawerRowDownRect(const Rect& row) {
    return {row.right - 68.0f, row.top + 12.0f, row.right - 38.0f, row.bottom - 12.0f};
}

Rect queueDrawerRowRemoveRect(const Rect& row) {
    return {row.right - 34.0f, row.top + 12.0f, row.right - 8.0f, row.bottom - 12.0f};
}

void paintLikeButton(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, bool inPlayerBar) {
    const float cx = (bounds.left + bounds.right) * 0.5f;
    const float cy = (bounds.top + bounds.bottom) * 0.5f;
    if (s.heartPopTick > 0 && s.heartPopInPlayerBar == inPlayerBar) {
        const float elapsed = static_cast<float>(6 - s.heartPopTick) / 5.0f;
        for (int ring = 0; ring < 3; ++ring) {
            const float start = static_cast<float>(ring) * 0.18f;
            if (elapsed < start) continue;
            const float phase = std::clamp((elapsed - start) / (1.0f - start), 0.0f, 1.0f);
            const float radius = 7.0f + phase * 14.0f;
            const float opacity = 0.32f * (1.0f - phase);
            r.strokeCircle(cx, cy, radius, s.theme.accent.withAlpha(opacity), 1.4f);
        }
    }
    const bool saved = s.playbackIsRadio ? s.radioCurrentFavorite : s.currentTrackLiked;
    paintIcon(r, saved ? ShellIcon::HeartFilled : ShellIcon::Heart, bounds,
              saved ? s.theme.accent : s.theme.fgSecondary, 1.5f, inPlayerBar ? 15.0f : 18.0f);
}

enum class FocusTargetKind {
    Button,
    SearchInput,
    LibraryFilterInput,
    LocalFilesFilterInput,
    LocalFileGroup,
    LocalFileFolder,
    LocalFileTrack,
    RadioSearchInput,
    RadioCustomNameInput,
    RadioCustomUrlInput,
    RadioStation,
    DownloadInput,
    VolumeSlider,
    EqPreamp,
    EqBand,
    AutoEqSearchInput,
    AutoEqResult,
    NowPlayingSeek,
    PlayerSeek,
    SearchResult,
    NewReleaseCard,
    LibraryTrack,
    LikedTrack,
    PlaylistNameInput,
    PlaylistDescriptionInput,
    PlaylistImportInput,
    PlaylistRow,
    PlaylistTrackRow,
    DownloadAction,
    AlbumTrack,
    ProxyHostInput,
    ProxyPortInput,
    ProxyUserInput,
    ProxyPasswordInput,
    ThemePreset,
    ThemeFont,
    ThemeGrain,
    ThemeReduceMotion,
    ThemeSaturationValue,
    ThemeHue,
    LyricsText,
    LyricsLine,
    PodcastQueryInput,
    JamInviteInput,
    BlendInviteInput,
    SmartListNameInput,
    SmartListValueInput,
    StationNameInput,
    StationArtistInput,
    StationTagsInput,
    StationEraFromInput,
    StationEraToInput
};

struct FocusTarget {
    Rect bounds;
    FocusTargetKind kind = FocusTargetKind::Button;
    std::size_t index = 0;
    bool scrollable = false;
};

Rect shellContentRect(const ShellState& state) {
    return {kContentLeft, kTitleBarHeight + 8.0f,
            static_cast<float>(state.windowWidth) - kContentRightInset,
            static_cast<float>(state.windowHeight) - kPlayerHeight - 16.0f};
}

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
        case ScrollSurface::Queue: {
            const Rect panel = queueDrawerPanelRect(state);
            metrics.viewport = {panel.left + 16.0f, panel.top + 124.0f, panel.right - 8.0f, panel.bottom - 12.0f};
            metrics.rowHeight = 54.0f;
            metrics.rowGap = 8.0f;
            metrics.itemCount = static_cast<int>(state.queueRows.size());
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
        case ScrollSurface::Count:
            return metrics;
    }
    const float availableHeight = (std::max)(0.0f, metrics.viewport.height());
    if (metrics.rowHeight > 0.0f && availableHeight > 0.0f) {
        const float stride = metrics.rowHeight + metrics.rowGap;
        const int fullRows = (std::max)(1, static_cast<int>(std::floor(
            (availableHeight + metrics.rowGap) / stride)));
        const float fittedHeight = (std::min)(availableHeight,
            fullRows * metrics.rowHeight + (fullRows - 1) * metrics.rowGap);
        metrics.viewport.bottom = metrics.viewport.top + fittedHeight;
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
        case Route::Artist: return ScrollSurface::Count;
        case Route::TrackInfo: return ScrollSurface::Count;
        case Route::SmartLists: return ScrollSurface::Count;
        case Route::StationMix: return ScrollSurface::Count;
        case Route::Profile: return ScrollSurface::Count;
        case Route::LikedSongs: return ScrollSurface::LikedSongs;
        case Route::Playlists:
            return state.selectedPlaylistId.empty() ? ScrollSurface::Playlists : ScrollSurface::PlaylistTracks;
        case Route::Downloads: return ScrollSurface::Downloads;
        case Route::Settings: return ScrollSurface::Settings;
        case Route::Podcasts: return ScrollSurface::Podcasts;
        case Route::Social: return ScrollSurface::Social;
        default: return ScrollSurface::Count;
    }
}

void setScrollTarget(ShellState& state, ScrollSurface surface, float target) {
    if (surface == ScrollSurface::Count) return;
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    auto& scroll = state.scrolls[scrollIndex(surface)];
    scroll.targetOffset = std::clamp(target, 0.0f, metrics.maxOffset);
}

void setScrollOffset(ShellState& state, ScrollSurface surface, float offset) {
    if (surface == ScrollSurface::Count) return;
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    auto& scroll = state.scrolls[scrollIndex(surface)];
    scroll.offset = std::clamp(offset, 0.0f, metrics.maxOffset);
    scroll.targetOffset = scroll.offset;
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

void paintScrollBar(ot::gfx::Renderer& r, const ShellState& state, ScrollSurface surface) {
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    if (!metrics.scrollable()) return;
    r.fillRect(metrics.track, state.theme.hairlineSubtle, 2.0f);
    const bool dragging = state.scrollThumbDragging && state.scrollDragSurface == surface;
    r.fillRect(metrics.thumb, dragging ? state.theme.accent : state.theme.fgTertiary.withAlpha(0.75f), 3.0f);
}

std::vector<FocusTarget> keyboardFocusTargets(const ShellState& state) {
    std::vector<FocusTarget> targets;
    targets.reserve(32 + state.searchResults.size() + state.downloads.size());
    for (std::size_t i = 0; i < kPrimaryNav.size(); ++i)
        targets.push_back({primaryNavRow(i), FocusTargetKind::Button});
    targets.push_back({moreToggleRow(), FocusTargetKind::Button});
    const float playerTop = static_cast<float>(state.windowHeight) - kPlayerHeight;
    if (state.moreNavExpanded || moreNavActive(navigationContextRoute(state)))
        for (std::size_t i = 0; i < kMoreNav.size(); ++i)
            targets.push_back({moreNavRow(i, playerTop), FocusTargetKind::Button});
    targets.push_back({sidebarSettingsRow(playerTop), FocusTargetKind::Button});
    const float playlistTop = ((state.moreNavExpanded || moreNavActive(navigationContextRoute(state)))
                                   ? moreNavRow(kMoreNav.size() - 1, playerTop).bottom
                                   : moreToggleRow().bottom) + 12.0f;
    const Rect sidebarList{12.0f, sidebarPlaylistHeader(playlistTop).bottom,
                           kSidebarWidth - 12.0f, sidebarSettingsRow(playerTop).top - 10.0f};
    if (playlistTop + 40.0f <= sidebarSettingsRow(playerTop).top && sidebarList.height() > 0.0f) {
        targets.push_back({sidebarLikedRow(sidebarList.top), FocusTargetKind::Button});
        for (std::size_t i = 0; i < state.localPlaylists.size(); ++i) {
            const Rect row = sidebarPlaylistRow(sidebarList.top, i);
            if (row.top >= sidebarList.bottom) break;
            targets.push_back({row, FocusTargetKind::Button});
        }
    }

    const Rect content = shellContentRect(state);
    switch (state.route) {
        case Route::Search: {
            targets.push_back({searchBoxRect(content), FocusTargetKind::SearchInput});
            for (std::size_t p = 0; p < kSearchFilterModes.size(); ++p)
                targets.push_back({searchFilterPillRect(content, p), FocusTargetKind::Button});
            const float offset = state.scrolls[scrollIndex(ScrollSurface::Search)].offset;
            if (state.searchMoodPageActive) {
                targets.push_back({searchMoodBackRect(content), FocusTargetKind::Button});
                if (!state.searchMoodError.empty()) {
                    targets.push_back({searchMoodRetryRect(content, state), FocusTargetKind::Button});
                } else if (!state.searchMoodLoading) {
                    for (std::size_t si = 0; si < state.searchMoodShelves.size(); ++si) {
                        const auto& shelf = state.searchMoodShelves[si];
                        const std::size_t count = homeVisibleCardCount(content, shelf.items.size());
                        for (std::size_t ci = 0; ci < count; ++ci)
                            targets.push_back({searchMoodShelfCardRect(content, si, ci, offset),
                                               FocusTargetKind::Button});
                    }
                }
            } else if (state.query.empty()) {
                if (!state.recentSearches.empty()) {
                    const Rect clear = searchRecentClearRect(content);
                    targets.push_back({{clear.left, clear.top - offset, clear.right, clear.bottom - offset},
                                       FocusTargetKind::Button});
                    const auto chips = searchRecentChipRects(content, state, offset);
                    const std::size_t count = (std::min)(chips.size(), state.recentSearches.size());
                    for (std::size_t i = 0; i < count; ++i) {
                        targets.push_back({searchRecentBodyRect(chips[i]), FocusTargetKind::Button});
                        targets.push_back({searchRecentRemoveRect(chips[i]), FocusTargetKind::Button});
                    }
                }
                if (!state.searchMoodsError.empty()) {
                    const Rect retry = searchMoodRetryRect(content, state);
                    targets.push_back({{retry.left, retry.top - offset, retry.right, retry.bottom - offset},
                                       FocusTargetKind::Button});
                } else if (!state.searchMoodsLoading) {
                    for (std::size_t i = 0; i < state.searchMoods.size(); ++i)
                        targets.push_back({searchMoodTileRect(content, state, i, offset), FocusTargetKind::Button});
                }
            } else if (!state.searchInProgress && !state.searchError.empty()) {
                targets.push_back({searchErrorRetryRect(content), FocusTargetKind::Button});
            } else {
                const auto vis = visibleSearchIndices(state);
                const int visCount = state.searchInProgress ? 0 : static_cast<int>(vis.size());
                for (int rowIndex = 0; rowIndex < visCount; ++rowIndex) {
                    const Rect row = searchResultRowRect(content, rowIndex, offset);
                    if (state.searchResults[vis[static_cast<std::size_t>(rowIndex)]].kind == "album")
                        targets.push_back({row, FocusTargetKind::Button});
                    targets.push_back({searchResultQueueRect(row),
                                       FocusTargetKind::SearchResult, static_cast<std::size_t>(rowIndex)});
                }
                if (!state.searchInProgress && state.searchHasMore) {
                    targets.push_back({searchResultRowRect(content, visCount, offset),
                                       FocusTargetKind::SearchResult, static_cast<std::size_t>(visCount)});
                }
            }
            break;
        }
        case Route::Radio: {
            if (state.radioCustomDialogOpen) {
                const Rect panel = radioCustomPanelRect(content);
                targets.push_back({radioCustomNameRect(panel), FocusTargetKind::RadioCustomNameInput});
                targets.push_back({radioCustomUrlRect(panel), FocusTargetKind::RadioCustomUrlInput});
                targets.push_back({radioCustomCancelRect(panel), FocusTargetKind::Button});
                targets.push_back({radioCustomSaveRect(panel), FocusTargetKind::Button});
            } else {
                targets.push_back({radioStationMixButtonRect(content), FocusTargetKind::Button});
                if (!state.savedStationMixes.empty()) {
                    const int columns = radioStationMixColumnCount(content);
                    const std::size_t pageCount = (state.savedStationMixes.size() + static_cast<std::size_t>(columns) - 1) /
                                                  static_cast<std::size_t>(columns);
                    const std::size_t page = std::min(static_cast<std::size_t>((std::max)(0, state.stationMixCarouselPage)),
                                                      pageCount - 1);
                    const std::size_t start = page * static_cast<std::size_t>(columns);
                    const std::size_t end = (std::min)(state.savedStationMixes.size(), start + static_cast<std::size_t>(columns));
                    for (std::size_t i = start; i < end; ++i) {
                        const Rect card = radioStationMixCardRect(content, i - start);
                        targets.push_back({card, FocusTargetKind::Button});
                        targets.push_back({radioStationMixEditRect(card), FocusTargetKind::Button});
                    }
                    if (pageCount > 1) {
                        targets.push_back({radioStationMixPreviousRect(content), FocusTargetKind::Button});
                        targets.push_back({radioStationMixNextRect(content), FocusTargetKind::Button});
                    }
                }
                targets.push_back({radioSearchRect(state, content), FocusTargetKind::RadioSearchInput});
                targets.push_back({radioSearchButtonRect(state, content), FocusTargetKind::Button});
                targets.push_back({radioCountryRect(state, content), FocusTargetKind::Button});
                targets.push_back({radioCustomButtonRect(state, content), FocusTargetKind::Button});
                if (state.radioCountryMenuOpen) {
                    for (std::size_t i = 0; i < kRadioCountries.size(); ++i)
                        targets.push_back({radioCountryOptionRect(state, content, i), FocusTargetKind::Button, 0, true});
                }
                for (std::size_t i = 0; i < 3; ++i)
                    targets.push_back({radioTabRect(state, content, i), FocusTargetKind::Button});
                for (std::size_t i = 0; i < kRadioGenres.size(); ++i)
                    targets.push_back({radioGenreRect(state, content, i), FocusTargetKind::Button});
                const auto& stations = visibleRadioStations(state);
                const float offset = state.scrolls[scrollIndex(ScrollSurface::Radio)].offset;
                const VisibleRows range = visibleRows(state, ScrollSurface::Radio);
                const int columns = radioColumnCount(content);
                const int firstItem = range.first * columns;
                const int endItem = (std::min)(static_cast<int>(stations.size()), (range.first + range.count) * columns);
                for (int i = firstItem; i < endItem; ++i) {
                    const Rect card = radioStationCardRect(state, content, static_cast<std::size_t>(i), offset);
                    targets.push_back({card, FocusTargetKind::RadioStation, static_cast<std::size_t>(i), true});
                    targets.push_back({radioStationFavoriteRect(card), FocusTargetKind::Button, 0, true});
                }
                if (state.radioTab == RadioTab::Discover && state.radioHasMore && !stations.empty()) {
                    const std::size_t rows = (stations.size() + static_cast<std::size_t>(radioColumnCount(content)) - 1) /
                                             static_cast<std::size_t>(radioColumnCount(content));
                    targets.push_back({radioLoadMoreRect(state, content, rows, offset), FocusTargetKind::Button, 0, true});
                }
            }
            break;
        }
        case Route::Album: {
            targets.push_back({albumBackRect(content), FocusTargetKind::Button});
            targets.push_back({albumQueueRect(content, state.albumIsPlaylist), FocusTargetKind::Button});
            if (state.albumIsPlaylist)
                targets.push_back({albumSpotifyOpenRect(content), FocusTargetKind::Button});
            const float offset = state.scrolls[scrollIndex(ScrollSurface::Album)].offset;
            for (std::size_t i = 0; i < state.albumTracks.size(); ++i)
                targets.push_back({albumTrackRowRect(content, static_cast<int>(i), offset),
                                   FocusTargetKind::AlbumTrack, i});
            break;
        }
        case Route::Library: {
            targets.push_back({libraryImportPlaylistRect(content), FocusTargetKind::Button});
            targets.push_back({libraryNewPlaylistRect(content), FocusTargetKind::Button});
            targets.push_back({libraryFilterRect(content), FocusTargetKind::LibraryFilterInput});
            for (std::size_t tab = 0; tab < kLibraryTabs.size(); ++tab)
                targets.push_back({libraryTabButtonRect(content, tab), FocusTargetKind::Button});
            targets.push_back({libraryViewButtonRect(content), FocusTargetKind::Button});
            targets.push_back({librarySortButtonRect(content), FocusTargetKind::Button});
            if (state.libraryTab == LibraryTab::History) {
                targets.push_back({libraryLastfmImportRect(content), FocusTargetKind::Button});
                targets.push_back({libraryLastfmClearRect(content), FocusTargetKind::Button});
                targets.push_back({libraryListenBrainzImportRect(content), FocusTargetKind::Button});
                targets.push_back({libraryListenBrainzClearRect(content), FocusTargetKind::Button});
                targets.push_back({libraryListenBrainzUsernameRect(content), FocusTargetKind::Button});
                targets.push_back({libraryListenBrainzUsernameImportRect(content), FocusTargetKind::Button});
                targets.push_back({libraryYearReviewRect(content), FocusTargetKind::Button});
                targets.push_back({librarySmartListsRect(content), FocusTargetKind::Button});
                targets.push_back({libraryAnalyseNowRect(content), FocusTargetKind::Button});
            }
            if (state.libraryTab == LibraryTab::Playlists) {
                const auto playlistEntries = libraryPlaylistEntries(state);
                const std::size_t collectionCount = playlistEntries.size();
                const float offset = state.scrolls[scrollIndex(ScrollSurface::Library)].offset;
                if (state.libraryFilter.empty())
                    targets.push_back({librarySmartMixesRect(content), FocusTargetKind::Button});
                for (std::size_t i = 0; i < collectionCount; ++i)
                    targets.push_back({libraryPlaylistCardRect(content, static_cast<int>(i), offset,
                                                               state.smartRuleLists.size(),
                                                               !state.libraryFilter.empty()),
                                       FocusTargetKind::Button});
                if (state.libraryFilter.empty()) {
                    const float ruleTop = libraryRulePlaylistsTop(content, collectionCount, offset);
                    targets.push_back({{content.right - 190.0f, ruleTop, content.right, ruleTop + 24.0f},
                                        FocusTargetKind::Button});
                    for (std::size_t i = 0; i < state.smartRuleLists.size(); ++i)
                        targets.push_back({libraryRulePlaylistRect(content, i, ruleTop), FocusTargetKind::Button});
                }
                break;
            }
            int itemCount = static_cast<int>(libraryHistoryOrder(state).size());
            if (state.libraryTab == LibraryTab::Tracks) {
                itemCount = static_cast<int>(buildLibraryTracks(state).size());
            } else if (state.libraryTab == LibraryTab::Albums) {
                itemCount = static_cast<int>(buildLibraryGroups(state, true).size());
            } else if (state.libraryTab == LibraryTab::Artists) {
                itemCount = static_cast<int>(buildLibraryGroups(state, false).size());
            }
            for (int rowIndex = 0; rowIndex < itemCount; ++rowIndex) {
                targets.push_back({libraryTrackRect(
                                       content, rowIndex, state.scrolls[scrollIndex(ScrollSurface::Library)].offset,
                                       state.libraryViewMode, libraryItemsTop(state.libraryTab)),
                                   FocusTargetKind::LibraryTrack, static_cast<std::size_t>(rowIndex)});
            }
            break;
        }
        case Route::LocalFiles: {
            targets.push_back({localFilesAddFolderRect(content), FocusTargetKind::Button});
            targets.push_back({localFilesRescanRect(content), FocusTargetKind::Button});
            targets.push_back({localFilesFilterRect(content), FocusTargetKind::LocalFilesFilterInput});
            for (std::size_t tab = 0; tab < 4; ++tab)
                targets.push_back({localFilesTabRect(content, tab), FocusTargetKind::Button});
            for (std::size_t i = 0; i < state.localFilesFolders.size() && i < 3; ++i)
                targets.push_back({localFilesFolderChipRect(content, i), FocusTargetKind::Button, i});
            const auto groups = (state.localFilesTab == LocalFilesTab::Albums ||
                                 state.localFilesTab == LocalFilesTab::Artists)
                ? buildLocalFileGroups(state, state.localFilesTab == LocalFilesTab::Albums)
                : std::vector<LocalFileGroupSummary>{};
            const float offset = state.scrolls[scrollIndex(ScrollSurface::LocalFiles)].offset;
            if (!state.localFilesSelectedGroup.empty())
                targets.push_back({{content.left, content.top + 218.0f, content.left + 220.0f,
                                    content.top + 244.0f}, FocusTargetKind::Button});
            else if (!groups.empty()) {
                for (std::size_t i = 0; i < groups.size(); ++i)
                    targets.push_back({localFilesCardRect(content, static_cast<int>(i), offset),
                                       FocusTargetKind::LocalFileGroup, i});
            }
            if (state.localFilesTab == LocalFilesTab::Folders) {
                const auto folders = localFileChildFolders(state);
                for (std::size_t i = 0; i < folders.size(); ++i)
                    targets.push_back({localFilesRowRect(content, static_cast<int>(i), offset),
                                       FocusTargetKind::LocalFileFolder, i});
            }
            const bool showingGroups = (state.localFilesTab == LocalFilesTab::Albums ||
                                         state.localFilesTab == LocalFilesTab::Artists) &&
                                        state.localFilesSelectedGroup.empty();
            const auto tracks = showingGroups ? std::vector<std::size_t>{}
                                               : visibleLocalFileTrackIndices(state);
            const int folderOffset = state.localFilesTab == LocalFilesTab::Folders
                                         ? static_cast<int>(localFileChildFolders(state).size()) : 0;
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                const Rect row = (state.localFilesSelectedGroup.empty() &&
                                  state.localFilesTab != LocalFilesTab::Folders)
                                     ? localFilesCardRect(content, static_cast<int>(i), offset)
                                     : localFilesRowRect(content, folderOffset + static_cast<int>(i), offset);
                targets.push_back({row, FocusTargetKind::LocalFileTrack, folderOffset + i});
            }
            break;
        }
        case Route::YearReview:
            targets.push_back({yearReviewBackRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewPreviousRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewNextRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewLocalExportRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewSpotifyExportRect(content), FocusTargetKind::Button});
            break;
        case Route::Stats:
            for (std::size_t i = 0; i < 3; ++i)
                targets.push_back({listeningStatsRangeRect(content, i), FocusTargetKind::Button, i});
            targets.push_back({listeningStatsYearReviewRect(content), FocusTargetKind::Button});
            targets.push_back({listeningStatsLastfmImportRect(content), FocusTargetKind::Button});
            targets.push_back({listeningStatsLastfmClearRect(content), FocusTargetKind::Button});
            targets.push_back({listeningStatsListenBrainzImportRect(content), FocusTargetKind::Button});
            targets.push_back({listeningStatsListenBrainzClearRect(content), FocusTargetKind::Button});
            break;
        case Route::NewReleases: {
            const float offset = state.scrolls[scrollIndex(ScrollSurface::NewReleases)].offset;
            for (std::size_t i = 0; i < state.newReleases.size(); ++i)
                targets.push_back({newReleaseCardRect(content, i, offset), FocusTargetKind::NewReleaseCard, i});
            break;
        }
        case Route::Artist:
            targets.push_back({artistBackRect(content), FocusTargetKind::Button});
            targets.push_back({artistQueueTopTracksRect(content), FocusTargetKind::Button});
            for (std::size_t index = 0; index < state.artistAlbums.size() && index < 3; ++index)
                if (!state.artistAlbums[index].id.empty())
                    targets.push_back({artistReleaseRect(content, index, false, state.artistAlbums.size()),
                                       FocusTargetKind::Button});
            for (std::size_t index = 0; index < state.artistSingles.size() && index < 3; ++index)
                if (!state.artistSingles[index].id.empty())
                    targets.push_back({artistReleaseRect(content, index, true, state.artistAlbums.size()),
                                       FocusTargetKind::Button});
            for (std::size_t index = 0; index < state.artistSimilar.size() && index < 4; ++index)
                targets.push_back({artistSimilarRect(content, index), FocusTargetKind::Button});
            break;
        case Route::Profile:
            for (std::size_t i = 0; i < state.profilePlaylists.size() && i < 6; ++i)
                targets.push_back({profilePlaylistRect(content, i), FocusTargetKind::Button});
            break;
        case Route::TrackInfo:
            targets.push_back({trackInfoBackRect(content), FocusTargetKind::Button});
            break;
        case Route::SmartLists:
            targets.push_back({smartListsBackRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsStationMixRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsCreateRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsNameRect(content), FocusTargetKind::SmartListNameInput});
            targets.push_back({smartListsImportRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsExportRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsAddGroupRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsAddRuleRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsFieldRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsOperatorRect(content), FocusTargetKind::Button});
            targets.push_back({smartListsValueRect(content), FocusTargetKind::SmartListValueInput});
            targets.push_back({smartListsDeleteRect(content), FocusTargetKind::Button});
            break;
        case Route::StationMix: {
            targets.push_back({stationMixBackRect(content), FocusTargetKind::Button});
            targets.push_back({stationMixNameRect(content), FocusTargetKind::StationNameInput});
            targets.push_back({stationMixArtistRect(content), FocusTargetKind::StationArtistInput});
            targets.push_back({stationMixSearchButtonRect(content), FocusTargetKind::Button});
            targets.push_back({stationMixTagsRect(content), FocusTargetKind::StationTagsInput});
            const auto stationSeeds = stationMixEffectiveSeeds(state);
            for (std::size_t i = 0; i < stationSeeds.size(); ++i)
                targets.push_back({stationMixSeedChipRect(content, i, stationSeeds.size()), FocusTargetKind::Button, i});
            for (std::size_t i = 0; i < stationMixSearchResultCount(state, content); ++i)
                targets.push_back({stationMixSearchResultRect(content, i), FocusTargetKind::Button, i});
            for (std::size_t i = 0; i < kStationMixGenres.size(); ++i)
                targets.push_back({stationMixGenreRect(content, i), FocusTargetKind::Button, i});
            for (std::size_t i = 0; i < kStationMixMoods.size(); ++i)
                targets.push_back({stationMixMoodRect(content, i), FocusTargetKind::Button, i});
            targets.push_back({stationMixEraFromRect(content), FocusTargetKind::StationEraFromInput});
            targets.push_back({stationMixEraToRect(content), FocusTargetKind::StationEraToInput});
            targets.push_back({stationMixSaveRect(content), FocusTargetKind::Button});
            if (!state.stationMixDraft.id.empty())
                targets.push_back({stationMixDeleteRect(content), FocusTargetKind::Button});
            targets.push_back({stationMixGenerateRect(content), FocusTargetKind::Button});
            targets.push_back({stationMixQueueRect(content), FocusTargetKind::Button});
            break;
        }
        case Route::LikedSongs: {
            targets.push_back({likedSongsBackRect(content), FocusTargetKind::Button});
            const auto vis = visibleLikedTrackIndices(state);
            for (std::size_t rowIndex = 0; rowIndex < vis.size(); ++rowIndex) {
                targets.push_back({likedTrackRowRect(
                                       content, static_cast<int>(rowIndex),
                                       state.scrolls[scrollIndex(ScrollSurface::LikedSongs)].offset),
                                   FocusTargetKind::LikedTrack, rowIndex});
            }
            break;
        }
        case Route::Playlists:
            targets.push_back({playlistsBackRect(content), FocusTargetKind::Button});
            if (state.selectedPlaylistId.empty()) {
                targets.push_back({playlistImportUrlRect(content), FocusTargetKind::PlaylistImportInput});
                targets.push_back({playlistImportLinkRect(content), FocusTargetKind::Button});
                targets.push_back({playlistCreateRect(content), FocusTargetKind::Button});
                for (std::size_t rowIndex = 0; rowIndex < state.localPlaylists.size(); ++rowIndex)
                    targets.push_back({playlistListRowRect(
                                           content, static_cast<int>(rowIndex),
                                           state.scrolls[scrollIndex(ScrollSurface::Playlists)].offset),
                                       FocusTargetKind::PlaylistRow, rowIndex});
            } else {
                targets.push_back({playlistNameRect(content), FocusTargetKind::PlaylistNameInput});
                targets.push_back({playlistSaveRect(content), FocusTargetKind::Button});
                targets.push_back({playlistDescriptionRect(content), FocusTargetKind::PlaylistDescriptionInput});
                targets.push_back({playlistDeleteRect(content), FocusTargetKind::Button});
                targets.push_back({playlistAddCurrentRect(content), FocusTargetKind::Button});
                targets.push_back({playlistUndoRect(content), FocusTargetKind::Button});
                targets.push_back({playlistChooseCoverRect(content), FocusTargetKind::Button});
                targets.push_back({playlistRemoveCoverRect(content), FocusTargetKind::Button});
                const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                                   [&](const auto& item) { return item.id == state.selectedPlaylistId; });
                if (playlist != state.localPlaylists.end()) {
                    for (std::size_t rowIndex = 0; rowIndex < playlist->tracks.size(); ++rowIndex)
                        targets.push_back({playlistTrackRowRect(
                                               content, static_cast<int>(rowIndex),
                                               state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)].offset),
                                           FocusTargetKind::PlaylistTrackRow, rowIndex});
                }
            }
            break;
        case Route::Downloads: {
            targets.push_back({youtubeUrlRect(content), FocusTargetKind::DownloadInput});
            targets.push_back({queueVideoButtonRect(content), FocusTargetKind::Button});
            targets.push_back({addDownloadButtonRect(content), FocusTargetKind::Button});
            for (std::size_t rowIndex = 0; rowIndex < state.downloads.size(); ++rowIndex) {
                const auto& row = state.downloads[rowIndex];
                if (row.canCancel || row.canPlay)
                    targets.push_back({downloadActionRect(downloadRowRect(
                                           content, static_cast<int>(rowIndex),
                                           state.scrolls[scrollIndex(ScrollSurface::Downloads)].offset)),
                                       FocusTargetKind::DownloadAction, rowIndex});
            }
            break;
        }
        case Route::Settings: {
            const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::Settings)].offset;
            targets.push_back({settingsMiniPlayerButtonRect(content), FocusTargetKind::Button});
            targets.push_back({settingsSpotifyButtonRect(content), FocusTargetKind::Button});
            if (state.spotifyAccounts.size() > 1)
                targets.push_back({settingsSpotifySwitchButtonRect(content), FocusTargetKind::Button});
            targets.push_back({settingsThemeButtonRect(content), FocusTargetKind::Button});
            targets.push_back({settingsEqualizerButtonRect(content), FocusTargetKind::Button});
            targets.push_back({settingsDownloadsDirectoryButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
            targets.push_back({settingsOutputDeviceButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
            targets.push_back({settingsVolumeSliderRect(content, scrollOffset), FocusTargetKind::VolumeSlider, 0, true});
            targets.push_back({settingsExclusiveButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
            targets.push_back({settingsBitrateButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
            targets.push_back({settingsSponsorButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
            for (std::size_t modeIndex = 0; modeIndex < kProxyModes.size(); ++modeIndex) {
                targets.push_back({settingsProxyModeButtonRect(content, modeIndex, scrollOffset),
                                   FocusTargetKind::Button, 0, true});
            }
            if (isCustomProxyMode(state.proxyMode)) {
                targets.push_back({settingsProxyHostRect(content, scrollOffset), FocusTargetKind::ProxyHostInput, 0, true});
                targets.push_back({settingsProxyPortRect(content, scrollOffset), FocusTargetKind::ProxyPortInput, 0, true});
                targets.push_back({settingsProxyUserRect(content, scrollOffset), FocusTargetKind::ProxyUserInput, 0, true});
                targets.push_back({settingsProxyPasswordRect(content, scrollOffset), FocusTargetKind::ProxyPasswordInput, 0, true});
                if (state.proxyPasswordSaved || !state.proxyPassword.empty()) {
                    targets.push_back({settingsProxyClearPasswordRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
                }
                targets.push_back({settingsProxyApplyButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
                targets.push_back({settingsProxyBypassButtonRect(content, scrollOffset), FocusTargetKind::Button, 0, true});
            }
            targets.push_back({settingsProxyTestButtonRect(content, state, scrollOffset), FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsVoiceBoostTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsTrimSilenceTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsSyncMeteredTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsNewReleasesTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsGenreLookupTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRemoteAdapterButtonRect(content, state, scrollOffset),
                               FocusTargetKind::Button, 0, true});
            for (std::size_t aiIndex = 0; aiIndex < kAiFilterModes.size(); ++aiIndex) {
                targets.push_back({settingsAiFilterButtonRect(content, state, aiIndex, scrollOffset),
                                   FocusTargetKind::Button, 0, true});
            }
            targets.push_back({settingsAiListRefreshButtonRect(content, state, scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsVideoQualityButtonRect(content, state, scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsVideoOfficialTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsRememberVideoTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsLyricsEnabledTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsLyricsRomanizeTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsLyricsDownloadsTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsLyricsSourcesButtonRect(content, state, scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRightToggleRect(content, settingsRemoteEnabledTop(state), scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRemoteShowQrButtonRect(content, state, scrollOffset),
                               FocusTargetKind::Button, 0, true});
            targets.push_back({settingsRemoteNewCodeButtonRect(content, state, scrollOffset),
                               FocusTargetKind::Button, 0, true});
            for (std::size_t idx = 0; idx < state.remotePairedDevices.size(); ++idx) {
                targets.push_back({settingsRemoteDeviceRevokeRect(content, state, idx, scrollOffset),
                                   FocusTargetKind::Button, 0, true});
            }
            targets.push_back({settingsUpdateToggleRect(content, state, scrollOffset), FocusTargetKind::Button, 0, true});
            targets.push_back({settingsUpdateActionRect(content, state, scrollOffset), FocusTargetKind::Button, 0, true});
            if (state.updateAvailable)
                targets.push_back({settingsUpdateSkipRect(content, state, scrollOffset), FocusTargetKind::Button, 0, true});
            break;
        }
        case Route::NowPlaying:
            if (state.playbackActive) {
                if (!state.playbackIsRadio && !state.nowPlayingArtist.empty())
                    targets.push_back({nowPlayingArtistRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingToggleRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingStopRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingLikeRect(content), FocusTargetKind::Button});
                if (!state.playbackIsRadio) {
                    targets.push_back({nowPlayingCreditsRect(content), FocusTargetKind::Button});
                    targets.push_back({nowPlayingVideoToggleRect(content), FocusTargetKind::Button});
                    targets.push_back({nowPlayingVideoWindowRect(content), FocusTargetKind::Button});
                    targets.push_back({nowPlayingVideoPickerRect(content), FocusTargetKind::Button});
                    targets.push_back({nowPlayingLyricsFullscreenRect(content), FocusTargetKind::Button});
                    targets.push_back({nowPlayingLyricsPickerRect(content), FocusTargetKind::Button});
                    targets.push_back({nowPlayingLyricsRomanizeRect(content), FocusTargetKind::Button});
                }
            } else if (state.playbackConnecting) {
                targets.push_back({nowPlayingStopRect(content), FocusTargetKind::Button});
            }
            if (state.playbackActive && state.playbackDurationMs > 0)
                targets.push_back({nowPlayingSeekRect(content), FocusTargetKind::NowPlayingSeek});
            break;
        case Route::Equalizer:
            targets.push_back({settingsEqualizerButtonRect(content), FocusTargetKind::Button});
            targets.push_back({equalizerEnabledButtonRect(content), FocusTargetKind::Button});
            targets.push_back({autoEqSearchRect(content), FocusTargetKind::AutoEqSearchInput});
            if (state.autoEqSearchFocused) {
                for (std::size_t i = 0; i < (std::min<std::size_t>)(3, state.autoEqResults.size()); ++i)
                    targets.push_back({autoEqResultRect(content, i), FocusTargetKind::AutoEqResult, i});
            }
            targets.push_back({equalizerPreampSliderRect(content), FocusTargetKind::EqPreamp});
            for (std::size_t i = 0; i < state.eqGainsDb.size(); ++i)
                targets.push_back({equalizerBandSliderRect(content, i), FocusTargetKind::EqBand, i});
            targets.push_back({equalizerPresetButtonRect(content), FocusTargetKind::Button});
            targets.push_back({equalizerResetButtonRect(content), FocusTargetKind::Button});
            targets.push_back({autoEqImportButtonRect(content), FocusTargetKind::Button});
            if (!state.autoEqActiveProfile.empty())
                targets.push_back({autoEqClearButtonRect(content), FocusTargetKind::Button});
            break;
        case Route::ThemeStudio: {
            const auto options = themePresets(state.theme.light);
            for (std::size_t i = 0; i < options.size(); ++i)
                targets.push_back({themeStudioPresetRect(content, i), FocusTargetKind::ThemePreset, i});
            for (std::size_t i = 0; i < kThemeStudioFonts.size(); ++i)
                targets.push_back({themeStudioFontRect(content, i), FocusTargetKind::ThemeFont, i});
            targets.push_back({themeStudioGrainRect(content), FocusTargetKind::ThemeGrain});
            targets.push_back({themeStudioReduceMotionRect(content), FocusTargetKind::ThemeReduceMotion});
            targets.push_back({themeStudioSvRect(content), FocusTargetKind::ThemeSaturationValue});
            targets.push_back({themeStudioHueRect(content), FocusTargetKind::ThemeHue});
            break;
        }
        case Route::SyncStudio: {
            for (std::size_t step = 0; step < 3; ++step)
                targets.push_back({lyricsStepRect(content, step), FocusTargetKind::Button, step});
            targets.push_back({lyricsTextRect(content), FocusTargetKind::LyricsText});
            targets.push_back({lyricsApplyRect(content), FocusTargetKind::Button});
            targets.push_back({lyricsAddRect(content), FocusTargetKind::Button});
            if (state.lyricsEditor.step() == ot::lyrics::SyncStep::Timestamp ||
                state.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate)
                targets.push_back({lyricsActionRect(content), FocusTargetKind::Button});
            targets.push_back({lyricsAlignClipboardRect(content), FocusTargetKind::Button});
            targets.push_back({lyricsFetchOnlineRect(content), FocusTargetKind::Button});
            targets.push_back({lyricsUndoRect(content), FocusTargetKind::Button});
            targets.push_back({lyricsSaveRect(content), FocusTargetKind::Button});
            const std::size_t first = lyricsFirstVisibleIndex(state);
            const std::size_t end = std::min(first + kLyricsVisibleLines, state.lyricsEditor.lines().size());
            for (std::size_t line = first; line < end; ++line)
                targets.push_back({lyricsLineRect(content, line - first), FocusTargetKind::LyricsLine, line});
            break;
        }
        case Route::Home: {
            const float offset = state.scrolls[scrollIndex(ScrollSurface::Home)].offset;
            targets.push_back({homeHeroActionRect(content, offset), FocusTargetKind::Button});
            const auto shortcuts = homeShortcuts(state);
            for (std::size_t i = 0; i < shortcuts.size(); ++i)
                targets.push_back({homeShortcutRect(content, i, offset), FocusTargetKind::Button});
            if (!state.libraryHistory.empty()) {
                targets.push_back({homeSectionActionRect(content, homeRecentTop(state, content) - offset), FocusTargetKind::Button});
                for (std::size_t i = 0; i < homeVisibleCardCount(content, state.libraryHistory.size()); ++i)
                    targets.push_back({homeHistoryCardRect(state, content, i, offset), FocusTargetKind::Button});
            }
            targets.push_back({homeSectionActionRect(content, homeMadeForYouTop(state, content) - offset), FocusTargetKind::Button});
            targets.push_back({homeCreateBlendCardRect(state, content, offset), FocusTargetKind::Button});
            const std::size_t playlistCards = homePlaylistCardCount(state);
            if (playlistCards > 0) {
                targets.push_back({homeSectionActionRect(content, homeYourPlaylistsTop(state, content) - offset), FocusTargetKind::Button});
                for (std::size_t i = 0; i < homeVisibleCardCount(content, playlistCards); ++i)
                    targets.push_back({homePlaylistCardRect(state, content, i, offset), FocusTargetKind::Button});
            }
            for (std::size_t si = 0; si < state.homeShelves.size(); ++si) {
                const auto& shelf = state.homeShelves[si];
                for (std::size_t ci = 0; ci < homeVisibleCardCount(content, shelf.items.size()); ++ci)
                    targets.push_back({homeShelfCardRect(state, content, si, ci, offset), FocusTargetKind::Button});
            }
            if (isSupportCardVisible(state)) {
                targets.push_back({homeSupportGitHubRect(content, state, offset), FocusTargetKind::Button});
                targets.push_back({homeSupportDismissRect(content, state, offset), FocusTargetKind::Button});
            }
            break;
        }
            break;
        case Route::Podcasts: {
            for (std::size_t t = 0; t < 3; ++t) targets.push_back({podcastTabRect(content, t), FocusTargetKind::Button});
            targets.push_back({podcastQueryRect(content), FocusTargetKind::PodcastQueryInput});
            targets.push_back({podcastSearchBtnRect(content), FocusTargetKind::Button});
            targets.push_back({podcastChartsBtnRect(content), FocusTargetKind::Button});
            targets.push_back({podcastImportOpmlRect(content), FocusTargetKind::Button});
            targets.push_back({podcastExportOpmlRect(content), FocusTargetKind::Button});
            break;
        }
        case Route::Social: {
            const Rect leftPanel = socialLeftPanelRect(content);
            const Rect rightPanel = socialRightPanelRect(content);
            if (!state.jamActive) {
                targets.push_back({jamStartHostBtnRect(leftPanel), FocusTargetKind::Button});
                targets.push_back({jamInviteInputRect(leftPanel), FocusTargetKind::JamInviteInput});
                targets.push_back({jamJoinBtnRect(leftPanel), FocusTargetKind::Button});
            } else {
                targets.push_back({jamCopyInviteRect(leftPanel), FocusTargetKind::Button});
                if (state.jamIsHost) {
                    targets.push_back({jamRotateInviteRect(leftPanel), FocusTargetKind::Button});
                    targets.push_back({jamGuestsControlRect(leftPanel), FocusTargetKind::Button});
                }
                targets.push_back({jamLeaveBtnRect(leftPanel), FocusTargetKind::Button});
            }
            targets.push_back({blendInviteInputRect(rightPanel), FocusTargetKind::BlendInviteInput});
            targets.push_back({blendCreateBtnRect(rightPanel), FocusTargetKind::Button});
            targets.push_back({blendJoinBtnRect(rightPanel), FocusTargetKind::Button});
            break;
        }
    }
    targets.push_back({playerBarShuffleRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarPreviousRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarToggleRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarNextRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarRepeatRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarSocialRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarCastRect(state), FocusTargetKind::Button});
    if (playerBarVideoVisible(state)) targets.push_back({playerBarVideoRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarLyricsRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarQueueRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarVisualizerRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarVolumeRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarMiniPlayerRect(state), FocusTargetKind::Button});
    targets.push_back({playerBarExpandRect(state), FocusTargetKind::Button});
    if (state.playbackActive) {
        targets.push_back({playerBarLikeRect(state), FocusTargetKind::Button});
    }
    if (state.playbackActive && state.playbackDurationMs > 0)
        targets.push_back({playerBarSeekRect(state), FocusTargetKind::PlayerSeek});
    return targets;
}

void revealFocusedScrollRow(ShellState& state, const FocusTarget& target) {
    if (state.route == Route::Settings && target.scrollable) {
        const ScrollMetrics metrics = scrollMetrics(state, ScrollSurface::Settings);
        const auto& scroll = state.scrolls[scrollIndex(ScrollSurface::Settings)];
        const float topInContent = target.bounds.top + scroll.offset - metrics.viewport.top;
        const float height = target.bounds.height();
        const float topAtTarget = metrics.viewport.top + topInContent - scroll.targetOffset;
        const float bottomAtTarget = topAtTarget + height;
        float targetOffset = scroll.targetOffset;
        if (topAtTarget < metrics.viewport.top + 24.0f) targetOffset = topInContent - 24.0f;
        else if (bottomAtTarget > metrics.viewport.bottom - 24.0f)
            targetOffset = topInContent + height - metrics.viewport.height() + 24.0f;
        if (targetOffset < 24.0f) targetOffset = 0.0f;
        else if (metrics.maxOffset - targetOffset < 24.0f) targetOffset = metrics.maxOffset;
        if (std::abs(targetOffset - scroll.targetOffset) > 0.5f)
            setScrollTarget(state, ScrollSurface::Settings, targetOffset);
        return;
    }
    ScrollSurface surface = ScrollSurface::Count;
    switch (target.kind) {
        case FocusTargetKind::SearchResult: surface = ScrollSurface::Search; break;
        case FocusTargetKind::NewReleaseCard: surface = ScrollSurface::NewReleases; break;
        case FocusTargetKind::AlbumTrack: surface = ScrollSurface::Album; break;
        case FocusTargetKind::LibraryTrack: surface = ScrollSurface::Library; break;
        case FocusTargetKind::LocalFileGroup:
        case FocusTargetKind::LocalFileFolder:
        case FocusTargetKind::LocalFileTrack: surface = ScrollSurface::LocalFiles; break;
        case FocusTargetKind::RadioStation: surface = ScrollSurface::Radio; break;
        case FocusTargetKind::LikedTrack: surface = ScrollSurface::LikedSongs; break;
        case FocusTargetKind::PlaylistRow: surface = ScrollSurface::Playlists; break;
        case FocusTargetKind::PlaylistTrackRow: surface = ScrollSurface::PlaylistTracks; break;
        case FocusTargetKind::DownloadAction: surface = ScrollSurface::Downloads; break;
        default: return;
    }
    const ScrollMetrics metrics = scrollMetrics(state, surface);
    const float stride = metrics.rowHeight + metrics.rowGap;
    const std::size_t rowIndex = surface == ScrollSurface::Library && state.libraryViewMode == LibraryViewMode::Grid
                                     ? target.index / 3
                                 : surface == ScrollSurface::LocalFiles &&
                                           target.kind == FocusTargetKind::LocalFileGroup
                                     ? target.index / 3
                                 : surface == ScrollSurface::NewReleases
                                     ? target.index / static_cast<std::size_t>(newReleaseColumnCount(shellContentRect(state)))
                                 : surface == ScrollSurface::Radio
                                     ? target.index / static_cast<std::size_t>(radioColumnCount(shellContentRect(state)))
                                     : target.index;
    const float rowTopInContent = static_cast<float>(rowIndex) * stride;
    const auto& scroll = state.scrolls[scrollIndex(surface)];
    const float rowTop = metrics.viewport.top + rowTopInContent - scroll.targetOffset;
    const float rowBottom = rowTop + metrics.rowHeight;
    float targetOffset = scroll.targetOffset;
    if (rowTop < metrics.viewport.top) targetOffset = rowTopInContent;
    else if (rowBottom > metrics.viewport.bottom)
        targetOffset = rowTopInContent + metrics.rowHeight - metrics.viewport.height();
    if (std::abs(targetOffset - scroll.targetOffset) > 0.5f) setScrollTarget(state, surface, targetOffset);
}

void applyKeyboardFocus(ShellState& state, const std::vector<FocusTarget>& targets, int index) {
    if (index < 0 || index >= static_cast<int>(targets.size())) {
        state.keyboardFocusActive = false;
        state.keyboardFocusIndex = -1;
        state.searchFocused = false;
        state.libraryFilterFocused = false;
        state.localFilesFilterFocused = false;
        state.radioSearchFocused = false;
        state.radioCustomNameFocused = false;
        state.radioCustomUrlFocused = false;
        state.youtubeUrlFocused = false;
        state.autoEqSearchFocused = false;
        state.playlistNameFocused = false;
        state.playlistDescriptionFocused = false;
        state.listenBrainzUsernameFocused = false;
        state.podcastQueryFocused = false;
        state.jamInviteFocused = false;
        state.blendInviteFocused = false;
        state.smartListNameFocused = false;
        state.smartListValueFocused = false;
        state.stationMixNameFocused = false;
        state.stationMixArtistFocused = false;
        state.stationMixTagsFocused = false;
        state.stationMixEraFromFocused = false;
        state.stationMixEraToFocused = false;
        clearProxyInputFocus(state, true);
        return;
    }
    state.keyboardFocusActive = true;
    state.keyboardFocusIndex = index;
    const FocusTarget& target = targets[static_cast<std::size_t>(index)];
    revealFocusedScrollRow(state, target);
    const FocusTargetKind kind = target.kind;
    state.searchFocused = kind == FocusTargetKind::SearchInput;
    state.libraryFilterFocused = kind == FocusTargetKind::LibraryFilterInput;
    state.localFilesFilterFocused = kind == FocusTargetKind::LocalFilesFilterInput;
    state.radioSearchFocused = kind == FocusTargetKind::RadioSearchInput;
    state.radioCustomNameFocused = kind == FocusTargetKind::RadioCustomNameInput;
    state.radioCustomUrlFocused = kind == FocusTargetKind::RadioCustomUrlInput;
    state.youtubeUrlFocused = kind == FocusTargetKind::DownloadInput;
    state.autoEqSearchFocused = kind == FocusTargetKind::AutoEqSearchInput || kind == FocusTargetKind::AutoEqResult;
    state.playlistNameFocused = kind == FocusTargetKind::PlaylistNameInput;
    state.playlistDescriptionFocused = kind == FocusTargetKind::PlaylistDescriptionInput;
    state.playlistImportUrlFocused = kind == FocusTargetKind::PlaylistImportInput;
    state.listenBrainzUsernameFocused = false;
    state.podcastQueryFocused = kind == FocusTargetKind::PodcastQueryInput;
    state.jamInviteFocused = kind == FocusTargetKind::JamInviteInput;
    state.blendInviteFocused = kind == FocusTargetKind::BlendInviteInput;
    state.smartListNameFocused = kind == FocusTargetKind::SmartListNameInput;
    state.smartListValueFocused = kind == FocusTargetKind::SmartListValueInput;
    state.stationMixNameFocused = kind == FocusTargetKind::StationNameInput;
    state.stationMixArtistFocused = kind == FocusTargetKind::StationArtistInput;
    state.stationMixTagsFocused = kind == FocusTargetKind::StationTagsInput;
    state.stationMixEraFromFocused = kind == FocusTargetKind::StationEraFromInput;
    state.stationMixEraToFocused = kind == FocusTargetKind::StationEraToInput;
    const bool isProxyInput = kind == FocusTargetKind::ProxyHostInput || kind == FocusTargetKind::ProxyPortInput ||
                              kind == FocusTargetKind::ProxyUserInput || kind == FocusTargetKind::ProxyPasswordInput;
    if (!isProxyInput) {
        clearProxyInputFocus(state, true);
    } else {
        state.proxyHostFocused = kind == FocusTargetKind::ProxyHostInput;
        state.proxyPortFocused = kind == FocusTargetKind::ProxyPortInput;
        state.proxyUserFocused = kind == FocusTargetKind::ProxyUserInput;
        state.proxyPasswordFocused = kind == FocusTargetKind::ProxyPasswordInput;
    }
    if (kind != FocusTargetKind::NowPlayingSeek && kind != FocusTargetKind::PlayerSeek) {
        state.seekFocused = false;
        state.seekFocusedInPlayerBar = false;
    }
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
    const Rect rail{track.left, centerY - 2.0f, track.right, centerY + 2.0f};
    r.fillRect(rail, state.theme.hairlineDefault, 2.0f);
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
                   state.theme.fgTertiary.withAlpha(0.30f), 2.0f);
    r.fillRect({track.left, rail.top, track.left + track.width() * progress, rail.bottom}, state.theme.accent, 2.0f);

    for (const auto& chapter : state.playbackChapters) {
        if (chapter.startMs <= 0 || chapter.startMs >= state.playbackDurationMs) continue;
        const float ratio = static_cast<float>(chapter.startMs) / static_cast<float>(state.playbackDurationMs);
        const float x = track.left + track.width() * ratio;
        r.fillRect({x - 0.75f, centerY - 6.0f, x + 0.75f, centerY + 6.0f}, state.theme.bgBase);
    }

    if (state.playbackActive && state.playbackDurationMs > 0) {
        const float knobX = track.left + track.width() * progress;
        const bool focused = state.seekFocused && state.seekFocusedInPlayerBar == playerBar;
        if (focused) r.fillCircle(knobX, centerY, 7.0f, state.theme.accent.withAlpha(0.35f));
        r.fillCircle(knobX, centerY, focused ? 4.5f : 3.0f,
                     focused ? state.theme.accent : state.theme.fgSecondary);
    }

    if (!state.seekHoverActive || state.seekHoverInPlayerBar != playerBar) return;
    std::wstring tooltip = formatPlaybackTime(state.seekPreviewMs);
    if (!state.seekHoverChapter.empty()) tooltip += L"  ·  " + state.seekHoverChapter;
    const float tooltipWidth = (std::min)(240.0f, track.width());
    const float tooltipLeft = std::clamp(state.seekHoverX - tooltipWidth * 0.5f, track.left,
                                         track.right - tooltipWidth);
    const Rect pill{tooltipLeft, track.top - 39.0f, tooltipLeft + tooltipWidth, track.top - 8.0f};
    r.fillRect(pill, state.theme.bgElevated, 7.0f);
    r.strokeRect(pill, state.theme.hairlineDefault, 1.0f, 7.0f);
    r.drawText(tooltip, {pill.left + 8.0f, pill.top + 6.0f, pill.right - 8.0f, pill.bottom - 4.0f}, 10.5f,
               state.theme.fgPrimary, TextAlign::Center);
}

std::wstring formatDb(float value) {
    const int halfSteps = static_cast<int>(std::lround(value * 2.0f));
    const int absolute = std::abs(halfSteps);
    std::wstring result = halfSteps > 0 ? L"+" : halfSteps < 0 ? L"-" : L"";
    result += std::to_wstring(absolute / 2);
    if (absolute % 2 != 0) result += L".5";
    return result + L" dB";
}

void paintNowPlaying(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Now Playing", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);

    if (!s.playbackError.empty())
        r.drawText(s.playbackError, {content.left, content.top + 82.0f, content.right, content.top + 116.0f},
                   12.0f, s.theme.statusError, TextAlign::Left, false, true);

    if (!s.playbackActive && !s.playbackConnecting) {
        const Rect empty{content.left, content.top + 142.0f, content.right, content.top + 280.0f};
        paintSurfaceCard(r, s, empty, 12.0f);
        r.drawText(L"Nothing playing", {empty.left + 20.0f, empty.top + 28.0f, empty.right - 20.0f,
                                           empty.top + 58.0f},
                   17.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Play a track from Library, Local Files, or Downloads to start listening.",
                   {empty.left + 20.0f, empty.top + 66.0f, empty.right - 20.0f, empty.top + 94.0f}, 13.0f,
                   s.theme.fgSecondary);
        return;
    }
    if (s.playbackConnecting) {
        const Rect card{content.left, content.top + 142.0f, content.right, content.top + 280.0f};
        paintSurfaceCard(r, s, card, 12.0f);
        r.drawText(s.playbackIsRadio ? L"CONNECTING TO LIVE RADIO" : L"LOADING AUDIO STREAM",
                   {card.left + 20.0f, card.top + 23.0f, card.right - 20.0f, card.top + 43.0f}, 9.5f,
                   s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(s.nowPlayingTitle.empty() ? (s.playbackIsRadio ? L"Opening station\u2026" : L"Preparing track\u2026")
                                             : s.nowPlayingTitle,
                   {card.left + 20.0f, card.top + 51.0f, card.right - 274.0f, card.top + 81.0f}, 18.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(s.playbackIsRadio
                       ? L"The stream is opening. You can cancel the connection at any time."
                       : L"Resolving and buffering the track stream. You can cancel at any time.",
                   {card.left + 20.0f, card.top + 88.0f, card.right - 274.0f, card.top + 112.0f}, 12.0f,
                   s.theme.fgSecondary);
        const float phase = s.reduceMotion ? 0.5f
                                           : 0.5f + 0.5f * std::sin(static_cast<float>(s.animationTimeMs) * 0.006f);
        const float cx = card.right - 220.0f;
        const float cy = card.top + 69.0f;
        r.strokeCircle(cx, cy, 16.0f + phase * 4.0f, s.theme.accent.withAlpha(0.18f + phase * 0.18f), 2.0f);
        r.fillCircle(cx, cy, 5.0f + phase * 1.5f, s.theme.accent);
        const Rect cancel = nowPlayingStopRect(content);
        paintControlSurface(r, s, cancel, 8.0f, false, false, false);
        paintButtonLabel(r, L"Cancel", cancel, 12.0f, s.theme.fgSecondary, true);
        return;
    }

    const Rect backdrop{content.left, content.top + 78.0f, content.right, content.top + 250.0f};
    r.fillVerticalGradient(backdrop, mixColor(s.theme.bgRaised, s.theme.bgSunken, 0.55f), s.theme.bgSunken, 14.0f);
    const Color accent = s.coverAccentAvailable ? s.coverAccent : s.theme.accent;
    r.pushClip(backdrop);
    for (const CoverBackdropPoint& point : coverBackdropPoints(backdrop, s.reduceMotion ? 0 : s.coverBackdropTimeMs))
        r.fillCircle(point.x, point.y, point.radius, accent.withAlpha(point.opacity));
    r.drawEmbeddedTiledImage(L"textures/noise-tile.png", backdrop, 0.035f);
    r.popClip();
    r.fillRect({backdrop.left + 12.0f, backdrop.top, backdrop.right - 12.0f, backdrop.top + 1.0f},
               s.theme.surfaceTopHighlight);

    r.drawText(s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle,
               {content.left + 16.0f, content.top + 96.0f, content.right - 178.0f, content.top + 132.0f},
               20.0f, s.theme.fgPrimary, TextAlign::Left, true);
    if (s.playbackIsRadio)
        r.drawText(L"LIVE RADIO",
                   {content.left + 16.0f, content.top + 80.0f, content.right - 178.0f, content.top + 94.0f},
                   9.0f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
    if (!s.nowPlayingArtist.empty())
        r.drawText(s.nowPlayingArtist, nowPlayingArtistRect(content), 13.0f, s.theme.accent);
    if (!s.nowPlayingAlbum.empty())
        r.drawText(s.nowPlayingAlbum,
                   {content.left + 16.0f, content.top + 156.0f, content.right - 178.0f, content.top + 174.0f},
                   11.0f, s.theme.fgTertiary);
    paintCoverArt(r, s, nowPlayingCoverRect(content), s.nowPlayingCoverSource, 12.0f);

    const Rect toggle = nowPlayingToggleRect(content);
    paintControlSurface(r, s, toggle, 8.0f, false, true, false);
    r.drawText(s.playbackPlaying ? L"Pause" : L"Play",
               {toggle.left + 6.0f, toggle.top + 14.0f, toggle.right - 6.0f, toggle.bottom - 8.0f}, 13.0f,
               s.theme.onAccent, TextAlign::Center, true);
    const Rect stop = nowPlayingStopRect(content);
    paintControlSurface(r, s, stop, 8.0f, false, false, false);
    r.drawText(L"Stop", {stop.left + 6.0f, stop.top + 14.0f, stop.right - 6.0f, stop.bottom - 8.0f}, 13.0f,
               s.theme.fgSecondary, TextAlign::Center, true);
    paintLikeButton(r, s, nowPlayingLikeRect(content), false);
    if (s.playbackIsRadio) {
        const Rect live = nowPlayingSeekRect(content);
        r.fillRect({live.left, live.top + 7.0f, live.right, live.bottom - 7.0f}, s.theme.hairlineDefault, 2.0f);
        const float phase = s.reduceMotion ? 0.5f
                                           : 0.5f + 0.5f * std::sin(static_cast<float>(s.animationTimeMs) * 0.004f);
        const float liveX = live.left + 12.0f + std::fmod(static_cast<float>(s.animationTimeMs) * 0.08f,
                                                          (std::max)(1.0f, live.width() - 24.0f));
        r.fillCircle(liveX, (live.top + live.bottom) * 0.5f, 4.0f + phase * 1.5f,
                     s.theme.accent.withAlpha(0.56f + phase * 0.40f));
        r.drawText(L"LIVE", {live.left, live.bottom + 8.0f, live.left + 100.0f, live.bottom + 30.0f}, 10.0f,
                   s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(s.radioCurrentFavorite ? L"SAVED TO RADIO FAVORITES" : L"SAVE TO RADIO FAVORITES",
                   {content.left + 344.0f, content.top + 186.0f, content.left + 634.0f, content.top + 208.0f},
                   9.0f, s.radioCurrentFavorite ? s.theme.accent : s.theme.fgTertiary,
                   TextAlign::Center, true, false, TextFont::Monospace);
        return;
    }
    const Rect queueBtn = nowPlayingQueueRect(content);
    paintControlSurface(r, s, queueBtn, 8.0f, s.queueDrawerOpen, false, false);
    r.drawText(L"Queue \u00B7 " + std::to_wstring(s.queueRows.size()),
               {queueBtn.left + 4.0f, queueBtn.top + 14.0f, queueBtn.right - 4.0f, queueBtn.bottom - 8.0f}, 12.5f,
               s.queueDrawerOpen ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect creditsBtn = nowPlayingCreditsRect(content);
    paintControlSurface(r, s, creditsBtn, 8.0f, false, false, false);
    paintButtonLabel(r, L"Credits & facts", creditsBtn, 11.5f, s.theme.fgSecondary, true);

    const Rect seek = nowPlayingSeekRect(content);
    paintWaveSeekBar(r, s, seek, false);
    const std::wstring elapsed = formatPlaybackTime(s.playbackPositionMs);
    const std::wstring duration = s.playbackDurationMs > 0 ? formatPlaybackTime(s.playbackDurationMs) : L"--:--";
    r.drawText(elapsed, {seek.left, seek.bottom + 8.0f, seek.left + 100.0f, seek.bottom + 30.0f}, 11.0f,
               s.theme.fgTertiary);
    r.drawText(duration, {seek.right - 100.0f, seek.bottom + 8.0f, seek.right, seek.bottom + 30.0f}, 11.0f,
               s.theme.fgTertiary, TextAlign::Right);

    const Rect vBtn = nowPlayingVideoToggleRect(content);
    paintControlSurface(r, s, vBtn, 8.0f, false, s.videoModeActive, false);
    r.drawText(s.videoModeActive ? L"Video: On" : L"Video mode",
               {vBtn.left + 4.0f, vBtn.top + 9.0f, vBtn.right - 4.0f, vBtn.bottom - 6.0f}, 12.0f,
               s.videoModeActive ? s.theme.onAccent : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect popBtn = nowPlayingVideoWindowRect(content);
    paintControlSurface(r, s, popBtn, 8.0f, s.videoWindowOpen, false, false);
    r.drawText(s.videoWindowOpen ? L"Close window" : L"Pop-out video",
               {popBtn.left + 4.0f, popBtn.top + 9.0f, popBtn.right - 4.0f, popBtn.bottom - 6.0f}, 12.0f,
               s.videoWindowOpen ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect pickBtn = nowPlayingVideoPickerRect(content);
    paintControlSurface(r, s, pickBtn, 8.0f, false, false, false);
    r.drawText(L"Video match...",
               {pickBtn.left + 4.0f, pickBtn.top + 9.0f, pickBtn.right - 4.0f, pickBtn.bottom - 6.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect fsBtn = nowPlayingLyricsFullscreenRect(content);
    paintControlSurface(r, s, fsBtn, 8.0f, s.lyricsFullscreenOpen, false, false);
    r.drawText(L"Lyrics", {fsBtn.left + 4.0f, fsBtn.top + 9.0f, fsBtn.right - 4.0f, fsBtn.bottom - 6.0f},
               12.0f, s.lyricsFullscreenOpen ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect lPickBtn = nowPlayingLyricsPickerRect(content);
    paintControlSurface(r, s, lPickBtn, 8.0f, false, false, false);
    r.drawText(L"Wrong lyrics?", {lPickBtn.left + 4.0f, lPickBtn.top + 9.0f, lPickBtn.right - 4.0f, lPickBtn.bottom - 6.0f},
               11.0f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect romBtn = nowPlayingLyricsRomanizeRect(content);
    paintControlSurface(r, s, romBtn, 8.0f, s.lyricsRomanize, false, false);
    r.drawText(L"Rom", {romBtn.left + 4.0f, romBtn.top + 9.0f, romBtn.right - 4.0f, romBtn.bottom - 6.0f},
               11.5f, s.lyricsRomanize ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    if (content.width() >= 440.0f) {
        const Rect minusBtn = nowPlayingLyricsMinusRect(content);
        paintControlSurface(r, s, minusBtn, 7.0f, false, false, false);
        r.drawText(L"-0.25", {minusBtn.left + 2.0f, minusBtn.top + 9.0f, minusBtn.right - 2.0f, minusBtn.bottom - 6.0f},
                   10.5f, s.theme.fgSecondary, TextAlign::Center, true, false, TextFont::Monospace);

        const Rect offBtn = nowPlayingLyricsOffsetRect(content);
        r.fillRect(offBtn, s.lyricsOffsetMs != 0 ? s.theme.accentSubtle : s.theme.bgOverlay, 7.0f);
        r.drawText(formatLyricsOffsetShort(s.lyricsOffsetMs),
                   {offBtn.left + 2.0f, offBtn.top + 9.0f, offBtn.right - 2.0f, offBtn.bottom - 6.0f},
                   10.0f, s.lyricsOffsetMs != 0 ? s.theme.accent : s.theme.fgTertiary, TextAlign::Center, true, false,
                   TextFont::Monospace);

        const Rect plusBtn = nowPlayingLyricsPlusRect(content);
        paintControlSurface(r, s, plusBtn, 7.0f, false, false, false);
        r.drawText(L"+0.25", {plusBtn.left + 2.0f, plusBtn.top + 9.0f, plusBtn.right - 2.0f, plusBtn.bottom - 6.0f},
                   10.5f, s.theme.fgSecondary, TextAlign::Center, true, false, TextFont::Monospace);
    }

    const int64_t adjLyricsPosMs = s.playbackPositionMs - static_cast<int64_t>(s.lyricsOffsetMs);
    if (s.videoModeActive && !s.videoWindowOpen) {
        const Rect stage = nowPlayingVideoStageRect(content);
        if (stage.height() >= 100.0f) {
            r.fillRect(stage, Color{0.03f, 0.03f, 0.04f, 1.0f}, 12.0f);
            if (s.videoBitmap) {
                r.drawBitmapRect(s.videoBitmap, stage, s.videoBitmapSrc, true, 1.0f, 12.0f);
            } else {
                const std::wstring msg = s.videoStatusText.empty()
                                             ? (s.videoLoading ? L"Preparing video stream..." : L"Cover only (no video)")
                                             : s.videoStatusText;
                r.drawText(msg, {stage.left + 20.0f, stage.top + stage.height() * 0.44f, stage.right - 20.0f, stage.bottom - 12.0f},
                           13.0f, s.theme.fgSecondary, TextAlign::Center, false, true);
            }
            if (s.videoUsingOfficial || s.videoSoftwareFallback) {
                const wchar_t* tag = s.videoUsingOfficial
                                         ? (s.videoSoftwareFallback ? L"OFFICIAL \u2022 SW" : L"OFFICIAL")
                                         : L"SW";
                const Rect pill{stage.left + 12.0f, stage.top + 10.0f, stage.left + 132.0f, stage.top + 32.0f};
                r.fillRect(pill, Color{0.05f, 0.05f, 0.07f, 0.78f}, 6.0f);
                r.drawText(tag, {pill.left + 4.0f, pill.top + 4.0f, pill.right - 4.0f, pill.bottom - 3.0f}, 10.0f,
                           s.theme.fgPrimary, TextAlign::Center, true, false, TextFont::Monospace);
            }
            if (s.lyricsEnabled && !s.lyricsNoneChosen && s.activeRichLyrics.synced && !s.activeRichLyrics.lines.empty()) {
                const int activeIdx = ot::lyrics::activeRichLineIndex(s.activeRichLyrics, adjLyricsPosMs);
                if (activeIdx >= 0 && static_cast<std::size_t>(activeIdx) < s.activeRichLyrics.lines.size()) {
                    const Rect caption{stage.left + 24.0f, stage.bottom - 52.0f, stage.right - 24.0f, stage.bottom - 10.0f};
                    r.fillRect(caption, Color{0.04f, 0.04f, 0.06f, 0.80f}, 8.0f);
                    paintRichLyricLine(r, {caption.left + 10.0f, caption.top + 4.0f, caption.right - 10.0f, caption.bottom - 2.0f},
                                       s.activeRichLyrics, static_cast<std::size_t>(activeIdx), adjLyricsPosMs,
                                       s.lyricsRomanize, !s.reduceMotion, s.theme, 15.0f, true);
                }
            }
            r.strokeRect(stage, s.theme.hairlineSubtle, 1.0f, 12.0f);
        }
    } else if (s.lyricsEnabled) {
        const Rect stage = nowPlayingVideoStageRect(content);
        if (stage.height() >= 100.0f) {
            paintSurfaceCard(r, s, stage, 12.0f);
            const std::wstring srcBadge = lyricsSourceUpperBadge(s.activeRichLyrics.source);
            const Rect pill{stage.left + 16.0f, stage.top + 12.0f, stage.left + 148.0f, stage.top + 32.0f};
            r.fillRect(pill, s.theme.bgElevated, 6.0f);
            r.drawText(srcBadge, {pill.left + 4.0f, pill.top + 4.0f, pill.right - 4.0f, pill.bottom - 3.0f}, 9.5f,
                       s.theme.fgTertiary, TextAlign::Center, true, false, TextFont::Monospace);
            const std::string scriptName =
                ot::lyrics::scriptDisplayLabel(s.lyricsDetectedScript, s.activeRichLyrics.language);
            if (!scriptName.empty()) {
                std::wstring scriptW = ot::core::toWide(scriptName);
                std::transform(scriptW.begin(), scriptW.end(), scriptW.begin(),
                               [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
                const Rect sPill{pill.right + 8.0f, stage.top + 12.0f, pill.right + 120.0f, stage.top + 32.0f};
                r.fillRect(sPill, s.theme.accent.withAlpha(0.16f), 6.0f);
                r.drawText(scriptW, {sPill.left + 4.0f, sPill.top + 4.0f, sPill.right - 4.0f, sPill.bottom - 3.0f},
                           9.5f, s.theme.accent, TextAlign::Center, true, false, TextFont::Monospace);
            }
            if (s.lyricsLoading) {
                r.drawText(L"Fetching synced lyrics...",
                           {stage.left + 20.0f, stage.top + stage.height() * 0.48f, stage.right - 20.0f, stage.bottom - 12.0f},
                           13.5f, s.theme.fgSecondary, TextAlign::Center);
            } else if (s.lyricsNoneChosen) {
                r.drawText(L"Lyrics hidden for this track. Click Wrong lyrics? to choose one.",
                           {stage.left + 20.0f, stage.top + stage.height() * 0.48f, stage.right - 20.0f, stage.bottom - 12.0f},
                           13.0f, s.theme.fgTertiary, TextAlign::Center);
            } else if (s.activeRichLyrics.instrumental) {
                r.drawText(L"\u266A   Instrumental track   \u266A",
                           {stage.left + 20.0f, stage.top + stage.height() * 0.48f, stage.right - 20.0f, stage.bottom - 12.0f},
                           16.0f, s.theme.fgSecondary, TextAlign::Center, true);
            } else if (s.activeRichLyrics.lines.empty()) {
                r.drawText(L"No synced lyrics yet. Try Wrong lyrics? or Sync Studio.",
                           {stage.left + 20.0f, stage.top + stage.height() * 0.48f, stage.right - 20.0f, stage.bottom - 12.0f},
                           13.0f, s.theme.fgTertiary, TextAlign::Center);
            } else {
                const int activeIdx = s.activeRichLyrics.synced
                                          ? ot::lyrics::activeRichLineIndex(s.activeRichLyrics, adjLyricsPosMs)
                                          : -1;
                constexpr std::size_t kInlineSlots = 5;
                const std::size_t count = s.activeRichLyrics.lines.size();
                const std::size_t center = activeIdx >= 0 ? static_cast<std::size_t>(activeIdx) : 0;
                const std::size_t first = count <= kInlineSlots ? 0
                                                                : (std::min)(center > 2 ? center - 2 : 0, count - kInlineSlots);
                const std::size_t shown = (std::min)(kInlineSlots, count - first);
                for (std::size_t slot = 0; slot < shown; ++slot) {
                    const std::size_t lineIdx = first + slot;
                    const Rect row = nowPlayingInlineLyricsLineRect(stage, slot, shown);
                    const bool isActive = activeIdx >= 0 && lineIdx == static_cast<std::size_t>(activeIdx);
                    paintRichLyricLine(r, row, s.activeRichLyrics, lineIdx, adjLyricsPosMs, s.lyricsRomanize,
                                       !s.reduceMotion, s.theme, 16.5f, isActive);
                }
            }
        }
    }
}

void paintSyncStudio(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Sync Studio", {content.left, content.top + 22.0f, content.right, content.top + 60.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring track = s.playbackActive
                                   ? (s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle)
                                   : L"No active track";
    r.drawText(track, {content.left, content.top + 65.0f, content.right, content.top + 87.0f}, 13.0f,
               s.theme.fgSecondary, TextAlign::Left, true);
    const std::wstring status = s.lyricsDirty ? s.lyricsStatus + L"  •  Unsaved changes" : s.lyricsStatus;
    r.drawText(status, {content.left, content.top + 89.0f, content.right, content.top + 112.0f}, 12.0f,
               s.theme.fgTertiary, TextAlign::Left, false, true);

    constexpr std::array<const wchar_t*, 3> labels{{L"1  Timestamp", L"2  Interpolate", L"3  Preview"}};
    const std::size_t activeStep = static_cast<std::size_t>(s.lyricsEditor.step());
    for (std::size_t index = 0; index < labels.size(); ++index) {
        const Rect step = lyricsStepRect(content, index);
        const bool active = index == activeStep;
        paintControlSurface(r, s, step, 8.0f, active, false, false);
        r.drawText(labels[index], {step.left + 6.0f, step.top + 10.0f, step.right - 6.0f, step.bottom - 6.0f}, 12.0f,
                   active ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, active);
    }

    if (s.lyricsEditor.step() == ot::lyrics::SyncStep::Preview) {
        const Rect previewCard{content.left, content.top + 178.0f, content.right, content.top + 220.0f};
        paintSurfaceCard(r, s, previewCard, 8.0f, false, true);
        const ot::lyrics::RichLyrics previewRich =
            ot::lyrics::fromSyncLines(s.lyricsEditor.lines(), ot::lyrics::kSourceFile);
        const int64_t adjPos = s.playbackPositionMs - static_cast<int64_t>(s.lyricsOffsetMs);
        const int activeIdx = ot::lyrics::activeRichLineIndex(previewRich, adjPos);
        if (activeIdx >= 0 && static_cast<std::size_t>(activeIdx) < previewRich.lines.size()) {
            const float sweep = ot::lyrics::karaokeCharProgress(previewRich, static_cast<std::size_t>(activeIdx),
                                                                adjPos, !s.reduceMotion);
            r.drawKaraokeLine(previewRich.lines[static_cast<std::size_t>(activeIdx)].text,
                              {previewCard.left + 16.0f, previewCard.top + 7.0f, previewCard.right - 16.0f,
                               previewCard.bottom - 5.0f},
                              15.0f, s.theme.accent, s.theme.fgPrimary.withAlpha(0.55f), sweep, TextAlign::Center, true,
                              false);
        } else {
            r.drawText(L"Live karaoke preview — click any timed row below to audition playback.",
                       {previewCard.left + 16.0f, previewCard.top + 11.0f, previewCard.right - 16.0f,
                        previewCard.bottom - 7.0f},
                       12.5f, s.theme.fgSecondary, TextAlign::Center);
        }
    } else {
        const Rect text = lyricsTextRect(content);
        paintInputSurface(r, s, text, s.lyricsTextFocused, 8.0f);
        r.drawText(s.lyricsTextEntry.empty() ? L"Type or edit one lyric line" : s.lyricsTextEntry,
                   {text.left + 14.0f, text.top + 10.0f, text.right - 12.0f, text.bottom - 8.0f}, 13.0f,
                   s.lyricsTextEntry.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
        const Rect apply = lyricsApplyRect(content);
        paintControlSurface(r, s, apply, 8.0f, false, false, false);
        r.drawText(L"Apply text", {apply.left + 4.0f, apply.top + 11.0f, apply.right - 4.0f, apply.bottom - 6.0f},
                   12.0f, s.theme.fgSecondary, TextAlign::Center, true);
        const Rect add = lyricsAddRect(content);
        paintControlSurface(r, s, add, 8.0f, false, false, false);
        r.drawText(L"Add line", {add.left + 4.0f, add.top + 11.0f, add.right - 4.0f, add.bottom - 6.0f}, 12.0f,
                   s.theme.fgSecondary, TextAlign::Center, true);
    }

    const Rect alignClip = lyricsAlignClipboardRect(content);
    paintControlSurface(r, s, alignClip, 8.0f, false, false, false);
    r.drawText(L"Align clipboard",
               {alignClip.left + 6.0f, alignClip.top + 10.0f, alignClip.right - 6.0f, alignClip.bottom - 6.0f}, 11.5f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect fetchOnline = lyricsFetchOnlineRect(content);
    paintControlSurface(r, s, fetchOnline, 8.0f, false, false, false);
    r.drawText(L"Fetch online",
               {fetchOnline.left + 6.0f, fetchOnline.top + 10.0f, fetchOnline.right - 6.0f, fetchOnline.bottom - 6.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect action = lyricsActionRect(content);
    const bool hasLines = !s.lyricsEditor.lines().empty();
    if (s.lyricsEditor.step() == ot::lyrics::SyncStep::Timestamp) {
        paintControlSurface(r, s, action, 8.0f, false, hasLines && s.playbackActive, !(hasLines && s.playbackActive));
        r.drawText(L"Stamp at playhead",
                   {action.left + 6.0f, action.top + 10.0f, action.right - 6.0f, action.bottom - 6.0f}, 12.0f,
                   hasLines && s.playbackActive ? s.theme.onAccent : s.theme.fgTertiary, TextAlign::Center, true);
    } else if (s.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate) {
        const bool anchors = s.lyricsHasFirstAnchor && s.lyricsHasSecondAnchor;
        paintControlSurface(r, s, action, 8.0f, false, anchors, !anchors);
        r.drawText(anchors ? L"Interpolate anchors" : L"Shift-click two anchors",
                   {action.left + 6.0f, action.top + 10.0f, action.right - 6.0f, action.bottom - 6.0f}, 11.5f,
                   anchors ? s.theme.onAccent : s.theme.fgTertiary, TextAlign::Center, true);
    }
    const Rect undo = lyricsUndoRect(content);
    paintControlSurface(r, s, undo, 8.0f, false, false, s.lyricsEditor.undoCount() == 0);
    r.drawText(L"Undo", {undo.left + 4.0f, undo.top + 10.0f, undo.right - 4.0f, undo.bottom - 6.0f}, 12.0f,
               s.lyricsEditor.undoCount() > 0 ? s.theme.fgSecondary : s.theme.fgTertiary,
               TextAlign::Center, true);
    const Rect save = lyricsSaveRect(content);
    const bool canSave = !s.currentTrackPath.empty();
    paintControlSurface(r, s, save, 8.0f, false, canSave && s.lyricsDirty, !canSave);
    r.drawText(L"Save", {save.left + 4.0f, save.top + 10.0f, save.right - 4.0f, save.bottom - 6.0f}, 12.0f,
               !canSave ? s.theme.fgTertiary : s.lyricsDirty ? s.theme.onAccent : s.theme.fgSecondary,
               TextAlign::Center, true);

    const auto& lines = s.lyricsEditor.lines();
    if (lines.empty()) {
        const Rect empty = lyricsLineRect(content, 0);
        paintSurfaceCard(r, s, empty, 8.0f);
        r.drawText(L"Add a line above. Select it, then stamp it while the track plays.",
                   {empty.left + 14.0f, empty.top + 11.0f, empty.right - 12.0f, empty.bottom - 8.0f}, 12.5f,
                   s.theme.fgTertiary);
        return;
    }

    const std::size_t first = lyricsFirstVisibleIndex(s);
    const std::size_t end = std::min(first + kLyricsVisibleLines, lines.size());
    for (std::size_t line = first; line < end; ++line) {
        const std::size_t visible = line - first;
        const Rect row = lyricsLineRect(content, visible);
        const bool selected = line == s.lyricsSelectedLine;
        const bool current = line == s.lyricsCurrentLine;
        paintRowSurface(r, s, row, 8.0f, selected || current, true);
        r.drawText(formatLyricsTime(lines[line].timestampMs),
                   {row.left + 12.0f, row.top + 12.0f, row.left + 98.0f, row.bottom - 8.0f},
                   11.0f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(lines[line].text, {row.left + 106.0f, row.top + 10.0f, row.right - 14.0f, row.bottom - 8.0f},
                   13.0f, s.theme.fgPrimary, TextAlign::Left, selected, true);
    }
}

void paintSearch(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const Rect box = searchBoxRect(content);
    paintInputSurface(r, s, box, s.searchFocused, 24.0f);
    paintIcon(r, ShellIcon::Search, {box.left + 14.0f, box.top + 14.0f, box.left + 34.0f, box.top + 34.0f},
              s.query.empty() ? s.theme.fgTertiary : s.theme.accent, 1.55f);
    const std::wstring_view text = s.query.empty() ? std::wstring_view(L"Search songs, artists, albums and more")
                                                   : std::wstring_view(s.query);
    r.drawText(text, {box.left + 46, box.top + 12, box.right - 16, box.bottom - 10}, 14.0f,
               s.query.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    for (std::size_t p = 0; p < kSearchFilterModes.size(); ++p) {
        const Rect pill = searchFilterPillRect(content, p);
        const bool active = s.searchFilter == kSearchFilterModes[p].first;
        paintControlSurface(r, s, pill, 16.0f, false, active, false);
        paintButtonLabel(r, kSearchFilterModes[p].second, pill, 11.0f,
                         active ? s.theme.onAccent : s.theme.fgPrimary, active);
    }

    {
        const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Search);
        const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Search)].offset;

    if (s.searchMoodPageActive) {
        const Rect back = searchMoodBackRect(content);
        paintHoverFill(r, s, back, s.theme.bgRaised, 0.7f, 16.0f);
        r.drawText(L"\u2190  All moods & genres", {back.left + 8.0f, back.top + 6.0f, back.right - 6.0f,
                                                  back.bottom - 4.0f}, 12.0f, s.theme.fgSecondary,
                   TextAlign::Left, true);
        r.drawText(s.searchMoodTitle, {content.left, content.top + searchRowsTop(content) + 38.0f,
                                       content.right, content.top + searchRowsTop(content) + 76.0f},
                   27.0f, s.theme.fgPrimary, TextAlign::Left, true);

        r.pushClip(metrics.viewport);
        if (s.searchMoodLoading && s.searchMoodShelves.empty()) {
            const float sectionTop = searchMoodShelfTitleTop(content, 0);
            r.drawText(L"Finding music for this mood…", {content.left, sectionTop, content.right, sectionTop + 26.0f},
                       18.0f, s.theme.fgPrimary, TextAlign::Left, true);
            const float phase = s.reduceMotion ? 0.5f : searchShimmerPhase(s.animationTimeMs);
            for (std::size_t i = 0; i < 4; ++i) {
                const Rect card = searchMoodShelfCardRect(content, 0, i, scrollOffset);
                paintSurfaceCard(r, s, card, 10.0f);
                const Rect art = homeCardCoverRect(card);
                r.fillRect(art, s.theme.skeletonBase, 8.0f);
                const float sweep = art.left - 38.0f + phase * (art.width() + 76.0f);
                const Rect shimmer{(std::max)(art.left + 1.0f, sweep - 20.0f), art.top + 1.0f,
                                   (std::min)(art.right - 1.0f, sweep + 20.0f), art.bottom - 1.0f};
                if (shimmer.left < shimmer.right) r.fillRect(shimmer, s.theme.skeletonShine, 5.0f);
                r.fillRect({card.left + 10.0f, card.top + 176.0f, card.left + 132.0f, card.top + 186.0f},
                           s.theme.skeletonBase, 4.0f);
                r.fillRect({card.left + 10.0f, card.top + 196.0f, card.left + 112.0f, card.top + 204.0f},
                           s.theme.skeletonBase, 4.0f);
            }
        } else if (!s.searchMoodError.empty()) {
            const float errorTop = content.top + searchRowsTop(content) + 88.0f;
            r.drawText(s.searchMoodError, {content.left, errorTop, content.right, errorTop + 40.0f},
                       12.5f, s.theme.statusError, TextAlign::Left, false, true);
            const Rect retry = searchMoodRetryRect(content, s);
            paintControlSurface(r, s, retry, 16.0f, false, false, false);
            paintButtonLabel(r, L"Try again", retry, 11.5f, s.theme.fgPrimary, true);
        } else if (s.searchMoodShelves.empty()) {
            r.drawText(L"No music was returned for this mood.",
                       {content.left, content.top + searchRowsTop(content) + 96.0f, content.right,
                        content.top + searchRowsTop(content) + 124.0f}, 12.5f, s.theme.fgTertiary);
        } else {
            for (std::size_t si = 0; si < s.searchMoodShelves.size(); ++si) {
                const auto& shelf = s.searchMoodShelves[si];
                const float top = searchMoodShelfTitleTop(content, si) - scrollOffset;
                r.drawText(shelf.title, {content.left, top, content.right - 150.0f, top + 28.0f},
                           19.0f, s.theme.fgPrimary, TextAlign::Left, true);
                r.fillRect({content.left, top + 34.0f, content.right, top + 35.0f}, s.theme.hairlineSubtle);
                const std::size_t count = homeVisibleCardCount(content, shelf.items.size());
                for (std::size_t ci = 0; ci < count; ++ci) {
                    const Rect card = searchMoodShelfCardRect(content, si, ci, scrollOffset);
                    const auto& item = shelf.items[ci];
                    paintHoverFill(r, s, card, s.theme.bgRaised, 0.85f, 10.0f);
                    const Rect art = homeCardCoverRect(card);
                    r.fillElevationShadow(art, 8.0f, s.theme.surfaceShadow.withAlpha(0.18f), 5.0f, 2.0f);
                    r.fillVerticalGradient(art, mixColor(s.theme.bgRaised, s.theme.bgOverlay, 0.45f), s.theme.bgRaised, 8.0f);
                    paintCoverArt(r, s, art, item.coverSource, 8.0f, L"\u266B");
                    r.drawText(item.title, {card.left + 10.0f, card.top + 176.0f, card.right - 4.0f,
                                            card.top + 196.0f}, 13.0f, s.theme.fgPrimary,
                               TextAlign::Left, true);
                    r.drawText(item.subtitle, {card.left + 10.0f, card.top + 198.0f, card.right - 4.0f,
                                               card.top + 216.0f}, 11.0f, s.theme.fgSecondary);
                }
            }
        }
        r.popClip();
        paintScrollBar(r, s, ScrollSurface::Search);
        return;
    }

    if (s.query.empty()) {
        r.pushClip(metrics.viewport);
        if (!s.recentSearches.empty()) {
            const float top = content.top + searchRowsTop(content) - scrollOffset;
            r.drawText(L"Recent searches", {content.left, top, content.right - 164.0f, top + 28.0f},
                       19.0f, s.theme.fgPrimary, TextAlign::Left, true);
            const Rect clear = searchRecentClearRect(content);
            const Rect shiftedClear{clear.left, clear.top - scrollOffset, clear.right, clear.bottom - scrollOffset};
            r.drawText(L"Clear recent", shiftedClear, 11.0f,
                       mixColor(s.theme.fgSecondary, s.theme.fgPrimary, pointerHoverOpacity(s, shiftedClear)),
                       TextAlign::Right, false);
            const auto chips = searchRecentChipRects(content, s, scrollOffset);
            const std::size_t count = (std::min)(chips.size(), s.recentSearches.size());
            for (std::size_t i = 0; i < count; ++i) {
                const Rect chip = chips[i];
                paintControlSurface(r, s, chip, 18.0f, false, false, false);
                r.drawText(s.recentSearches[i].title,
                           {chip.left + 14.0f, chip.top + 5.0f, chip.right - 34.0f, chip.bottom - 4.0f},
                           12.5f, s.theme.fgPrimary, TextAlign::Left, false, false);
                const Rect remove = searchRecentRemoveRect(chip);
                r.drawText(L"\u00D7", remove, 14.0f,
                           mixColor(s.theme.fgTertiary, s.theme.fgPrimary, pointerHoverOpacity(s, remove)),
                           TextAlign::Center);
            }
        }

        const float moodTop = searchMoodsHeadingTop(content, s, scrollOffset);
        r.drawText(L"Moods & genres", {content.left, moodTop, content.right, moodTop + 28.0f},
                   19.0f, s.theme.fgPrimary, TextAlign::Left, true);
        if (!s.searchMoodsError.empty()) {
            r.drawText(s.searchMoodsError, {content.left, moodTop + 38.0f, content.right, moodTop + 64.0f},
                       12.5f, s.theme.statusError);
            const Rect retry = searchMoodRetryRect(content, s);
            const Rect shiftedRetry{retry.left, retry.top - scrollOffset, retry.right, retry.bottom - scrollOffset};
            paintControlSurface(r, s, shiftedRetry, 16.0f, false, false, false);
            paintButtonLabel(r, L"Try again", shiftedRetry, 11.5f, s.theme.fgPrimary, true);
        } else if ((!s.searchMoodsLoaded || s.searchMoodsLoading) && s.searchMoods.empty()) {
            const float phase = s.reduceMotion ? 0.5f : searchShimmerPhase(s.animationTimeMs);
            for (std::size_t i = 0; i < 8; ++i) {
                const Rect tile = searchMoodTileRect(content, s, i, scrollOffset);
                paintSurfaceCard(r, s, tile, 8.0f);
                r.fillRect({tile.left + 2.0f, tile.top + 6.0f, tile.left + 6.0f, tile.bottom - 6.0f},
                           s.theme.skeletonBase, 2.0f);
                const float sweep = tile.left - 44.0f + phase * (tile.width() + 88.0f);
                const Rect shimmer{(std::max)(tile.left + 8.0f, sweep - 18.0f), tile.top + 2.0f,
                                   (std::min)(tile.right - 2.0f, sweep + 18.0f), tile.bottom - 2.0f};
                if (shimmer.left < shimmer.right) r.fillRect(shimmer, s.theme.skeletonShine, 5.0f);
            }
        } else if (s.searchMoods.empty()) {
            r.drawText(L"No moods or genres are available right now.",
                       {content.left, moodTop + 40.0f, content.right, moodTop + 66.0f},
                       12.5f, s.theme.fgTertiary);
        } else {
            for (std::size_t i = 0; i < s.searchMoods.size(); ++i) {
                const Rect tile = searchMoodTileRect(content, s, i, scrollOffset);
                const uint32_t color = s.searchMoods[i].color;
                const Color stripe = color == 0
                    ? s.theme.accent
                    : Color{static_cast<float>((color >> 16) & 0xFFu) / 255.0f,
                            static_cast<float>((color >> 8) & 0xFFu) / 255.0f,
                            static_cast<float>(color & 0xFFu) / 255.0f, 1.0f};
                r.fillVerticalGradient(tile, mixColor(s.theme.bgRaised, stripe, s.theme.light ? 0.14f : 0.16f),
                                       mixColor(s.theme.bgRaised, stripe, 0.04f), 8.0f);
                paintHoverFill(r, s, tile, s.theme.bgElevated, 0.65f, 8.0f);
                r.fillRect({tile.left + 2.0f, tile.top + 6.0f, tile.left + 6.0f, tile.bottom - 6.0f}, stripe, 2.0f);
                r.drawText(s.searchMoods[i].title,
                           {tile.left + 16.0f, tile.top + 9.0f, tile.right - 10.0f, tile.bottom - 7.0f},
                           13.5f, s.theme.fgPrimary, TextAlign::Left, true, true);
            }
        }
        r.popClip();
        paintScrollBar(r, s, ScrollSurface::Search);
        return;
    }
    }

    if (s.searchInProgress) {
        const float phase = s.reduceMotion ? 0.5f : searchShimmerPhase(s.animationTimeMs);
        for (int i = 0; i < 3; ++i) {
            const Rect row = searchResultRowRect(content, i);
            paintSurfaceCard(r, s, row, 10.0f);
            const Rect title{row.left + 16.0f, row.top + 11.0f, row.right - 156.0f - i * 22.0f, row.top + 22.0f};
            const Rect byline{row.left + 16.0f, row.top + 34.0f, row.left + 220.0f + i * 28.0f, row.top + 42.0f};
            r.fillRect(title, s.theme.skeletonBase, 4.0f);
            r.fillRect(byline, s.theme.skeletonBase, 4.0f);
            r.fillRect(searchResultQueueRect(row), s.theme.skeletonBase, 7.0f);

            const float sweepX = row.left - 56.0f + phase * (row.width() + 112.0f);
            const Rect shimmer{(std::max)(row.left + 1.0f, sweepX - 26.0f), row.top + 1.0f,
                               (std::min)(row.right - 1.0f, sweepX + 26.0f), row.bottom - 1.0f};
            if (shimmer.left < shimmer.right) r.fillRect(shimmer, s.theme.skeletonShine, 9.0f);
        }
        return;
    }
    if (!s.searchError.empty()) {
        const Rect card = searchErrorCardRect(content);
        paintSurfaceCard(r, s, card, 12.0f);
        r.drawText(s.searchError, {card.left + 16.0f, card.top + 14.0f, card.right - 16.0f, card.bottom - 52.0f},
                   12.0f, s.theme.statusError, TextAlign::Left, false, true);
        const Rect retry = searchErrorRetryRect(content);
        paintControlSurface(r, s, retry, 8.0f, false, false, false);
        paintButtonLabel(r, L"Retry search", retry, 11.5f, s.theme.fgPrimary, true);
        return;
    }
    const auto vis = visibleSearchIndices(s);
    if (vis.empty() && !s.searchHasMore) {
        const wchar_t* message = s.query.empty() ? L"Type a song or artist to start searching."
                                 : s.query.size() < 2 ? L"Enter at least two characters to search."
                                 : (!s.searchResults.empty() && s.aiFilter == "hide")
                                     ? L"All matching results were hidden by the AI artist filter."
                                     : L"No matching results found.";
        r.drawText(message, {content.left, content.top + searchRowsTop(content) + 24.0f, content.right,
                             content.top + searchRowsTop(content) + 50.0f}, 12.5f,
                   s.theme.fgTertiary);
        return;
    }

    const VisibleRows range = visibleRows(s, ScrollSurface::Search);
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Search)].offset;
    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Search);
    r.pushClip(metrics.viewport);
    for (int i = range.first; i < range.first + range.count; ++i) {
        const Rect row = searchResultRowRect(content, i, scrollOffset);
        if (i == static_cast<int>(vis.size())) {
            paintControlSurface(r, s, row, 10.0f, false, false, false);
            r.drawText(s.searchLoadingMore ? L"Loading more results..." : L"Load more results",
                       row, 12.5f, s.theme.accent, TextAlign::Center, true);
            continue;
        }
        const auto& item = s.searchResults[vis[static_cast<size_t>(i)]];
        paintRowSurface(r, s, row, 10.0f, false, true);
        const Rect art = searchResultArtRect(row);
        paintCoverArt(r, s, art, item.coverSource, 6.0f, L"\u266A",
                      coverFlightOriginOpacity(s, Route::Album, art));

        const Rect queue = searchResultQueueRect(row);
        const float badgesRight = queue.left - 10.0f;
        float textRight = badgesRight;
        if (s.aiFilter == "mark" && item.isAiMarked) {
            const Rect aiBadge{textRight - 36.0f, row.top + 16.0f, textRight, row.top + 38.0f};
            r.fillRect(aiBadge, kErrorColor.withAlpha(0.18f), 6.0f);
            r.drawText(L"AI", aiBadge, 9.5f, kErrorColor, TextAlign::Center, true);
            textRight -= 42.0f;
        }
        if (!item.isLocal()) {
            const wchar_t* tag = item.kind == "user"
                                     ? L"PROFILE"
                                     : item.kind == "lyrics"
                                     ? (item.snippetSource == "lrclib" ? L"LRCLIB" : L"LYRICS")
                                     : (item.kind == "musicbrainz" ? L"CATALOG" : L"CLOUD");
            const Rect provBadge{textRight - 58.0f, row.top + 16.0f, textRight, row.top + 38.0f};
            r.fillRect(provBadge, item.kind == "lyrics" ? s.theme.accent.withAlpha(0.16f) : s.theme.bgElevated, 6.0f);
            r.drawText(tag, provBadge, 9.0f, item.kind == "lyrics" ? s.theme.accent : s.theme.fgTertiary,
                       TextAlign::Center, true, false, ot::gfx::TextFont::Monospace);
            textRight -= 64.0f;
        }

        r.drawText(item.title, {row.left + 58.0f, row.top + 8.0f, textRight - 6.0f, row.top + 29.0f}, 13.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        if (item.kind == "lyrics" && !item.subtitleHighlights.empty() && !item.album.empty()) {
            const std::wstring prefix = item.artist.empty() ? L"" : item.artist + L"  \u2014  ";
            std::vector<std::pair<uint32_t, uint32_t>> shifted;
            shifted.reserve(item.subtitleHighlights.size());
            const uint32_t delta = static_cast<uint32_t>(prefix.size());
            for (const auto& [st, en] : item.subtitleHighlights) shifted.push_back({st + delta, en + delta});
            r.drawHighlightedText(prefix + item.album,
                                  {row.left + 58.0f, row.top + 31.0f, textRight - 6.0f, row.bottom - 8.0f}, 11.0f,
                                  s.theme.fgTertiary, s.theme.accent, s.theme.accent.withAlpha(0.18f), shifted);
        } else {
            std::wstring byline = item.artist;
            if (!item.album.empty()) {
                if (!byline.empty()) byline += L"  |  ";
                byline += item.album;
            }
            if (!item.duration.empty()) byline += L"  |  " + item.duration;
            r.drawText(byline, {row.left + 58.0f, row.top + 31.0f, textRight - 6.0f, row.bottom - 8.0f}, 11.0f,
                       s.theme.fgTertiary);
        }
        r.fillRect(queue, s.theme.bgElevated, 7.0f);
        paintHoverFill(r, s, queue, s.theme.accent, 0.14f, 7.0f);
        const wchar_t* actionLabel = L"Queue";
        if (item.kind == "artist" || item.kind == "user") actionLabel = L"Open";
        else if (item.kind == "musicbrainz" || item.kind == "lyrics") actionLabel = L"Find";
        r.drawText(actionLabel, {queue.left + 2.0f, queue.top + 5.0f, queue.right - 2.0f, queue.bottom - 4.0f},
                   11.0f, s.theme.fgSecondary, TextAlign::Center, true);
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Search);
}

void paintCommandPalette(ot::gfx::Renderer& r, const ShellState& s) {
    const float width = static_cast<float>(r.width()) / r.dpiScale();
    const float height = static_cast<float>(r.height()) / r.dpiScale();
    r.fillRect({0, 0, width, height}, s.theme.scrim);

    const Rect panel = commandPalettePanelRect(static_cast<int>(width), static_cast<int>(height));
    paintElevatedPanel(r, s, panel, 16.0f);
    r.drawText(L"COMMAND PALETTE", {panel.left + 24.0f, panel.top + 20.0f, panel.right - 24.0f, panel.top + 42.0f},
               11.0f, s.theme.accent, TextAlign::Left, true, false, ot::gfx::TextFont::Monospace);

    const Rect query = commandPaletteQueryRect(panel);
    paintInputSurface(r, s, query, s.commandPaletteFocus == CommandPaletteFocus::Query, 9.0f);
    const std::wstring_view queryText = s.commandPaletteQuery.empty()
                                            ? std::wstring_view(L"Search pages, your library, or YouTube")
                                            : std::wstring_view(s.commandPaletteQuery);
    r.drawText(queryText, {query.left + 16.0f, query.top + 14.0f, query.right - 16.0f, query.bottom - 10.0f}, 15.0f,
               s.commandPaletteQuery.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const auto options = commandPaletteOptions(s);
    if (options.empty()) {
        r.drawText(L"No matching pages or library tracks. Keep typing to search YouTube.",
                   {panel.left + 24.0f, panel.top + 156.0f, panel.right - 24.0f, panel.top + 188.0f}, 12.5f,
                   s.theme.fgTertiary);
    }
    for (size_t i = 0; i < options.size(); ++i) {
        const Rect row = commandPaletteRowRect(panel, static_cast<int>(i));
        const bool selected = static_cast<int>(i) == s.commandPaletteSelection;
        r.fillRect(row, selected ? s.theme.accent.withAlpha(0.13f) : s.theme.bgRaised, 8.0f);
        if (selected) {
            const Color ring = s.commandPaletteFocus == CommandPaletteFocus::Results
                                   ? s.theme.accent
                                   : s.theme.accent.withAlpha(0.28f);
            r.strokeRect(row, ring, s.commandPaletteFocus == CommandPaletteFocus::Results ? 1.75f : 1.0f, 8.0f);
        }
        const wchar_t* kind = options[i].kind == CommandPaletteEntryKind::Video ? L"VIDEO"
                              : options[i].kind == CommandPaletteEntryKind::LibraryTrack ? L"TRACK"
                                                                                       : L"PAGE";
        r.drawText(kind, {row.left + 12.0f, row.top + 12.0f, row.left + 64.0f, row.bottom - 8.0f}, 9.5f,
                   selected ? s.theme.accent : s.theme.fgTertiary, TextAlign::Left, true,
                   false, ot::gfx::TextFont::Monospace);
        r.drawText(options[i].title, {row.left + 70.0f, row.top + 5.0f, row.right - 12.0f, row.top + 23.0f},
                   12.5f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(options[i].detail, {row.left + 70.0f, row.top + 22.0f, row.right - 12.0f, row.bottom - 5.0f},
                   10.5f, s.theme.fgTertiary);
    }
    r.drawText(L"↑ ↓  Navigate     Enter  Open     Shift+Enter  Queue video     Esc  Close",
               {panel.left + 24.0f, panel.bottom - 30.0f, panel.right - 24.0f, panel.bottom - 10.0f}, 10.0f,
               s.theme.fgTertiary);
}

void paintLibrary(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Library", {content.left, content.top + 20.0f, content.right - 280.0f, content.top + 66.0f}, 39.0f,
               s.theme.fgPrimary, TextAlign::Left, true);

    const Rect importPlaylist = libraryImportPlaylistRect(content);
    paintHoverFill(r, s, importPlaylist, s.theme.bgRaised, 1.0f, 18.0f);
    paintButtonLabel(r, L"Import Playlist…", importPlaylist, 11.5f, s.theme.fgSecondary);
    const Rect newPlaylist = libraryNewPlaylistRect(content);
    paintControlSurface(r, s, newPlaylist, 22.0f, false, true, false);
    paintButtonLabel(r, L"+  New Playlist", newPlaylist, 11.5f, s.theme.onAccent, true);

    for (std::size_t t = 0; t < kLibraryTabs.size(); ++t) {
        const Rect tab = libraryTabButtonRect(content, t);
        const bool active = s.libraryTab == kLibraryTabs[t].first;
        const Rect hoverArea{tab.left, tab.top + 4.0f, tab.right, tab.bottom - 2.0f};
        paintHoverFill(r, s, hoverArea, s.theme.bgRaised, 1.0f, 6.0f);
        r.drawText(kLibraryTabs[t].second, {tab.left + 2.0f, tab.top + 8.0f, tab.right - 2.0f, tab.bottom - 7.0f},
                   12.0f, active ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Center, active);
        if (active) r.fillRect({tab.left + 1.0f, tab.bottom - 1.5f, tab.right - 1.0f, tab.bottom},
                               s.theme.accent, 1.0f);
    }
    r.fillRect({content.left, content.top + 120.0f, content.right, content.top + 121.0f}, s.theme.hairlineSubtle);

    const Rect filter = libraryFilterRect(content);
    paintInputSurface(r, s, filter, s.libraryFilterFocused, 18.0f);
    const bool filterPlaceholder = s.libraryFilter.empty() && !s.libraryFilterFocused;
    r.drawText(filterPlaceholder ? L"Filter..." : s.libraryFilter,
               {filter.left + 16.0f, filter.top + 8.0f, filter.right - 14.0f, filter.bottom - 6.0f},
               12.0f, filterPlaceholder ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect view = libraryViewButtonRect(content);
    paintControlSurface(r, s, view, 8.0f, false, false, false);
    paintButtonLabel(r, s.libraryViewMode == LibraryViewMode::Grid ? L"Grid View" : L"List View",
                     view, 10.5f, s.theme.fgSecondary);

    const Rect sort = librarySortButtonRect(content);
    paintControlSurface(r, s, sort, 8.0f, false, false, false);
    const wchar_t* sortLabel = L"Sort: Recent";
    if (s.librarySortMode == LibrarySortMode::Track) sortLabel = L"Sort: Track A-Z";
    else if (s.librarySortMode == LibrarySortMode::Artist) sortLabel = L"Sort: Artist A-Z";
    r.drawText(sortLabel, {sort.left + 12.0f, sort.top + 8.0f, sort.right - 24.0f, sort.bottom - 6.0f},
               10.5f, s.theme.fgSecondary, TextAlign::Left);
    paintIcon(r, ShellIcon::ChevronDown, {sort.right - 22.0f, sort.top + 6.0f, sort.right - 8.0f, sort.bottom - 6.0f},
              s.theme.fgTertiary, 1.3f, 12.0f);
    const auto paintAnalyticsButton = [&](const Rect& bounds, const std::wstring& label, bool enabled = true) {
        paintControlSurface(r, s, bounds, 8.0f, false, false, !enabled);
        paintButtonLabel(r, label, bounds, 10.5f, enabled ? s.theme.fgSecondary : s.theme.fgDisabled, enabled);
    };
    if (s.libraryTab == LibraryTab::History) {
    paintAnalyticsButton(libraryLastfmImportRect(content), L"Import Last.fm files");
    paintAnalyticsButton(libraryLastfmClearRect(content), L"Clear Last.fm \u00B7 " +
                         std::to_wstring(s.lastfmImportedCount), s.lastfmImportedCount > 0);
    paintAnalyticsButton(libraryListenBrainzImportRect(content), L"Import ListenBrainz files");
    paintAnalyticsButton(libraryListenBrainzClearRect(content), L"Clear ListenBrainz \u00B7 " +
                         std::to_wstring(s.listenBrainzImportedCount), s.listenBrainzImportedCount > 0);
    paintAnalyticsButton(libraryYearReviewRect(content), L"Open Year Review");
    paintAnalyticsButton(librarySmartListsRect(content), L"Smart Lists & rules");
    paintAnalyticsButton(libraryAnalyseNowRect(content),
                         s.analyseNowBusy ? L"Analyse " + std::to_wstring(s.analyseNowCompleted) + L"/" +
                                                std::to_wstring(s.analyseNowTotal)
                                          : L"Analyse Now: local BPM",
                         !s.analyseNowBusy && !s.libraryHistory.empty());
    if (!s.analyseNowStatus.empty()) {
        r.drawText(s.analyseNowStatus,
                   {content.right - 340.0f, content.top + 258.0f, content.right, content.top + 278.0f},
                   9.5f, s.theme.fgTertiary, TextAlign::Right);
    }

    const Rect username = libraryListenBrainzUsernameRect(content);
    r.fillRect(username, s.theme.bgRaised, 8.0f);
    r.strokeRect(username, s.listenBrainzUsernameFocused ? s.theme.accent : s.theme.hairlineDefault,
                 s.listenBrainzUsernameFocused ? 1.5f : 1.0f, 8.0f);
    const bool usernamePlaceholder = s.listenBrainzUsername.empty() && !s.listenBrainzUsernameFocused;
    r.drawText(usernamePlaceholder ? L"ListenBrainz username" : s.listenBrainzUsername,
               {username.left + 12.0f, username.top + 7.0f, username.right - 10.0f, username.bottom - 5.0f},
               11.0f, usernamePlaceholder ? s.theme.fgTertiary : s.theme.fgPrimary);
    paintAnalyticsButton(libraryListenBrainzUsernameImportRect(content),
                         s.analyticsImportBusy ? L"Importing\u2026" : L"Import recent listens",
                         !s.analyticsImportBusy);
    if (!s.analyticsImportStatus.empty()) {
        r.drawText(s.analyticsImportStatus,
                   {content.left + 478.0f, content.top + 220.0f, content.right - 180.0f, content.top + 256.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left, false);
    }
    }

    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Library);
    if (s.libraryTab == LibraryTab::Playlists) {
        const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Library)].offset;
        const auto playlistEntries = libraryPlaylistEntries(s);
        const bool compact = !s.libraryFilter.empty();
        const std::size_t collectionCount = playlistEntries.size();
        if (!compact) {
            r.drawText(L"Made for you", {content.left, content.top + 190.0f, content.right - 180.0f,
                                         content.top + 220.0f},
                       20.0f, s.theme.fgPrimary, TextAlign::Left, true);
            const Rect allMixes = librarySmartMixesRect(content);
            r.drawText(L"All Smart Mixes →", {allMixes.left, allMixes.top + 4.0f, allMixes.right,
                                              allMixes.bottom - 2.0f},
                       11.0f, mixColor(s.theme.fgSecondary, s.theme.fgPrimary,
                                       pointerHoverOpacity(s, allMixes)), TextAlign::Right);
        }
        r.pushClip(metrics.viewport);
        for (std::size_t i = 0; i < collectionCount; ++i) {
            const Rect card = libraryPlaylistCardRect(content, static_cast<int>(i), scrollOffset,
                                                       s.smartRuleLists.size(), compact);
            paintHoverFill(r, s, card, s.theme.bgElevated, 0.22f, 8.0f);
            const Rect art = libraryPlaylistCoverRect(card);
            std::wstring_view cover;
            std::wstring title;
            std::wstring subtitle;
            const std::size_t entry = playlistEntries[i];
            if (entry == kLikedPlaylistEntry) {
                if (!s.likedTracks.empty()) cover = s.likedTracks.front().coverSource;
                title = L"Liked Songs · Local";
                subtitle = std::to_wstring(s.likedTracks.size()) + L" songs";
            } else {
                const auto& playlist = s.localPlaylists[entry];
                cover = playlist.coverPath;
                if (cover.empty() && !playlist.tracks.empty()) cover = playlist.tracks.front().localPath;
                title = playlist.name;
                subtitle = std::to_wstring(playlist.tracks.size()) + L" songs";
            }
            paintCoverArt(r, s, art, cover, 6.0f);
            r.drawText(title, {card.left + 10.0f, card.top + 178.0f, card.right - 10.0f, card.top + 196.0f},
                       14.0f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(subtitle, {card.left + 10.0f, card.top + 196.0f, card.right - 10.0f, card.bottom - 2.0f},
                       12.0f, s.theme.fgSecondary);
        }
        if (compact && playlistEntries.empty()) {
            r.drawText(L"No playlists match this filter.", {content.left + 16.0f, content.top + 280.0f,
                                                            content.right - 16.0f, content.top + 312.0f},
                       13.0f, s.theme.fgSecondary);
        }
        if (!compact) {
            const float ruleTop = libraryRulePlaylistsTop(content, collectionCount, scrollOffset);
            r.drawText(L"Rule Playlists", {content.left, ruleTop, content.right - 190.0f, ruleTop + 28.0f},
                       20.0f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(L"Open Rule Builder →", {content.right - 190.0f, ruleTop + 2.0f, content.right,
                                                ruleTop + 27.0f}, 11.0f, s.theme.fgSecondary, TextAlign::Right);
            if (s.smartRuleLists.empty())
                r.drawText(L"Create a rule playlist from your listening history.",
                           {content.left, ruleTop + 31.0f, content.right, ruleTop + 58.0f},
                           12.0f, s.theme.fgSecondary);
            for (std::size_t i = 0; i < s.smartRuleLists.size(); ++i) {
                const Rect row = libraryRulePlaylistRect(content, i, ruleTop);
                const auto& rule = s.smartRuleLists[i];
                r.fillRect(row, s.theme.bgRaised, 5.0f);
                paintHoverFill(r, s, row, s.theme.bgElevated, 1.0f, 5.0f);
                r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 5.0f);
                r.drawText(ot::core::toWide(rule.name), {row.left + 12.0f, row.top + 8.0f,
                                                          row.right - 12.0f, row.top + 30.0f},
                           12.0f, s.theme.fgPrimary, TextAlign::Left, true);
                r.drawText(L"SORT: " + upper(ot::core::toWide(rule.sortBy)),
                           {row.left + 12.0f, row.top + 32.0f, row.right - 12.0f, row.bottom - 7.0f},
                           8.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
            }
        }
        r.popClip();
        paintScrollBar(r, s, ScrollSurface::Library);
        return;
    }
    if (metrics.itemCount <= 0) {
        const float emptyTop = content.top + libraryItemsTop(s.libraryTab);
        const Rect empty{content.left, emptyTop, content.right, emptyTop + 126.0f};
        paintSurfaceCard(r, s, empty, 12.0f);
        const wchar_t* emptyTitle = s.libraryTab == LibraryTab::History ? L"No listening history yet" :
                                    s.libraryTab == LibraryTab::Tracks ? L"No tracks to show yet" :
                                    s.libraryTab == LibraryTab::Albums ? L"No albums to show yet" : L"No artists to show yet";
        r.drawText(emptyTitle, {empty.left + 20.0f, empty.top + 24.0f, empty.right - 20.0f,
                                empty.top + 52.0f}, 16.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(s.libraryTab == LibraryTab::History
                       ? L"Play music or import a history file to see recent tracks here."
                       : L"Play music or add local files to build your library.",
                   {empty.left + 20.0f, empty.top + 58.0f, empty.right - 20.0f, empty.top + 88.0f}, 13.0f,
                   s.theme.fgSecondary);
        return;
    }

    const VisibleRows range = visibleRows(s, ScrollSurface::Library);
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Library)].offset;
    r.pushClip(metrics.viewport);
    if (s.libraryTab == LibraryTab::History) {
        const std::vector<std::size_t> order = libraryHistoryOrder(s);
        if (s.libraryViewMode == LibraryViewMode::Grid) {
            constexpr int columns = 3;
            for (int gridRow = range.first; gridRow < range.first + range.count; ++gridRow) {
                for (int column = 0; column < columns; ++column) {
                    const int itemIndex = gridRow * columns + column;
                    if (itemIndex >= static_cast<int>(order.size())) break;
                    const auto& item = s.libraryHistory[order[static_cast<std::size_t>(itemIndex)]];
                    const Rect tile = libraryTrackRect(content, itemIndex, scrollOffset, s.libraryViewMode,
                                                       libraryItemsTop(s.libraryTab));
                    const bool highlighted = item.track == s.libraryHighlightTrack;
                    paintSurfaceCard(r, s, tile, 10.0f, true, highlighted);
                    const Rect art{tile.left + 14.0f, tile.top + 14.0f, tile.left + 66.0f, tile.top + 66.0f};
                    paintCoverArt(r, s, art, item.coverSource, 8.0f);
                    r.drawText(item.track, {tile.left + 78.0f, tile.top + 15.0f, tile.right - 14.0f, tile.top + 42.0f},
                               12.5f, s.theme.fgPrimary, TextAlign::Left, true);
                    r.drawText(item.artist, {tile.left + 78.0f, tile.top + 43.0f, tile.right - 14.0f, tile.top + 64.0f},
                               10.5f, s.theme.fgTertiary);
                    r.drawText(item.album, {tile.left + 14.0f, tile.top + 84.0f, tile.right - 14.0f, tile.bottom - 12.0f},
                               10.5f, s.theme.fgSecondary);
                }
            }
        } else {
            for (int i = range.first; i < range.first + range.count; ++i) {
                const auto& item = s.libraryHistory[order[static_cast<std::size_t>(i)]];
                const Rect row = libraryTrackRect(content, i, scrollOffset, s.libraryViewMode,
                                                   libraryItemsTop(s.libraryTab));
                const bool highlighted = item.track == s.libraryHighlightTrack;
                paintRowSurface(r, s, row, 9.0f, highlighted, true);
                const Rect art{row.left + 10.0f, row.top + 8.0f, row.left + 48.0f, row.top + 46.0f};
                paintCoverArt(r, s, art, item.coverSource, 6.0f);
                r.drawText(item.track, {row.left + 58.0f, row.top + 8.0f, row.right - 16.0f, row.top + 29.0f}, 13.0f,
                           s.theme.fgPrimary, TextAlign::Left, true);
                std::wstring byline = item.artist;
                if (!item.album.empty()) byline += L"  |  " + item.album;
                r.drawText(byline, {row.left + 58.0f, row.top + 31.0f, row.right - 16.0f, row.bottom - 7.0f}, 11.0f,
                           s.theme.fgTertiary);
            }
        }
    } else if (s.libraryTab == LibraryTab::Tracks) {
        const auto tracks = buildLibraryTracks(s);
        if (s.libraryViewMode == LibraryViewMode::Grid) {
            constexpr int columns = 3;
            for (int gridRow = range.first; gridRow < range.first + range.count; ++gridRow) {
                for (int column = 0; column < columns; ++column) {
                    const int itemIndex = gridRow * columns + column;
                    if (itemIndex >= static_cast<int>(tracks.size())) break;
                    const auto& item = tracks[static_cast<std::size_t>(itemIndex)];
                    const Rect tile = libraryTrackRect(content, itemIndex, scrollOffset, s.libraryViewMode,
                                                       libraryItemsTop(s.libraryTab));
                    paintSurfaceCard(r, s, tile, 10.0f, true);
                    paintCoverArt(r, s, {tile.left + 14.0f, tile.top + 14.0f, tile.left + 66.0f, tile.top + 66.0f},
                                  item.coverSource, 8.0f);
                    r.drawText(item.title, {tile.left + 78.0f, tile.top + 15.0f, tile.right - 14.0f, tile.top + 42.0f},
                               12.5f, s.theme.fgPrimary, TextAlign::Left, true);
                    r.drawText(item.artist, {tile.left + 78.0f, tile.top + 43.0f, tile.right - 14.0f, tile.top + 64.0f},
                               10.5f, s.theme.fgTertiary);
                    r.drawText(item.isLocal() ? L"Local" : L"Cloud / History",
                               {tile.left + 14.0f, tile.top + 84.0f, tile.right - 14.0f, tile.bottom - 12.0f},
                               10.5f, s.theme.fgSecondary);
                }
            }
        } else {
            for (int i = range.first; i < range.first + range.count; ++i) {
                const auto& item = tracks[static_cast<std::size_t>(i)];
                const Rect row = libraryTrackRect(content, i, scrollOffset, s.libraryViewMode,
                                                   libraryItemsTop(s.libraryTab));
                paintRowSurface(r, s, row, 9.0f, false, true);
                paintCoverArt(r, s, {row.left + 10.0f, row.top + 8.0f, row.left + 48.0f, row.top + 46.0f},
                              item.coverSource, 6.0f);
                r.drawText(item.title, {row.left + 58.0f, row.top + 8.0f, row.right - 130.0f, row.top + 29.0f}, 13.0f,
                           s.theme.fgPrimary, TextAlign::Left, true);
                std::wstring byline = item.artist;
                if (!item.album.empty()) byline += L"  |  " + item.album;
                r.drawText(byline, {row.left + 58.0f, row.top + 31.0f, row.right - 130.0f, row.bottom - 7.0f}, 11.0f,
                           s.theme.fgTertiary);
                r.drawText(item.isLocal() ? L"LOCAL" : L"CLOUD",
                           {row.right - 116.0f, row.top + 16.0f, row.right - 16.0f, row.bottom - 16.0f},
                           10.0f, item.isLocal() ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right, true, false,
                           ot::gfx::TextFont::Monospace);
            }
        }
    } else {
        const auto groups = buildLibraryGroups(s, s.libraryTab == LibraryTab::Albums);
        if (s.libraryViewMode == LibraryViewMode::Grid) {
            constexpr int columns = 3;
            for (int gridRow = range.first; gridRow < range.first + range.count; ++gridRow) {
                for (int column = 0; column < columns; ++column) {
                    const int itemIndex = gridRow * columns + column;
                    if (itemIndex >= static_cast<int>(groups.size())) break;
                    const auto& item = groups[static_cast<std::size_t>(itemIndex)];
                    const Rect tile = libraryTrackRect(content, itemIndex, scrollOffset, s.libraryViewMode,
                                                       libraryItemsTop(s.libraryTab));
                    paintSurfaceCard(r, s, tile, 10.0f, true);
                    paintCoverArt(r, s, {tile.left + 14.0f, tile.top + 14.0f, tile.left + 66.0f, tile.top + 66.0f},
                                  item.coverSource, 8.0f);
                    r.drawText(item.name, {tile.left + 78.0f, tile.top + 15.0f, tile.right - 14.0f, tile.top + 42.0f},
                               12.5f, s.theme.fgPrimary, TextAlign::Left, true);
                    r.drawText(item.subtitle, {tile.left + 78.0f, tile.top + 43.0f, tile.right - 14.0f, tile.top + 64.0f},
                               10.5f, s.theme.fgTertiary);
                    r.drawText(std::to_wstring(item.trackCount) + L" tracks",
                               {tile.left + 14.0f, tile.top + 84.0f, tile.right - 14.0f, tile.bottom - 12.0f},
                               10.5f, s.theme.fgSecondary);
                }
            }
        } else {
            for (int i = range.first; i < range.first + range.count; ++i) {
                const auto& item = groups[static_cast<std::size_t>(i)];
                const Rect row = libraryTrackRect(content, i, scrollOffset, s.libraryViewMode,
                                                   libraryItemsTop(s.libraryTab));
                paintRowSurface(r, s, row, 9.0f, false, true);
                paintCoverArt(r, s, {row.left + 10.0f, row.top + 8.0f, row.left + 48.0f, row.top + 46.0f},
                              item.coverSource, 6.0f);
                r.drawText(item.name, {row.left + 58.0f, row.top + 8.0f, row.right - 110.0f, row.top + 29.0f}, 13.0f,
                           s.theme.fgPrimary, TextAlign::Left, true);
                r.drawText(item.subtitle, {row.left + 58.0f, row.top + 31.0f, row.right - 110.0f, row.bottom - 7.0f},
                           11.0f, s.theme.fgTertiary);
                r.drawText(std::to_wstring(item.trackCount) + L" tracks",
                           {row.right - 106.0f, row.top + 16.0f, row.right - 16.0f, row.bottom - 16.0f},
                           11.0f, s.theme.fgTertiary, TextAlign::Right);
            }
        }
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Library);
}

void paintLocalFiles(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"LOCAL FILES · INCREMENTAL INDEX · FOLDER TREE",
               {content.left, content.top + 1.0f, content.right, content.top + 18.0f},
               9.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
    r.drawText(L"Local Files", {content.left, content.top + 20.0f, content.right - 300.0f, content.top + 66.0f},
               39.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring summary = std::to_wstring(s.localFileTracks.size()) + L" tracks indexed  ·  " +
                                 std::to_wstring(s.localFilesFolders.size()) + L" folders" +
                                 (s.localFilesScanReused > 0 ? L"  ·  " + std::to_wstring(s.localFilesScanReused) +
                                                                    L" reused" : L"");
    r.drawText(summary, {content.left, content.top + 62.0f, content.right - 300.0f, content.top + 80.0f},
               11.5f, s.theme.fgSecondary);

    const auto button = [&](const Rect& bounds, std::wstring_view label, bool primary = false) {
        r.fillRect(bounds, primary ? s.theme.accent : s.theme.bgRaised, 9.0f);
        paintHoverFill(r, s, bounds, primary ? s.theme.accent.withAlpha(0.82f) : s.theme.bgElevated,
                       0.9f, 9.0f);
        r.strokeRect(bounds, primary ? s.theme.accent.withAlpha(0.8f) : s.theme.hairlineDefault, 1.0f, 9.0f);
        paintButtonLabel(r, label, bounds, 11.0f, primary ? s.theme.onAccent : s.theme.fgSecondary, primary);
    };
    button(localFilesAddFolderRect(content), L"+  Add Music Folder", true);
    button(localFilesRescanRect(content), s.localFilesLoading ? L"Scanning…" : L"Rescan");

    constexpr std::array<std::pair<LocalFilesTab, const wchar_t*>, 4> tabs{{
        {LocalFilesTab::Songs, L"Songs"}, {LocalFilesTab::Albums, L"Albums"},
        {LocalFilesTab::Artists, L"Artists"}, {LocalFilesTab::Folders, L"Folders"},
    }};
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        const Rect tab = localFilesTabRect(content, i);
        const bool active = s.localFilesTab == tabs[i].first;
        paintHoverFill(r, s, {tab.left, tab.top + 4.0f, tab.right, tab.bottom - 2.0f}, s.theme.bgRaised, 1.0f, 4.0f);
        r.drawText(tabs[i].second, {tab.left + 2.0f, tab.top + 8.0f, tab.right - 2.0f, tab.bottom - 7.0f},
                   12.0f, active ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Center, active);
        if (active) r.fillRect({tab.left + 5.0f, tab.bottom - 1.5f, tab.right - 5.0f, tab.bottom},
                               s.theme.accent, 1.0f);
    }
    r.fillRect({content.left, content.top + 120.0f, content.right, content.top + 121.0f}, s.theme.hairlineSubtle);

    const Rect filter = localFilesFilterRect(content);
    r.fillRect(filter, s.theme.bgRaised, 9.0f);
    r.strokeRect(filter, s.localFilesFilterFocused ? s.theme.accent.withAlpha(0.86f) : s.theme.hairlineSubtle,
                 s.localFilesFilterFocused ? 1.5f : 1.0f, 9.0f);
    const bool filterPlaceholder = s.localFilesFilter.empty() && !s.localFilesFilterFocused;
    r.drawText(filterPlaceholder ? L"Filter songs, albums, artists…" : s.localFilesFilter,
               {filter.left + 14.0f, filter.top + 9.0f, filter.right - 12.0f, filter.bottom - 6.0f}, 11.5f,
               filterPlaceholder ? s.theme.fgTertiary : s.theme.fgPrimary);
    std::wstring status = s.localFilesLoading ? L"Scanning folders…" :
                          !s.localFilesStatus.empty() ? s.localFilesStatus :
                          s.localFilesLoaded ? L"Index is up to date" : L"Add a music folder to build your index";
    r.drawText(status, {filter.right + 14.0f, filter.top + 9.0f, content.right, filter.bottom - 6.0f},
               10.5f, s.localFilesLoading ? s.theme.accent : s.theme.fgTertiary, TextAlign::Left, false, true);

    r.drawText(L"WATCHED FOLDERS", {content.left, content.top + 184.0f, content.left + 152.0f, content.top + 200.0f},
               8.8f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    constexpr std::size_t visibleRoots = 3;
    for (std::size_t i = 0; i < s.localFilesFolders.size() && i < visibleRoots; ++i) {
        const Rect chip = localFilesFolderChipRect(content, i);
        paintControlSurface(r, s, chip, 7.0f, false, false, false);
        r.drawText(s.localFilesFolders[i], {chip.left + 10.0f, chip.top + 8.0f, chip.right - 34.0f, chip.bottom - 6.0f},
                   10.0f, s.theme.fgSecondary, TextAlign::Left, false, true);
        r.drawText(L"×", {chip.right - 28.0f, chip.top + 5.0f, chip.right - 7.0f, chip.bottom - 3.0f},
                   15.0f, s.theme.fgTertiary, TextAlign::Center);
    }
    if (s.localFilesFolders.size() > visibleRoots) {
        const std::wstring more = L"+ " + std::to_wstring(s.localFilesFolders.size() - visibleRoots) + L" more";
        r.drawText(more, {content.left + static_cast<float>(visibleRoots) * 234.0f,
                          content.top + 191.0f, content.right, content.top + 210.0f},
                   10.0f, s.theme.fgTertiary);
    }
    if (!s.localFilesMissingFolders.empty())
        r.drawText(std::to_wstring(s.localFilesMissingFolders.size()) + L" folder(s) are offline; cached tracks are retained.",
                   {content.left, content.top + 218.0f, content.right, content.top + 238.0f},
                   10.0f, s.theme.accent);
    else if (s.localFilesTab == LocalFilesTab::Folders) {
        const std::wstring crumb = s.localFilesCurrentFolder.empty()
            ? L"FOLDER TREE  ·  Choose a watched folder to browse"
            : L"‹  All folders   /   " + std::filesystem::path(s.localFilesCurrentFolder).filename().wstring();
        r.drawText(crumb, {content.left, content.top + 218.0f, content.right, content.top + 240.0f},
                   10.5f, s.theme.fgSecondary, TextAlign::Left, true);
    } else if (!s.localFilesSelectedGroup.empty()) {
        const std::wstring label = L"‹  All " +
            std::wstring(s.localFilesTab == LocalFilesTab::Albums ? L"albums" : L"artists") + L"   /   " +
            s.localFilesSelectedGroup;
        r.drawText(label, {content.left, content.top + 218.0f, content.left + 420.0f, content.top + 242.0f},
                   10.5f, s.theme.accent, TextAlign::Left, true);
    } else {
        r.drawText(L"INCREMENTAL INDEX  ·  ADDED " + std::to_wstring(s.localFilesScanRead) +
                       L"  ·  REUSED " + std::to_wstring(s.localFilesScanReused) +
                       L"  ·  FAILED " + std::to_wstring(s.localFilesScanFailed),
                   {content.left, content.top + 218.0f, content.right, content.top + 238.0f},
                   8.8f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
    }

    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::LocalFiles);
    const float offset = s.scrolls[scrollIndex(ScrollSurface::LocalFiles)].offset;
    const auto groups = (s.localFilesTab == LocalFilesTab::Albums || s.localFilesTab == LocalFilesTab::Artists) &&
                        s.localFilesSelectedGroup.empty()
        ? buildLocalFileGroups(s, s.localFilesTab == LocalFilesTab::Albums)
        : std::vector<LocalFileGroupSummary>{};
    const auto tracks = visibleLocalFileTrackIndices(s);
    const auto folders = s.localFilesTab == LocalFilesTab::Folders ? localFileChildFolders(s)
                                                                    : std::vector<std::wstring>{};
    const bool groupPage = !groups.empty() ||
        ((s.localFilesTab == LocalFilesTab::Albums || s.localFilesTab == LocalFilesTab::Artists) &&
         s.localFilesSelectedGroup.empty());
    if (metrics.itemCount <= 0) {
        const Rect empty{content.left, content.top + 250.0f, content.right, content.top + 366.0f};
        paintSurfaceCard(r, s, empty, 12.0f);
        const std::wstring title = s.localFilesLoading ? L"Indexing your music folders…" :
                                   s.localFilesFolders.empty() ? L"Add a music folder to get started" :
                                   L"No local tracks match this view";
        r.drawText(title, {empty.left + 20.0f, empty.top + 22.0f, empty.right - 20.0f, empty.top + 48.0f},
                   15.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(s.localFilesFolders.empty()
                       ? L"Choose a folder with MP3, FLAC, M4A, AAC, WAV, WMA, OGG, or Opus files."
                       : L"Try another tab or clear the filter to see more of your collection.",
                   {empty.left + 20.0f, empty.top + 54.0f, empty.right - 20.0f, empty.top + 86.0f},
                   11.5f, s.theme.fgSecondary, TextAlign::Left, false, true);
        paintScrollBar(r, s, ScrollSurface::LocalFiles);
        return;
    }

    const VisibleRows range = visibleRows(s, ScrollSurface::LocalFiles);
    r.pushClip(metrics.viewport);
    if (groupPage) {
        constexpr int columns = 3;
        for (int gridRow = range.first; gridRow < range.first + range.count; ++gridRow) {
            for (int column = 0; column < columns; ++column) {
                const int index = gridRow * columns + column;
                if (index >= static_cast<int>(groups.size())) break;
                const auto& group = groups[static_cast<std::size_t>(index)];
                const Rect card = localFilesCardRect(content, index, offset);
                paintSurfaceCard(r, s, card, 10.0f, true);
                const float artSide = (std::min)(86.0f, card.height() - 40.0f);
                const Rect art{card.left + 13.0f, card.top + 13.0f, card.left + 13.0f + artSide,
                               card.top + 13.0f + artSide};
                paintCoverArt(r, s, art, group.coverSource, 8.0f, L"♫");
                r.drawText(group.name, {art.right + 12.0f, card.top + 18.0f, card.right - 12.0f, card.top + 44.0f},
                           12.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
                r.drawText(group.subtitle.empty() ? L"Local Files" : group.subtitle,
                           {art.right + 12.0f, card.top + 46.0f, card.right - 12.0f, card.top + 69.0f},
                           10.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
                r.drawText(std::to_wstring(group.trackCount) + L" tracks",
                           {card.left + 13.0f, card.bottom - 26.0f, card.right - 12.0f, card.bottom - 8.0f},
                           9.5f, s.theme.fgSecondary);
            }
        }
    } else {
        const int dirCount = static_cast<int>(folders.size());
        for (int rowIndex = range.first; rowIndex < range.first + range.count; ++rowIndex) {
            const Rect row = localFilesRowRect(content, rowIndex, offset);
            if (s.localFilesTab == LocalFilesTab::Folders && rowIndex < dirCount) {
                const auto& folder = folders[static_cast<std::size_t>(rowIndex)];
                paintRowSurface(r, s, row, 8.0f, false, true);
                r.drawText(L"▸", {row.left + 14.0f, row.top + 14.0f, row.left + 38.0f, row.bottom - 10.0f},
                           14.0f, s.theme.accent, TextAlign::Center, true);
                r.drawText(std::filesystem::path(folder).filename().wstring(),
                           {row.left + 50.0f, row.top + 7.0f, row.right - 40.0f, row.top + 28.0f},
                           12.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
                r.drawText(folder, {row.left + 50.0f, row.top + 30.0f, row.right - 40.0f, row.bottom - 6.0f},
                           10.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
                r.drawText(L"›", {row.right - 34.0f, row.top + 13.0f, row.right - 12.0f, row.bottom - 8.0f},
                           16.0f, s.theme.fgTertiary, TextAlign::Center);
                continue;
            }
            const std::size_t trackIndex = static_cast<std::size_t>(rowIndex - dirCount);
            if (trackIndex >= tracks.size()) continue;
            const auto& track = s.localFileTracks[tracks[trackIndex]];
            paintRowSurface(r, s, row, 8.0f, false, true);
            paintCoverArt(r, s, {row.left + 8.0f, row.top + 7.0f, row.left + 47.0f, row.top + 46.0f},
                          track.coverSource, 6.0f, L"♫");
            r.drawText(track.title, {row.left + 58.0f, row.top + 7.0f, row.right - 132.0f, row.top + 27.0f},
                       12.2f, s.theme.fgPrimary, TextAlign::Left, true, true);
            r.drawText(track.artist + (track.album.empty() ? L"" : L"  ·  " + track.album),
                       {row.left + 58.0f, row.top + 29.0f, row.right - 132.0f, row.bottom - 7.0f},
                       10.3f, s.theme.fgTertiary, TextAlign::Left, false, true);
            r.drawText(formatPlaybackTime(track.durationMs),
                       {row.right - 112.0f, row.top + 16.0f, row.right - 12.0f, row.bottom - 13.0f},
                       10.0f, s.theme.fgTertiary, TextAlign::Right);
        }
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::LocalFiles);
}

void paintListeningStats(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"LISTENING STATS · YEAR IN REVIEW · HEATMAP · IMPORTS",
               {content.left, content.top + 1.0f, content.right, content.top + 18.0f},
               9.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
    r.drawText(L"Listening Stats", {content.left, content.top + 23.0f, content.right - 190.0f, content.top + 66.0f},
               36.0f, s.theme.fgPrimary, TextAlign::Left, true);

    constexpr std::array<std::wstring_view, 3> rangeLabels{L"Last 7 Days", L"Last 30 Days", L"All Time"};
    for (std::size_t i = 0; i < rangeLabels.size(); ++i) {
        const Rect button = listeningStatsRangeRect(content, i);
        const bool active = static_cast<int>(i) == s.listeningStatsRange;
        paintControlSurface(r, s, button, 8.0f, active, false, false);
        paintButtonLabel(r, rangeLabels[i], button, 11.0f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }

    const Rect yearButton = listeningStatsYearReviewRect(content);
    paintControlSurface(r, s, yearButton, 8.0f, true, false, false);
    paintButtonLabel(r, L"Open Year Review →", yearButton, 11.0f, s.theme.fgPrimary, true);

    const auto paintImportButton = [&](const Rect& bounds, std::wstring label, bool enabled = true) {
        paintControlSurface(r, s, bounds, 8.0f, false, false, !enabled);
        paintButtonLabel(r, label, bounds, 10.5f,
                         enabled ? s.theme.fgSecondary : s.theme.fgDisabled, enabled);
    };
    paintImportButton(listeningStatsLastfmImportRect(content), L"Import Last.fm files");
    paintImportButton(listeningStatsLastfmClearRect(content),
                      L"Clear Last.fm · " + std::to_wstring(s.lastfmImportedCount), s.lastfmImportedCount > 0);
    paintImportButton(listeningStatsListenBrainzImportRect(content), L"Import ListenBrainz files");
    paintImportButton(listeningStatsListenBrainzClearRect(content),
                      L"Clear ListenBrainz · " + std::to_wstring(s.listenBrainzImportedCount),
                      s.listenBrainzImportedCount > 0);
    if (!s.analyticsImportStatus.empty()) {
        r.drawText(s.analyticsImportStatus,
                   {content.left + 634.0f, content.top + 119.0f, content.right, content.top + 151.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
    }

    const int period = std::clamp(s.listeningStatsRange, 0, 2);
    const ListeningStatsRangeState& stats = s.listeningStats[static_cast<std::size_t>(period)];
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Stats)].offset;
    const Rect viewport = scrollMetrics(s, ScrollSurface::Stats).viewport;
    r.pushClip(viewport);

    const float kpiTop = content.top + 166.0f - scrollOffset;
    const float gap = 12.0f;
    const float kpiWidth = (content.width() - gap * 3.0f) / 4.0f;
    std::wostringstream hours;
    hours << std::fixed << std::setprecision(1) <<
        (static_cast<double>(stats.totalPlayedMs) / 3'600'000.0) << L" hrs";
    const std::array<std::pair<std::wstring_view, std::wstring>, 4> kpis{{
        {L"LISTENING TIME", hours.str()},
        {L"STREAMS", std::to_wstring(stats.streams)},
        {L"DISTINCT SONGS", std::to_wstring(stats.distinctTracks)},
        {L"DISTINCT ARTISTS", std::to_wstring(stats.distinctArtists)},
    }};
    for (std::size_t i = 0; i < kpis.size(); ++i) {
        const float left = content.left + static_cast<float>(i) * (kpiWidth + gap);
        const Rect card{left, kpiTop, left + kpiWidth, kpiTop + 82.0f};
        paintSurfaceCard(r, s, card, 12.0f);
        r.drawText(kpis[i].first, {card.left + 14.0f, card.top + 12.0f, card.right - 12.0f, card.top + 28.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(kpis[i].second, {card.left + 14.0f, card.top + 34.0f, card.right - 12.0f, card.bottom - 8.0f},
                   25.0f, s.theme.accent, TextAlign::Left, true, true, TextFont::Monospace);
    }

    const Rect heat{content.left, content.top + 262.0f - scrollOffset, content.right,
                    content.top + 450.0f - scrollOffset};
    paintSurfaceCard(r, s, heat, 12.0f);
    r.drawText(L"Listening Hours Heatmap", {heat.left + 16.0f, heat.top + 13.0f, heat.right - 16.0f, heat.top + 35.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Local time · Monday to Sunday", {heat.left + 16.0f, heat.top + 34.0f,
                                                   heat.right - 16.0f, heat.top + 49.0f},
               9.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);

    const int64_t maxCell = *std::max_element(stats.heatmapMs.begin(), stats.heatmapMs.end());
    constexpr std::array<const wchar_t*, 7> dayLabels{L"MON", L"TUE", L"WED", L"THU", L"FRI", L"SAT", L"SUN"};
    constexpr float cellSize = 14.0f;
    constexpr float cellGap = 3.0f;
    const float gridLeft = heat.left + 52.0f;
    const float gridTop = heat.top + 69.0f;
    for (const auto [hour, label] : std::array<std::pair<int, const wchar_t*>, 5>{{
             {0, L"00"}, {6, L"06"}, {12, L"12"}, {18, L"18"}, {23, L"23"}}}) {
        const float x = gridLeft + static_cast<float>(hour) * (cellSize + cellGap);
        r.drawText(label, {x, heat.top + 52.0f, x + 24.0f, heat.top + 66.0f},
                   8.0f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
    }
    for (std::size_t day = 0; day < dayLabels.size(); ++day) {
        const float y = gridTop + static_cast<float>(day) * (cellSize + cellGap);
        r.drawText(dayLabels[day], {heat.left + 14.0f, y, heat.left + 44.0f, y + cellSize},
                   8.0f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
        for (int hour = 0; hour < 24; ++hour) {
            const int64_t value = stats.heatmapMs[day * 24 + static_cast<std::size_t>(hour)];
            const float strength = maxCell > 0 ? std::sqrt(static_cast<float>(value) / static_cast<float>(maxCell)) : 0.0f;
            const Color color = value > 0 ? s.theme.accent.withAlpha(0.12f + 0.78f * strength)
                                          : s.theme.bgElevated;
            const float x = gridLeft + static_cast<float>(hour) * (cellSize + cellGap);
            r.fillRect({x, y, x + cellSize, y + cellSize}, color, 3.0f);
        }
    }

    const float rankingTop = content.top + 464.0f - scrollOffset;
    const float rankingWidth = (content.width() - gap * 2.0f) / 3.0f;
    const auto paintRanking = [&](const Rect& panel, std::wstring_view title,
                                  const std::vector<ListeningStatsRowState>& rows) {
        paintSurfaceCard(r, s, panel, 12.0f);
        r.drawText(title, {panel.left + 15.0f, panel.top + 13.0f, panel.right - 15.0f, panel.top + 37.0f},
                   14.0f, s.theme.fgPrimary, TextAlign::Left, true);
        if (rows.empty()) {
            r.drawText(L"No plays in this period.", {panel.left + 15.0f, panel.top + 48.0f,
                                                       panel.right - 15.0f, panel.top + 72.0f},
                       11.0f, s.theme.fgTertiary);
            return;
        }
        for (std::size_t i = 0; i < rows.size() && i < 5; ++i) {
            const float rowTop = panel.top + 44.0f + static_cast<float>(i) * 34.0f;
            r.drawText(std::to_wstring(i + 1), {panel.left + 14.0f, rowTop + 1.0f,
                                                panel.left + 36.0f, rowTop + 19.0f},
                       9.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
            r.drawText(rows[i].title, {panel.left + 40.0f, rowTop, panel.right - 12.0f, rowTop + 18.0f},
                       11.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
            r.drawText(rows[i].detail, {panel.left + 40.0f, rowTop + 17.0f, panel.right - 12.0f, rowTop + 31.0f},
                       9.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
        }
    };
    paintRanking({content.left, rankingTop, content.left + rankingWidth, rankingTop + 222.0f},
                 L"Top Artists", stats.topArtists);
    paintRanking({content.left + rankingWidth + gap, rankingTop, content.left + rankingWidth * 2.0f + gap,
                  rankingTop + 222.0f}, L"Top Songs", stats.topTracks);
    paintRanking({content.left + (rankingWidth + gap) * 2.0f, rankingTop, content.right,
                  rankingTop + 222.0f}, L"Top Albums", stats.topAlbums);

    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Stats);
}

void paintNewReleases(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"NEW RELEASES \u00B7 SPOTIFY & OPEN CATALOG",
               {content.left, content.top + 1.0f, content.right, content.top + 18.0f},
               9.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
    r.drawText(L"New Releases", {content.left, content.top + 20.0f, content.right, content.top + 68.0f},
               40.0f, s.theme.fgPrimary, TextAlign::Left, true);

    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::NewReleases)].offset;
    const Rect viewport = scrollMetrics(s, ScrollSurface::NewReleases).viewport;
    r.pushClip(viewport);
    if (s.newReleases.empty()) {
        const std::wstring message = s.newReleasesLoading
            ? L"Finding new releases…"
            : !s.newReleasesStatus.empty() ? s.newReleasesStatus
                                           : L"No new releases are available right now.";
        r.drawText(message, {content.left + 10.0f, content.top + 146.0f,
                             content.right - 10.0f, content.top + 184.0f},
                   14.0f, s.newReleasesLoading ? s.theme.fgTertiary : s.theme.fgSecondary,
                   TextAlign::Left, false, true);
    } else {
        const int columns = newReleaseColumnCount(content);
        const VisibleRows rows = visibleRows(s, ScrollSurface::NewReleases);
        const std::size_t end = (std::min)(static_cast<std::size_t>(rows.first + rows.count),
            (s.newReleases.size() + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));
        for (std::size_t row = static_cast<std::size_t>(rows.first); row < end; ++row) {
            for (int column = 0; column < columns; ++column) {
                const std::size_t index = row * static_cast<std::size_t>(columns) + static_cast<std::size_t>(column);
                if (index >= s.newReleases.size()) break;
                const Rect card = newReleaseCardRect(content, index, scrollOffset);
                paintSurfaceCard(r, s, card, 12.0f, true);
                const Rect art = newReleaseArtRect(content, index, scrollOffset);
                r.fillElevationShadow(art, 8.0f, s.theme.surfaceShadow.withAlpha(0.18f), 5.0f, 2.0f);
                r.fillRect(art, s.theme.bgOverlay, 8.0f);
                paintCoverArt(r, s, art, s.newReleases[index].coverSource, 8.0f, L"\u266B",
                              coverFlightOriginOpacity(s, Route::Album, art));
                r.drawText(s.newReleases[index].title,
                           {card.left + 12.0f, art.bottom + 10.0f, card.right - 12.0f, art.bottom + 30.0f},
                           13.0f, s.theme.fgPrimary, TextAlign::Left, true, false);
                r.drawText(s.newReleases[index].subtitle,
                           {card.left + 12.0f, art.bottom + 32.0f, card.right - 12.0f, card.bottom - 10.0f},
                           10.5f, s.theme.fgSecondary, TextAlign::Left, false, true);
            }
        }
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::NewReleases);
}

void paintYearReview(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Your Year in Music", {content.left, content.top + 20.0f, content.right, content.top + 58.0f},
               28.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(s.yearReviewYear > 0 ? std::to_wstring(s.yearReviewYear) + L" · a look back at your listening"
                                    : L"A look back at your listening",
               {content.left, content.top + 62.0f, content.right, content.top + 86.0f}, 12.5f,
               s.theme.fgSecondary);

    const Rect card{content.left, content.top + 106.0f, content.right, content.bottom - 82.0f};
    paintSurfaceCard(r, s, card, 18.0f);
    if (s.yearReviewSlides.empty()) {
        r.drawText(L"No listening history for a Year Review yet.",
                   {card.left + 32.0f, card.top + 78.0f, card.right - 32.0f, card.top + 118.0f},
                   24.0f, s.theme.fgPrimary, TextAlign::Center, true);
        r.drawText(L"Play music or import a Last.fm / ListenBrainz history file from Library.",
                   {card.left + 32.0f, card.top + 130.0f, card.right - 32.0f, card.top + 160.0f},
                   13.0f, s.theme.fgSecondary, TextAlign::Center);
    } else {
        const std::size_t index = static_cast<std::size_t>(std::clamp(
            s.yearReviewSlide, 0, static_cast<int>(s.yearReviewSlides.size()) - 1));
        const auto& slide = s.yearReviewSlides[index];
        const uint64_t elapsed = s.animationTimeMs >= s.yearReviewSlideStartedAtMs
                                     ? s.animationTimeMs - s.yearReviewSlideStartedAtMs : 0;
        const float fade = (s.reduceMotion || s.yearReviewSlideStartedAtMs == 0)
                               ? 1.0f
                               : std::clamp(static_cast<float>(elapsed) / 300.0f, 0.0f, 1.0f);
        const float inset = card.width() < 700.0f ? 22.0f : 36.0f;
        const bool compactYear = card.height() < 340.0f;
        const float coverRight = card.width() < 700.0f ? card.left + 178.0f : card.left + 232.0f;
        const Rect cover{card.left + inset, card.top + inset, coverRight, card.bottom - inset};
        r.fillRect(cover, s.theme.accent.withAlpha(0.22f), 14.0f);
        r.strokeRect(cover, s.theme.accent.withAlpha(0.48f), 1.0f, 14.0f);
        r.drawText(L"OT", {cover.left + 8.0f, cover.top + (compactYear ? 14.0f : 20.0f), cover.right - 8.0f, cover.top + 82.0f},
                   compactYear ? 40.0f : 50.0f, s.theme.accent.withAlpha(fade), TextAlign::Center, true, false,
                   ot::gfx::TextFont::Monospace);
        r.drawText(std::to_wstring(index + 1) + L" / " + std::to_wstring(s.yearReviewSlides.size()),
                   {cover.left + 8.0f, cover.bottom - 40.0f, cover.right - 8.0f, cover.bottom - 14.0f},
                   11.0f, s.theme.fgSecondary, TextAlign::Center, true, false,
                   ot::gfx::TextFont::Monospace);
        const float textLeft = cover.right + (card.width() < 700.0f ? 28.0f : 48.0f);
        const float textRight = card.right - inset;
        const float eyebrowTop = card.top + (compactYear ? 26.0f : 72.0f);
        const float headlineTop = card.top + (compactYear ? 52.0f : 112.0f);
        const float headlineBottom = card.top + (compactYear ? 140.0f : 236.0f);
        const float detailTop = card.top + (compactYear ? 146.0f : 246.0f);
        r.drawText(slide.eyebrow, {textLeft, eyebrowTop, textRight, eyebrowTop + 24.0f},
                   12.0f, s.theme.accent.withAlpha(fade), TextAlign::Left, true, false,
                   ot::gfx::TextFont::Monospace);
        r.drawText(slide.headline, {textLeft, headlineTop, textRight, headlineBottom},
                   compactYear ? 26.0f : 36.0f, s.theme.fgPrimary.withAlpha(fade), TextAlign::Left, true);
        r.drawText(slide.detail, {textLeft, detailTop, textRight, card.bottom - 40.0f},
                   compactYear ? 13.5f : 16.0f, s.theme.fgSecondary.withAlpha(fade),
                   TextAlign::Left, false, true);
        const float dotGap = 14.0f;
        const float dotStart = (card.left + card.right - static_cast<float>(s.yearReviewSlides.size() - 1) * dotGap) * 0.5f;
        for (std::size_t i = 0; i < s.yearReviewSlides.size(); ++i) {
            const float x = dotStart + static_cast<float>(i) * dotGap;
            r.fillRect({x, card.bottom - 24.0f, x + 6.0f, card.bottom - 18.0f},
                       i == index ? s.theme.accent : s.theme.fgTertiary.withAlpha(0.42f), 3.0f);
        }
    }

    const auto paintButton = [&](const Rect& bounds, std::wstring_view text, bool primary = false) {
        paintControlSurface(r, s, bounds, 8.0f, false, primary, false);
        paintButtonLabel(r, text, bounds, 11.0f, primary ? s.theme.onAccent : s.theme.fgSecondary, primary);
    };
    paintButton(yearReviewBackRect(content), L"Back to Library");
    paintButton(yearReviewPreviousRect(content), L"Previous");
    paintButton(yearReviewNextRect(content), L"Next", true);
    paintButton(yearReviewLocalExportRect(content), L"Save local list");
    paintButton(yearReviewSpotifyExportRect(content), s.yearReviewExportBusy ? L"Saving…" : L"Spotify");
    if (!s.yearReviewStatus.empty()) {
        r.drawText(s.yearReviewStatus,
                   {content.left + 168.0f, content.bottom - 44.0f, content.right - 410.0f, content.bottom - 18.0f},
                   10.5f, s.theme.fgTertiary);
    }
}

void paintAlbumPage(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const Rect back = albumBackRect(content);
    paintControlSurface(r, s, back, 8.0f, false, false, false);
    paintButtonLabel(r, L"Back", back, 12.0f, s.theme.fgSecondary, true);

    const Rect queue = albumQueueRect(content, s.albumIsPlaylist);
    paintControlSurface(r, s, queue, 8.0f, !s.albumTracks.empty(), false, s.albumTracks.empty());
    paintButtonLabel(r, s.albumIsPlaylist ? L"Add playlist to queue" : L"Add album to queue", queue, 11.0f,
                     s.albumTracks.empty() ? s.theme.fgTertiary : s.theme.fgPrimary,
                     !s.albumTracks.empty());
    if (s.albumIsPlaylist) {
        const Rect openSpotify = albumSpotifyOpenRect(content);
        paintControlSurface(r, s, openSpotify, 8.0f, false, false, false);
        paintButtonLabel(r, L"Open in Spotify", openSpotify, 10.5f, s.theme.fgSecondary, true);
    }

    const Rect hero{content.left, content.top + 68.0f, content.right, content.top + 284.0f};
    r.fillVerticalGradient(hero, s.theme.headerWash, s.theme.bgRaised, 14.0f);
    if (!s.albumCover.empty()) r.drawCachedCover(s.albumCover, hero, 0.16f, 14.0f);
    r.fillRect(hero, s.theme.bgRaised.withAlpha(0.76f), 14.0f);
    r.fillRect({hero.left + 12.0f, hero.top, hero.right - 12.0f, hero.top + 1.0f}, s.theme.surfaceTopHighlight);
    const Rect cover = albumCoverRect(content);
    const float coverOpacity = coverFlightTargetOpacity(s, Route::Album);
    r.fillElevationShadow(cover, 10.0f, s.theme.surfaceShadow, 8.0f, 3.0f);
    paintCoverArt(r, s, cover, s.albumCover, 10.0f, L"\u266B", coverOpacity);
    r.drawText(s.albumIsPlaylist ? L"SPOTIFY PLAYLIST" : L"ALBUM",
               {hero.left + 218.0f, hero.top + 22.0f, hero.right - 22.0f, hero.top + 42.0f},
               10.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    r.drawText(s.albumName.empty() ? (s.albumIsPlaylist ? L"Spotify Playlist" : L"Album") : s.albumName,
               {hero.left + 216.0f, hero.top + 47.0f, hero.right - 24.0f, hero.top + 99.0f},
               31.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
    r.drawText(s.albumArtist,
               {hero.left + 218.0f, hero.top + 107.0f, hero.right - 24.0f, hero.top + 131.0f},
               14.0f, s.theme.fgSecondary, TextAlign::Left, true, true);
    std::wstring facts;
    if (!s.albumDate.empty()) facts = s.albumDate;
    if (!s.albumLabel.empty()) {
        if (!facts.empty()) facts += L"  ·  ";
        facts += s.albumLabel;
    }
    if (!s.albumTracks.empty()) {
        if (!facts.empty()) facts += L"  ·  ";
        facts += std::to_wstring(s.albumTracks.size()) + L" tracks";
    }
    r.drawText(facts, {hero.left + 218.0f, hero.top + 137.0f, hero.right - 24.0f, hero.top + 159.0f},
               11.5f, s.theme.fgTertiary, TextAlign::Left, false, true);
    r.drawText(s.albumIsPlaylist ? L"Choose a track to add it to your queue."
                                 : L"Downloaded audio plays locally; cloud tracks are added to the queue.",
               {hero.left + 218.0f, hero.top + 170.0f, hero.right - 24.0f, hero.top + 195.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Left, false, true);

    if (s.albumLoading) {
        if (!s.albumStatus.empty())
            r.drawText(s.albumStatus, {content.left + 2.0f, content.top + 290.0f,
                                       content.right - 12.0f, content.top + 308.0f},
                       10.5f, s.theme.fgTertiary);
        const float offset = s.scrolls[scrollIndex(ScrollSurface::Album)].offset;
        const int skeletonRows = s.albumIsPlaylist ? 8 : 5;
        for (int i = 0; i < skeletonRows; ++i) {
            const Rect row = albumTrackRowRect(content, i, offset);
            r.fillRect(row, s.theme.bgRaised, 8.0f);
            r.fillRect({row.left + 14.0f, row.top + 19.0f, row.left + 36.0f, row.top + 31.0f},
                       s.theme.skeletonBase, 4.0f);
            r.fillRect({row.left + 52.0f, row.top + 13.0f, row.left + 300.0f, row.top + 25.0f},
                       s.theme.skeletonBase, 4.0f);
            r.fillRect({row.left + 52.0f, row.top + 31.0f, row.left + 220.0f, row.top + 39.0f},
                       s.theme.skeletonBase, 4.0f);
        }
        return;
    }
    if (!s.albumStatus.empty())
        r.drawText(s.albumStatus, {content.left + 2.0f, content.top + 290.0f,
                                   content.right - 12.0f, content.top + 308.0f},
                   10.5f, s.theme.fgTertiary);
    if (s.albumTracks.empty()) {
        const Rect empty{content.left, content.top + 310.0f, content.right, content.top + 390.0f};
        paintSurfaceCard(r, s, empty, 10.0f);
        r.drawText(s.albumStatus.empty() ? L"No playable tracks listed" : s.albumStatus,
                   {empty.left + 20.0f, empty.top + 23.0f, empty.right - 20.0f, empty.top + 51.0f},
                   14.0f, s.theme.fgSecondary, TextAlign::Center, true, true);
        return;
    }

    const auto range = visibleRows(s, ScrollSurface::Album);
    const auto& scroll = s.scrolls[scrollIndex(ScrollSurface::Album)];
    const auto metrics = scrollMetrics(s, ScrollSurface::Album);
    r.pushClip(metrics.viewport);
    for (int i = range.first; i < range.first + range.count; ++i) {
        const auto& track = s.albumTracks[static_cast<std::size_t>(i)];
        const Rect row = albumTrackRowRect(content, i, scroll.offset);
        paintRowSurface(r, s, row, 8.0f, false, true);
        const std::wstring number = track.trackNumber > 0 ? std::to_wstring(track.trackNumber)
                                                           : std::to_wstring(i + 1);
        r.drawText(number, {row.left + 8.0f, row.top + 14.0f, row.left + 40.0f, row.bottom - 8.0f},
                   11.0f, s.theme.fgTertiary, TextAlign::Center);
        r.drawText(track.title.empty() ? L"Untitled track" : track.title,
                   {row.left + 46.0f, row.top + 7.0f, row.right - 160.0f, row.top + 29.0f},
                   12.5f, s.theme.fgPrimary, TextAlign::Left, true, true);
        r.drawText(track.artist,
                   {row.left + 46.0f, row.top + 29.0f, row.right - 160.0f, row.bottom - 5.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left, false, true);
        r.drawText(track.localPath.empty() ? L"Queue" : L"Play",
                   {row.right - 126.0f, row.top + 15.0f, row.right - 72.0f, row.bottom - 13.0f},
                   10.0f, track.localPath.empty() ? s.theme.fgTertiary : s.theme.accent,
                   TextAlign::Center, true);
        r.drawText(formatPlaybackTime(track.durationMs),
                   {row.right - 68.0f, row.top + 14.0f, row.right - 12.0f, row.bottom - 8.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Album);
}

void paintArtistPage(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    paintButtonLabel(r, L"Back", artistBackRect(content), 12.0f, s.theme.fgSecondary, true);
    r.strokeRect(artistBackRect(content), s.theme.hairlineDefault, 1.0f, 8.0f);
    r.fillRect(artistQueueTopTracksRect(content), s.theme.accent.withAlpha(0.16f), 8.0f);
    r.strokeRect(artistQueueTopTracksRect(content), s.theme.accent, 1.0f, 8.0f);
    paintButtonLabel(r, L"Queue top tracks", artistQueueTopTracksRect(content), 11.5f,
                     s.theme.fgPrimary, true);

    const Rect hero{content.left, content.top + 72.0f, content.right, content.top + 222.0f};
    r.fillRect(hero, s.theme.bgRaised, 16.0f);
    if (!s.artistImage.empty()) r.drawCachedCover(s.artistImage, hero, 0.24f, 16.0f);
    r.fillRect(hero, s.theme.bgRaised.withAlpha(0.70f), 16.0f);
    r.drawText(s.artistName.empty() ? L"Artist" : s.artistName,
               {hero.left + 24.0f, hero.top + 28.0f, hero.right - 24.0f, hero.top + 82.0f}, 34.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    std::wstring facts = s.artistCountry.empty() ? L"Artist" : s.artistCountry;
    if (s.artistMonthlyListeners > 0)
        facts += L"  •  " + std::to_wstring(s.artistMonthlyListeners) + L" monthly listeners";
    r.drawText(facts, {hero.left + 26.0f, hero.top + 91.0f, hero.right - 24.0f, hero.top + 115.0f},
               12.0f, s.theme.fgSecondary);

    if (s.artistLoading || !s.artistStatus.empty())
        r.drawText(s.artistStatus, {content.left, content.top + 230.0f, content.right, content.top + 254.0f},
                   11.5f, s.theme.fgTertiary);
    if (s.artistLoading) return;
    if (s.artistId.empty()) {
        r.drawText(L"Choose an artist from Search to see top songs, releases, biography and similar artists.",
                   {content.left + 12.0f, content.top + 236.0f, content.right - 12.0f, content.top + 270.0f},
                   12.5f, s.theme.fgSecondary, TextAlign::Center);
        return;
    }

    const float columnGap = 18.0f;
    const float mid = content.left + (content.width() - columnGap) * 0.52f;
    const Rect tracks{content.left, content.top + 260.0f, mid, content.bottom - 108.0f};
    const Rect releases{mid + columnGap, content.top + 260.0f, content.right, content.bottom - 108.0f};
    r.fillRect(tracks, s.theme.bgRaised, 12.0f);
    r.fillRect(releases, s.theme.bgRaised, 12.0f);
    r.drawText(L"TOP SONGS", {tracks.left + 16.0f, tracks.top + 14.0f, tracks.right - 16.0f, tracks.top + 36.0f},
               11.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    r.drawText(L"ABOUT & RELEASES", {releases.left + 16.0f, releases.top + 14.0f,
                                    releases.right - 16.0f, releases.top + 36.0f},
               11.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    const std::size_t trackCount = (std::min<std::size_t>)(s.artistTopTracks.size(), 7);
    for (std::size_t i = 0; i < trackCount; ++i) {
        const float y = tracks.top + 48.0f + static_cast<float>(i) * 35.0f;
        r.drawText(std::to_wstring(i + 1), {tracks.left + 14.0f, y, tracks.left + 39.0f, y + 24.0f},
                   11.0f, s.theme.fgTertiary, TextAlign::Center);
        r.drawText(s.artistTopTracks[i].title, {tracks.left + 46.0f, y, tracks.right - 16.0f, y + 24.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, true);
    }
    r.drawText(s.artistBio.empty() ? L"Artist biography is not available from this catalog." : s.artistBio,
               {releases.left + 16.0f, releases.top + 48.0f, releases.right - 16.0f, releases.top + 122.0f},
               11.0f, s.theme.fgSecondary, TextAlign::Left, false, true);
    float releaseY = releases.top + 132.0f;
    const auto paintReleases = [&](const std::vector<ArtistReleaseUiState>& list, std::wstring_view label,
                                   bool singles) {
        if (list.empty()) return;
        r.drawText(label, {releases.left + 16.0f, releaseY, releases.right - 16.0f, releaseY + 20.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        releaseY += 22.0f;
        for (std::size_t i = 0; i < list.size() && i < 3; ++i) {
            const std::wstring text = list[i].title + (list[i].year.empty() ? L"" : L"  •  " + list[i].year);
            const Rect row = artistReleaseRect(content, i, singles, s.artistAlbums.size());
            if (!list[i].id.empty()) {
                r.fillRect(row, s.theme.bgElevated.withAlpha(0.72f), 5.0f);
                const Rect cover = artistReleaseCoverRect(row);
                paintCoverArt(r, s, cover, list[i].cover, 3.0f, L"\u266B",
                              coverFlightOriginOpacity(s, Route::Album, cover));
                r.drawText(text + L"  ›", {cover.right + 6.0f, row.top + 2.0f, row.right - 5.0f, row.bottom - 2.0f},
                           10.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
            } else {
                r.drawText(text, {row.left, row.top + 2.0f, row.right, row.bottom - 2.0f},
                           10.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
            }
            releaseY += 22.0f;
        }
    };
    paintReleases(s.artistAlbums, L"ALBUMS", false);
    paintReleases(s.artistSingles, L"SINGLES & EPS", true);
    if (!s.artistSimilar.empty()) {
        r.drawText(L"SIMILAR ARTISTS", {releases.left + 16.0f, releases.bottom - 51.0f,
                                        releases.right - 16.0f, releases.bottom - 33.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        for (std::size_t i = 0; i < s.artistSimilar.size() && i < 4; ++i) {
            const Rect item = artistSimilarRect(content, i);
            paintControlSurface(r, s, item, 6.0f, false, false, false);
            r.drawText(s.artistSimilar[i], {item.left + 3.0f, item.top + 5.0f, item.right - 3.0f,
                                            item.bottom - 3.0f},
                       8.5f, s.theme.accent, TextAlign::Center, true);
        }
    }
    if (!s.artistEvents.empty()) {
        r.drawText(L"Upcoming: " + s.artistEvents.front(),
                   {content.left, content.bottom - 84.0f, content.right, content.bottom - 62.0f},
                   11.0f, s.theme.fgSecondary);
    }
}

void paintProfilePage(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Your Profile", {content.left, content.top + 20.0f, content.right, content.top + 60.0f},
               28.0f, s.theme.fgPrimary, TextAlign::Left, true);
    if (s.profileLoading) {
        r.drawText(L"Loading your Spotify profile…",
                   {content.left, content.top + 86.0f, content.right, content.top + 112.0f},
                   12.5f, s.theme.fgSecondary);
        return;
    }
    if (s.profileName.empty()) {
        r.fillRect({content.left, content.top + 82.0f, content.right, content.top + 186.0f},
                   s.theme.bgRaised, 14.0f);
        r.drawText(s.profileStatus.empty() ? L"Connect Spotify to open your user profile."
                                           : s.profileStatus,
                   {content.left + 20.0f, content.top + 104.0f, content.right - 20.0f, content.top + 138.0f},
                   14.0f, s.theme.fgSecondary, TextAlign::Center);
        return;
    }

    const Rect hero{content.left, content.top + 78.0f, content.right, content.top + 216.0f};
    r.fillRect(hero, s.theme.bgRaised, 14.0f);
    paintCoverArt(r, s, {hero.left + 20.0f, hero.top + 20.0f, hero.left + 118.0f, hero.top + 118.0f},
                  s.profileImage, 49.0f, L"\u266B");
    std::wstring name = s.profileName;
    if (s.profileVerified) name += L"  \u2713";
    r.drawText(name, {hero.left + 140.0f, hero.top + 28.0f, hero.right - 20.0f, hero.top + 66.0f},
               24.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring followerText = s.profileFollowers >= 0
                                          ? std::to_wstring(s.profileFollowers) + L" followers"
                                          : L"Followers unavailable";
    const std::wstring followingText = s.profileFollowing >= 0
                                           ? std::to_wstring(s.profileFollowing) + L" following"
                                           : L"Following unavailable";
    r.drawText(L"@" + s.profileUsername + L"  \u2022  " + followerText + L"  \u2022  " + followingText,
               {hero.left + 142.0f, hero.top + 72.0f, hero.right - 20.0f, hero.top + 98.0f},
               11.5f, s.theme.fgSecondary);
    const std::wstring playlistsText = s.profilePublicPlaylists >= 0
                                           ? std::to_wstring(s.profilePublicPlaylists) + L" public playlists"
                                           : L"Public playlist count unavailable";
    r.drawText(playlistsText,
               {hero.left + 142.0f, hero.top + 101.0f, hero.right - 20.0f, hero.top + 122.0f},
               10.5f, s.theme.fgTertiary);
    r.drawText(L"PUBLIC PLAYLISTS", {content.left, content.top + 222.0f, content.right,
                                    content.top + 242.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    for (std::size_t i = 0; i < s.profilePlaylists.size() && i < 6; ++i) {
        const auto& item = s.profilePlaylists[i];
        const Rect row = profilePlaylistRect(content, i);
        r.fillRect(row, s.theme.bgRaised, 9.0f);
        const Rect cover = profilePlaylistCoverRect(row);
        paintCoverArt(r, s, cover, item.cover, 6.0f,
                      L"\u266B", coverFlightOriginOpacity(s, Route::Album, cover));
        r.drawText(item.title, {row.left + 62.0f, row.top + 8.0f, row.right - 220.0f, row.top + 29.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(item.owner + L"  \u2022  " + std::to_wstring(item.trackCount) + L" tracks",
                   {row.left + 62.0f, row.top + 30.0f, row.right - 220.0f, row.bottom - 6.0f},
                   10.5f, s.theme.fgTertiary);
        r.drawText(L"Open", {row.right - 84.0f, row.top + 12.0f, row.right - 12.0f, row.bottom - 12.0f},
                   10.5f, s.theme.accent, TextAlign::Center, true);
    }
    if (!s.profileStatus.empty())
        r.drawText(s.profileStatus, {content.left, content.bottom - 34.0f, content.right, content.bottom - 10.0f},
                   10.5f, s.theme.fgTertiary);
}

void paintTrackInfo(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    paintControlSurface(r, s, trackInfoBackRect(content), 8.0f, false, false, false);
    paintButtonLabel(r, L"Back", trackInfoBackRect(content), 11.5f, s.theme.fgSecondary, true);
    r.drawText(L"Credits & facts", {content.left, content.top + 64.0f, content.right, content.top + 102.0f},
               28.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(s.trackInfoTitle + (s.trackInfoArtist.empty() ? L"" : L"  •  " + s.trackInfoArtist) +
                   (s.trackInfoAlbum.empty() ? L"" : L"  •  " + s.trackInfoAlbum),
               {content.left, content.top + 106.0f, content.right, content.top + 130.0f},
               11.5f, s.theme.fgSecondary);
    if (s.trackInfoLoading) {
        r.drawText(L"Looking up credits and Genius facts…",
                   {content.left, content.top + 150.0f, content.right, content.top + 180.0f},
                   12.5f, s.theme.fgTertiary);
        return;
    }
    const float gap = 18.0f;
    const float mid = content.left + (content.width() - gap) * 0.52f;
    const Rect left{content.left, content.top + 142.0f, mid, content.bottom - 18.0f};
    const Rect right{mid + gap, content.top + 142.0f, content.right, content.bottom - 18.0f};
    paintSurfaceCard(r, s, left, 12.0f);
    paintSurfaceCard(r, s, right, 12.0f);
    r.drawText(L"RECORDING CREDITS", {left.left + 16.0f, left.top + 14.0f, left.right - 16.0f, left.top + 34.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    r.drawText(s.trackInfoProvider.empty() ? L"MusicBrainz" : s.trackInfoProvider,
               {left.left + 16.0f, left.top + 38.0f, left.right - 16.0f, left.top + 58.0f},
               10.0f, s.theme.accent);
    if (s.trackCredits.empty()) {
        r.drawText(L"No recording credits were returned for this track.",
                   {left.left + 16.0f, left.top + 72.0f, left.right - 16.0f, left.top + 104.0f},
                   12.0f, s.theme.fgSecondary, TextAlign::Left, false, true);
    }
    for (std::size_t i = 0; i < s.trackCredits.size() && i < 13; ++i) {
        const auto& row = s.trackCredits[i];
        const float y = left.top + 64.0f + static_cast<float>(i) * 38.0f;
        r.drawText(row.group, {left.left + 16.0f, y, left.left + 124.0f, y + 18.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(row.name, {left.left + 132.0f, y, left.right - 16.0f, y + 19.0f},
                   11.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(row.roles, {left.left + 132.0f, y + 17.0f, left.right - 16.0f, y + 34.0f},
                   9.0f, s.theme.fgTertiary);
    }
    r.drawText(L"GENIUS LYRIC FACTS", {right.left + 16.0f, right.top + 14.0f,
                                      right.right - 16.0f, right.top + 34.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    if (s.geniusFacts.empty()) {
        r.drawText(L"No matching Genius lyric snippets were found.",
                   {right.left + 16.0f, right.top + 48.0f, right.right - 16.0f, right.top + 82.0f},
                   12.0f, s.theme.fgSecondary, TextAlign::Left, false, true);
    }
    for (std::size_t i = 0; i < s.geniusFacts.size() && i < 4; ++i) {
        const auto& fact = s.geniusFacts[i];
        const float y = right.top + 48.0f + static_cast<float>(i) * 118.0f;
        r.drawText(fact.title, {right.left + 16.0f, y, right.right - 16.0f, y + 24.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(fact.artist, {right.left + 16.0f, y + 23.0f, right.right - 16.0f, y + 42.0f},
                   10.0f, s.theme.accent);
        r.drawText(fact.snippet, {right.left + 16.0f, y + 45.0f, right.right - 16.0f, y + 110.0f},
                   10.0f, s.theme.fgSecondary, TextAlign::Left, false, true);
    }
    if (!s.trackInfoStatus.empty())
        r.drawText(s.trackInfoStatus, {content.left, content.bottom - 16.0f, content.right, content.bottom + 4.0f},
                   9.5f, s.theme.fgTertiary);
}

void paintSmartLists(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const auto button = [&](const Rect& rect, std::wstring_view label, bool active = false) {
        paintControlSurface(r, s, rect, 8.0f, active, false, false);
        paintButtonLabel(r, label, rect, 10.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    };
    button(smartListsBackRect(content), L"Back to Library");
    r.drawText(L"Smart Lists & Rule Builder", {content.left + 144.0f, content.top + 12.0f,
               content.right - 180.0f, content.top + 48.0f}, 22.0f, s.theme.fgPrimary, TextAlign::Left, true);
    button(smartListsStationMixRect(content), L"StationMix");

    const float paneW = smartListPaneWidth(content) + 12.0f;
    const Rect listPane{content.left, content.top + 66.0f, content.left + paneW, content.bottom - 14.0f};
    const Rect editorPane{content.left + paneW + 16.0f, content.top + 66.0f, content.right, content.bottom - 14.0f};
    paintSurfaceCard(r, s, listPane, 12.0f);
    paintSurfaceCard(r, s, editorPane, 12.0f);
    button(smartListsCreateRect(content), L"+ Create smart list");
    const Rect name = smartListsNameRect(content);
    paintInputSurface(r, s, name, s.smartListNameFocused, 8.0f);
    r.drawText(s.smartListNameInput.empty() && !s.smartListNameFocused ? L"List name" : s.smartListNameInput,
               {name.left + 10.0f, name.top + 10.0f, name.right - 8.0f, name.bottom - 6.0f},
               11.0f, s.smartListNameInput.empty() && !s.smartListNameFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    button(smartListsImportRect(content), L"Import JSON");
    button(smartListsExportRect(content), L"Export JSON");
    button(smartListsAddGroupRect(content), s.smartListAnyGroup ? L"Add Any group" : L"Add All group",
           s.smartListAnyGroup);
    button(smartListsAddRuleRect(content), L"Add rule", true);

    const float rowTop = listPane.top + 52.0f;
    const std::size_t shownLists = (std::min<std::size_t>)(s.smartRuleLists.size(), 10);
    for (std::size_t i = 0; i < shownLists; ++i) {
        const Rect row{listPane.left + 10.0f, rowTop + static_cast<float>(i) * 48.0f,
                       listPane.right - 10.0f, rowTop + 42.0f + static_cast<float>(i) * 48.0f};
        const bool selected = static_cast<int>(i) == s.smartListSelectedIndex;
        r.fillRect(row, selected ? s.theme.accent.withAlpha(0.14f) : s.theme.bgSunken, 7.0f);
        r.strokeRect(row, selected ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 7.0f);
        r.drawText(ot::core::toWide(s.smartRuleLists[i].name), {row.left + 9.0f, row.top + 5.0f, row.right - 8.0f, row.top + 23.0f},
                   10.5f, selected ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Left, true);
        r.drawText(std::to_wstring(s.smartRuleLists[i].lastCount) + L" matching tracks",
                   {row.left + 9.0f, row.top + 23.0f, row.right - 8.0f, row.bottom - 3.0f},
                   9.0f, s.theme.fgTertiary);
    }
    if (shownLists == 0)
        r.drawText(L"Create a list to start building a dynamic playlist.",
                   {listPane.left + 14.0f, rowTop + 4.0f, listPane.right - 14.0f, rowTop + 62.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left, false, true);

    if (s.smartListSelectedIndex >= 0 && s.smartListSelectedIndex < static_cast<int>(s.smartRuleLists.size())) {
        const auto& list = s.smartRuleLists[static_cast<std::size_t>(s.smartListSelectedIndex)];
        button(smartListsFieldRect(content), L"Field: " + ot::core::toWide(s.smartListField));
        button(smartListsOperatorRect(content), L"Operator: " + ot::core::toWide(s.smartListOperator));
        const Rect value = smartListsValueRect(content);
        r.fillRect(value, s.theme.bgSunken, 8.0f);
        r.strokeRect(value, s.smartListValueFocused ? s.theme.accent : s.theme.hairlineDefault,
                     s.smartListValueFocused ? 1.5f : 1.0f, 8.0f);
        r.drawText(s.smartListValueInput.empty() && !s.smartListValueFocused ? L"Rule value" : s.smartListValueInput,
                   {value.left + 10.0f, value.top + 9.0f, value.right - 8.0f, value.bottom - 6.0f},
                   10.5f, s.smartListValueInput.empty() && !s.smartListValueFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
        button(smartListsDeleteRect(content), L"Delete list");
        float y = editorPane.top + (content.width() < 900.0f ? 132.0f : 104.0f);
        for (std::size_t groupIndex = 0; groupIndex < list.groups.size() && groupIndex < 5; ++groupIndex) {
            const auto& group = list.groups[groupIndex];
            r.drawText(group.matchAny ? L"ANY OF THESE" : L"ALL OF THESE",
                       {editorPane.left + 14.0f, y, editorPane.right - 14.0f, y + 18.0f},
                       9.0f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
            y += 20.0f;
            for (std::size_t ruleIndex = 0; ruleIndex < group.rules.size() && ruleIndex < 12; ++ruleIndex) {
                const auto& rule = group.rules[ruleIndex];
                const Rect row{editorPane.left + 14.0f, y, editorPane.right - 14.0f, y + 28.0f};
                r.fillRect(row, s.theme.bgSunken, 6.0f);
                r.drawText(ot::core::toWide(rule.field + "  " + rule.op + "  " + rule.value1),
                           {row.left + 8.0f, row.top + 4.0f, row.right - 10.0f, row.bottom - 4.0f},
                           10.0f, s.theme.fgSecondary);
                y += 32.0f;
            }
            y += 4.0f;
        }
        if (list.groups.empty() && list.rules.empty())
            r.drawText(L"Add All/Any groups, then add rules. Results update from your listening history.",
                       {editorPane.left + 14.0f, y, editorPane.right - 14.0f, y + 44.0f},
                       10.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
        const float resultTop = (std::max)(y + 8.0f, editorPane.top + 210.0f);
        r.drawText(L"MATCHING TRACKS · " + std::to_wstring(s.smartListResults.size()),
                   {editorPane.left + 14.0f, resultTop, editorPane.right - 14.0f, resultTop + 18.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        for (std::size_t i = 0; i < s.smartListResults.size() && i < 5; ++i) {
            const auto& track = s.smartListResults[i];
            r.drawText(ot::core::toWide(track.title + "  ·  " + track.artist),
                       {editorPane.left + 14.0f, resultTop + 20.0f + static_cast<float>(i) * 20.0f,
                        editorPane.right - 14.0f, resultTop + 38.0f + static_cast<float>(i) * 20.0f},
                       9.5f, s.theme.fgSecondary);
        }
    } else {
        r.drawText(L"Choose a smart list or create one to edit its rule groups.",
                   {editorPane.left + 18.0f, editorPane.top + 22.0f, editorPane.right - 18.0f, editorPane.top + 70.0f},
                   12.0f, s.theme.fgTertiary);
    }
    if (!s.smartListStatus.empty())
        r.drawText(s.smartListStatus, {content.left, content.bottom - 12.0f, content.right, content.bottom + 8.0f},
                   9.5f, s.theme.fgTertiary);
}

void paintRadio(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const auto button = [&](const Rect& rect, std::wstring_view label, bool active = false) {
        paintControlSurface(r, s, rect, 8.0f, active, false, false);
        paintButtonLabel(r, label, rect, 10.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    };

    r.drawText(L"Your Stations (StationMix · ListenBrainz)",
               {content.left, content.top + 2.0f, content.right - 198.0f, content.top + 29.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect stationMixButton = radioStationMixButtonRect(content);
    paintControlSurface(r, s, stationMixButton, 16.0f, false, true, false);
    paintButtonLabel(r, L"+  Create Custom Station", stationMixButton, 10.0f, s.theme.onAccent, true);
    if (s.savedStationMixes.empty()) {
        const Rect stationMixEmpty{content.left, content.top + 42.0f, content.right, content.top + 100.0f};
        paintSurfaceCard(r, s, stationMixEmpty, 10.0f);
        r.drawText(L"Create a ListenBrainz station from an artist or up to five tags, then tune familiar tracks against deeper discoveries.",
                   {stationMixEmpty.left + 18.0f, stationMixEmpty.top + 12.0f,
                    stationMixEmpty.right - 18.0f, stationMixEmpty.bottom - 8.0f},
                   11.0f, s.theme.fgSecondary);
    } else {
        const int columns = radioStationMixColumnCount(content);
        const std::size_t pageCount = (s.savedStationMixes.size() + static_cast<std::size_t>(columns) - 1) /
                                      static_cast<std::size_t>(columns);
        const std::size_t page = std::min(static_cast<std::size_t>((std::max)(0, s.stationMixCarouselPage)),
                                          pageCount - 1);
        const std::size_t start = page * static_cast<std::size_t>(columns);
        const std::size_t end = (std::min)(s.savedStationMixes.size(), start + static_cast<std::size_t>(columns));
        for (std::size_t i = start; i < end; ++i) {
            const std::size_t visibleIndex = i - start;
            const auto& station = s.savedStationMixes[i];
            const Rect card = radioStationMixCardRect(content, visibleIndex);
            paintHoverFill(r, s, card, s.theme.accent, 0.055f, 9.0f);
            r.fillRect(card, s.theme.bgRaised, 9.0f);
            r.strokeRect(card, s.theme.hairlineSubtle, 1.0f, 9.0f);
            const Rect art{card.left + 10.0f, card.top + 8.0f, card.left + 166.0f, card.top + 164.0f};
            if (station.covers.size() >= 4) {
                const float midX = (art.left + art.right) * 0.5f;
                const float midY = (art.top + art.bottom) * 0.5f;
                const std::array<Rect, 4> tiles{{
                    {art.left, art.top, midX, midY}, {midX, art.top, art.right, midY},
                    {art.left, midY, midX, art.bottom}, {midX, midY, art.right, art.bottom}
                }};
                for (std::size_t cover = 0; cover < tiles.size(); ++cover)
                    r.drawCachedCover(station.covers[cover], tiles[cover], 1.0f, 2.0f);
            } else if (station.covers.size() > 1) {
                const float midX = (art.left + art.right) * 0.5f;
                const std::array<Rect, 4> tiles{{
                    {art.left, art.top, midX, art.bottom}, {midX, art.top, art.right, art.bottom},
                    {art.left, art.top, midX, art.bottom}, {midX, art.top, art.right, art.bottom}
                }};
                for (std::size_t cover = 0; cover < station.covers.size() && cover < 4; ++cover)
                    r.drawCachedCover(station.covers[cover], tiles[cover], 1.0f, 2.0f);
            } else if (!station.covers.empty()) {
                r.drawCachedCover(station.covers.front(), art, 1.0f, 5.0f);
            } else {
                const float midX = (art.left + art.right) * 0.5f;
                const float midY = (art.top + art.bottom) * 0.5f;
                const std::array<Rect, 4> tiles{{
                    {art.left, art.top, midX - 1.0f, midY - 1.0f},
                    {midX + 1.0f, art.top, art.right, midY - 1.0f},
                    {art.left, midY + 1.0f, midX - 1.0f, art.bottom},
                    {midX + 1.0f, midY + 1.0f, art.right, art.bottom}
                }};
                constexpr std::array<float, 4> alpha{{0.34f, 0.20f, 0.16f, 0.28f}};
                for (std::size_t tile = 0; tile < tiles.size(); ++tile)
                    r.fillRect(tiles[tile], s.theme.accent.withAlpha(alpha[tile]), 2.0f);
            }
            const Rect band{art.left, art.bottom - 38.0f, art.right, art.bottom};
            r.fillRect(band, s.theme.bgBase.withAlpha(0.88f));
            r.fillRect({band.left, band.top, band.right, band.top + 2.0f}, s.theme.accent);
            r.drawText(L"STATION MIX", {band.left + 7.0f, band.top + 5.0f, band.right - 6.0f, band.top + 16.0f},
                       7.0f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
            r.drawText(station.name, {band.left + 7.0f, band.top + 17.0f, band.right - 6.0f, band.bottom - 4.0f},
                       9.5f, s.theme.fgPrimary, TextAlign::Left, true);
            const Rect edit = radioStationMixEditRect(card);
            r.fillRect(edit, s.theme.bgBase.withAlpha(0.72f), 6.0f);
            r.drawText(L"Edit", edit, 8.0f, s.theme.fgPrimary, TextAlign::Center, true);
            r.drawText(L"▶ Queue  ·  " + std::to_wstring(station.discovery) + L"% discovery",
                       {card.left + 10.0f, card.top + 169.0f, card.right - 10.0f, card.top + 185.0f},
                       8.8f, s.theme.accent, TextAlign::Left, true);
            std::wstring seeds;
            for (const auto& seed : station.seeds) {
                if (seed.name.empty()) continue;
                if (!seeds.empty()) seeds += L" · ";
                seeds += seed.name;
                if (seeds.size() > 30) { seeds += L"…"; break; }
            }
            r.drawText(seeds.empty() ? L"Choose a seed to edit" : seeds,
                       {card.left + 10.0f, card.top + 185.0f, card.right - 10.0f, card.bottom - 7.0f},
                       8.5f, s.theme.fgTertiary);
        }
        if (pageCount > 1) {
            r.drawText(std::to_wstring(start + 1) + L"–" + std::to_wstring(end) + L" of " +
                       std::to_wstring(s.savedStationMixes.size()),
                       {content.right - 120.0f, content.top + 256.0f, content.right - 64.0f, content.top + 274.0f},
                       8.0f, s.theme.fgTertiary, TextAlign::Right);
            paintButtonLabel(r, L"‹", radioStationMixPreviousRect(content), 13.0f,
                             page > 0 ? s.theme.fgSecondary : s.theme.fgTertiary, page > 0);
            paintButtonLabel(r, L"›", radioStationMixNextRect(content), 13.0f,
                             page + 1 < pageCount ? s.theme.fgSecondary : s.theme.fgTertiary, page + 1 < pageCount);
        }
    }

    const float sectionTop = content.top + radioStationMixSectionHeight(s);
    const Rect custom = radioCustomButtonRect(s, content);
    r.drawText(L"LIVE AUDIO", {content.left, sectionTop + 5.0f, content.left + 130.0f, sectionTop + 20.0f},
               9.0f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
    if (!s.radioSearchStatus.empty()) {
        r.drawText(s.radioSearchStatus, {content.left + 110.0f, sectionTop + 4.0f, content.right, sectionTop + 21.0f},
                   9.5f, s.theme.fgTertiary, TextAlign::Right, false, false);
    }
    r.drawText(L"Radio", {content.left, sectionTop + 22.0f, custom.left - 12.0f, sectionTop + 60.0f},
               29.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Discover stations from around the world or add a stream you already know.",
               {content.left, sectionTop + 60.0f, content.right, sectionTop + 86.0f},
               11.5f, s.theme.fgSecondary);
    button(custom, L"+  Custom Stream URL");

    const Rect search = radioSearchRect(s, content);
    r.fillRect(search, s.theme.bgRaised, 9.0f);
    r.strokeRect(search, s.radioSearchFocused ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 9.0f);
    paintIcon(r, ShellIcon::Search, {search.left + 10.0f, search.top + 6.0f, search.left + 34.0f, search.bottom - 6.0f},
              s.theme.fgTertiary, 1.4f, 15.0f);
    r.drawText(s.radioSearchQuery.empty() && !s.radioSearchFocused ? L"Search stations by name"
                                                                  : s.radioSearchQuery,
               {search.left + 42.0f, search.top + 9.0f, search.right - 10.0f, search.bottom - 6.0f},
               11.0f, s.radioSearchQuery.empty() && !s.radioSearchFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    button(radioSearchButtonRect(s, content), s.radioLoading ? L"Searching…" : L"Search", true);

    const Rect country = radioCountryRect(s, content);
    std::wstring countryLabel = L"All Countries";
    for (const auto& option : kRadioCountries) {
        if (option.first == s.radioCountryCode) {
            countryLabel = option.second;
            break;
        }
    }
    const bool countryActive = !s.radioCountryCode.empty();
    r.fillRect(country, countryActive ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
    paintHoverFill(r, s, country, s.theme.bgElevated, 0.85f, 8.0f);
    r.strokeRect(country, countryActive ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(countryLabel, {country.left + 12.0f, country.top + 10.0f, country.right - 26.0f, country.bottom - 6.0f},
               10.5f, countryActive ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, countryActive);
    paintIcon(r, ShellIcon::ChevronDown,
              {country.right - 24.0f, country.top + 8.0f, country.right - 8.0f, country.bottom - 8.0f},
              countryActive ? s.theme.fgPrimary : s.theme.fgTertiary, 1.3f, 12.0f);

    constexpr std::array<std::pair<RadioTab, std::wstring_view>, 3> tabs{{
        {RadioTab::Discover, L"Discover"}, {RadioTab::Favorites, L"Favorites"}, {RadioTab::Recent, L"Recently Played"}
    }};
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        const bool active = s.radioTab == tabs[i].first;
        std::wstring label(tabs[i].second);
        const std::size_t count = tabs[i].first == RadioTab::Favorites ? s.radioFavorites.size()
                                 : tabs[i].first == RadioTab::Recent ? s.radioRecent.size() : 0;
        if (tabs[i].first != RadioTab::Discover) label += L"  " + std::to_wstring(count);
        button(radioTabRect(s, content, i), label, active);
    }

    for (std::size_t i = 0; i < kRadioGenres.size(); ++i)
        button(radioGenreRect(s, content, i), kRadioGenres[i].second, s.radioActiveTag == kRadioGenres[i].first);

    const auto& stations = visibleRadioStations(s);
    const float offset = s.scrolls[scrollIndex(ScrollSurface::Radio)].offset;
    const VisibleRows visible = visibleRows(s, ScrollSurface::Radio);
    const int stationColumns = radioColumnCount(content);
    const int firstStation = visible.first * stationColumns;
    const int endStation = (std::min)(static_cast<int>(stations.size()),
                                      (visible.first + visible.count) * stationColumns);
    for (int index = firstStation; index < endStation; ++index) {
        const auto& station = stations[static_cast<std::size_t>(index)];
        const Rect card = radioStationCardRect(s, content, static_cast<std::size_t>(index), offset);
        paintSurfaceCard(r, s, card, 11.0f);
        paintHoverFill(r, s, card, s.theme.overlayHover, 1.0f, 11.0f);
        paintPressFill(r, s, card, 11.0f);
        const Rect badge{card.left + 12.0f, card.top + 12.0f, card.left + 60.0f, card.top + 31.0f};
        r.fillRect(badge, s.theme.accent.withAlpha(0.14f), 5.0f);
        r.drawText(L"LIVE", badge, 8.5f, s.theme.accent, TextAlign::Center, true, false, TextFont::Monospace);
        const Rect favorite = radioStationFavoriteRect(card);
        paintHoverFill(r, s, favorite, s.theme.overlayHover, 1.0f, 8.0f);
        paintPressFill(r, s, favorite, 8.0f);
        const bool isFavorite = std::any_of(s.radioFavorites.begin(), s.radioFavorites.end(), [&](const auto& item) {
            return item.id == station.id;
        });
        r.drawText(isFavorite ? L"♥" : L"♡", favorite, 18.0f,
                   isFavorite ? s.theme.accent : s.theme.fgTertiary, TextAlign::Center, true);
        r.drawText(station.name.empty() ? L"Untitled station" : station.name,
                   {card.left + 12.0f, card.top + 42.0f, card.right - 12.0f, card.top + 68.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, true);
        std::wstring format = station.codec.empty() ? L"STREAM" : ot::core::toWide(station.codec);
        std::transform(format.begin(), format.end(), format.begin(), [](wchar_t ch) { return std::towupper(ch); });
        if (station.bitrate > 0) format += L"  ·  " + std::to_wstring(station.bitrate) + L" kbps";
        if (!station.country.empty()) format += L"  ·  " + station.country;
        r.drawText(format, {card.left + 12.0f, card.top + 72.0f, card.right - 12.0f, card.top + 91.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
        r.drawText(station.tags.empty() ? L"Internet radio" : station.tags,
                   {card.left + 12.0f, card.top + 96.0f, card.right - 12.0f, card.top + 119.0f},
                   9.0f, s.theme.fgSecondary);
        r.fillRect({card.left + 12.0f, card.bottom - 30.0f, card.right - 12.0f, card.bottom - 12.0f},
                   s.theme.bgElevated, 6.0f);
        r.drawText(L"▶  Listen", {card.left + 14.0f, card.bottom - 29.0f, card.right - 14.0f, card.bottom - 12.0f},
                   9.5f, s.theme.fgSecondary, TextAlign::Center, true);
    }

    if (stations.empty()) {
        const float emptyTop = radioGridTop(s, content);
        const Rect empty{content.left, emptyTop, content.right, emptyTop + 136.0f};
        paintSurfaceCard(r, s, empty, 12.0f);
        std::wstring title = s.radioLoading ? L"Finding stations…"
                             : s.radioTab == RadioTab::Favorites ? L"No favorite stations yet"
                             : s.radioTab == RadioTab::Recent ? L"No recently played stations"
                             : L"Find your next station";
        std::wstring detail = s.radioLoading ? L"Searching the public Radio Browser catalog."
                              : s.radioTab == RadioTab::Favorites ? L"Save a station with the heart button and it will appear here."
                              : s.radioTab == RadioTab::Recent ? L"Stations you listen to will appear here."
                              : L"Choose a genre or country, or search by station name.";
        r.drawText(title, {empty.left + 18.0f, empty.top + 30.0f, empty.right - 18.0f, empty.top + 60.0f},
                   16.0f, s.theme.fgPrimary, TextAlign::Center, true);
        r.drawText(detail, {empty.left + 18.0f, empty.top + 65.0f, empty.right - 18.0f, empty.top + 94.0f},
                   10.5f, s.theme.fgSecondary, TextAlign::Center);
    }

    if (s.radioTab == RadioTab::Discover && s.radioHasMore && !stations.empty()) {
        const int columns = radioColumnCount(content);
        const std::size_t rows = (stations.size() + static_cast<std::size_t>(columns) - 1) /
                                 static_cast<std::size_t>(columns);
        button(radioLoadMoreRect(s, content, rows, offset), s.radioLoading ? L"Loading…" : L"Load more stations");
    }

    if (s.radioCountryMenuOpen) {
        for (std::size_t i = 0; i < kRadioCountries.size(); ++i) {
            const Rect option = radioCountryOptionRect(s, content, i);
            const bool selected = kRadioCountries[i].first == s.radioCountryCode;
            r.fillRect(option, selected ? s.theme.accent.withAlpha(0.18f) : s.theme.bgOverlay, 4.0f);
            r.drawText(kRadioCountries[i].second,
                       {option.left + 10.0f, option.top + 5.0f, option.right - 8.0f, option.bottom - 4.0f},
                       10.0f, selected ? s.theme.accent : s.theme.fgSecondary, TextAlign::Left, selected);
            r.strokeRect(option, s.theme.hairlineSubtle, 0.5f, 4.0f);
        }
    }

    if (s.radioCustomDialogOpen) {
        r.fillRect(content, s.theme.scrim);
        const Rect panel = radioCustomPanelRect(content);
        paintElevatedPanel(r, s, panel, 14.0f);
        r.drawText(L"Add a custom stream", {panel.left + 24.0f, panel.top + 20.0f,
                   panel.right - 24.0f, panel.top + 52.0f}, 21.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Use a public HTTP or HTTPS radio stream URL.",
                   {panel.left + 24.0f, panel.top + 54.0f, panel.right - 24.0f, panel.top + 74.0f},
                   10.0f, s.theme.fgSecondary);
        const Rect name = radioCustomNameRect(panel);
        const Rect url = radioCustomUrlRect(panel);
        r.drawText(L"STATION NAME", {name.left, name.top - 18.0f, name.right, name.top - 2.0f},
                   8.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        paintInputSurface(r, s, name, s.radioCustomNameFocused, 7.0f);
        r.drawText(s.radioCustomName.empty() && !s.radioCustomNameFocused ? L"Station name" : s.radioCustomName,
                   {name.left + 10.0f, name.top + 10.0f, name.right - 8.0f, name.bottom - 6.0f},
                   10.5f, s.radioCustomName.empty() && !s.radioCustomNameFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
        r.drawText(L"STREAM URL", {url.left, url.top - 18.0f, url.right, url.top - 2.0f},
                   8.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        paintInputSurface(r, s, url, s.radioCustomUrlFocused, 7.0f);
        r.drawText(s.radioCustomUrl.empty() && !s.radioCustomUrlFocused ? L"https://example.com/stream.mp3"
                                                                       : s.radioCustomUrl,
                   {url.left + 10.0f, url.top + 10.0f, url.right - 8.0f, url.bottom - 6.0f},
                   10.0f, s.radioCustomUrl.empty() && !s.radioCustomUrlFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
        button(radioCustomCancelRect(panel), L"Cancel");
        button(radioCustomSaveRect(panel), L"Save Station", true);
    }
}

void paintStationMix(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const auto button = [&](const Rect& rect, std::wstring_view label, bool active = false) {
        paintControlSurface(r, s, rect, 8.0f, active, false, false);
        paintButtonLabel(r, label, rect, 11.0f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    };
    button(stationMixBackRect(content), s.stationMixBackRoute == Route::SmartLists ? L"Back to Smart Lists" : L"Back to Radio");
    r.drawText(s.stationMixDraft.id.empty() ? L"ListenBrainz StationMix" : L"Edit station",
               {content.left + 142.0f, content.top + 12.0f,
               content.right, content.top + 48.0f}, 24.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Combine up to five artists, songs, genres, and moods, then tune familiarity and era.",
               {content.left, content.top + (stationMixCompact(content) ? 55.0f : 62.0f), content.right,
                content.top + (stationMixCompact(content) ? 74.0f : 86.0f)},
               stationMixCompact(content) ? 10.5f : 11.5f, s.theme.fgSecondary);
    const Rect name = stationMixNameRect(content);
    r.drawText(L"STATION NAME", {name.left, name.top - 17.0f, name.right, name.top - 3.0f},
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    paintInputSurface(r, s, name, s.stationMixNameFocused, 8.0f);
    r.drawText(s.stationMixName.empty() && !s.stationMixNameFocused ? L"Name this station" : s.stationMixName,
               {name.left + 10.0f, name.top + 7.0f, name.right - 8.0f, name.bottom - 5.0f},
               10.5f, s.stationMixName.empty() && !s.stationMixNameFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    const Rect artist = stationMixArtistRect(content);
    r.drawText(L"SEARCH ARTISTS OR SONGS", {artist.left, artist.top - 17.0f, artist.right + 72.0f, artist.top - 3.0f},
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    paintInputSurface(r, s, artist, s.stationMixArtistFocused, 8.0f);
    r.drawText(s.stationMixArtist.empty() && !s.stationMixArtistFocused ? L"Artist or song name" : s.stationMixArtist,
               {artist.left + 10.0f, artist.top + 7.0f, artist.right - 8.0f, artist.bottom - 5.0f},
               10.5f, s.stationMixArtist.empty() && !s.stationMixArtistFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    button(stationMixSearchButtonRect(content), s.stationMixSearchLoading ? L"…" : L"Find",
           !s.stationMixArtist.empty() && !s.stationMixSearchLoading);
    const Rect tags = stationMixTagsRect(content);
    r.drawText(L"GENRE / TAG SEEDS", {tags.left, tags.top - 17.0f, tags.right, tags.top - 3.0f},
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    paintInputSurface(r, s, tags, s.stationMixTagsFocused, 8.0f);
    r.drawText(s.stationMixTags.empty() && !s.stationMixTagsFocused ? L"Tags separated by commas" : s.stationMixTags,
               {tags.left + 10.0f, tags.top + 7.0f, tags.right - 8.0f, tags.bottom - 5.0f},
               10.5f, s.stationMixTags.empty() && !s.stationMixTagsFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    const auto selectedSeeds = stationMixEffectiveSeeds(s);
    const Rect selectedRow{content.left, (stationMixCompact(content) ? 181.0f : 197.0f) + content.top,
                           content.left + 148.0f, (stationMixCompact(content) ? 194.0f : 210.0f) + content.top};
    r.drawText(L"SELECTED SEEDS  ·  " + std::to_wstring(selectedSeeds.size()) + L" / 5",
               selectedRow,
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    if (selectedSeeds.empty() && s.stationMixSearchResults.empty()) {
        const float hintTop = content.top + (stationMixCompact(content) ? 198.0f : 211.0f);
        r.drawText(s.stationMixSearchLoading ? L"Searching for artists and songs…"
                                             : L"Pick an artist or song above, or choose a genre or mood below.",
                   {content.left + 154.0f, hintTop, content.right, hintTop + 20.0f},
                   9.0f, s.theme.fgTertiary);
    }
    for (std::size_t i = 0; i < selectedSeeds.size(); ++i) {
        const auto& seed = selectedSeeds[i];
        const Rect chip = stationMixSeedChipRect(content, i, selectedSeeds.size());
        paintControlSurface(r, s, chip, 6.0f, true, false, false);
        const std::wstring_view kind = seed.kind == 0 ? L"ARTIST" : seed.kind == 1 ? L"SONG"
                                         : seed.kind == 2 ? L"TAG" : L"MOOD";
        const std::wstring label = std::wstring(kind) + L"  ·  " + seed.name;
        r.drawText(label, {chip.left + 7.0f, chip.top + 3.0f, chip.right - 20.0f, chip.bottom - 3.0f},
                   8.5f, s.theme.fgPrimary, TextAlign::Left, true, true);
        r.drawText(L"×", {chip.right - 18.0f, chip.top + 2.0f, chip.right - 4.0f, chip.bottom - 2.0f},
                   10.0f, s.theme.fgSecondary, TextAlign::Center, true);
    }
    const float genreLabelTop = content.top + (stationMixCompact(content) ? 225.0f : 236.0f);
    r.drawText(L"GENRE SEEDS", {content.left, genreLabelTop, content.left + 140.0f, genreLabelTop + 12.0f},
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    for (std::size_t i = 0; i < kStationMixGenres.size(); ++i) {
        const std::wstring_view genre = kStationMixGenres[i];
        const bool selected = std::any_of(selectedSeeds.begin(), selectedSeeds.end(),
            [&](const StationMixSeedUiState& seed) {
                return seed.kind == 2 && stationMixSameSeedName(seed.name, genre);
            });
        const Rect chip = stationMixGenreRect(content, i);
        paintControlSurface(r, s, chip, 6.0f, selected, false, false);
        paintButtonLabel(r, genre, chip, 8.5f, selected ? s.theme.fgPrimary : s.theme.fgSecondary, selected);
    }
    const float moodLabelTop = content.top + (stationMixCompact(content) ? 290.0f : 307.0f);
    r.drawText(L"MOOD SEEDS", {content.left, moodLabelTop, content.left + 140.0f, moodLabelTop + 12.0f},
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    for (std::size_t i = 0; i < kStationMixMoods.size(); ++i) {
        const std::wstring_view mood = kStationMixMoods[i];
        const bool selected = std::any_of(selectedSeeds.begin(), selectedSeeds.end(),
            [&](const StationMixSeedUiState& seed) {
                return seed.kind == 3 && stationMixSameSeedName(seed.name, mood);
            });
        const Rect chip = stationMixMoodRect(content, i);
        paintControlSurface(r, s, chip, 7.0f, selected, false, false);
        paintButtonLabel(r, mood, chip, 9.5f, selected ? s.theme.fgPrimary : s.theme.fgSecondary, selected);
    }
    const int discoveryPercent = std::clamp(s.stationMixDiscovery, 0, 100);
    const int familiarPercent = static_cast<int>(std::lround(75.0 * (100 - discoveryPercent) / 100.0));
    const float discLabelTop = content.top + (stationMixCompact(content) ? 330.0f : 355.0f);
    r.drawText(std::to_wstring(discoveryPercent) + L"% discovery",
               {content.left, discLabelTop, content.left + 120.0f, discLabelTop + 14.0f},
               9.5f, s.theme.fgTertiary);
    r.drawText(std::to_wstring(familiarPercent) + L"% familiar",
               {content.left + 388.0f, discLabelTop, (std::min)(content.left + 500.0f, content.right), discLabelTop + 14.0f},
               9.5f, s.theme.fgTertiary, TextAlign::Right);
    const Rect slider = stationMixDiscoveryRect(content);
    const float sliderCy = (slider.top + slider.bottom) * 0.5f;
    const float fillEnd = slider.left + slider.width() * static_cast<float>(discoveryPercent) / 100.0f;
    r.fillRect({slider.left, sliderCy - 2.0f, slider.right, sliderCy + 2.0f}, s.theme.hairlineDefault, 2.0f);
    r.fillRect({slider.left, sliderCy - 2.0f, fillEnd, sliderCy + 2.0f}, s.theme.accent, 2.0f);
    r.fillCircle(fillEnd, sliderCy, 7.0f, s.theme.accent);
    const float eraLabelTop = content.top + (stationMixCompact(content) ? 373.0f : 402.0f);
    r.drawText(L"ERA RANGE  ·  OPTIONAL", {content.left, eraLabelTop,
               content.left + 220.0f, eraLabelTop + 14.0f},
               8.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    const auto drawEraInput = [&](const Rect& field, const std::wstring& value, bool focused,
                                  std::wstring_view placeholder) {
        r.fillRect(field, s.theme.bgRaised, 7.0f);
        r.strokeRect(field, focused ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
        const std::wstring_view text = value.empty() && !focused ? placeholder : std::wstring_view(value);
        r.drawText(text, {field.left + 9.0f, field.top + 8.0f, field.right - 7.0f, field.bottom - 5.0f},
                   10.0f, value.empty() && !focused ? s.theme.fgTertiary : s.theme.fgPrimary);
    };
    drawEraInput(stationMixEraFromRect(content), s.stationMixEraFrom, s.stationMixEraFromFocused, L"From year");
    drawEraInput(stationMixEraToRect(content), s.stationMixEraTo, s.stationMixEraToFocused, L"To year");
    const bool hasSeed = !selectedSeeds.empty();
    button(stationMixSaveRect(content), L"Save station", !s.stationMixName.empty() && hasSeed);
    if (!s.stationMixDraft.id.empty()) button(stationMixDeleteRect(content), L"Delete station");
    button(stationMixGenerateRect(content), s.stationMixLoading ? L"Building radio…" : L"Generate station", true);
    button(stationMixQueueRect(content), L"Queue station", !s.stationMixRecordings.empty());
    const std::size_t searchCount = stationMixSearchResultCount(s, content);
    if (!s.stationMixSearchResults.empty() && searchCount > 0) {
        const std::size_t columns = stationMixSearchResultLimit(content) == 8 ? 2 : 1;
        const float panelWidth = columns == 2 ? (std::min)(758.0f, content.width() - 398.0f) : content.width();
        const float panelTop = content.top + 193.0f;
        const float panelBottom = stationMixSearchResultRect(content, searchCount - 1).bottom + 4.0f;
        const Rect panel{content.left, panelTop, content.left + panelWidth, panelBottom};
        r.fillRect(panel, s.theme.bgElevated, 9.0f);
        r.strokeRect(panel, s.theme.hairlineDefault, 1.0f, 9.0f);
        for (std::size_t i = 0; i < searchCount; ++i) {
            const Rect result = stationMixSearchResultRect(content, i);
            r.fillRect(result, s.theme.bgRaised, 6.0f);
            paintHoverFill(r, s, result, s.theme.accent, 0.10f, 6.0f);
            const auto& seed = s.stationMixSearchResults[i];
            const std::wstring_view type = seed.kind == 0 ? L"ARTIST" : L"SONG";
            r.drawText(type, {result.left + 7.0f, result.top + 3.0f, result.left + 50.0f, result.bottom - 3.0f},
                       7.5f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
            const std::wstring detail = seed.kind == 1 && !seed.artistName.empty()
                ? seed.name + L"  ·  " + seed.artistName : seed.name;
            r.drawText(detail, {result.left + 52.0f, result.top + 3.0f, result.right - 7.0f, result.bottom - 3.0f},
                       9.0f, s.theme.fgPrimary, TextAlign::Left, true, true);
        }
    }
    if (!stationMixCompact(content)) {
        const Rect list{content.left, content.top + 516.0f, content.right - 196.0f, content.bottom - 8.0f};
        r.fillRect(list, s.theme.bgRaised, 12.0f);
        r.strokeRect(list, s.theme.hairlineSubtle, 1.0f, 12.0f);
        if (s.stationMixRecordings.empty()) {
            r.drawText(s.stationMixLoading ? L"Building your station…" : L"Generated recordings will appear here.",
                       {list.left + 18.0f, list.top + 18.0f, list.right - 18.0f, list.top + 44.0f},
                       11.0f, s.theme.fgTertiary);
        }
        for (std::size_t i = 0; i < s.stationMixRecordings.size() && i < 9; ++i) {
            const auto& row = s.stationMixRecordings[i];
            const float y = list.top + 8.0f + static_cast<float>(i) * 48.0f;
            if (!row.coverUrl.empty())
                r.drawCachedCover(row.coverUrl, {list.left + 10.0f, y + 3.0f, list.left + 42.0f, y + 35.0f}, 1.0f, 4.0f);
            r.drawText(row.title, {list.left + 52.0f, y, list.right - 12.0f, y + 21.0f},
                       10.5f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(row.artist + (row.year.empty() ? L"" : L"  ·  " + row.year),
                       {list.left + 52.0f, y + 21.0f, list.right - 12.0f, y + 39.0f},
                       9.0f, s.theme.fgTertiary);
        }
        if (!s.stationMixStatus.empty())
            r.drawText(s.stationMixStatus, {content.right - 184.0f, content.top + 508.0f, content.right, content.bottom - 8.0f},
                       9.5f, s.theme.fgTertiary, TextAlign::Left, false, true);
    } else if (!s.stationMixStatus.empty()) {
        r.drawText(s.stationMixStatus, {content.left, content.top + 424.0f, content.right - 388.0f, content.bottom - 4.0f},
                   9.5f, s.theme.fgTertiary, TextAlign::Left, false, true);
    }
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

void paintLikedSongs(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Liked Songs", {content.left, content.top + 22.0f, content.right - 180.0f, content.top + 58.0f}, 28.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring subtitle = std::to_wstring(s.likedTracks.size()) + L" saved tracks \u00B7 Local files play here";
    r.drawText(subtitle, {content.left, content.top + 58.0f, content.right - 180.0f, content.top + 78.0f}, 12.5f,
               s.theme.fgSecondary);
    const Rect back = likedSongsBackRect(content);
    paintControlSurface(r, s, back, 8.0f, false, false, false);
    paintButtonLabel(r, L"Back to Library", back, 11.0f, s.theme.fgSecondary, true);

    const Rect colsBtn = likedToolbarColsRect(content);
    paintControlSurface(r, s, colsBtn, 6.0f, false, false, false);
    paintButtonLabel(r, L"Cols", colsBtn, 10.5f, s.theme.fgSecondary, true);

    const Rect bpmBtn = likedToolbarBpmRect(content);
    const bool bpmActive = s.bpmPresetFilter != BpmPresetFilter::All;
    paintControlSurface(r, s, bpmBtn, 6.0f, bpmActive, false, false);
    paintButtonLabel(r, bpmFilterLabel(s.bpmPresetFilter), bpmBtn, 10.0f,
                     bpmActive ? s.theme.fgPrimary : s.theme.fgSecondary, bpmActive);

    const Rect keyBtn = likedToolbarKeyRect(content);
    paintControlSurface(r, s, keyBtn, 6.0f, false, false, false);
    paintButtonLabel(r, keyNotationLabel(s.keyNotation), keyBtn, 10.0f, s.theme.fgSecondary, false);

    if (!s.selectedTrackIds.empty()) {
        constexpr std::array<const wchar_t*, 4> kBatchLabels{{L"Play Next", L"Queue", L"Snooze", L"Unsnooze"}};
        for (std::size_t b = 0; b < kBatchLabels.size(); ++b) {
            const Rect btn = likedBatchButtonRect(content, b);
            if (btn.width() < 28.0f) continue;
            paintControlSurface(r, s, btn, 6.0f, false, b == 0, false);
            paintButtonLabel(r, kBatchLabels[b], btn, 9.5f, b == 0 ? s.theme.onAccent : s.theme.fgPrimary, true);
        }
    }

    const auto vis = visibleLikedTrackIndices(s);
    const auto headers = richTrackColumnHeaders(content, s.trackColumnsMask);
    if (!vis.empty()) {
        for (const auto& h : headers) {
            const bool sorted = s.trackSortColumn == h.sortKey;
            std::wstring label = h.label;
            if (sorted) label += s.trackSortAscending ? L" \u2191" : L" \u2193";
            r.drawText(label, h.bounds, 10.0f, sorted ? s.theme.accent : s.theme.fgTertiary,
                       h.rightAligned ? TextAlign::Right : TextAlign::Left, sorted, false,
                       ot::gfx::TextFont::Monospace);
        }
    }

    if (vis.empty()) {
        const Rect empty{content.left, content.top + 124.0f, content.right, content.top + 248.0f};
        paintSurfaceCard(r, s, empty, 12.0f);
        const bool filteredOut = !s.likedTracks.empty() && s.bpmPresetFilter != BpmPresetFilter::All;
        r.drawText(filteredOut ? L"No liked tracks match this BPM filter" : L"No liked tracks yet",
                   {empty.left + 20.0f, empty.top + 24.0f, empty.right - 20.0f, empty.top + 52.0f},
                   16.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(filteredOut
                       ? L"Click the BPM pill above to reset or switch tempo bands."
                       : L"Use the heart in Now Playing, the player bar, or Ctrl+L to save a local track.",
                   {empty.left + 20.0f, empty.top + 58.0f, empty.right - 20.0f, empty.top + 88.0f}, 13.0f,
                   s.theme.fgSecondary);
        return;
    }

    const VisibleRows range = visibleRows(s, ScrollSurface::LikedSongs);
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::LikedSongs)].offset;
    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::LikedSongs);
    r.pushClip(metrics.viewport);
    for (int i = range.first; i < range.first + range.count; ++i) {
        const Rect row = likedTrackRowRect(content, i, scrollOffset);
        const auto& item = s.likedTracks[vis[static_cast<std::size_t>(i)]];
        const bool selected = std::find(s.selectedTrackIds.begin(), s.selectedTrackIds.end(), item.id) !=
                              s.selectedTrackIds.end();
        const bool snoozed = isTrackSnoozed(s, item.id);
        const float rowAlpha = snoozed ? 0.48f : 1.0f;

        const bool highlighted = item.title == s.libraryHighlightTrack;
        paintRowSurface(r, s, row, 9.0f, selected || highlighted, true);

        const Rect chk = likedTrackSelectRect(row);
        r.fillRect(chk, selected ? s.theme.accent : s.theme.bgSunken, 4.0f);
        r.strokeRect(chk, selected ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 4.0f);
        if (selected) r.drawText(L"\u2713", chk, 10.0f, s.theme.onAccent, TextAlign::Center, true);

        paintCoverArt(r, s, {row.left + 28.0f, row.top + 9.0f, row.left + 68.0f, row.top + 49.0f},
                      item.coverSource, 6.0f, L"\u266A", rowAlpha);

        const Rect& titleCol = headers.back().bounds;
        const float titleRight = titleCol.right;
        std::wstring titleText = item.title;
        if (snoozed) titleText += L"  [SNOOZED]";
        else if (!item.isLocal()) titleText += L"  [CLOUD]";
        r.drawText(titleText, {row.left + 78.0f, row.top + 7.0f, titleRight, row.top + 29.0f}, 13.0f,
                   s.theme.fgPrimary.withAlpha(rowAlpha), TextAlign::Left, true);
        r.drawText(item.artist, {row.left + 78.0f, row.top + 31.0f, titleRight, row.bottom - 6.0f}, 11.0f,
                   s.theme.fgTertiary.withAlpha(rowAlpha));

        for (std::size_t c = 0; c + 1 < headers.size(); ++c) {
            const auto& col = headers[c];
            const Rect cell{col.bounds.left, row.top + 18.0f, col.bounds.right, row.bottom - 14.0f};
            std::wstring cellText;
            switch (col.sortKey) {
                case TrackSortColumn::Album: cellText = item.album.empty() ? L"-" : item.album; break;
                case TrackSortColumn::Added: cellText = formatShortDate(item.addedAtUnix); break;
                case TrackSortColumn::Year:
                    cellText = item.releaseYear > 0 ? std::to_wstring(item.releaseYear) : L"-";
                    break;
                case TrackSortColumn::Plays: cellText = std::to_wstring(item.playCount); break;
                case TrackSortColumn::Bpm:
                    cellText = item.bpm > 0.0 ? std::to_wstring(static_cast<int>(std::lround(item.bpm))) : L"-";
                    break;
                case TrackSortColumn::Key:
                    if (s.keyNotation == "musical") cellText = item.musicalKey.empty() ? L"-" : item.musicalKey;
                    else if (s.keyNotation == "both")
                        cellText = !item.camelotKey.empty() && !item.musicalKey.empty()
                                       ? (item.camelotKey + L"/" + item.musicalKey)
                                       : (!item.camelotKey.empty() ? item.camelotKey : L"-");
                    else cellText = item.camelotKey.empty() ? L"-" : item.camelotKey;
                    break;
                case TrackSortColumn::Duration:
                    cellText = item.durationMs > 0 ? formatPlaybackTime(item.durationMs) : L"--:--";
                    break;
                default: break;
            }
            r.pushClip(cell);
            r.drawText(cellText, cell, 11.0f, s.theme.fgSecondary.withAlpha(rowAlpha),
                       col.rightAligned ? TextAlign::Right : TextAlign::Left, false);
            r.popClip();
        }

        const float actionLeft = row.right - 118.0f;
        const Rect action{actionLeft, row.top + 12.0f, row.right - 14.0f, row.bottom - 12.0f};
        r.fillRect(action, item.localPath.empty() ? s.theme.bgBase : s.theme.bgElevated, 7.0f);
        const std::wstring actionLabel = item.localPath.empty() ? L"Unavailable"
                                                                : L"Play  " + formatPlaybackTime(item.durationMs);
        r.drawText(actionLabel,
                   {action.left + 4.0f, action.top + 5.0f, action.right - 4.0f, action.bottom - 4.0f}, 10.0f,
                   item.localPath.empty() ? s.theme.fgTertiary : s.theme.fgSecondary, TextAlign::Center, true);
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::LikedSongs);
}

void paintPlaylists(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const auto selected = std::find_if(s.localPlaylists.begin(), s.localPlaylists.end(),
                                       [&](const auto& item) { return item.id == s.selectedPlaylistId; });
    const bool inDetails = !s.selectedPlaylistId.empty() && selected != s.localPlaylists.end();
    if (!inDetails) {
        r.drawText(L"Playlists", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(s.playlistStoreReady ? L"Your local playlists are shared with OmniTune v0.2.1."
                                        : L"The playlist file could not be read. It is open in read-only mode.",
                   {content.left, content.top + 84.0f, content.right, content.top + 112.0f}, 14.0f,
                   s.playlistStoreReady ? s.theme.fgSecondary : kErrorColor);
        const Rect back = playlistsBackRect(content);
        paintControlSurface(r, s, back, 8.0f, false, false, false);
        paintButtonLabel(r, L"Back to Library", back, 11.5f, s.theme.fgSecondary, true);
        const Rect importUrl = playlistImportUrlRect(content);
        paintInputSurface(r, s, importUrl, s.playlistImportUrlFocused, 8.0f);
        const std::wstring importText = s.playlistImportUrl.empty() && !s.playlistImportUrlFocused
            ? (importUrl.width() < 360.0f ? L"Paste playlist URL (YTM / Apple / TIDAL)"
                                           : L"Paste YouTube Music, Deezer, Apple Music, or TIDAL link")
            : s.playlistImportUrl;
        r.drawText(importText, {importUrl.left + 12.0f, importUrl.top + 11.0f, importUrl.right - 10.0f,
                                importUrl.bottom - 7.0f}, 11.0f,
                   s.playlistImportUrl.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
        const Rect importButton = playlistImportLinkRect(content);
        paintControlSurface(r, s, importButton, 8.0f, false, false, false);
        paintButtonLabel(r, s.playlistImportBusy ? L"Fetching…" : L"Fetch & Import",
                         importButton, 11.0f, s.theme.accent, true);
        const Rect create = playlistCreateRect(content);
        paintControlSurface(r, s, create, 8.0f, false, s.playlistStoreReady, !s.playlistStoreReady);
        paintButtonLabel(r, L"Create Playlist", create, 11.5f,
                         s.playlistStoreReady ? s.theme.onAccent : s.theme.fgDisabled, true);
        if (s.localPlaylists.empty()) {
            const Rect empty{content.left, content.top + 190.0f, content.right, content.top + 316.0f};
            paintSurfaceCard(r, s, empty, 12.0f);
            r.drawText(L"No local playlists yet", {empty.left + 20.0f, empty.top + 24.0f, empty.right - 20.0f,
                                                        empty.top + 52.0f}, 16.0f, s.theme.fgPrimary,
                       TextAlign::Left, true);
            r.drawText(L"Create one to collect local tracks and edit its order.",
                       {empty.left + 20.0f, empty.top + 58.0f, empty.right - 20.0f, empty.top + 88.0f}, 13.0f,
                       s.theme.fgSecondary);
        } else {
            const VisibleRows range = visibleRows(s, ScrollSurface::Playlists);
            const float offset = s.scrolls[scrollIndex(ScrollSurface::Playlists)].offset;
            const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Playlists);
            r.pushClip(metrics.viewport);
            for (int i = range.first; i < range.first + range.count; ++i) {
                const Rect row = playlistListRowRect(content, i, offset);
                const auto& playlist = s.localPlaylists[static_cast<std::size_t>(i)];
                paintRowSurface(r, s, row, 9.0f, false, true);
                const Rect cover = playlistListCoverRect(row);
                r.fillRect(cover, s.theme.accent.withAlpha(0.20f), 6.0f);
                const std::wstring coverSource = playlistCoverSource(playlist);
                if (!coverSource.empty())
                    paintCoverArt(r, s, cover, coverSource, 6.0f, L"\u266B",
                                  coverFlightOriginOpacity(s, Route::Playlists, cover));
                r.drawText(playlist.name, {row.left + 72.0f, row.top + 9.0f, row.right - 20.0f, row.top + 32.0f},
                           14.0f, s.theme.fgPrimary, TextAlign::Left, true);
                const std::wstring detail = playlist.description.empty()
                                                ? std::to_wstring(playlist.tracks.size()) + L" tracks"
                                                : playlist.description + L"  ·  " +
                                                      std::to_wstring(playlist.tracks.size()) + L" tracks";
                r.drawText(detail, {row.left + 72.0f, row.top + 35.0f, row.right - 20.0f, row.bottom - 7.0f},
                           11.5f, s.theme.fgTertiary);
            }
            r.popClip();
            paintScrollBar(r, s, ScrollSurface::Playlists);
        }
        if (!s.playlistStatus.empty())
            r.drawText(s.playlistStatus, {content.left, content.bottom - 28.0f, content.right - 18.0f,
                                              content.bottom - 8.0f},
                       11.0f, s.playlistStoreReady ? s.theme.fgTertiary : kErrorColor);
        return;
    }

    const Rect editorCover = playlistDetailCoverRect(content);
    r.fillRect(editorCover, s.theme.accent.withAlpha(0.20f), 8.0f);
    const std::wstring editorCoverSource = playlistCoverSource(*selected);
    if (!editorCoverSource.empty())
        paintCoverArt(r, s, editorCover, editorCoverSource, 8.0f, L"\u266B",
                      coverFlightTargetOpacity(s, Route::Playlists));
    r.drawText(L"Playlist", {content.left + 62.0f, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const Rect back = playlistsBackRect(content);
    r.fillRect(back, s.theme.bgRaised, 8.0f);
    paintHoverFill(r, s, back, s.theme.bgElevated, 0.85f, 8.0f);
    paintPressFill(r, s, back, 8.0f);
    r.strokeRect(back, s.theme.hairlineDefault, 1.0f, 8.0f);
    paintButtonLabel(r, L"All Playlists", back, 11.5f, s.theme.fgSecondary, true);

    const Rect name = playlistNameRect(content);
    r.fillRect(name, s.theme.bgRaised, 8.0f);
    r.strokeRect(name, s.playlistNameFocused ? s.theme.accent : s.theme.hairlineDefault,
                 s.playlistNameFocused ? 1.5f : 1.0f, 8.0f);
    r.drawText(s.playlistNameInput.empty() ? L"Playlist name" : s.playlistNameInput,
               {name.left + 12.0f, name.top + 10.0f, name.right - 12.0f, name.bottom - 8.0f}, 13.0f,
               s.playlistNameInput.empty() ? s.theme.fgTertiary : s.theme.fgPrimary,
               TextAlign::Left, !s.playlistNameInput.empty());
    const Rect save = playlistSaveRect(content);
    r.fillRect(save, s.playlistStoreReady ? s.theme.accent : s.theme.bgBase, 8.0f);
    if (s.playlistStoreReady) {
        paintHoverFill(r, s, save, s.theme.accentHover, 0.85f, 8.0f);
        paintPressFill(r, s, save, 8.0f);
    }
    paintButtonLabel(r, L"Save Details", save, 11.5f,
                     s.playlistStoreReady ? s.theme.bgBase : s.theme.fgTertiary, true);

    const Rect description = playlistDescriptionRect(content);
    r.fillRect(description, s.theme.bgRaised, 8.0f);
    r.strokeRect(description, s.playlistDescriptionFocused ? s.theme.accent : s.theme.hairlineDefault,
                 s.playlistDescriptionFocused ? 1.5f : 1.0f, 8.0f);
    r.drawText(s.playlistDescriptionInput.empty() ? L"Description (optional)" : s.playlistDescriptionInput,
               {description.left + 12.0f, description.top + 12.0f, description.right - 12.0f,
                description.bottom - 8.0f}, 12.0f,
               s.playlistDescriptionInput.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect remove = playlistDeleteRect(content);
    r.fillRect(remove, s.theme.bgRaised, 8.0f);
    paintHoverFill(r, s, remove, s.theme.bgElevated, 0.85f, 8.0f);
    paintPressFill(r, s, remove, 8.0f);
    paintButtonLabel(r, L"Delete Playlist", remove, 11.0f, kErrorColor, true);
    const Rect add = playlistAddCurrentRect(content);
    r.fillRect(add, s.playbackActive && s.playlistStoreReady ? s.theme.accent : s.theme.bgRaised, 8.0f);
    if (s.playbackActive && s.playlistStoreReady) {
        paintHoverFill(r, s, add, s.theme.accentHover, 0.85f, 8.0f);
        paintPressFill(r, s, add, 8.0f);
    }
    paintButtonLabel(r, L"Add Current Track", add, 11.0f,
                     s.playbackActive && s.playlistStoreReady ? s.theme.bgBase : s.theme.fgTertiary, true);
    const Rect undo = playlistUndoRect(content);
    r.fillRect(undo, s.playlistUndoAvailable ? s.theme.bgRaised : s.theme.bgBase, 8.0f);
    if (s.playlistUndoAvailable) {
        paintHoverFill(r, s, undo, s.theme.bgElevated, 0.85f, 8.0f);
        paintPressFill(r, s, undo, 8.0f);
    }
    paintButtonLabel(r, L"Undo", undo, 11.0f,
                     s.playlistUndoAvailable ? s.theme.fgSecondary : s.theme.fgTertiary, true);
    const Rect chooseCover = playlistChooseCoverRect(content);
    r.fillRect(chooseCover, s.playlistStoreReady ? s.theme.bgRaised : s.theme.bgBase, 8.0f);
    if (s.playlistStoreReady) {
        paintHoverFill(r, s, chooseCover, s.theme.bgElevated, 0.85f, 8.0f);
        paintPressFill(r, s, chooseCover, 8.0f);
    }
    paintButtonLabel(r, L"Choose JPEG", chooseCover, 10.5f,
                     s.playlistStoreReady ? s.theme.fgSecondary : s.theme.fgTertiary, true);
    const Rect removeCover = playlistRemoveCoverRect(content);
    r.fillRect(removeCover, selected->coverPath.empty() ? s.theme.bgBase : s.theme.bgRaised, 8.0f);
    if (!selected->coverPath.empty()) {
        paintHoverFill(r, s, removeCover, s.theme.bgElevated, 0.85f, 8.0f);
        paintPressFill(r, s, removeCover, 8.0f);
    }
    paintButtonLabel(r, L"Remove Cover", removeCover, 10.5f,
                     selected->coverPath.empty() ? s.theme.fgTertiary : s.theme.fgSecondary, true);

    r.drawText(std::to_wstring(selected->tracks.size()) + L" tracks",
               {content.left, content.top + 238.0f, content.right, content.top + 262.0f}, 12.0f,
               s.theme.fgSecondary);
    if (selected->tracks.empty()) {
        r.drawText(L"Add the playing local track to start this playlist.",
                   {content.left, content.top + 284.0f, content.right, content.top + 316.0f}, 13.0f,
                   s.theme.fgTertiary);
    } else {
        const VisibleRows range = visibleRows(s, ScrollSurface::PlaylistTracks);
        const float offset = s.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)].offset;
        const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::PlaylistTracks);
        r.pushClip(metrics.viewport);
        for (int i = range.first; i < range.first + range.count; ++i) {
            const Rect row = playlistTrackRowRect(content, i, offset);
            const auto& track = selected->tracks[static_cast<std::size_t>(i)];
            const bool active = s.selectedPlaylistTrack == static_cast<std::size_t>(i);
            paintRowSurface(r, s, row, 9.0f, active, true);
            r.drawText(track.title, {row.left + 14.0f, row.top + 6.0f, row.right - 188.0f, row.top + 27.0f},
                       12.5f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(track.artist + (track.album.empty() ? L"" : L"  ·  " + track.album),
                       {row.left + 14.0f, row.top + 29.0f, row.right - 188.0f, row.bottom - 5.0f},
                       10.5f, s.theme.fgTertiary);
            for (const auto& [rect, label] : std::array<std::pair<Rect, const wchar_t*>, 3>{{
                     {playlistTrackUpRect(row), L"↑"}, {playlistTrackDownRect(row), L"↓"},
                     {playlistTrackRemoveRect(row), L"Remove"}}}) {
                r.fillRect(rect, s.theme.bgElevated, 6.0f);
                paintHoverFill(r, s, rect, s.theme.bgOverlay, 0.9f, 6.0f);
                paintPressFill(r, s, rect, 6.0f);
                paintButtonLabel(r, label, rect, 10.5f, label[0] == L'R' ? kErrorColor : s.theme.fgSecondary, true);
            }
        }
        r.popClip();
        if (s.playlistTrackDragging && s.playlistDragSource < selected->tracks.size()) {
            const auto& track = selected->tracks[s.playlistDragSource];
            const float ghostWidth = (std::min)(360.0f, content.width() - 24.0f);
            const float left = std::clamp(s.playlistDragX + 14.0f, content.left + 8.0f,
                                          content.right - ghostWidth - 8.0f);
            const float minTop = metrics.viewport.top + 4.0f;
            const float maxTop = (std::max)(minTop, metrics.viewport.bottom - 54.0f);
            const float top = std::clamp(s.playlistDragY + 14.0f, minTop, maxTop);
            const Rect ghost{left, top, left + ghostWidth, top + 46.0f};
            r.fillRect(ghost, s.theme.bgElevated.withAlpha(0.96f), 9.0f);
            r.strokeRect(ghost, s.theme.accent, 1.8f, 9.0f);
            r.drawText(track.title, {ghost.left + 14.0f, ghost.top + 7.0f, ghost.right - 14.0f,
                                     ghost.top + 25.0f}, 11.5f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(track.artist, {ghost.left + 14.0f, ghost.top + 25.0f, ghost.right - 14.0f,
                                     ghost.bottom - 4.0f}, 9.5f, s.theme.fgTertiary);
        }
        paintScrollBar(r, s, ScrollSurface::PlaylistTracks);
    }
    if (!s.playlistStatus.empty())
        r.drawText(s.playlistStatus, {content.left, content.bottom - 22.0f, content.right - 18.0f,
                                          content.bottom - 6.0f},
                   10.5f, s.playlistStoreReady ? s.theme.fgTertiary : kErrorColor);
}

void paintSettings(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Settings", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const Rect profileButton = settingsProfileButtonRect(content);
    paintControlSurface(r, s, profileButton, 8.0f, false, false, false);
    paintButtonLabel(r, L"My Profile", profileButton, 11.5f, s.theme.fgSecondary, true);
    const Rect miniPlayerButton = settingsMiniPlayerButtonRect(content);
    paintControlSurface(r, s, miniPlayerButton, 8.0f, false, false, false);
    paintButtonLabel(r, L"Mini player", miniPlayerButton, 11.5f, s.theme.fgSecondary, true);
    const Rect spotifyButton = settingsSpotifyButtonRect(content);
    const bool spotifyBusy = s.spotifyLoginBusy || s.spotifySwitchBusy;
    paintControlSurface(r, s, spotifyButton, 8.0f, false, spotifyBusy, false);
    const std::wstring spotifyLabel = s.spotifyLoginBusy ? L"Signing in..."
                                         : s.spotifySwitchBusy ? L"Verifying..."
                                         : s.spotifyAccountName.empty() ? L"Connect Spotify"
                                                                        : L"Add account";
    paintButtonLabel(r, spotifyLabel, spotifyButton, 11.5f, spotifyBusy ? s.theme.onAccent : s.theme.fgSecondary, true);
    const Rect spotifySwitchButton = settingsSpotifySwitchButtonRect(content);
    const bool canSwitchSpotifyAccount = s.spotifyAccounts.size() > 1;
    paintControlSurface(r, s, spotifySwitchButton, 8.0f, false, spotifyBusy, !canSwitchSpotifyAccount && !spotifyBusy);
    paintButtonLabel(r, s.spotifySwitchBusy ? L"Verifying..." : s.spotifyLoginBusy ? L"Signing in..." : L"Switch account",
                     spotifySwitchButton, 11.5f,
                     spotifyBusy ? s.theme.onAccent : (canSwitchSpotifyAccount ? s.theme.fgSecondary : s.theme.fgDisabled),
                     true);
    const Rect themeButton = settingsThemeButtonRect(content);
    paintControlSurface(r, s, themeButton, 8.0f, false, false, false);
    paintButtonLabel(r, themeModeLabel(s.themeMode), themeButton, 11.5f, s.theme.fgSecondary, true);
    const Rect equalizerButton = settingsEqualizerButtonRect(content);
    paintControlSurface(r, s, equalizerButton, 8.0f, false, false, false);
    paintButtonLabel(r, L"Equalizer", equalizerButton, 11.5f, s.theme.fgSecondary, true);
    r.drawText(L"Manage playback, output and download options.",
               {content.left, content.top + (settingsCompactHeader(content) ? 72.0f : 84.0f),
                settingsCompactHeader(content) ? content.right - 380.0f : content.right,
                content.top + (settingsCompactHeader(content) ? 114.0f : 108.0f)},
               settingsCompactHeader(content) ? 12.5f : 14.0f,
               s.theme.fgSecondary, TextAlign::Left, false, true);
    const std::wstring spotifyStatus = !s.spotifyLoginError.empty()
                                           ? s.spotifyLoginError
                                           : (s.spotifySwitchBusy ? L"Verifying the saved Spotify account..."
                                              : (!s.spotifyAccountName.empty()
                                                  ? L"Saved Spotify account: " + s.spotifyAccountName
                                                  : (s.spotifyLoginBusy ? L"Complete sign-in in the Spotify window." : L"")));
    if (!spotifyStatus.empty())
        r.drawText(spotifyStatus, {content.left, content.top + 108.0f, content.right - 160.0f, content.top + 130.0f}, 11.0f,
                   s.spotifyLoginError.empty() ? s.theme.accent : s.theme.statusError);

    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Settings);
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Settings)].offset;
    r.pushClip(metrics.viewport);

    const Rect bitrateRow{content.left, content.top + 132.0f - scrollOffset,
                          content.right, content.top + 218.0f - scrollOffset};
    paintSurfaceCard(r, s, bitrateRow, 10.0f);
    r.drawText(L"MP3 output quality", {bitrateRow.left + 18.0f, bitrateRow.top + 15.0f,
                                          bitrateRow.right - 254.0f, bitrateRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Applies to the next download", {bitrateRow.left + 18.0f, bitrateRow.top + 44.0f,
                                                     bitrateRow.right - 254.0f, bitrateRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect bitrate = settingsBitrateButtonRect(content, scrollOffset);
    paintControlSurface(r, s, bitrate, 8.0f, false, false, false);
    const std::wstring bitrateLabel = s.downloadMp3Kbps > 0
                                          ? std::to_wstring(s.downloadMp3Kbps) + L" kbps"
                                          : L"Original audio";
    paintButtonLabel(r, bitrateLabel, bitrate, 12.0f, s.theme.fgSecondary, true);

    const Rect sponsorRow{content.left, content.top + 224.0f - scrollOffset,
                          content.right, content.top + 310.0f - scrollOffset};
    paintSurfaceCard(r, s, sponsorRow, 10.0f);
    r.drawText(L"Skip SponsorBlock segments", {sponsorRow.left + 18.0f, sponsorRow.top + 15.0f,
                                                  sponsorRow.right - 254.0f, sponsorRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Remove marked segments from MP3 output", {sponsorRow.left + 18.0f, sponsorRow.top + 44.0f,
                                                             sponsorRow.right - 254.0f, sponsorRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect sponsor = settingsSponsorButtonRect(content, scrollOffset);
    paintControlSurface(r, s, sponsor, 8.0f, false, s.sponsorBlockEnabled, false);
    paintButtonLabel(r, s.sponsorBlockEnabled ? L"On" : L"Off", sponsor, 12.0f,
                     s.sponsorBlockEnabled ? s.theme.onAccent : s.theme.fgSecondary, true);
    const Rect downloadsFolderRow{content.left, content.top + 314.0f - scrollOffset,
                                  content.right, content.top + 356.0f - scrollOffset};
    paintSurfaceCard(r, s, downloadsFolderRow, 10.0f);
    r.drawText(L"Download folder", {downloadsFolderRow.left + 18.0f, downloadsFolderRow.top + 10.0f,
                                         downloadsFolderRow.right - 446.0f, downloadsFolderRow.bottom - 8.0f},
               13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect downloadsFolder = settingsDownloadsDirectoryButtonRect(content, scrollOffset);
    paintControlSurface(r, s, downloadsFolder, 8.0f, false, false, false);
    std::wstring folderLabel = s.downloadsDirectory;
    constexpr std::size_t kMaxFolderLabel = 46;
    if (folderLabel.size() > kMaxFolderLabel)
        folderLabel = L"…" + folderLabel.substr(folderLabel.size() - (kMaxFolderLabel - 1));
    paintButtonLabel(r, folderLabel.empty() ? L"Choose folder" : folderLabel, downloadsFolder, 11.5f,
                     s.theme.fgSecondary, true);
    const Rect outputRow{content.left, content.top + 360.0f - scrollOffset,
                         content.right, content.top + 446.0f - scrollOffset};
    paintSurfaceCard(r, s, outputRow, 10.0f);
    r.drawText(L"Output device", {outputRow.left + 18.0f, outputRow.top + 16.0f,
                                      outputRow.right - 360.0f, outputRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(s.outputDeviceFormatText.empty() ? std::wstring_view(L"Used the next time playback starts")
                                                : std::wstring_view(s.outputDeviceFormatText),
               {outputRow.left + 18.0f, outputRow.top + 45.0f,
                outputRow.right - 360.0f, outputRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect outputButton = settingsOutputDeviceButtonRect(content, scrollOffset);
    paintControlSurface(r, s, outputButton, 8.0f, false, false, false);
    paintButtonLabel(r, selectedOutputDeviceName(s), outputButton, 12.0f, s.theme.fgSecondary, true);

    const Rect volumeRow{content.left, content.top + 450.0f - scrollOffset,
                         content.right, content.top + 536.0f - scrollOffset};
    paintSurfaceCard(r, s, volumeRow, 10.0f);
    r.drawText(L"Playback volume", {volumeRow.left + 18.0f, volumeRow.top + 16.0f,
                                        volumeRow.left + 172.0f, volumeRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(std::to_wstring(s.volumePercent) + L"%", {volumeRow.left + 18.0f, volumeRow.top + 45.0f,
                                                             volumeRow.left + 172.0f, volumeRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect volume = settingsVolumeSliderRect(content, scrollOffset);
    const float volCy = (volume.top + volume.bottom) * 0.5f;
    const float volumeFraction = std::clamp(static_cast<float>(s.volumePercent) / 100.0f, 0.0f, 1.0f);
    const float volThumbX = volume.left + volume.width() * volumeFraction;
    r.fillRect({volume.left, volCy - 2.0f, volume.right, volCy + 2.0f}, s.theme.hairlineStrong, 2.0f);
    r.fillRect({volume.left, volCy - 2.0f, volThumbX, volCy + 2.0f}, s.theme.accent, 2.0f);
    r.fillCircle(volThumbX, volCy, 6.5f, s.theme.fgPrimary);

    const Rect exclusiveRow{content.left, content.top + 540.0f - scrollOffset,
                            content.right, content.top + 626.0f - scrollOffset};
    paintSurfaceCard(r, s, exclusiveRow, 10.0f);
    r.drawText(L"WASAPI exclusive mode", {exclusiveRow.left + 18.0f, exclusiveRow.top + 16.0f,
                                              exclusiveRow.right - 220.0f, exclusiveRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Used the next time playback starts", {exclusiveRow.left + 18.0f, exclusiveRow.top + 45.0f,
                                                            exclusiveRow.right - 220.0f, exclusiveRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect exclusive = settingsExclusiveButtonRect(content, scrollOffset);
    paintControlSurface(r, s, exclusive, 8.0f, false, s.exclusiveAudio, false);
    paintButtonLabel(r, s.exclusiveAudio ? L"On" : L"Off", exclusive, 12.0f,
                     s.exclusiveAudio ? s.theme.onAccent : s.theme.fgSecondary, true);

    r.drawText(L"NETWORK & PROXY", {content.left, content.top + 640.0f - scrollOffset,
                                    content.right - 24.0f, content.top + 664.0f - scrollOffset},
               11.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);

    const Rect proxyModeRow{content.left, content.top + 672.0f - scrollOffset,
                            content.right, content.top + 758.0f - scrollOffset};
    paintSurfaceCard(r, s, proxyModeRow, 10.0f);
    r.drawText(L"Connect via", {proxyModeRow.left + 18.0f, proxyModeRow.top + 15.0f,
                                proxyModeRow.right - 386.0f, proxyModeRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"System uses Windows proxy. Off connects directly.",
               {proxyModeRow.left + 18.0f, proxyModeRow.top + 44.0f,
                proxyModeRow.right - 386.0f, proxyModeRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const std::string_view activeProxyMode =
        (s.proxyMode == "off" || s.proxyMode == "http" || s.proxyMode == "socks5")
            ? std::string_view(s.proxyMode)
            : std::string_view("system");
    for (std::size_t modeIndex = 0; modeIndex < kProxyModes.size(); ++modeIndex) {
        const Rect button = settingsProxyModeButtonRect(content, modeIndex, scrollOffset);
        const bool selected = activeProxyMode == kProxyModes[modeIndex].first;
        paintControlSurface(r, s, button, 8.0f, false, selected, false);
        paintButtonLabel(r, kProxyModes[modeIndex].second, button, 11.5f,
                         selected ? s.theme.onAccent : s.theme.fgSecondary, true);
    }

    const auto paintProxyTextBox = [&](const Rect& box, bool focused, const std::wstring& value,
                                       const std::wstring& placeholder) {
        paintInputSurface(r, s, box, focused, 8.0f);
        r.pushClip({box.left + 8.0f, box.top + 4.0f, box.right - 8.0f, box.bottom - 4.0f});
        r.drawText(value.empty() ? placeholder : value,
                   {box.left + 12.0f, box.top + 13.0f, box.right - 12.0f, box.bottom - 8.0f}, 12.0f,
                   value.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
        r.popClip();
    };

    if (isCustomProxyMode(activeProxyMode)) {
        const Rect serverRow{content.left, content.top + 764.0f - scrollOffset,
                             content.right, content.top + 850.0f - scrollOffset};
        paintSurfaceCard(r, s, serverRow, 10.0f);
        r.drawText(L"Proxy server", {serverRow.left + 18.0f, serverRow.top + 15.0f,
                                     serverRow.right - 434.0f, serverRow.top + 39.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Hostname or IP address and port (1-65535)",
                   {serverRow.left + 18.0f, serverRow.top + 44.0f,
                    serverRow.right - 434.0f, serverRow.bottom - 12.0f},
                   11.5f, s.theme.fgTertiary);
        paintProxyTextBox(settingsProxyHostRect(content, scrollOffset), s.proxyHostFocused, s.proxyHost, L"127.0.0.1");
        paintProxyTextBox(settingsProxyPortRect(content, scrollOffset), s.proxyPortFocused, s.proxyPort, L"7890");

        const Rect credsRow{content.left, content.top + 856.0f - scrollOffset,
                            content.right, content.top + 942.0f - scrollOffset};
        paintSurfaceCard(r, s, credsRow, 10.0f);
        r.drawText(L"Proxy credentials", {credsRow.left + 18.0f, credsRow.top + 15.0f,
                                          credsRow.right - 514.0f, credsRow.top + 39.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Password is stored encrypted with DPAPI",
                   {credsRow.left + 18.0f, credsRow.top + 44.0f,
                    credsRow.right - 514.0f, credsRow.bottom - 12.0f},
                   11.5f, s.theme.fgTertiary);
        paintProxyTextBox(settingsProxyUserRect(content, scrollOffset), s.proxyUserFocused, s.proxyUser,
                          L"Username (optional)");
        const std::wstring maskedPassword(s.proxyPassword.size(), L'\u2022');
        paintProxyTextBox(settingsProxyPasswordRect(content, scrollOffset), s.proxyPasswordFocused, maskedPassword,
                          s.proxyPasswordSaved ? L"\u2022\u2022\u2022\u2022\u2022\u2022 (saved)"
                                               : L"Password (optional)");
        const Rect clearPassword = settingsProxyClearPasswordRect(content, scrollOffset);
        const bool canClearPassword = s.proxyPasswordSaved || !s.proxyPassword.empty();
        paintControlSurface(r, s, clearPassword, 8.0f, false, false, !canClearPassword);
        paintButtonLabel(r, L"Clear", clearPassword, 11.5f,
                         canClearPassword ? s.theme.fgSecondary : s.theme.fgDisabled, true);

        const Rect bypassRow{content.left, content.top + 948.0f - scrollOffset,
                             content.right, content.top + 1034.0f - scrollOffset};
        paintSurfaceCard(r, s, bypassRow, 10.0f);
        r.drawText(L"Bypass proxy for local addresses", {bypassRow.left + 18.0f, bypassRow.top + 15.0f,
                                                         bypassRow.right - 232.0f, bypassRow.top + 39.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Connect directly to localhost and intranet names",
                   {bypassRow.left + 18.0f, bypassRow.top + 44.0f,
                    bypassRow.right - 232.0f, bypassRow.bottom - 12.0f},
                   11.5f, s.theme.fgTertiary);
        const Rect apply = settingsProxyApplyButtonRect(content, scrollOffset);
        paintControlSurface(r, s, apply, 8.0f, false, s.proxyInputsDirty, false);
        paintButtonLabel(r, L"Apply", apply, 11.5f,
                         s.proxyInputsDirty ? s.theme.onAccent : s.theme.fgSecondary, true);
        const Rect bypass = settingsProxyBypassButtonRect(content, scrollOffset);
        paintControlSurface(r, s, bypass, 8.0f, false, s.proxyBypassLocal, false);
        paintButtonLabel(r, s.proxyBypassLocal ? L"On" : L"Off", bypass, 11.5f,
                         s.proxyBypassLocal ? s.theme.onAccent : s.theme.fgSecondary, true);
    }

    const float testTop = settingsProxyTestTop(s);
    const Rect testRow{content.left, content.top + testTop - scrollOffset,
                       content.right, content.top + testTop + 86.0f - scrollOffset};
    paintSurfaceCard(r, s, testRow, 10.0f);
    r.drawText(L"Connection test", {testRow.left + 18.0f, testRow.top + 15.0f,
                                    testRow.right - 200.0f, testRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring testDetail = !s.proxyError.empty() ? s.proxyError
                                    : (!s.proxyTestStatus.empty() ? s.proxyTestStatus
                                                                  : L"Sends a request to YouTube with this setting.");
    const Color testDetailColor = !s.proxyError.empty() ? s.theme.statusError
                                  : (!s.proxyTestStatus.empty()
                                         ? (s.proxyTestBusy ? s.theme.fgSecondary
                                                            : (s.proxyTestOk ? s.theme.statusSuccess : s.theme.statusError))
                                         : s.theme.fgTertiary);
    r.drawText(testDetail, {testRow.left + 18.0f, testRow.top + 44.0f,
                            testRow.right - 200.0f, testRow.bottom - 12.0f},
               11.5f, testDetailColor);
    const Rect testBtn = settingsProxyTestButtonRect(content, s, scrollOffset);
    paintControlSurface(r, s, testBtn, 8.0f, false, s.proxyTestBusy, false);
    paintButtonLabel(r, s.proxyTestBusy ? L"Testing..." : L"Test connection", testBtn, 11.5f,
                     s.proxyTestBusy ? s.theme.onAccent : s.theme.fgSecondary, true);

    const float afterProxy = settingsAfterProxyTop(s);
    const auto paintSectionTitle = [&](float topOffset, const wchar_t* title) {
        r.drawText(title, {content.left, content.top + topOffset - scrollOffset,
                           content.right - 24.0f, content.top + topOffset + 24.0f - scrollOffset},
                   11.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    };
    const auto paintToggleRow = [&](float topOffset, const wchar_t* title, std::wstring_view detail, bool enabled) {
        const Rect row{content.left, content.top + topOffset - scrollOffset,
                       content.right, content.top + topOffset + 86.0f - scrollOffset};
        paintSurfaceCard(r, s, row, 10.0f);
        r.drawText(title, {row.left + 18.0f, row.top + 15.0f, row.right - 220.0f, row.top + 39.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(detail, {row.left + 18.0f, row.top + 44.0f, row.right - 220.0f, row.bottom - 12.0f}, 11.5f,
                   s.theme.fgTertiary);
        const Rect toggle = settingsRightToggleRect(content, topOffset, scrollOffset);
        paintControlSurface(r, s, toggle, 8.0f, false, enabled, false);
        paintButtonLabel(r, enabled ? L"On" : L"Off", toggle, 12.0f,
                         enabled ? s.theme.onAccent : s.theme.fgSecondary, true);
    };

    paintSectionTitle(afterProxy, L"PODCASTS");
    paintToggleRow(settingsVoiceBoostTop(s), L"Voice boost",
                   L"High-pass filter and gentle compression for clearer dialogue", s.podcastVoiceBoost);
    const std::wstring trimSubtitle = L"Shorten long pauses in speech  \u2022  " + formatSavedTimeLabel(s.podcastSavedTimeMs);
    paintToggleRow(settingsTrimSilenceTop(s), L"Shorten silences", trimSubtitle, s.podcastTrimSilence);

    paintSectionTitle(afterProxy + 224.0f, L"OFFLINE, CATALOG & NOTIFICATIONS");
    paintToggleRow(settingsSyncMeteredTop(s), L"Sync on metered connections",
                   L"Allow automatic offline sync downloads on metered Wi-Fi or cellular networks", s.syncOnMetered);
    paintToggleRow(settingsNewReleasesTop(s), L"New release notifications",
                   L"Notify when followed artists publish new releases", s.newReleaseNotifications);
    paintToggleRow(settingsGenreLookupTop(s), L"Genre lookup",
                   L"Resolve artist genres via MusicBrainz and YouTube tags", s.genreLookup);

    paintSectionTitle(afterProxy + 540.0f, L"PHONE REMOTE");
    const Rect remoteRow{content.left, content.top + settingsRemoteAdapterTop(s) - scrollOffset,
                         content.right, content.top + settingsRemoteAdapterTop(s) + 86.0f - scrollOffset};
    r.fillRect(remoteRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(remoteRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Remote network adapter", {remoteRow.left + 18.0f, remoteRow.top + 15.0f,
                                            remoteRow.right - 398.0f, remoteRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Network interface shown in the Phone Remote pairing link",
               {remoteRow.left + 18.0f, remoteRow.top + 44.0f,
                remoteRow.right - 398.0f, remoteRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect remoteBtn = settingsRemoteAdapterButtonRect(content, s, scrollOffset);
    r.fillRect(remoteBtn, s.theme.bgElevated, 8.0f);
    r.drawText(selectedRemoteAdapterLabel(s),
               {remoteBtn.left + 8.0f, remoteBtn.top + 13.0f, remoteBtn.right - 8.0f, remoteBtn.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    paintSectionTitle(afterProxy + 672.0f, L"CONTENT FILTERS");
    const Rect aiRow{content.left, content.top + settingsAiFilterTop(s) - scrollOffset,
                     content.right, content.top + settingsAiFilterTop(s) + 86.0f - scrollOffset};
    r.fillRect(aiRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(aiRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"AI-generated artists", {aiRow.left + 18.0f, aiRow.top + 15.0f,
                                         aiRow.right - 300.0f, aiRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Mark or hide artists identified on the community blocklist",
               {aiRow.left + 18.0f, aiRow.top + 44.0f,
                aiRow.right - 300.0f, aiRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const std::string_view activeAiMode =
        (s.aiFilter == "mark" || s.aiFilter == "hide") ? std::string_view(s.aiFilter) : std::string_view("off");
    for (std::size_t modeIndex = 0; modeIndex < kAiFilterModes.size(); ++modeIndex) {
        const Rect btn = settingsAiFilterButtonRect(content, s, modeIndex, scrollOffset);
        const bool selected = activeAiMode == kAiFilterModes[modeIndex].first;
        r.fillRect(btn, selected ? s.theme.accent : s.theme.bgElevated, 8.0f);
        r.drawText(kAiFilterModes[modeIndex].second,
                   {btn.left + 4.0f, btn.top + 13.0f, btn.right - 4.0f, btn.bottom - 8.0f}, 11.5f,
                   selected ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    }

    const Rect aiListRow{content.left, content.top + settingsAiListTop(s) - scrollOffset,
                         content.right, content.top + settingsAiListTop(s) + 86.0f - scrollOffset};
    paintSurfaceCard(r, s, aiListRow, 10.0f);
    r.drawText(L"Community AI blocklist", {aiListRow.left + 18.0f, aiListRow.top + 15.0f,
                                            aiListRow.right - 200.0f, aiListRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring aiDetail = s.aiBlocklistStatus.empty() ? std::wstring(L"CennoxX / loved.music weekly cache")
                                                             : s.aiBlocklistStatus;
    r.drawText(aiDetail, {aiListRow.left + 18.0f, aiListRow.top + 44.0f,
                          aiListRow.right - 200.0f, aiListRow.bottom - 12.0f},
               11.5f, s.aiBlocklistBusy ? s.theme.fgSecondary : s.theme.fgTertiary);
    const Rect aiRefreshBtn = settingsAiListRefreshButtonRect(content, s, scrollOffset);
    paintControlSurface(r, s, aiRefreshBtn, 8.0f, false, s.aiBlocklistBusy, false);
    r.drawText(s.aiBlocklistBusy ? L"Updating..." : L"Update now",
               {aiRefreshBtn.left + 6.0f, aiRefreshBtn.top + 13.0f,
                aiRefreshBtn.right - 6.0f, aiRefreshBtn.bottom - 8.0f},
               11.5f, s.aiBlocklistBusy ? s.theme.onAccent : s.theme.fgSecondary, TextAlign::Center, true);

    paintSectionTitle(afterProxy + 902.0f, L"VIDEO PLAYBACK");
    const Rect vQualRow{content.left, content.top + settingsVideoQualityTop(s) - scrollOffset,
                        content.right, content.top + settingsVideoQualityTop(s) + 86.0f - scrollOffset};
    paintSurfaceCard(r, s, vQualRow, 10.0f);
    r.drawText(L"Video quality ceiling", {vQualRow.left + 18.0f, vQualRow.top + 15.0f,
                                          vQualRow.right - 220.0f, vQualRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Maximum picture height selected for synced music videos",
               {vQualRow.left + 18.0f, vQualRow.top + 44.0f,
                vQualRow.right - 220.0f, vQualRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect vQualBtn = settingsVideoQualityButtonRect(content, s, scrollOffset);
    paintControlSurface(r, s, vQualBtn, 8.0f, false, false, false);
    r.drawText(std::to_wstring(s.videoQuality) + L"p",
               {vQualBtn.left + 6.0f, vQualBtn.top + 13.0f, vQualBtn.right - 6.0f, vQualBtn.bottom - 8.0f},
               12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    paintToggleRow(settingsVideoOfficialTop(s), L"Prefer official music video",
                   L"When an audio upload only carries a still cover, automatically align the artist's music video",
                   s.videoOfficial);
    paintToggleRow(settingsRememberVideoTop(s), L"Remember video mode",
                   L"Keep video mode active across restarts", s.rememberVideoMode);

    paintSectionTitle(settingsLyricsHeaderTop(s), L"LYRICS");
    paintToggleRow(settingsLyricsEnabledTop(s), L"Song lyrics",
                   L"Show synced and word-level lyrics on Now Playing and fullscreen", s.lyricsEnabled);
    paintToggleRow(settingsLyricsRomanizeTop(s), L"Romanize non-Latin lyrics",
                   L"Add Latin phonetic lines beneath Japanese, Korean, Russian, and Ukrainian lyrics",
                   s.lyricsRomanize);
    paintToggleRow(settingsLyricsDownloadsTop(s), L"Embed lyrics in downloads",
                   L"Save synced LRC tags and .lrc sidecar files with offline MP3 downloads", s.lyricsInDownloads);

    const Rect srcRow{content.left, content.top + settingsLyricsSourcesTop(s) - scrollOffset,
                      content.right, content.top + settingsLyricsSourcesTop(s) + 86.0f - scrollOffset};
    paintSurfaceCard(r, s, srcRow, 10.0f);
    r.drawText(L"Lyrics source priority", {srcRow.left + 18.0f, srcRow.top + 15.0f,
                                           srcRow.right - 240.0f, srcRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Order used when matching word-timed and community lyrics",
               {srcRow.left + 18.0f, srcRow.top + 44.0f,
                srcRow.right - 240.0f, srcRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect srcBtn = settingsLyricsSourcesButtonRect(content, s, scrollOffset);
    paintControlSurface(r, s, srcBtn, 8.0f, false, false, false);
    r.drawText(lyricsSourcesLabel(s.lyricsSources),
               {srcBtn.left + 6.0f, srcBtn.top + 13.0f, srcBtn.right - 6.0f, srcBtn.bottom - 8.0f},
               12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    paintSectionTitle(settingsRemoteServerHeaderTop(s), L"PHONE REMOTE SERVER & PAIRING");
    paintToggleRow(settingsRemoteEnabledTop(s), L"Phone remote server",
                   L"Control playback, queue, and search from your phone on local Wi-Fi", s.remoteEnabled);

    const Rect pairRow{content.left, content.top + settingsRemotePairingTop(s) - scrollOffset,
                       content.right, content.top + settingsRemotePairingTop(s) + 86.0f - scrollOffset};
    paintSurfaceCard(r, s, pairRow, 10.0f);
    r.drawText(L"QR code & pairing link",
               {pairRow.left + 18.0f, pairRow.top + 15.0f, pairRow.right - 280.0f, pairRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    std::wstring pairSub = L"Turn on Phone remote server to pair a device";
    if (!s.remoteError.empty()) {
        pairSub = s.remoteError;
    } else if (s.remoteRunning && !s.remoteUrl.empty()) {
        pairSub = s.remoteUrl;
        if (!s.remotePairingSecret.empty()) pairSub += L"  \u2022  Code: " + s.remotePairingSecret;
    } else if (s.remoteEnabled && !s.remoteUrl.empty()) {
        pairSub = s.remoteUrl;
    }
    r.drawText(pairSub, {pairRow.left + 18.0f, pairRow.top + 44.0f, pairRow.right - 280.0f, pairRow.bottom - 12.0f},
               11.5f,
               !s.remoteError.empty() ? s.theme.statusError
                                      : (s.remoteRunning ? s.theme.accent : s.theme.fgTertiary),
               TextAlign::Left, false, false, s.remoteRunning ? TextFont::Monospace : TextFont::Interface);
    const Rect qrBtn = settingsRemoteShowQrButtonRect(content, s, scrollOffset);
    paintControlSurface(r, s, qrBtn, 8.0f, false, s.remoteRunning, false);
    r.drawText(L"Show QR code",
               {qrBtn.left + 6.0f, qrBtn.top + 13.0f, qrBtn.right - 6.0f, qrBtn.bottom - 8.0f},
               12.0f, s.remoteRunning ? s.theme.onAccent : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect rotBtn = settingsRemoteNewCodeButtonRect(content, s, scrollOffset);
    paintControlSurface(r, s, rotBtn, 8.0f, false, false, false);
    r.drawText(L"New code",
               {rotBtn.left + 6.0f, rotBtn.top + 13.0f, rotBtn.right - 6.0f, rotBtn.bottom - 8.0f},
               12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    for (std::size_t idx = 0; idx < s.remotePairedDevices.size(); ++idx) {
        const auto& dev = s.remotePairedDevices[idx];
        const float top = settingsRemoteDeviceRowTop(s, idx);
        const Rect devRow{content.left, content.top + top - scrollOffset,
                          content.right, content.top + top + 70.0f - scrollOffset};
        paintSurfaceCard(r, s, devRow, 10.0f, false, dev.connected);
        r.drawText(dev.name.empty() ? L"Paired phone" : dev.name,
                   {devRow.left + 18.0f, devRow.top + 12.0f, devRow.right - 140.0f, devRow.top + 36.0f},
                   13.5f, s.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring sub = dev.connected ? L"Connected now" : dev.seenText;
        r.drawText(sub, {devRow.left + 18.0f, devRow.top + 38.0f, devRow.right - 140.0f, devRow.bottom - 10.0f},
                   11.0f, dev.connected ? s.theme.accent : s.theme.fgTertiary);
        const Rect revBtn = settingsRemoteDeviceRevokeRect(content, s, idx, scrollOffset);
        paintControlSurface(r, s, revBtn, 8.0f, false, false, false);
        r.drawText(L"Revoke", {revBtn.left + 6.0f, revBtn.top + 11.0f, revBtn.right - 6.0f, revBtn.bottom - 6.0f},
                   12.0f, s.theme.fgSecondary, TextAlign::Center, true);
    }

    const float footerTop = settingsRemoteFooterTop(s);
    r.drawText(L"Settings are saved automatically.",
               {content.left, content.top + footerTop - scrollOffset,
                content.right, content.top + footerTop + 22.0f - scrollOffset},
               11.0f, s.theme.fgTertiary);

    const float updateTop = settingsUpdateTop(s);
    r.drawText(L"ABOUT & UPDATES", {content.left, content.top + updateTop - scrollOffset,
                                   content.right, content.top + updateTop + 23.0f - scrollOffset},
               11.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    const Rect updateRow{content.left, content.top + updateTop + 30.0f - scrollOffset,
                         content.right, content.top + updateTop + 204.0f - scrollOffset};
    paintSurfaceCard(r, s, updateRow, 10.0f);
    r.drawText(L"OmniTune updates", {updateRow.left + 18.0f, updateRow.top + 14.0f,
                                     updateRow.right - 210.0f, updateRow.top + 37.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    std::wstring updateLine = s.updateStatus;
    if (s.updateAvailable && !s.updateVersion.empty()) updateLine = L"Version " + s.updateVersion + L" is available.";
    if (s.updateDownloading && s.updateProgressPercent >= 0)
        updateLine = L"Downloading update: " + std::to_wstring(s.updateProgressPercent) + L"%";
    r.drawText(updateLine, {updateRow.left + 18.0f, updateRow.top + 42.0f,
                            updateRow.right - 210.0f, updateRow.top + 68.0f},
               11.5f, s.updateBusy ? s.theme.accent : s.theme.fgSecondary);
    if (!s.updateNotes.empty())
        r.drawText(s.updateNotes, {updateRow.left + 18.0f, updateRow.top + 76.0f,
                                   updateRow.right - 210.0f, updateRow.bottom - 14.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left, false, true);
    const Rect updateToggle = settingsUpdateToggleRect(content, s, scrollOffset);
    paintControlSurface(r, s, updateToggle, 8.0f, false, s.updateCheckEnabled, false);
    r.drawText(s.updateCheckEnabled ? L"Auto-check: On" : L"Auto-check: Off",
               {updateToggle.left + 4.0f, updateToggle.top + 11.0f, updateToggle.right - 4.0f,
                updateToggle.bottom - 7.0f}, 11.0f,
               s.updateCheckEnabled ? s.theme.onAccent : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect updateAction = settingsUpdateActionRect(content, s, scrollOffset);
    paintControlSurface(r, s, updateAction, 8.0f, false, !s.updateBusy, false);
    r.drawText(s.updateBusy ? (s.updateDownloading ? L"Cancel download" : L"Checking…")
                            : (s.updateAvailable ? L"Download and install" : L"Check now"),
               {updateAction.left + 4.0f, updateAction.top + 11.0f,
                updateAction.right - 4.0f, updateAction.bottom - 7.0f}, 11.0f,
               s.updateBusy ? s.theme.fgSecondary : s.theme.onAccent, TextAlign::Center, true);
    if (s.updateAvailable) {
        const Rect skip = settingsUpdateSkipRect(content, s, scrollOffset);
        paintControlSurface(r, s, skip, 8.0f, false, false, false);
        r.drawText(L"Skip this version", {skip.left + 4.0f, skip.top + 11.0f,
                                          skip.right - 4.0f, skip.bottom - 7.0f}, 11.0f,
                   s.theme.fgSecondary, TextAlign::Center, true);
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Settings);
}

void paintThemeStudio(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Theme Studio", {content.left, content.top + 22.0f, content.right, content.top + 62.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Choose a palette and tune an accent color. Changes save automatically.",
               {content.left, content.top + 66.0f, content.right, content.top + 92.0f}, 13.0f, s.theme.fgSecondary);

    const Rect presetPanel = themeStudioPresetPanelRect(content);
    const bool compactTheme = presetPanel.height() < 510.0f;
    paintSurfaceCard(r, s, presetPanel, 12.0f);
    r.drawText(s.theme.light ? L"Light palettes" : L"Dark palettes",
               {presetPanel.left + 16.0f, presetPanel.top + (compactTheme ? 10.0f : 17.0f), presetPanel.right - 16.0f,
                presetPanel.top + 40.0f}, compactTheme ? 13.5f : 15.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Saved separately for light and dark mode",
               {presetPanel.left + 16.0f, presetPanel.top + (compactTheme ? 31.0f : 42.0f), presetPanel.right - 16.0f,
                presetPanel.top + (compactTheme ? 50.0f : 63.0f)}, compactTheme ? 9.5f : 11.0f, s.theme.fgTertiary);

    const auto options = themePresets(s.theme.light);
    const std::string& selectedPreset = s.theme.light ? s.themeLight : s.themeDark;
    for (std::size_t index = 0; index < options.size(); ++index) {
        const auto& option = options[index];
        const Rect card = themeStudioPresetRect(content, index);
        const bool selected = option.key == selectedPreset;
        paintControlSurface(r, s, card, 9.0f, selected, false, false);
        r.fillCircle(card.left + (compactTheme ? 18.0f : 22.0f), card.top + (compactTheme ? 20.0f : 24.0f),
                     compactTheme ? 6.5f : 8.0f, option.accent);
        r.drawText(option.label,
                   {card.left + (compactTheme ? 32.0f : 40.0f), card.top + (compactTheme ? 4.0f : 12.0f),
                    card.right - 6.0f, card.top + (compactTheme ? 21.0f : 36.0f)},
                   compactTheme ? 11.0f : 12.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(selected ? L"Selected" : (compactTheme ? L"Palette" : L"Select palette"),
                   {card.left + (compactTheme ? 32.0f : 40.0f), card.top + (compactTheme ? 21.0f : 38.0f),
                    card.right - 6.0f, card.bottom - (compactTheme ? 2.0f : 11.0f)},
                   compactTheme ? 9.0f : 10.0f, selected ? s.theme.accent : s.theme.fgTertiary);
    }

    const Rect font0 = themeStudioFontRect(content, 0);
    r.drawText(L"Interface fonts",
               {presetPanel.left + 16.0f, font0.top - (compactTheme ? 18.0f : 24.0f), presetPanel.right - 16.0f,
                font0.top - 2.0f}, compactTheme ? 11.5f : 13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    for (std::size_t index = 0; index < kThemeStudioFonts.size(); ++index) {
        const Rect card = themeStudioFontRect(content, index);
        const bool selected = s.uiFont == kThemeStudioFonts[index] || (index == 0 && s.uiFont.empty());
        paintControlSurface(r, s, card, 8.0f, selected, false, false);
        const float textTop = compactTheme ? card.top + 5.0f : card.top + 12.0f;
        r.drawText(kThemeStudioFonts[index], {card.left + 14.0f, textTop,
                                                  card.right - 80.0f, card.bottom - 4.0f},
                   compactTheme ? 11.0f : 12.0f, s.theme.fgPrimary, TextAlign::Left, true,
                   false, index == 1 ? TextFont::Monospace : TextFont::EmbeddedDisplay);
        r.drawText(selected ? L"Selected" : L"Use",
                   {card.right - 84.0f, textTop + 1.0f, card.right - 12.0f, card.bottom - 4.0f},
                   compactTheme ? 9.5f : 10.5f, selected ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right);
    }
    const Rect grain = themeStudioGrainRect(content);
    paintControlSurface(r, s, grain, 8.0f, s.grainEnabled, false, false);
    const float togglePad = compactTheme ? 5.0f : 11.0f;
    r.drawText(L"Film grain  |  4% texture", {grain.left + 12.0f, grain.top + togglePad,
                                                   grain.right - 56.0f, grain.bottom - 4.0f},
               compactTheme ? 10.0f : 11.0f, s.theme.fgSecondary, TextAlign::Left, true);
    r.drawText(s.grainEnabled ? L"On" : L"Off", {grain.right - 56.0f, grain.top + togglePad,
                                                        grain.right - 12.0f, grain.bottom - 4.0f},
               compactTheme ? 10.0f : 11.0f, s.grainEnabled ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right, true);

    const Rect reduceMotion = themeStudioReduceMotionRect(content);
    paintControlSurface(r, s, reduceMotion, 8.0f, s.reduceMotion, false, false);
    r.drawText(compactTheme ? L"Reduce motion  |  Disable effects"
                            : L"Reduce motion  |  Disable moving UI effects",
               {reduceMotion.left + 12.0f, reduceMotion.top + togglePad,
                reduceMotion.right - 46.0f, reduceMotion.bottom - 4.0f},
               compactTheme ? 10.0f : 11.0f, s.theme.fgSecondary, TextAlign::Left, true);
    r.drawText(s.reduceMotion ? L"On" : L"Off", {reduceMotion.right - 56.0f, reduceMotion.top + togglePad,
                                                     reduceMotion.right - 12.0f, reduceMotion.bottom - 4.0f},
               compactTheme ? 10.0f : 11.0f, s.reduceMotion ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right, true);

    const Rect pickerPanel = themeStudioPickerPanelRect(content);
    const Rect hue = themeStudioHueRect(content);
    paintSurfaceCard(r, s, pickerPanel, 12.0f);
    r.drawText(L"Custom accent", {pickerPanel.left + 18.0f, pickerPanel.top + (compactTheme ? 12.0f : 18.0f),
                                       pickerPanel.right - 18.0f, pickerPanel.top + 42.0f},
               compactTheme ? 13.5f : 15.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Saturation and value", {pickerPanel.left + 18.0f, hue.top - 22.0f,
                                              hue.left - 12.0f, hue.top - 4.0f},
               10.5f, s.theme.fgTertiary);
    r.drawText(L"Hue", {hue.left - 8.0f, hue.top - 22.0f,
                             hue.right + 8.0f, hue.top - 4.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Center);

    const HsvColor hsv = toHsv(s.theme.accent);
    const Rect sv = themeStudioSvRect(content);
    {
        constexpr int kSvDim = 128;
        static float cachedHue = -999.0f;
        static int cachedHueBucket = -1;
        static std::vector<uint8_t> svPixels(static_cast<std::size_t>(kSvDim) * kSvDim * 4u);
        const int hueBucket = static_cast<int>(std::lround(hsv.h * 2.0f));
        if (hueBucket != cachedHueBucket || std::abs(hsv.h - cachedHue) > 0.25f) {
            cachedHue = hsv.h;
            cachedHueBucket = hueBucket;
            for (int y = 0; y < kSvDim; ++y) {
                const float v = 1.0f - static_cast<float>(y) / static_cast<float>(kSvDim - 1);
                for (int x = 0; x < kSvDim; ++x) {
                    const float sat = static_cast<float>(x) / static_cast<float>(kSvDim - 1);
                    const Color c = fromHsv({hsv.h, sat, v});
                    const std::size_t off = (static_cast<std::size_t>(y) * kSvDim + static_cast<std::size_t>(x)) * 4u;
                    svPixels[off + 0] = static_cast<uint8_t>(std::clamp(std::lround(c.b * 255.0f), 0l, 255l));
                    svPixels[off + 1] = static_cast<uint8_t>(std::clamp(std::lround(c.g * 255.0f), 0l, 255l));
                    svPixels[off + 2] = static_cast<uint8_t>(std::clamp(std::lround(c.r * 255.0f), 0l, 255l));
                    svPixels[off + 3] = 255;
                }
            }
        }
        const std::wstring svKey = L"theme-studio-sv-" + std::to_wstring(hueBucket);
        r.drawCoverPixels(svKey, svPixels.data(), kSvDim, kSvDim, kSvDim * 4, sv, 1.0f, 8.0f);
    }
    r.strokeRect(sv, s.theme.hairlineDefault, 1.0f, 8.0f);
    const float markerX = sv.left + hsv.s * sv.width();
    const float markerY = sv.top + (1.0f - hsv.v) * sv.height();
    r.fillCircle(markerX, markerY, 7.5f, {0.0f, 0.0f, 0.0f, 0.85f});
    r.fillCircle(markerX, markerY, 5.2f, {1.0f, 1.0f, 1.0f, 1.0f});
    r.fillCircle(markerX, markerY, 3.0f, s.theme.accent);

    {
        constexpr int kHueW = 8;
        constexpr int kHueH = 180;
        static std::vector<uint8_t> huePixels;
        if (huePixels.empty()) {
            huePixels.resize(static_cast<std::size_t>(kHueW) * kHueH * 4u);
            for (int y = 0; y < kHueH; ++y) {
                const float hDeg = 360.0f * static_cast<float>(y) / static_cast<float>(kHueH - 1);
                const Color c = fromHsv({hDeg, 1.0f, 1.0f});
                const uint8_t b = static_cast<uint8_t>(std::clamp(std::lround(c.b * 255.0f), 0l, 255l));
                const uint8_t g = static_cast<uint8_t>(std::clamp(std::lround(c.g * 255.0f), 0l, 255l));
                const uint8_t rCh = static_cast<uint8_t>(std::clamp(std::lround(c.r * 255.0f), 0l, 255l));
                for (int x = 0; x < kHueW; ++x) {
                    const std::size_t off = (static_cast<std::size_t>(y) * kHueW + static_cast<std::size_t>(x)) * 4u;
                    huePixels[off + 0] = b;
                    huePixels[off + 1] = g;
                    huePixels[off + 2] = rCh;
                    huePixels[off + 3] = 255;
                }
            }
        }
        r.drawCoverPixels(L"theme-studio-hue-v1", huePixels.data(), kHueW, kHueH, kHueW * 4, hue, 1.0f, 6.0f);
    }
    r.strokeRect(hue, s.theme.hairlineDefault, 1.0f, 6.0f);
    const float hueY = hue.top + std::clamp(hsv.h / 360.0f, 0.0f, 1.0f) * hue.height();
    r.fillRect({hue.left - 3.0f, hueY - 3.5f, hue.right + 3.0f, hueY + 3.5f},
               Color{1.0f, 1.0f, 1.0f, 0.92f}, 3.5f);
    r.strokeRect({hue.left - 3.0f, hueY - 3.5f, hue.right + 3.0f, hueY + 3.5f},
                 Color{0.0f, 0.0f, 0.0f, 0.55f}, 1.0f, 3.5f);

    const float previewTop = sv.bottom + (compactTheme ? 10.0f : 22.0f);
    const float previewH = compactTheme ? 32.0f : 58.0f;
    const Rect preview{pickerPanel.left + 18.0f, previewTop,
                       pickerPanel.right - 18.0f, previewTop + previewH};
    r.fillRect(preview, s.theme.accent, 9.0f);
    r.drawText(L"Readable accent text", {preview.left + 14.0f, preview.top + (compactTheme ? 7.0f : 18.0f),
                                               preview.right - 14.0f, preview.bottom - 6.0f},
               compactTheme ? 12.0f : 14.0f, s.theme.onAccent, TextAlign::Left, true);
    const std::string hex = colorHex(s.theme.accent);
    const std::wstring hexLabel(hex.begin(), hex.end());
    const double contrast = ot::gfx::Theme::contrastRatio(s.theme.accent, s.theme.onAccent);
    const float contrastTop = preview.bottom + (compactTheme ? 6.0f : 14.0f);
    r.drawText(hexLabel + L"   |   contrast " + std::to_wstring(contrast).substr(0, 4) + L":1",
               {pickerPanel.left + 18.0f, contrastTop,
                pickerPanel.right - 18.0f, contrastTop + 22.0f},
               11.5f, contrast >= 4.5 ? s.theme.fgSecondary : kErrorColor);
    if (pickerPanel.bottom - (contrastTop + 26.0f) >= 18.0f) {
        r.drawText(L"Use Tab to reach the palette and picker; arrow keys adjust the focused control.",
                   {pickerPanel.left + 18.0f, contrastTop + 26.0f,
                    pickerPanel.right - 18.0f, pickerPanel.bottom - 8.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Left, true, true);
    }
}

void paintEqualizer(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const bool compactEq = equalizerCompactHeight(content);
    r.drawText(L"Equalizer", {content.left, content.top + (compactEq ? 18.0f : 26.0f), content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const Rect back = settingsEqualizerButtonRect(content);
    paintControlSurface(r, s, back, 8.0f, false, false, false);
    paintButtonLabel(r, L"Back to Settings", back, 11.5f, s.theme.fgSecondary, true);

    const Rect enabledRow{content.left, content.top + (compactEq ? 82.0f : 88.0f),
                          content.right, content.top + (compactEq ? 136.0f : 152.0f)};
    const Rect presetBtn = equalizerPresetButtonRect(content);
    paintSurfaceCard(r, s, enabledRow, 10.0f);
    r.drawText(L"10-band equalizer", {enabledRow.left + 18.0f, enabledRow.top + (compactEq ? 9.0f : 13.0f),
                                          presetBtn.left - 12.0f, enabledRow.top + 34.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"For " + selectedOutputDeviceName(s),
               {enabledRow.left + 18.0f, enabledRow.top + (compactEq ? 31.0f : 38.0f), presetBtn.left - 12.0f,
                enabledRow.bottom - 6.0f}, 11.5f, s.theme.fgTertiary);
    paintControlSurface(r, s, presetBtn, 8.0f, false, false, false);
    paintButtonLabel(r, L"Preset: " + eqPresetDisplayLabel(s.eqPreset), presetBtn, 11.0f, s.theme.fgSecondary, true);
    const Rect resetBtn = equalizerResetButtonRect(content);
    paintControlSurface(r, s, resetBtn, 8.0f, false, false, false);
    paintButtonLabel(r, L"Reset", resetBtn, 11.0f, s.theme.fgSecondary, true);
    const Rect enabled = equalizerEnabledButtonRect(content);
    paintControlSurface(r, s, enabled, 8.0f, false, s.eqEnabled, false);
    paintButtonLabel(r, s.eqEnabled ? L"On" : L"Off", enabled, 11.5f,
                     s.eqEnabled ? s.theme.onAccent : s.theme.fgSecondary, true);

    const Rect search = autoEqSearchRect(content);
    paintInputSurface(r, s, search, s.autoEqSearchFocused, 8.0f);
    const std::wstring_view query = s.autoEqSearchQuery.empty()
                                        ? std::wstring_view(L"Search 8,800+ AutoEq profiles")
                                        : std::wstring_view(s.autoEqSearchQuery);
    r.drawText(query, {search.left + 14.0f, search.top + 8.0f, search.right - 12.0f, search.bottom - 6.0f},
               12.0f, s.autoEqSearchQuery.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
    const Rect applied{search.right + 12.0f, search.top, content.right - 190.0f, search.bottom};
    const std::wstring appliedLabel = s.autoEqActiveProfile.empty()
                                          ? (applied.width() < 180.0f ? L"No AutoEq profile" : L"No correction profile selected")
                                          : L"Applied: " + s.autoEqActiveProfile;
    r.drawText(appliedLabel, {applied.left + 6.0f, applied.top + 8.0f, applied.right - 6.0f, applied.bottom - 6.0f},
               applied.width() < 180.0f ? 10.0f : 11.0f, s.autoEqActiveProfile.empty() ? s.theme.fgTertiary : s.theme.accent);
    const Rect importBtn = autoEqImportButtonRect(content);
    paintControlSurface(r, s, importBtn, 8.0f, false, false, false);
    paintButtonLabel(r, L"Import .txt", importBtn, 11.0f, s.theme.fgSecondary, true);
    const Rect clearBtn = autoEqClearButtonRect(content);
    const bool hasAutoEq = !s.autoEqActiveProfile.empty();
    paintControlSurface(r, s, clearBtn, 8.0f, false, false, !hasAutoEq);
    paintButtonLabel(r, L"Clear", clearBtn, 11.0f, hasAutoEq ? s.theme.fgSecondary : s.theme.fgDisabled, true);

    const Rect preampRow{content.left, content.top + (compactEq ? 182.0f : 204.0f),
                         content.right, content.top + (compactEq ? 222.0f : 266.0f)};
    paintSurfaceCard(r, s, preampRow, 10.0f);
    const std::wstring preampLabel = L"Preamp  " + formatDb(s.eqPreampDb);
    r.drawText(preampLabel, {preampRow.left + 18.0f,
                             (s.eqAutoHeadroomDb > 0.05f && !compactEq) ? preampRow.top + 10.0f : preampRow.top + (compactEq ? 10.0f : 18.0f),
                             preampRow.left + 178.0f,
                             (s.eqAutoHeadroomDb > 0.05f && !compactEq) ? preampRow.top + 34.0f : preampRow.bottom - 8.0f},
               13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    if (s.eqAutoHeadroomDb > 0.05f) {
        r.drawText(L"Auto cut " + formatDb(-s.eqAutoHeadroomDb),
                   {preampRow.left + 18.0f, preampRow.top + 36.0f, preampRow.left + 178.0f, preampRow.bottom - 8.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left);
    }
    const Rect preamp = equalizerPreampSliderRect(content);
    const float preampCy = (preamp.top + preamp.bottom) * 0.5f;
    r.fillRect({preamp.left, preampCy - 2.0f, preamp.right, preampCy + 2.0f}, s.theme.hairlineStrong, 2.0f);
    const float preampFraction = std::clamp((s.eqPreampDb + 12.0f) / 24.0f, 0.0f, 1.0f);
    const float preampCenter = preamp.left + preamp.width() * 0.5f;
    const float preampX = preamp.left + preamp.width() * preampFraction;
    r.fillRect({(std::min)(preampCenter, preampX), preampCy - 2.0f,
                (std::max)(preampCenter, preampX), preampCy + 2.0f}, s.theme.accent, 2.0f);
    r.fillCircle(preampX, preampCy, 6.5f, s.theme.fgPrimary);

    const Rect plot = equalizerPlotRect(content);
    paintSurfaceCard(r, s, plot, 12.0f);
    const float zeroY = plot.top + plot.height() * 0.5f;
    r.fillRect({plot.left + 14.0f, zeroY - 0.5f, plot.right - 14.0f, zeroY + 0.5f}, s.theme.hairlineDefault);
    std::vector<std::pair<float, float>> curvePoints;
    const auto buildAndDrawCurve = [&](const std::vector<float>& curve) {
        curvePoints.clear();
        curvePoints.reserve(curve.size());
        const std::size_t segments = curve.size() - 1;
        for (std::size_t i = 0; i < curve.size(); ++i) {
            const float x = plot.left + 20.0f + (plot.width() - 40.0f) * static_cast<float>(i) /
                                                  static_cast<float>(segments);
            const float y = zeroY - std::clamp(curve[i] / 12.0f, -1.0f, 1.0f) * (plot.height() * 0.42f);
            curvePoints.emplace_back(x, y);
        }
        r.drawPolyline(curvePoints.data(), curvePoints.size(), s.theme.accent, 2.4f);
    };
    if (s.autoEqResponseDb.size() >= 2) {
        buildAndDrawCurve(s.autoEqResponseDb);
    } else if (s.eqResponseDb.size() >= 2) {
        buildAndDrawCurve(s.eqResponseDb);
    } else {
        curvePoints.reserve(10);
        for (int step = 0; step < 10; ++step) {
            const float x = plot.left + 20.0f + (plot.width() - 40.0f) * static_cast<float>(step) / 9.0f;
            const float y = zeroY - std::clamp(s.eqGainsDb[static_cast<std::size_t>(step)] / 12.0f, -1.0f, 1.0f) *
                                          (plot.height() * 0.42f);
            curvePoints.emplace_back(x, y);
        }
        r.drawPolyline(curvePoints.data(), curvePoints.size(), s.theme.accent, 2.4f);
    }
    r.drawText(L"+12 dB", {plot.left + 14.0f, plot.top + 4.0f, plot.left + 72.0f, plot.top + 19.0f},
               9.5f, s.theme.fgTertiary);
    r.drawText(L"-12 dB", {plot.left + 14.0f, plot.bottom - 18.0f, plot.left + 72.0f, plot.bottom - 3.0f},
               9.5f, s.theme.fgTertiary);

    const Rect firstCard = equalizerBandCardRect(content, 0);
    const Rect lastCard = equalizerBandCardRect(content, 9);
    const Rect bankRect{firstCard.left, firstCard.top, lastCard.right, lastCard.bottom};
    paintSurfaceCard(r, s, bankRect, 12.0f);
    if (compactEq) {
        const Rect row0End = equalizerBandCardRect(content, 4);
        const Rect row1Start = equalizerBandCardRect(content, 5);
        const float splitY = (row0End.bottom + row1Start.top) * 0.5f;
        r.fillRect({bankRect.left + 12.0f, splitY, bankRect.right - 12.0f, splitY + 1.0f}, s.theme.hairlineSubtle);
    }
    for (std::size_t index = 0; index < kEqBandLabels.size(); ++index) {
        const Rect card = equalizerBandCardRect(content, index);
        const float hover = pointerHoverOpacity(s, card);
        if (hover > 0.001f) {
            r.fillRect(card, s.theme.overlayHover.withAlpha(s.theme.overlayHover.a * 1.4f * hover), 8.0f);
        }
        r.drawText(kEqBandLabels[index],
                   {card.left + 5.0f, card.top + (compactEq ? 4.0f : 9.0f), card.right - 5.0f,
                    card.top + (compactEq ? 19.0f : 26.0f)},
                   compactEq ? 9.5f : 10.5f, s.theme.fgSecondary, TextAlign::Center, true);
        const Rect slider = equalizerBandSliderRect(content, index);
        const float middle = slider.top + slider.height() * 0.5f;
        const float cx = (slider.left + slider.right) * 0.5f;
        r.fillRect({cx - 2.0f, slider.top, cx + 2.0f, slider.bottom}, s.theme.hairlineDefault, 2.0f);
        r.fillRect({cx - 8.0f, middle - 0.5f, cx + 8.0f, middle + 0.5f}, s.theme.hairlineStrong);
        const float value = std::clamp(s.eqGainsDb[index], -12.0f, 12.0f);
        const float markerY = middle - value / 12.0f * (slider.height() * 0.5f);
        if (std::abs(markerY - middle) > 0.5f) {
            r.fillRect({cx - 2.0f, (std::min)(middle, markerY), cx + 2.0f, (std::max)(middle, markerY)},
                       s.theme.accent, 2.0f);
        }
        if (hover > 0.01f) r.fillCircle(cx, markerY, 9.5f, s.theme.accent.withAlpha(0.18f * hover));
        r.fillCircle(cx, markerY, 6.0f, s.theme.accent);
        const std::wstring valueLabel = formatDb(value);
        r.drawText(valueLabel,
                   {card.left + 5.0f, card.bottom - (compactEq ? 18.0f : 24.0f), card.right - 5.0f,
                    card.bottom - (compactEq ? 2.0f : 5.0f)},
                   compactEq ? 9.5f : 10.0f, s.theme.fgTertiary, TextAlign::Center);
    }

    if (s.autoEqSearchFocused) {
        const Rect panel = autoEqResultsPanelRect(content);
        paintElevatedPanel(r, s, panel, 10.0f);
        if (s.autoEqSearching || s.autoEqProfileLoading) {
            r.drawText(s.autoEqProfileLoading ? L"Loading and applying profile…" : L"Searching AutoEq…",
                       {panel.left + 16.0f, panel.top + 38.0f, panel.right - 16.0f, panel.top + 66.0f},
                       12.0f, s.theme.fgSecondary);
        } else if (!s.autoEqStatus.empty() && s.autoEqResults.empty()) {
            r.drawText(s.autoEqStatus, {panel.left + 16.0f, panel.top + 38.0f, panel.right - 16.0f,
                                        panel.top + 66.0f}, 12.0f,
                       s.autoEqStatus.starts_with(L"Could not") ? kErrorColor : s.theme.fgSecondary);
        } else {
            const std::size_t count = (std::min<std::size_t>)(3, s.autoEqResults.size());
            for (std::size_t index = 0; index < count; ++index) {
                const Rect row = autoEqResultRect(content, index);
                if (static_cast<int>(index) == s.autoEqSelection)
                    r.fillRect(row, s.theme.accent.withAlpha(0.12f), 6.0f);
                r.drawText(s.autoEqResults[index].name,
                           {row.left + 10.0f, row.top + 2.0f, row.right - 240.0f, row.bottom - 2.0f},
                           11.5f, s.theme.fgPrimary, TextAlign::Left, true);
                r.drawText(s.autoEqResults[index].source,
                           {row.right - 232.0f, row.top + 2.0f, row.right - 10.0f, row.bottom - 2.0f},
                           10.5f, s.theme.fgTertiary, TextAlign::Right);
            }
        }
    }
}

void paintDownloads(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Downloads", {content.left, content.top + 26, content.right, content.top + 72}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Queue a YouTube link or transcode an audio file from this device.",
               {content.left, content.top + 84, content.right, content.top + 112}, 14.0f, s.theme.fgSecondary);

    const Rect urlBox = youtubeUrlRect(content);
    paintInputSurface(r, s, urlBox, s.youtubeUrlFocused, 8.0f);
    const std::wstring_view urlText = s.youtubeUrl.empty() ? std::wstring_view(L"YouTube URL or video ID")
                                                           : std::wstring_view(s.youtubeUrl);
    r.drawText(urlText, {urlBox.left + 14.0f, urlBox.top + 11.0f, urlBox.right - 12.0f, urlBox.bottom - 8.0f},
               12.5f, s.youtubeUrl.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect queueVideo = queueVideoButtonRect(content);
    paintControlSurface(r, s, queueVideo, 8.0f, false, true, false);
    r.drawText(L"Queue link", {queueVideo.left + 4.0f, queueVideo.top + 11.0f, queueVideo.right - 4.0f,
                                  queueVideo.bottom - 8.0f},
               12.0f, s.theme.onAccent, TextAlign::Center, true);

    const Rect add = addDownloadButtonRect(content);
    paintControlSurface(r, s, add, 8.0f, false, false, false);
    r.drawText(L"Add local file", {add.left + 5.0f, add.top + 11.0f, add.right - 5.0f, add.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    if (!s.downloadInputError.empty())
        r.drawText(s.downloadInputError, {content.left, content.top + 181.0f, content.right, content.top + 201.0f},
                   11.0f, s.theme.statusError);

    if (s.downloads.empty()) {
        const Rect empty{content.left, content.top + 208.0f, content.right, content.top + 326.0f};
        paintSurfaceCard(r, s, empty, 12.0f);
        r.drawText(L"Your queue is clear", {empty.left + 20.0f, empty.top + 24.0f, empty.right - 20.0f,
                                               empty.top + 52.0f}, 16.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Queue a YouTube link or add a local audio file to transcode it.",
                   {empty.left + 20.0f, empty.top + 58.0f, empty.right - 20.0f, empty.top + 86.0f},
                   13.0f, s.theme.fgSecondary);
        return;
    }

    const VisibleRows range = visibleRows(s, ScrollSurface::Downloads);
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Downloads)].offset;
    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Downloads);
    r.pushClip(metrics.viewport);
    for (int i = range.first; i < range.first + range.count; ++i) {
        const DownloadRowState& item = s.downloads[static_cast<size_t>(i)];
        const Rect row = downloadRowRect(content, i, scrollOffset);
        paintRowSurface(r, s, row, 10.0f, false, false);
        const bool hasAction = item.canCancel || item.canPlay;
        const float textRight = hasAction ? row.right - 124.0f : row.right - 18.0f;
        r.drawText(item.title, {row.left + 16.0f, row.top + 10.0f, textRight, row.top + 31.0f}, 13.5f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        std::wstring status = item.status;
        if (item.status == L"Running" || item.status == L"Queued") {
            const int percent = static_cast<int>(std::clamp(item.progress, 0.0f, 1.0f) * 100.0f);
            status += L"  " + std::to_wstring(percent) + L"%";
        }
        r.drawText(status, {row.left + 16.0f, row.top + 34.0f, textRight, row.top + 52.0f}, 11.5f,
                   s.theme.accent);
        if (!item.detail.empty())
            r.drawText(item.detail, {row.left + 16.0f, row.top + 52.0f, textRight, row.top + 64.0f}, 10.5f,
                       s.theme.fgTertiary);

        const Rect progress{row.left + 16.0f, row.bottom - 5.0f, textRight, row.bottom - 3.0f};
        r.fillRect(progress, s.theme.hairlineDefault, 1.5f);
        const float progressRight = progress.left + progress.width() * std::clamp(item.progress, 0.0f, 1.0f);
        if (progressRight > progress.left)
            r.fillRect({progress.left, progress.top, progressRight, progress.bottom}, s.theme.accent, 1.5f);

        if (hasAction) {
            const Rect action = downloadActionRect(row);
            r.fillRect(action, s.theme.bgElevated, 7.0f);
            r.drawText(item.canCancel ? L"Cancel" : L"Play",
                       {action.left, action.top + 7.0f, action.right, action.bottom - 6.0f}, 11.5f,
                       s.theme.fgSecondary, TextAlign::Center, true);
        }
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Downloads);
}

void paintPlayerBar(ot::gfx::Renderer& r, const ShellState& s) {
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();
    const float top = h - kPlayerHeight;
    const float centerX = playerBarCenterX(s);
    const Color barTop = s.theme.light ? mixColor(s.theme.bgRaised, s.theme.bgOverlay, 0.55f)
                                       : mixColor(s.theme.bgRaised, s.theme.bgBase, 0.35f);
    const Color barBottom = s.theme.light ? s.theme.bgSunken : s.theme.bgSunken;
    r.fillVerticalGradient({0.0f, top, w, h}, barTop, barBottom);
    r.fillRect({0.0f, top, w, top + 1.0f}, s.theme.surfaceTopHighlight);

    if (s.playbackActive || s.playbackConnecting) {
        const Rect trackBox = playerBarTrackRect(s);
        const Rect coverRect{20.0f, top + 16.0f, 76.0f, top + 72.0f};
        r.fillElevationShadow(coverRect, 8.0f, s.theme.surfaceShadow, 6.0f, 2.0f);
        paintCoverArt(r, s, coverRect, s.nowPlayingCoverSource, 8.0f);
        const std::wstring playerTitle = s.playbackConnecting
            ? (s.playbackIsRadio ? L"Connecting to radio\u2026"
                                 : (s.nowPlayingTitle.empty() ? L"Loading track\u2026" : s.nowPlayingTitle))
            : (s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle);
        const std::wstring playerArtist = s.playbackConnecting
            ? (s.playbackIsRadio ? s.nowPlayingTitle
                                 : (s.nowPlayingArtist.empty() ? L"Loading stream\u2026" : s.nowPlayingArtist))
            : s.nowPlayingArtist;
        const float textRight = (std::max)(96.0f, trackBox.right - 2.0f);
        r.drawText(playerTitle, {90.0f, top + 20.0f, textRight, top + 43.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(playerArtist, {90.0f, top + 44.0f, textRight, top + 64.0f}, 12.0f, s.theme.fgSecondary);
        paintLikeButton(r, s, playerBarLikeRect(s), true);
    }

    const auto paintPlayerControl = [&](const Rect& bounds, ShellIcon icon, bool active = false) {
        paintHoverFill(r, s, bounds, s.theme.bgElevated, 1.0f, 17.0f);
        paintPressFill(r, s, bounds, 17.0f);
        const float hover = pointerHoverOpacity(s, bounds);
        const Color color = active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover);
        paintIcon(r, icon, bounds, color, 1.5f, 16.0f);
    };
    paintPlayerControl(playerBarShuffleRect(s), ShellIcon::Shuffle, s.queueShuffle);
    paintPlayerControl(playerBarPreviousRect(s), ShellIcon::Previous);
    paintPlayerControl(playerBarNextRect(s), ShellIcon::Next);
    paintPlayerControl(playerBarRepeatRect(s),
                       s.queueRepeat == "One" ? ShellIcon::RepeatOne : ShellIcon::Repeat,
                       s.queueRepeat != "Off");

    const Rect playBounds = playerBarToggleRect(s);
    const float playHover = pointerHoverOpacity(s, playBounds);
    const float playCy = top + 33.0f;
    if (playHover > 0.001f) {
        r.fillCircle(centerX, playCy, 21.5f, s.theme.accent.withAlpha(0.12f * playHover));
    }
    if (s.playbackConnecting) {
        r.strokeCircle(centerX, playCy, 21.25f, s.theme.accent, 1.5f);
    } else {
        r.strokeCircle(centerX, playCy, 21.25f, mixColor(s.theme.fgPrimary, s.theme.accent, playHover), 1.5f);
    }
    paintIcon(r, s.playbackPlaying ? ShellIcon::Pause : ShellIcon::Play, playBounds, s.theme.fgPrimary, 1.6f, 16.0f);

    const Rect seek = playerBarSeekRect(s);
    if (s.playbackIsRadio) {
        r.drawText(L"LIVE", {seek.left - 46.0f, top + 60.0f, seek.left - 10.0f, top + 78.0f},
                   10.5f, s.theme.accent, TextAlign::Right, true, false, TextFont::Monospace);
        r.drawText(L"RADIO", {seek.right + 10.0f, top + 60.0f, seek.right + 48.0f, top + 78.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        r.fillRect({seek.left, (seek.top + seek.bottom) * 0.5f - 1.0f, seek.right,
                    (seek.top + seek.bottom) * 0.5f + 1.0f}, s.theme.hairlineDefault, 2.0f);
        const float liveX = seek.left + 4.0f + std::fmod(static_cast<float>(s.animationTimeMs) * 0.08f,
                                                        (std::max)(1.0f, seek.width() - 8.0f));
        r.fillCircle(liveX, (seek.top + seek.bottom) * 0.5f, 3.0f,
                     s.theme.accent.withAlpha(s.reduceMotion ? 0.85f
                                                             : 0.60f + 0.35f * std::sin(
                                                                   static_cast<float>(s.animationTimeMs) * 0.004f)));
    } else {
        r.drawText(formatPlaybackTime(s.playbackPositionMs),
                   {seek.left - 50.0f, top + 60.0f, seek.left - 10.0f, top + 78.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
        r.drawText(s.playbackDurationMs > 0 ? formatPlaybackTime(s.playbackDurationMs) : L"00:00",
                   {seek.right + 10.0f, top + 60.0f, seek.right + 50.0f, top + 78.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
        paintWaveSeekBar(r, s, seek, true);
    }

    const auto paintTool = [&](const Rect& bounds, ShellIcon icon, bool active = false, float iconDip = 15.0f) {
        if (active) {
            r.fillRect(bounds, s.theme.accent.withAlpha(0.14f), 14.0f);
            paintPressFill(r, s, bounds, 14.0f);
        } else {
            paintHoverFill(r, s, bounds, s.theme.bgElevated, 1.0f, 14.0f);
        }
        const float hover = pointerHoverOpacity(s, bounds);
        const Color color = active ? s.theme.accent : mixColor(s.theme.fgSecondary, s.theme.fgPrimary, hover);
        paintIcon(r, icon, bounds, color, 1.45f, iconDip);
    };
    paintTool(playerBarSocialRect(s), ShellIcon::Social, s.route == Route::Social || s.jamActive);
    paintTool(playerBarCastRect(s), ShellIcon::Cast, s.castConnected || s.castPickerOpen);
    if (playerBarVideoVisible(s)) paintTool(playerBarVideoRect(s), ShellIcon::Video, s.videoModeActive);
    paintTool(playerBarLyricsRect(s), ShellIcon::Lyrics, s.lyricsFullscreenOpen);
    const Rect queueBtn = playerBarQueueRect(s);
    paintTool(queueBtn, ShellIcon::Queue, s.queueDrawerOpen);
    if (!s.queueRows.empty()) {
        const std::wstring countLabel =
            s.queueRows.size() > 99 ? L"99+" : std::to_wstring(s.queueRows.size());
        const float badgeW = countLabel.size() >= 3 ? 20.0f : (countLabel.size() == 2 ? 16.0f : 13.0f);
        const Rect badge{queueBtn.right - badgeW + 2.0f, queueBtn.top - 1.0f, queueBtn.right + 2.0f, queueBtn.top + 11.0f};
        r.fillRect(badge, s.theme.accent, 5.5f);
        r.drawText(countLabel, badge, 7.5f, s.theme.onAccent, TextAlign::Center, true, false, TextFont::Monospace);
    }
    paintTool(playerBarVisualizerRect(s), ShellIcon::Visualizer, s.route == Route::NowPlaying);

    const Rect volume = playerBarVolumeRect(s);
    recordHoverTarget(volume);
    const Rect volumeIcon{volume.left, volume.top + 2.0f, volume.left + 28.0f, volume.bottom - 2.0f};
    const ShellIcon volIcon = s.volumePercent <= 0 ? ShellIcon::VolumeMute
                            : s.volumePercent < 34 ? ShellIcon::VolumeLow
                            : s.volumePercent < 67 ? ShellIcon::VolumeMid
                                                   : ShellIcon::Volume;
    paintHoverFill(r, s, volumeIcon, s.theme.bgElevated, 1.0f, 14.0f);
    paintIcon(r, volIcon, volumeIcon, s.volumePercent == 0 ? s.theme.fgTertiary : s.theme.fgPrimary, 1.4f, 15.0f);
    const float sliderLeft = volume.left + 30.0f;
    const float sliderRight = volume.left + 108.0f;
    const float sliderY = top + 44.0f;
    const bool volHovered = volume.contains(s.pointerX, s.pointerY) || s.volumeDragging;
    r.fillRect({sliderLeft, sliderY - 1.5f, sliderRight, sliderY + 1.5f}, s.theme.hairlineDefault, 1.5f);
    const float volumeRatio = std::clamp(static_cast<float>(s.volumePercent) / 100.0f, 0.0f, 1.0f);
    const float thumbX = sliderLeft + (sliderRight - sliderLeft) * volumeRatio;
    r.fillRect({sliderLeft, sliderY - 1.5f, thumbX, sliderY + 1.5f},
               volHovered ? s.theme.accent : s.theme.fgSecondary, 1.5f);
    r.fillCircle(thumbX, sliderY, volHovered ? 4.5f : 3.5f, s.theme.fgPrimary);
    r.drawText(std::to_wstring(s.volumePercent) + L"%",
               {sliderRight + 4.0f, top + 35.0f, volume.right, top + 53.0f}, 10.5f,
               volHovered ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Right, false, false,
               TextFont::Monospace);

    paintTool(playerBarMiniPlayerRect(s), ShellIcon::MiniPlayer);
    paintTool(playerBarExpandRect(s), ShellIcon::Maximize, s.route == Route::NowPlaying, 14.0f);
}

void paintQueueDrawer(ot::gfx::Renderer& r, const ShellState& s) {
    const Rect panel = queueDrawerPanelRect(s);
    paintElevatedPanel(r, s, panel, 14.0f);

    r.drawText(L"Queues", {panel.left + 16.0f, panel.top + 14.0f, panel.right - 90.0f, panel.top + 42.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect closeBtn = queueDrawerCloseRect(panel);
    paintControlSurface(r, s, closeBtn, 7.0f, false, false, false);
    paintButtonLabel(r, L"Close", closeBtn, 10.5f, s.theme.fgSecondary, true);

    const std::size_t tabCount = (std::min<std::size_t>)(3, s.queueNames.size());
    for (std::size_t q = 0; q < tabCount; ++q) {
        const Rect tab = queueDrawerTabRect(panel, q);
        const bool active = static_cast<int>(q) == s.activeQueueIndex;
        paintControlSurface(r, s, tab, 7.0f, active, false, false);
        const std::string& raw = s.queueNames[q];
        const std::wstring wide(raw.begin(), raw.end());
        paintButtonLabel(r, wide, tab, 10.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }
    const Rect addQ = queueDrawerAddButtonRect(panel);
    paintControlSurface(r, s, addQ, 7.0f, false, false, false);
    paintButtonLabel(r, L"+ Queue", addQ, 10.5f, s.theme.accent, true);

    const Rect smartBtn = queueDrawerSmartOrderRect(panel);
    paintControlSurface(r, s, smartBtn, 7.0f, false, false, false);
    paintButtonLabel(r, L"Smart Order", smartBtn, 10.5f, s.theme.fgPrimary, true);
    const float arcLeft = panel.left + 248.0f;
    const float arcRight = panel.right - 18.0f;
    if (arcRight > arcLeft + 24.0f) {
        r.drawText(L"ENERGY ARC", {arcLeft, panel.top + 84.0f, arcRight, panel.top + 99.0f},
                   8.5f, s.theme.fgTertiary, TextAlign::Center, true, false, TextFont::Monospace);
        constexpr int kArcDots = 7;
        for (int i = 0; i < kArcDots; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kArcDots - 1);
            constexpr float kHalfPi = 1.57079632679f;
            const float energy = t <= 0.62f
                ? 0.15f + 0.85f * std::sin((t / 0.62f) * kHalfPi)
                : 1.0f - 0.50f * std::sin(((t - 0.62f) / 0.38f) * kHalfPi);
            const float x = arcLeft + (arcRight - arcLeft) * t;
            const float y = panel.top + 111.0f - energy * 11.0f;
            r.fillCircle(x, y, 2.3f, s.theme.accent.withAlpha(0.55f + energy * 0.45f));
        }
    }

    const Rect clearBtn = queueDrawerClearRect(panel);
    paintControlSurface(r, s, clearBtn, 7.0f, false, false, false);
    paintButtonLabel(r, L"Clear", clearBtn, 10.5f, s.theme.fgSecondary, false);

    if (s.queueRows.empty()) {
        r.drawText(L"Queue is empty. Add songs from Search, Liked Songs, or Downloads.",
                   {panel.left + 16.0f, panel.top + 136.0f, panel.right - 16.0f, panel.top + 188.0f},
                   12.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
        return;
    }

    const VisibleRows range = visibleRows(s, ScrollSurface::Queue);
    const float offset = s.scrolls[scrollIndex(ScrollSurface::Queue)].offset;
    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Queue);
    r.pushClip(metrics.viewport);
    for (int i = range.first; i < range.first + range.count; ++i) {
        const auto& rowItem = s.queueRows[static_cast<std::size_t>(i)];
        const Rect row = queueDrawerRowRect(panel, i, offset);
        paintRowSurface(r, s, row, 8.0f, rowItem.current, true);
        paintCoverArt(r, s, {row.left + 8.0f, row.top + 8.0f, row.left + 44.0f, row.top + 44.0f},
                      rowItem.coverSource, 6.0f);

        const float controlsLeft = row.right - 108.0f;
        r.drawText(rowItem.title, {row.left + 52.0f, row.top + 7.0f, controlsLeft - 4.0f, row.top + 27.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, rowItem.current);
        std::wstring meta = rowItem.artist;
        meta += rowItem.isLocal() ? L"  [LOCAL]" : L"  [STREAM]";
        r.drawText(meta, {row.left + 52.0f, row.top + 28.0f, controlsLeft - 4.0f, row.bottom - 6.0f},
                   10.0f, rowItem.isLocal() ? s.theme.fgTertiary : s.theme.accent);

        const Rect up = queueDrawerRowUpRect(row);
        const Rect down = queueDrawerRowDownRect(row);
        const Rect rem = queueDrawerRowRemoveRect(row);
        r.fillRect(up, s.theme.bgElevated, 5.0f);
        r.drawText(L"\u2191", up, 11.0f, s.theme.fgSecondary, TextAlign::Center, true);
        r.fillRect(down, s.theme.bgElevated, 5.0f);
        r.drawText(L"\u2193", down, 11.0f, s.theme.fgSecondary, TextAlign::Center, true);
        r.fillRect(rem, s.theme.bgElevated, 5.0f);
        r.drawText(L"\u00D7", rem, 11.0f, s.theme.fgTertiary, TextAlign::Center, true);
    }
    r.popClip();
    paintScrollBar(r, s, ScrollSurface::Queue);
}

void paintToastHost(ot::gfx::Renderer& r, const ShellState& s) {
    const float width = static_cast<float>(r.width()) / r.dpiScale();
    const float height = static_cast<float>(r.height()) / r.dpiScale();
    const std::size_t count = (std::min<std::size_t>)(3, s.toasts.size());
    constexpr float kToastWidth = 360.0f;
    constexpr float kToastHeight = 58.0f;
    constexpr float kToastGap = 10.0f;
    const float right = width - 24.0f;
    const float bottom = height - kPlayerHeight - 18.0f;

    for (std::size_t visible = 0; visible < count; ++visible) {
        const ToastState& toast = s.toasts[s.toasts.size() - 1 - visible];
        const float top = bottom - kToastHeight - static_cast<float>(visible) * (kToastHeight + kToastGap);
        const Rect card{right - kToastWidth, top, right, top + kToastHeight};
        const Color accent = toast.kind == ToastKind::Error
                                 ? s.theme.statusError
                                 : toast.kind == ToastKind::Success ? s.theme.statusSuccess
                                                                    : s.theme.accent;
        paintElevatedPanel(r, s, card, 10.0f);
        r.fillRect({card.left + 1.0f, card.top + 11.0f, card.left + 4.0f, card.bottom - 11.0f}, accent, 1.5f);
        r.drawText(toast.message, {card.left + 16.0f, card.top + 13.0f, card.right - 14.0f, card.bottom - 10.0f},
                   12.5f, s.theme.fgPrimary, TextAlign::Left, true, true);
    }
}

void paintKeyboardFocusRing(ot::gfx::Renderer& r, const ShellState& s) {
    if (!s.keyboardFocusActive || s.commandPaletteOpen) return;
    const auto targets = keyboardFocusTargets(s);
    if (s.keyboardFocusIndex < 0 || s.keyboardFocusIndex >= static_cast<int>(targets.size())) return;
    const FocusTarget& target = targets[static_cast<std::size_t>(s.keyboardFocusIndex)];
    ScrollSurface surface = ScrollSurface::Count;
    switch (target.kind) {
        case FocusTargetKind::SearchResult: surface = ScrollSurface::Search; break;
        case FocusTargetKind::NewReleaseCard: surface = ScrollSurface::NewReleases; break;
        case FocusTargetKind::AlbumTrack: surface = ScrollSurface::Album; break;
        case FocusTargetKind::LibraryTrack: surface = ScrollSurface::Library; break;
        case FocusTargetKind::LikedTrack: surface = ScrollSurface::LikedSongs; break;
        case FocusTargetKind::DownloadAction: surface = ScrollSurface::Downloads; break;
        default:
            if (s.route == Route::Settings && target.scrollable) surface = ScrollSurface::Settings;
            break;
    }
    if (surface != ScrollSurface::Count) r.pushClip(scrollMetrics(s, surface).viewport);
    const Rect bounds = target.bounds;
    const Rect ring{bounds.left - 2.0f, bounds.top - 2.0f, bounds.right + 2.0f, bounds.bottom + 2.0f};
    r.strokeRect(ring, s.theme.accent, 2.0f, 10.0f);
    if (surface != ScrollSurface::Count) r.popClip();
}

} // namespace

bool isTrackSnoozed(const ShellState& state, std::string_view trackId) {
    if (trackId.empty()) return false;
    return std::find(state.snoozedTrackIds.begin(), state.snoozedTrackIds.end(), trackId) !=
           state.snoozedTrackIds.end();
}

bool isSupportCardVisible(const ShellState& state) {
    if (state.supportCardHiddenAt <= 0) return true;
    if (state.nowUnixSeconds <= 0 || state.nowUnixSeconds < state.supportCardHiddenAt) return false;
    return (state.nowUnixSeconds - state.supportCardHiddenAt) >= 30LL * 86'400LL;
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
                const std::wstring& ak = state.keyNotation == "musical" ? a.musicalKey : a.camelotKey;
                const std::wstring& bk = state.keyNotation == "musical" ? b.musicalKey : b.camelotKey;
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
        if (std::abs(scroll.targetOffset - scroll.offset) > 0.25f || std::abs(scroll.velocity) > 0.5f) return true;
    }
    return false;
}

bool advanceScrollAnimations(ShellState& state, float deltaSeconds) {
    const float dt = std::clamp(deltaSeconds, 0.0f, 0.05f);
    if (dt <= 0.0f) return false;
    constexpr float kSpring = 260.0f;
    constexpr float kDamping = 28.0f;
    bool changed = false;
    for (std::size_t i = 0; i < static_cast<std::size_t>(ScrollSurface::Count); ++i) {
        const auto surface = static_cast<ScrollSurface>(i);
        const ScrollMetrics metrics = scrollMetrics(state, surface);
        auto& scroll = state.scrolls[i];
        scroll.targetOffset = std::clamp(scroll.targetOffset, 0.0f, metrics.maxOffset);
        const float previous = scroll.offset;
        scroll.offset = std::clamp(scroll.offset, 0.0f, metrics.maxOffset);
        if (state.scrollThumbDragging && state.scrollDragSurface == surface) {
            scroll.targetOffset = scroll.offset;
            scroll.velocity = 0.0f;
            changed = changed || std::abs(previous - scroll.offset) > 0.01f;
            continue;
        }
        if (state.reduceMotion) {
            scroll.offset = scroll.targetOffset;
            scroll.velocity = 0.0f;
            changed = changed || std::abs(previous - scroll.offset) > 0.01f;
            continue;
        }
        const float error = scroll.targetOffset - scroll.offset;
        if (std::abs(error) < 0.25f && std::abs(scroll.velocity) < 0.5f) {
            scroll.offset = scroll.targetOffset;
            scroll.velocity = 0.0f;
        } else {
            const float acceleration = kSpring * error - kDamping * scroll.velocity;
            scroll.velocity += acceleration * dt;
            scroll.offset += scroll.velocity * dt;
            if (scroll.offset < 0.0f || scroll.offset > metrics.maxOffset) {
                scroll.offset = std::clamp(scroll.offset, 0.0f, metrics.maxOffset);
                if ((scroll.offset == 0.0f && scroll.velocity < 0.0f) ||
                    (scroll.offset == metrics.maxOffset && scroll.velocity > 0.0f)) scroll.velocity = 0.0f;
            }
            if (std::abs(scroll.targetOffset - scroll.offset) < 0.25f && std::abs(scroll.velocity) < 0.5f) {
                scroll.offset = scroll.targetOffset;
                scroll.velocity = 0.0f;
            }
        }
        changed = changed || std::abs(previous - scroll.offset) > 0.01f;
    }
    return changed;
}

std::array<CoverBackdropPoint, 48> coverBackdropPoints(const ot::gfx::Rect& bounds, uint64_t timeMs) {
    std::array<CoverBackdropPoint, 48> points{};
    constexpr float kTau = 6.28318530718f;
    constexpr float kPeriodMs = 12'000.0f;
    const float phase = static_cast<float>(timeMs % 12'000u) / kPeriodMs * kTau;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const float angle = kTau * static_cast<float>(i) / static_cast<float>(points.size()) + phase;
        const float x = 0.5f + 0.46f * std::sin(angle);
        const float y = 0.5f + 0.42f * std::sin(angle * 2.0f + 0.38f);
        const float radiusPhase = 0.5f + 0.5f * std::sin(angle * 3.0f + phase);
        const float opacityPhase = 0.5f + 0.5f * std::cos(angle + phase);
        points[i] = {bounds.left + x * bounds.width(), bounds.top + y * bounds.height(),
                     15.0f + 15.0f * radiusPhase, 0.012f + 0.012f * opacityPhase};
    }
    return points;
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
            if (value == "track-az") result.sort = LibrarySortMode::Track;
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
    float target = -1.0f;
    if (card == "proxy" || card == "connections") target = settingsProxyTestTop(state) - 530.0f;
    else if (card == "podcasts") target = settingsAfterProxyTop(state) - 138.0f;
    else if (card == "sync" || card == "offline") target = settingsAfterProxyTop(state) + 86.0f;
    else if (card == "notifications" || card == "catalog") target = settingsAfterProxyTop(state) + 178.0f;
    else if (card == "remote") target = settingsAfterProxyTop(state) + 276.0f;
    else if (card == "filters" || card == "ai") target = settingsAfterProxyTop(state) + 276.0f;
    else if (card == "video") target = settingsAfterProxyTop(state) + 792.0f;
    else if (card == "lyrics" || card == "lyrics-settings" || card == "lyrics-panel")
        target = settingsAfterProxyTop(state) + 1120.0f;
    else if (card == "remote-server" || card == "remote-pairing" || card == "remote-qr" || card == "phone-remote")
        target = settingsAfterProxyTop(state) + 1530.0f;
    else return false;

    state.route = Route::Settings;
    setScrollOffset(state, ScrollSurface::Settings, target);
    return true;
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
        case Route::Social: return "social";
        default: return "home";
    }
}

void pushToast(ShellState& state, ToastKind kind, std::wstring message, int64_t nowMs, int64_t durationMs) {
    if (message.empty()) return;
    expireToasts(state, nowMs);
    while (state.toasts.size() >= 3) state.toasts.erase(state.toasts.begin());
    const int64_t safeDuration = std::clamp<int64_t>(durationMs, 100, 60'000);
    state.toasts.push_back({state.nextToastId++, kind, std::move(message), nowMs, nowMs + safeDuration});
}

bool expireToasts(ShellState& state, int64_t nowMs) {
    const auto previousSize = state.toasts.size();
    std::erase_if(state.toasts, [nowMs](const ToastState& toast) { return toast.expiresAtMs <= nowMs; });
    return state.toasts.size() != previousSize;
}

float searchShimmerPhase(uint64_t timeMs) {
    constexpr uint64_t kSweepPeriodMs = 1'500;
    return static_cast<float>(timeMs % kSweepPeriodMs) / static_cast<float>(kSweepPeriodMs);
}

bool advanceHeartPop(ShellState& state) {
    if (state.reduceMotion) {
        const bool changed = state.heartPopTick > 0;
        state.heartPopTick = 0;
        return changed;
    }
    if (state.heartPopTick <= 0) return false;
    --state.heartPopTick;
    return true;
}

void markRouteBackNavigation(ShellState& state) {
    state.routeTransitionDirection = -1;
    state.routeTransitionDirectionExplicit = true;
}

bool handleInput(ShellState& state, const ShellInput& input) {
    bool pointerStateChanged = false;
    if (input.kind == ShellInputKind::PointerMove) {
        if (g_hoverTracker.hasFrame) {
            const uint64_t prevSig = state.pointerInside ? hoverHitSignature(state.pointerX, state.pointerY) : 0;
            const uint64_t nextSig = hoverHitSignature(input.x, input.y);
            pointerStateChanged = prevSig != nextSig;
        } else {
            pointerStateChanged = !state.pointerInside || state.pointerX != input.x || state.pointerY != input.y;
        }
        state.pointerInside = true;
        state.pointerX = input.x;
        state.pointerY = input.y;
    } else if (input.kind == ShellInputKind::PointerLeave) {
        if (g_hoverTracker.hasFrame) {
            pointerStateChanged = state.pointerInside && hoverHitSignature(state.pointerX, state.pointerY) != 0;
        } else {
            pointerStateChanged = state.pointerInside;
        }
        state.pointerInside = false;
    }
    if (pointerStateChanged && !state.reduceMotion)
        state.pointerHoverAnimationUntilMs = state.animationTimeMs + kHoverAnimationDurationMs;
    if (input.kind == ShellInputKind::PointerDown) {
        state.pointerPressActive = true;
        state.pointerPressX = input.x;
        state.pointerPressY = input.y;
        state.pointerPressRoute = state.route;
        state.pointerPressReleasedAtMs = 0;
        state.pointerPressAnimationUntilMs = 0;
    } else if (input.kind == ShellInputKind::PointerUp && state.pointerPressActive) {
        state.pointerPressActive = false;
        state.pointerPressReleasedAtMs = state.animationTimeMs;
        state.pointerPressAnimationUntilMs = state.reduceMotion ? 0 : state.animationTimeMs + 140;
    }
    if (input.kind == ShellInputKind::Key) {
        if (state.route == Route::LocalFiles && state.localFilesFilterFocused && input.key == ShellKey::Escape) {
            state.localFilesFilterFocused = false;
            return true;
        }
        if (state.route == Route::StationMix && input.key == ShellKey::Escape) {
            if (!state.stationMixSearchResults.empty()) {
                state.stationMixSearchResults.clear();
                state.stationMixStatus.clear();
                return true;
            }
            if (state.stationMixNameFocused || state.stationMixArtistFocused || state.stationMixTagsFocused ||
                state.stationMixEraFromFocused || state.stationMixEraToFocused) {
                state.stationMixNameFocused = false;
                state.stationMixArtistFocused = false;
                state.stationMixTagsFocused = false;
                state.stationMixEraFromFocused = false;
                state.stationMixEraToFocused = false;
                return true;
            }
        }
        if (state.route == Route::Radio && input.key == ShellKey::Escape) {
            if (state.radioCustomDialogOpen) {
                state.radioCustomDialogOpen = false;
                state.radioCustomNameFocused = false;
                state.radioCustomUrlFocused = false;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (state.radioSearchFocused) {
                state.radioSearchFocused = false;
                return true;
            }
        }
        if (state.route == Route::Radio && state.radioCustomDialogOpen && input.key == ShellKey::Tab) {
            const bool focusName = !state.radioCustomNameFocused;
            state.radioCustomNameFocused = focusName;
            state.radioCustomUrlFocused = !focusName;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            return true;
        }
        if (state.route == Route::Radio && input.key == ShellKey::Enter) {
            if (state.radioSearchFocused) {
                state.radioSearchFocused = false;
                if (!state.radioLoading) {
                    state.radioSearchOffset = 0;
                    state.scrolls[scrollIndex(ScrollSurface::Radio)] = {};
                    state.requestRadioSearch = true;
                }
                return true;
            }
            if (state.radioCustomNameFocused) {
                state.radioCustomNameFocused = false;
                state.radioCustomUrlFocused = true;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (state.radioCustomUrlFocused) {
                state.radioCustomUrlFocused = false;
                if (!state.radioLoading) state.requestRadioSaveCustomStation = true;
                return true;
            }
        }
        if (state.commandPaletteOpen) {
            if (input.key == ShellKey::Search || input.key == ShellKey::Escape) {
                state.commandPaletteOpen = false;
                state.commandPaletteQuery.clear();
                state.commandPaletteSelection = 0;
                state.commandPaletteFocus = CommandPaletteFocus::Query;
                return true;
            }
            if (input.key == ShellKey::Tab) {
                const auto options = commandPaletteOptions(state);
                if (options.empty()) {
                    state.commandPaletteFocus = CommandPaletteFocus::Query;
                    state.commandPaletteSelection = 0;
                    return true;
                }
                const int last = static_cast<int>(options.size()) - 1;
                if (state.commandPaletteFocus == CommandPaletteFocus::Query) {
                    state.commandPaletteFocus = CommandPaletteFocus::Results;
                    state.commandPaletteSelection = input.shiftPressed ? last : 0;
                } else if (input.shiftPressed) {
                    if (state.commandPaletteSelection > 0) --state.commandPaletteSelection;
                    else state.commandPaletteFocus = CommandPaletteFocus::Query;
                } else if (state.commandPaletteSelection < last) {
                    ++state.commandPaletteSelection;
                } else {
                    state.commandPaletteFocus = CommandPaletteFocus::Query;
                }
                return true;
            }
            if (input.key == ShellKey::Up || input.key == ShellKey::Down) {
                const auto options = commandPaletteOptions(state);
                if (!options.empty()) {
                    const int count = static_cast<int>(options.size());
                    state.commandPaletteFocus = CommandPaletteFocus::Results;
                    if (input.key == ShellKey::Up)
                        state.commandPaletteSelection = (state.commandPaletteSelection + count - 1) % count;
                    else
                        state.commandPaletteSelection = (state.commandPaletteSelection + 1) % count;
                } else {
                    state.commandPaletteFocus = CommandPaletteFocus::Query;
                }
                return true;
            }
            if (input.key == ShellKey::Enter) {
                const auto options = commandPaletteOptions(state);
                if (input.shiftPressed) {
                    const auto video = std::find_if(options.begin(), options.end(), [](const auto& entry) {
                        return entry.kind == CommandPaletteEntryKind::Video;
                    });
                    if (video != options.end()) {
                        choosePaletteEntry(state, *video);
                        return true;
                    }
                }
                if (!options.empty()) {
                    const size_t selected = static_cast<size_t>(std::clamp(
                        state.commandPaletteSelection, 0, static_cast<int>(options.size()) - 1));
                    choosePaletteEntry(state, options[selected]);
                }
                return true;
            }
            return false;
        }
        if (state.route == Route::Library && state.listenBrainzUsernameFocused) {
            if (input.key == ShellKey::Enter) {
                state.listenBrainzUsernameFocused = false;
                if (!state.analyticsImportBusy) state.requestImportListenBrainzUsername = true;
                return true;
            }
            if (input.key == ShellKey::Escape) {
                state.listenBrainzUsernameFocused = false;
                return true;
            }
        }
        if (state.route == Route::SmartLists && state.smartListValueFocused && input.key == ShellKey::Enter) {
            state.requestSmartListAddRule = true;
            state.smartListValueFocused = false;
            return true;
        }
        if (state.route == Route::StationMix && state.stationMixNameFocused && input.key == ShellKey::Enter) {
            state.stationMixNameFocused = false;
            state.stationMixArtistFocused = true;
            return true;
        }
        if (state.route == Route::StationMix && state.stationMixArtistFocused && input.key == ShellKey::Enter) {
            state.stationMixArtistFocused = false;
            state.requestStationMixSearch = true;
            return true;
        }
        if (state.route == Route::StationMix && state.stationMixTagsFocused && input.key == ShellKey::Enter) {
            state.stationMixTagsFocused = false;
            state.requestStationMixGenerate = true;
            return true;
        }
        if (state.route == Route::StationMix && state.stationMixEraFromFocused && input.key == ShellKey::Enter) {
            state.stationMixEraFromFocused = false;
            state.stationMixEraToFocused = true;
            return true;
        }
        if (state.route == Route::StationMix && state.stationMixEraToFocused && input.key == ShellKey::Enter) {
            state.stationMixEraToFocused = false;
            state.requestStationMixGenerate = true;
            return true;
        }
        if (state.route == Route::Stats && !state.keyboardFocusActive &&
            (input.key == ShellKey::Left || input.key == ShellKey::Right)) {
            state.listeningStatsRange = std::clamp(
                state.listeningStatsRange + (input.key == ShellKey::Right ? 1 : -1), 0, 2);
            return true;
        }
        if (state.route == Route::YearReview && !state.keyboardFocusActive &&
            (input.key == ShellKey::Left || input.key == ShellKey::Right)) {
            if (!state.yearReviewSlides.empty()) {
                const int last = static_cast<int>(state.yearReviewSlides.size()) - 1;
                state.yearReviewSlide = std::clamp(state.yearReviewSlide + (input.key == ShellKey::Right ? 1 : -1),
                                                   0, last);
                state.yearReviewSlideStartedAtMs = state.animationTimeMs;
            }
            return true;
        }
        if (state.route == Route::Playlists) {
            if (input.key == ShellKey::Tab && state.playlistImportUrlFocused && state.selectedPlaylistId.empty()) {
                state.playlistImportUrlFocused = false;
                const auto targets = keyboardFocusTargets(state);
                const auto found = std::find_if(targets.begin(), targets.end(), [](const FocusTarget& target) {
                    return target.kind == FocusTargetKind::PlaylistImportInput;
                });
                if (found == targets.end()) return false;
                const int currentIndex = static_cast<int>(found - targets.begin());
                const int nextIndex = (currentIndex +
                    (input.shiftPressed ? static_cast<int>(targets.size()) - 1 : 1)) % static_cast<int>(targets.size());
                applyKeyboardFocus(state, targets, nextIndex);
                return true;
            }
            if (input.key == ShellKey::Enter && state.playlistImportUrlFocused) {
                state.playlistImportUrlFocused = false;
                if (state.playlistImportBusy) return true;
                if (state.playlistImportUrl.empty()) state.playlistStatus = L"Paste a service playlist link first.";
                else state.requestImportPlaylistLink = true;
                return true;
            }
            if (input.key == ShellKey::Escape && state.playlistImportUrlFocused) {
                state.playlistImportUrlFocused = false;
                return true;
            }
            if (input.key == ShellKey::Tab && (state.playlistNameFocused || state.playlistDescriptionFocused)) {
                const auto targets = keyboardFocusTargets(state);
                const FocusTargetKind current = state.playlistNameFocused ? FocusTargetKind::PlaylistNameInput
                                                                          : FocusTargetKind::PlaylistDescriptionInput;
                const auto found = std::find_if(targets.begin(), targets.end(), [current](const FocusTarget& target) {
                    return target.kind == current;
                });
                if (found == targets.end()) return false;
                const int currentIndex = static_cast<int>(found - targets.begin());
                const int nextIndex = (currentIndex + (input.shiftPressed ? static_cast<int>(targets.size()) - 1 : 1)) %
                                      static_cast<int>(targets.size());
                applyKeyboardFocus(state, targets, nextIndex);
                return true;
            }
            if (input.key == ShellKey::Enter && state.playlistNameFocused) {
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = true;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (input.key == ShellKey::Enter && state.playlistDescriptionFocused) {
                state.playlistDescriptionFocused = false;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                state.requestSavePlaylistDetails = true;
                return true;
            }
            if (input.key == ShellKey::Escape && (state.playlistNameFocused || state.playlistDescriptionFocused)) {
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = false;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (input.key == ShellKey::Escape && !state.selectedPlaylistId.empty()) {
                state.selectedPlaylistId.clear();
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = false;
                state.scrolls[scrollIndex(ScrollSurface::Playlists)] = {};
                return true;
            }
            if (input.key == ShellKey::Undo && input.controlPressed && state.playlistUndoAvailable &&
                !state.selectedPlaylistId.empty()) {
                state.requestUndoPlaylistEdit = true;
                return true;
            }
        }
        if (input.key == ShellKey::Like && input.controlPressed && input.shiftPressed) {
            state.lyricsFullscreenOpen = !state.lyricsFullscreenOpen;
            state.lyricsFullscreenScrollOffset = 0;
            state.requestToggleLyricsFullscreen = true;
            return true;
        }
        if (input.key == ShellKey::Like && input.controlPressed && state.playbackActive) {
            state.requestToggleLike = true;
            state.requestLikeFromPlayerBar = state.route != Route::NowPlaying;
            return true;
        }
        if (state.route == Route::SyncStudio && input.key == ShellKey::Undo && input.controlPressed) {
            if (!state.lyricsEditor.undo()) return false;
            state.lyricsDirty = true;
            state.lyricsStatus = L"Undid the last lyric edit. Save to update the local sidecar.";
            if (!state.lyricsEditor.lines().empty()) {
                state.lyricsSelectedLine = std::min(state.lyricsSelectedLine, state.lyricsEditor.lines().size() - 1);
                state.lyricsTextEntry = state.lyricsEditor.lines()[state.lyricsSelectedLine].text;
            }
            return true;
        }
        if (state.seekFocused) {
            if (input.key == ShellKey::Escape) {
                state.seekFocused = false;
                state.seekFocusedInPlayerBar = false;
                return true;
            }
            if (state.playbackActive && state.playbackDurationMs > 0) {
                int64_t target = state.playbackPositionMs;
                switch (input.key) {
                    case ShellKey::Left: target -= 5'000; break;
                    case ShellKey::Right: target += 5'000; break;
                    case ShellKey::PageUp: target -= 30'000; break;
                    case ShellKey::PageDown: target += 30'000; break;
                    case ShellKey::Home: target = 0; break;
                    case ShellKey::End: target = state.playbackDurationMs; break;
                    default: break;
                }
                if (input.key == ShellKey::Left || input.key == ShellKey::Right ||
                    input.key == ShellKey::PageUp || input.key == ShellKey::PageDown ||
                    input.key == ShellKey::Home || input.key == ShellKey::End) {
                    state.requestSeekMs = std::clamp<int64_t>(target, 0, state.playbackDurationMs);
                    return true;
                }
            }
        }
        if (input.key == ShellKey::Tab) {
            if (state.route == Route::SyncStudio) state.lyricsTextFocused = false;
            state.podcastQueryFocused = false;
            state.jamInviteFocused = false;
            state.blendInviteFocused = false;
            state.seekFocused = false;
            state.seekFocusedInPlayerBar = false;
            const auto targets = keyboardFocusTargets(state);
            if (targets.empty()) {
                applyKeyboardFocus(state, targets, -1);
                return false;
            }
            const int last = static_cast<int>(targets.size()) - 1;
            int next = input.shiftPressed ? last : 0;
            if (state.keyboardFocusActive) {
                const int current = std::clamp(state.keyboardFocusIndex, 0, last);
                next = (current + (input.shiftPressed ? last : 1)) % static_cast<int>(targets.size());
            }
            applyKeyboardFocus(state, targets, next);
            return true;
        }
        if (state.keyboardFocusActive && input.key == ShellKey::Escape) {
            applyKeyboardFocus(state, {}, -1);
            return true;
        }
        if (state.keyboardFocusActive) {
            const auto targets = keyboardFocusTargets(state);
            if (state.keyboardFocusIndex >= 0 && state.keyboardFocusIndex < static_cast<int>(targets.size())) {
                const FocusTarget target = targets[static_cast<std::size_t>(state.keyboardFocusIndex)];
                const bool positive = input.key == ShellKey::Right || input.key == ShellKey::Up;
                const bool negative = input.key == ShellKey::Left || input.key == ShellKey::Down;
                if (target.kind == FocusTargetKind::SearchInput && input.key == ShellKey::Down) {
                    const auto firstResult = std::find_if(targets.begin(), targets.end(), [](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::SearchResult;
                    });
                    if (firstResult != targets.end()) {
                        applyKeyboardFocus(state, targets, static_cast<int>(firstResult - targets.begin()));
                        return true;
                    }
                }
                if (target.kind == FocusTargetKind::LibraryFilterInput && input.key == ShellKey::Enter) {
                    state.libraryFilterFocused = true;
                    return true;
                }
                if (target.kind == FocusTargetKind::AutoEqSearchInput) {
                    if (input.key == ShellKey::Enter) {
                        state.autoEqSearchFocused = true;
                        state.requestAutoEqSearch = true;
                        return true;
                    }
                    if (input.key == ShellKey::Down) {
                        const auto firstResult = std::find_if(targets.begin(), targets.end(), [](const FocusTarget& item) {
                            return item.kind == FocusTargetKind::AutoEqResult;
                        });
                        if (firstResult != targets.end()) {
                            applyKeyboardFocus(state, targets, static_cast<int>(firstResult - targets.begin()));
                            return true;
                        }
                    }
                }
                if (target.kind == FocusTargetKind::AutoEqResult &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                    const int desired = static_cast<int>(target.index) + (input.key == ShellKey::Up ? -1 : 1);
                    if (input.key == ShellKey::Up && target.index == 0) {
                        const auto query = std::find_if(targets.begin(), targets.end(), [](const FocusTarget& item) {
                            return item.kind == FocusTargetKind::AutoEqSearchInput;
                        });
                        if (query != targets.end())
                            applyKeyboardFocus(state, targets, static_cast<int>(query - targets.begin()));
                        return true;
                    }
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::AutoEqResult && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::SearchResult &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                    const int desired = static_cast<int>(target.index) + (input.key == ShellKey::Up ? -1 : 1);
                    if (input.key == ShellKey::Up && target.index == 0) {
                        const auto query = std::find_if(targets.begin(), targets.end(), [](const FocusTarget& item) {
                            return item.kind == FocusTargetKind::SearchInput;
                        });
                        if (query != targets.end())
                            applyKeyboardFocus(state, targets, static_cast<int>(query - targets.begin()));
                        return true;
                    }
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::SearchResult && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::LyricsLine &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                    const int desired = static_cast<int>(target.index) + (input.key == ShellKey::Up ? -1 : 1);
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::LyricsLine && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::LibraryTrack &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down ||
                     (state.libraryViewMode == LibraryViewMode::Grid &&
                      (input.key == ShellKey::Left || input.key == ShellKey::Right)))) {
                    if (input.key == ShellKey::Up && target.index == 0) {
                        const Rect sortBounds = librarySortButtonRect(shellContentRect(state));
                        const auto sortButton = std::find_if(targets.begin(), targets.end(), [&](const FocusTarget& item) {
                            return item.kind == FocusTargetKind::Button && item.bounds.left == sortBounds.left &&
                                   item.bounds.top == sortBounds.top;
                        });
                        if (sortButton != targets.end())
                            applyKeyboardFocus(state, targets, static_cast<int>(sortButton - targets.begin()));
                        return true;
                    }
                    int delta = input.key == ShellKey::Up ? -1 : 1;
                    if (state.libraryViewMode == LibraryViewMode::Grid) {
                        if (input.key == ShellKey::Up) delta = -3;
                        else if (input.key == ShellKey::Down) delta = 3;
                        else if (input.key == ShellKey::Left) delta = target.index % 3 > 0 ? -1 : 0;
                        else if (input.key == ShellKey::Right)
                            delta = target.index % 3 < 2 && target.index + 1 < state.libraryHistory.size() ? 1 : 0;
                    }
                    const int desired = static_cast<int>(target.index) + delta;
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::LibraryTrack && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if ((target.kind == FocusTargetKind::LocalFileTrack || target.kind == FocusTargetKind::LocalFileFolder) &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                    const int desired = static_cast<int>(target.index) + (input.key == ShellKey::Up ? -1 : 1);
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return (item.kind == FocusTargetKind::LocalFileTrack ||
                                item.kind == FocusTargetKind::LocalFileFolder) &&
                               static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::LocalFileGroup &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down ||
                     input.key == ShellKey::Left || input.key == ShellKey::Right)) {
                    int delta = input.key == ShellKey::Up ? -3 : input.key == ShellKey::Down ? 3 :
                                input.key == ShellKey::Left ? -1 : 1;
                    if (input.key == ShellKey::Left && target.index % 3 == 0) delta = 0;
                    if (input.key == ShellKey::Right && target.index % 3 == 2) delta = 0;
                    const int desired = static_cast<int>(target.index) + delta;
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::LocalFileGroup && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::LikedTrack &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                    const int desired = static_cast<int>(target.index) + (input.key == ShellKey::Up ? -1 : 1);
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::LikedTrack && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::RadioStation &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down ||
                     input.key == ShellKey::Left || input.key == ShellKey::Right)) {
                    const int columns = radioColumnCount(shellContentRect(state));
                    int desired = static_cast<int>(target.index);
                    if (input.key == ShellKey::Left && target.index % static_cast<std::size_t>(columns) > 0) --desired;
                    else if (input.key == ShellKey::Right) ++desired;
                    else if (input.key == ShellKey::Up) desired -= columns;
                    else if (input.key == ShellKey::Down) desired += columns;
                    const auto adjacent = std::find_if(targets.begin(), targets.end(), [desired](const FocusTarget& item) {
                        return item.kind == FocusTargetKind::RadioStation && static_cast<int>(item.index) == desired;
                    });
                    if (adjacent != targets.end())
                        applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                    return true;
                }
                if (target.kind == FocusTargetKind::DownloadAction &&
                    (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                    const FocusTarget* adjacent = nullptr;
                    for (const auto& candidate : targets) {
                        if (candidate.kind != FocusTargetKind::DownloadAction) continue;
                        if (input.key == ShellKey::Up && candidate.index < target.index &&
                            (!adjacent || candidate.index > adjacent->index)) adjacent = &candidate;
                        if (input.key == ShellKey::Down && candidate.index > target.index &&
                            (!adjacent || candidate.index < adjacent->index)) adjacent = &candidate;
                    }
                    if (adjacent) {
                        const auto position = std::find_if(targets.begin(), targets.end(), [&](const FocusTarget& item) {
                            return &item == adjacent;
                        });
                        if (position != targets.end()) applyKeyboardFocus(state, targets, static_cast<int>(position - targets.begin()));
                    }
                    return true;
                }
                if (target.kind == FocusTargetKind::VolumeSlider) {
                    int value = state.volumePercent;
                    if (input.key == ShellKey::Home) value = 0;
                    else if (input.key == ShellKey::End) value = 100;
                    else if (negative) value -= 5;
                    else if (positive) value += 5;
                    else return false;
                    state.volumePercent = std::clamp(value, 0, 100);
                    state.requestAudioSettingsChange = true;
                    return true;
                }
                if (target.kind == FocusTargetKind::EqPreamp || target.kind == FocusTargetKind::EqBand) {
                    if (target.kind == FocusTargetKind::EqBand && !input.shiftPressed &&
                        (input.key == ShellKey::Left || input.key == ShellKey::Right ||
                         input.key == ShellKey::Up || input.key == ShellKey::Down)) {
                        int adjacentBand = static_cast<int>(target.index);
                        if (input.key == ShellKey::Left && target.index % 5 > 0) --adjacentBand;
                        else if (input.key == ShellKey::Right && target.index % 5 < 4) ++adjacentBand;
                        else if (input.key == ShellKey::Up && target.index >= 5) adjacentBand -= 5;
                        else if (input.key == ShellKey::Down && target.index < 5) adjacentBand += 5;
                        const auto adjacent = std::find_if(targets.begin(), targets.end(), [adjacentBand](const FocusTarget& item) {
                            return item.kind == FocusTargetKind::EqBand && static_cast<int>(item.index) == adjacentBand;
                        });
                        if (adjacent != targets.end())
                            applyKeyboardFocus(state, targets, static_cast<int>(adjacent - targets.begin()));
                        return true;
                    }
                    float* value = target.kind == FocusTargetKind::EqPreamp
                                       ? &state.eqPreampDb
                                       : &state.eqGainsDb[target.index];
                    if (input.key == ShellKey::Home) *value = -12.0f;
                    else if (input.key == ShellKey::End) *value = 12.0f;
                    else if (input.key == ShellKey::PageUp) *value += 3.0f;
                    else if (input.key == ShellKey::PageDown) *value -= 3.0f;
                    else if (negative) *value -= 0.5f;
                    else if (positive) *value += 0.5f;
                    else return false;
                    *value = std::clamp(*value, -12.0f, 12.0f);
                    state.eqPreset = "custom";
                    state.requestEqSettingsChange = true;
                    return true;
                }
                if (target.kind == FocusTargetKind::ThemeHue) {
                    if (input.key != ShellKey::Left && input.key != ShellKey::Right) return false;
                    HsvColor hsv = toHsv(state.theme.accent);
                    hsv.h = std::fmod(hsv.h + (input.key == ShellKey::Right ? 6.0f : 354.0f), 360.0f);
                    applyAccentColor(state, hsv);
                    return true;
                }
                if (target.kind == FocusTargetKind::ThemeSaturationValue) {
                    HsvColor hsv = toHsv(state.theme.accent);
                    if (input.key == ShellKey::Left) hsv.s -= 0.04f;
                    else if (input.key == ShellKey::Right) hsv.s += 0.04f;
                    else if (input.key == ShellKey::Up) hsv.v += 0.04f;
                    else if (input.key == ShellKey::Down) hsv.v -= 0.04f;
                    else return false;
                    applyAccentColor(state, hsv);
                    return true;
                }
                if (target.kind == FocusTargetKind::NowPlayingSeek || target.kind == FocusTargetKind::PlayerSeek) {
                    if (input.key == ShellKey::Enter) {
                        state.keyboardFocusActive = false;
                        state.keyboardFocusIndex = -1;
                        state.seekFocused = true;
                        state.seekFocusedInPlayerBar = target.kind == FocusTargetKind::PlayerSeek;
                        return true;
                    }
                    if (input.key == ShellKey::Left || input.key == ShellKey::Right ||
                        input.key == ShellKey::PageUp || input.key == ShellKey::PageDown ||
                        input.key == ShellKey::Home || input.key == ShellKey::End) {
                        state.keyboardFocusActive = false;
                        state.keyboardFocusIndex = -1;
                        state.seekFocused = true;
                        state.seekFocusedInPlayerBar = target.kind == FocusTargetKind::PlayerSeek;
                        int64_t targetMs = state.playbackPositionMs;
                        switch (input.key) {
                            case ShellKey::Left: targetMs -= 5'000; break;
                            case ShellKey::Right: targetMs += 5'000; break;
                            case ShellKey::PageUp: targetMs -= 30'000; break;
                            case ShellKey::PageDown: targetMs += 30'000; break;
                            case ShellKey::Home: targetMs = 0; break;
                            case ShellKey::End: targetMs = state.playbackDurationMs; break;
                            default: break;
                        }
                        state.requestSeekMs = std::clamp<int64_t>(targetMs, 0, state.playbackDurationMs);
                        return true;
                    }
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::AutoEqResult) {
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    requestAutoEqProfile(state, target.index);
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::AutoEqSearchInput) {
                    state.autoEqSearchFocused = true;
                    state.requestAutoEqSearch = true;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::LocalFilesFilterInput) {
                    state.localFilesFilterFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::RadioSearchInput) {
                    state.radioSearchFocused = false;
                    if (!state.radioLoading) {
                        state.radioSearchOffset = 0;
                        state.scrolls[scrollIndex(ScrollSurface::Radio)] = {};
                        state.requestRadioSearch = true;
                    }
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::RadioCustomNameInput) {
                    state.radioCustomNameFocused = false;
                    state.radioCustomUrlFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::RadioCustomUrlInput) {
                    state.radioCustomUrlFocused = false;
                    if (!state.radioLoading) state.requestRadioSaveCustomStation = true;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::StationNameInput) {
                    state.stationMixNameFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::StationArtistInput) {
                    state.stationMixArtistFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::StationTagsInput) {
                    state.stationMixTagsFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::StationEraFromInput) {
                    state.stationMixEraFromFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::StationEraToInput) {
                    state.stationMixEraToFocused = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter &&
                           target.kind == FocusTargetKind::LyricsText) {
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    state.lyricsTextFocused = true;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::PodcastQueryInput) {
                    state.podcastQueryFocused = true;
                    state.requestPodcastSearch = true;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::JamInviteInput) {
                    state.jamInviteFocused = true;
                    state.requestJamJoin = true;
                    return true;
                } else if (input.key == ShellKey::Enter && target.kind == FocusTargetKind::BlendInviteInput) {
                    state.blendInviteFocused = true;
                    state.requestBlendJoin = true;
                    return true;
                } else if (input.key == ShellKey::Enter &&
                           (target.kind == FocusTargetKind::ProxyHostInput ||
                            target.kind == FocusTargetKind::ProxyPortInput ||
                            target.kind == FocusTargetKind::ProxyUserInput ||
                            target.kind == FocusTargetKind::ProxyPasswordInput)) {
                    clearProxyInputFocus(state, false);
                    state.proxyInputsDirty = false;
                    state.requestProxySettingsChange = true;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                } else if (input.key == ShellKey::Enter &&
                           (target.kind == FocusTargetKind::Button || target.kind == FocusTargetKind::SearchResult ||
                            target.kind == FocusTargetKind::RadioStation ||
                            target.kind == FocusTargetKind::NewReleaseCard ||
                            target.kind == FocusTargetKind::DownloadAction || target.kind == FocusTargetKind::LikedTrack ||
                            target.kind == FocusTargetKind::LibraryTrack ||
                            target.kind == FocusTargetKind::AlbumTrack ||
                            target.kind == FocusTargetKind::LocalFileGroup ||
                            target.kind == FocusTargetKind::LocalFileFolder ||
                            target.kind == FocusTargetKind::LocalFileTrack ||
                            target.kind == FocusTargetKind::PlaylistRow ||
                            target.kind == FocusTargetKind::PlaylistTrackRow ||
                            target.kind == FocusTargetKind::PlaylistImportInput ||
                            target.kind == FocusTargetKind::LyricsLine || target.kind == FocusTargetKind::ThemePreset ||
                            target.kind == FocusTargetKind::ThemeFont || target.kind == FocusTargetKind::ThemeGrain ||
                            target.kind == FocusTargetKind::ThemeReduceMotion)) {
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    Rect clickTarget = target.bounds;
                    if (state.route == Route::Settings && target.scrollable) {
                        const ScrollMetrics metrics = scrollMetrics(state, ScrollSurface::Settings);
                        const float centerY = (clickTarget.top + clickTarget.bottom) * 0.5f;
                        if (centerY < metrics.viewport.top || centerY > metrics.viewport.bottom) {
                            const float oldOffset = state.scrolls[scrollIndex(ScrollSurface::Settings)].offset;
                            const float targetOffset = state.scrolls[scrollIndex(ScrollSurface::Settings)].targetOffset;
                            setScrollOffset(state, ScrollSurface::Settings, targetOffset);
                            const float delta = state.scrolls[scrollIndex(ScrollSurface::Settings)].offset - oldOffset;
                            clickTarget.top -= delta;
                            clickTarget.bottom -= delta;
                        }
                    }
                    return handleInput(state, {ShellInputKind::PointerUp,
                                               (clickTarget.left + clickTarget.right) * 0.5f,
                                               (clickTarget.top + clickTarget.bottom) * 0.5f});
                }
            }
        }
        if (state.route == Route::SyncStudio && !state.keyboardFocusActive &&
            (input.key == ShellKey::Up || input.key == ShellKey::Down)) {
            const auto& lines = state.lyricsEditor.lines();
            if (lines.empty()) return false;
            if (input.key == ShellKey::Up && state.lyricsSelectedLine > 0) --state.lyricsSelectedLine;
            if (input.key == ShellKey::Down && state.lyricsSelectedLine + 1 < lines.size())
                ++state.lyricsSelectedLine;
            state.lyricsTextEntry = lines[state.lyricsSelectedLine].text;
            state.lyricsTextFocused = false;
            return true;
        }
        switch (input.key) {
            case ShellKey::Search:
                state.commandPaletteOpen = true;
                state.commandPaletteQuery.clear();
                state.commandPaletteSelection = 0;
                state.commandPaletteFocus = CommandPaletteFocus::Query;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                state.searchFocused = false;
                state.libraryFilterFocused = false;
                state.listenBrainzUsernameFocused = false;
                state.youtubeUrlFocused = false;
                state.podcastQueryFocused = false;
                state.jamInviteFocused = false;
                state.blendInviteFocused = false;
                clearProxyInputFocus(state, true);
                state.seekFocused = false;
                state.seekFocusedInPlayerBar = false;
                state.searchResults.clear();
                state.searchError.clear();
                state.searchInProgress = false;
                return true;
            case ShellKey::Enter:
                if (state.route == Route::Library && state.libraryFilterFocused) {
                    state.libraryFilterFocused = false;
                    return true;
                }
                if (state.route == Route::Settings && anyProxyInputFocused(state)) {
                    clearProxyInputFocus(state, false);
                    state.proxyInputsDirty = false;
                    state.requestProxySettingsChange = true;
                    return true;
                }
                if (state.route == Route::Equalizer && state.autoEqSearchFocused) {
                    if (!state.autoEqResults.empty()) {
                        const int selected = std::clamp(state.autoEqSelection, 0,
                                                        static_cast<int>((std::min<std::size_t>)(3, state.autoEqResults.size())) - 1);
                        requestAutoEqProfile(state, static_cast<std::size_t>(selected));
                    } else {
                        state.requestAutoEqSearch = true;
                    }
                    return true;
                }
                if (state.searchFocused) {
                    if (input.shiftPressed && !state.searchResults.empty()) {
                        queueSearchResult(state, 0);
                        return true;
                    }
                    state.searchFocused = false;
                    return true;
                }
                if (state.youtubeUrlFocused) {
                    state.youtubeUrlFocused = false;
                    state.requestYouTubeDownload = true;
                    return true;
                }
                if (state.route == Route::Podcasts && state.podcastQueryFocused) {
                    state.podcastQueryFocused = false;
                    state.requestPodcastSearch = true;
                    return true;
                }
                if (state.route == Route::Social && state.jamInviteFocused) {
                    state.jamInviteFocused = false;
                    state.requestJamJoin = true;
                    return true;
                }
                if (state.route == Route::Social && state.blendInviteFocused) {
                    state.blendInviteFocused = false;
                    state.requestBlendJoin = true;
                    return true;
                }
                return false;
            case ShellKey::Escape:
                if (state.route == Route::Library && state.libraryFilterFocused) {
                    state.libraryFilterFocused = false;
                    return true;
                }
                if (state.route == Route::Settings && anyProxyInputFocused(state)) {
                    clearProxyInputFocus(state, true);
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                }
                if (state.route == Route::Podcasts && state.podcastQueryFocused) {
                    state.podcastQueryFocused = false;
                    return true;
                }
                if (state.route == Route::Social && (state.jamInviteFocused || state.blendInviteFocused)) {
                    state.jamInviteFocused = false;
                    state.blendInviteFocused = false;
                    return true;
                }
                if (state.route == Route::Equalizer && state.autoEqSearchFocused) {
                    state.autoEqSearchFocused = false;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    return true;
                }
                if (state.route == Route::SyncStudio && state.lyricsTextFocused) {
                    state.lyricsTextFocused = false;
                    return true;
                }
                if (state.searchFocused) {
                    state.searchFocused = false;
                    return true;
                }
                if (state.youtubeUrlFocused) {
                    state.youtubeUrlFocused = false;
                    return true;
                }
                if (state.queueDrawerOpen) {
                    state.queueDrawerOpen = false;
                    return true;
                }
                if (state.lyricsPickerOpen) {
                    state.lyricsPickerOpen = false;
                    return true;
                }
                if (state.remoteQrModalOpen) {
                    state.remoteQrModalOpen = false;
                    return true;
                }
                if (state.castPickerOpen) {
                    state.castPickerOpen = false;
                    return true;
                }
                if (state.videoPickerOpen) {
                    state.videoPickerOpen = false;
                    return true;
                }
                if (state.lyricsFullscreenOpen) {
                    state.lyricsFullscreenOpen = false;
                    state.lyricsFullscreenScrollOffset = 0;
                    return true;
                }
                return false;
            case ShellKey::Up:
            case ShellKey::Down:
                if (state.route == Route::Equalizer && state.autoEqSearchFocused && !state.autoEqResults.empty()) {
                    const int count = static_cast<int>((std::min<std::size_t>)(3, state.autoEqResults.size()));
                    if (input.key == ShellKey::Up)
                        state.autoEqSelection = (state.autoEqSelection + count - 1) % count;
                    else
                        state.autoEqSelection = (state.autoEqSelection + 1) % count;
                    return true;
                }
                return false;
            default: return false;
        }
    }

    if (input.kind == ShellInputKind::PointerLeave) {
        const bool changed = state.seekHoverActive;
        state.seekHoverActive = false;
        state.seekHoverChapter.clear();
        return changed || pointerStateChanged;
    }

    if (input.kind == ShellInputKind::PointerMove) {
        if (state.route == Route::Playlists && state.playlistTrackPressActive) {
            const float dx = input.x - state.playlistDragStartX;
            const float dy = input.y - state.playlistDragStartY;
            if (dx * dx + dy * dy >= 36.0f) state.playlistTrackDragging = true;
            if (state.playlistTrackDragging) {
                state.playlistDragX = input.x;
                state.playlistDragY = input.y;
                return true;
            }
        }
        if (state.route == Route::ThemeStudio && (state.themeStudioHueDragging || state.themeStudioSvDragging)) {
            const Rect content = shellContentRect(state);
            HsvColor hsv = toHsv(state.theme.accent);
            if (state.themeStudioHueDragging) {
                const Rect hue = themeStudioHueRect(content);
                hsv.h = std::clamp((input.y - hue.top) / hue.height(), 0.0f, 1.0f) * 360.0f;
            } else {
                const Rect sv = themeStudioSvRect(content);
                hsv.s = std::clamp((input.x - sv.left) / sv.width(), 0.0f, 1.0f);
                hsv.v = 1.0f - std::clamp((input.y - sv.top) / sv.height(), 0.0f, 1.0f);
            }
            applyAccentColor(state, hsv);
            return true;
        }
        if (state.volumeDragging) {
            const Rect volume = playerBarVolumeRect(state);
            const float sliderLeft = volume.left + 30.0f;
            const float sliderRight = volume.left + 108.0f;
            state.volumePercent = std::clamp(static_cast<int>(std::lround(
                ((input.x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
            if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
            state.requestAudioSettingsChange = true;
            return true;
        }
        if (state.scrollThumbDragging) {
            moveScrollThumb(state, input.y);
            state.seekHoverActive = false;
            state.seekHoverChapter.clear();
            return true;
        }
        const bool wasActive = state.seekHoverActive;
        const bool wasPlayerBar = state.seekHoverInPlayerBar;
        const float oldX = state.seekHoverX;
        const int64_t oldPreview = state.seekPreviewMs;
        const std::wstring oldChapter = state.seekHoverChapter;
        state.seekHoverActive = false;
        state.seekHoverChapter.clear();
        if (!state.commandPaletteOpen && state.playbackActive && state.playbackDurationMs > 0) {
            const Rect content{kContentLeft, kTitleBarHeight + 8.0f,
                               static_cast<float>(state.windowWidth) - kContentRightInset,
                               static_cast<float>(state.windowHeight) - kPlayerHeight - 16.0f};
            const Rect nowPlayingSeek = nowPlayingSeekRect(content);
            const Rect playerSeek = playerBarSeekRect(state);
            const Rect* track = nullptr;
            bool inPlayerBar = false;
            if (state.route == Route::NowPlaying && nowPlayingSeek.contains(input.x, input.y)) {
                track = &nowPlayingSeek;
            } else if (playerSeek.contains(input.x, input.y)) {
                track = &playerSeek;
                inPlayerBar = true;
            }
            if (track) {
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

    if (input.kind == ShellInputKind::Character) {
        if (state.commandPaletteOpen) {
            if (state.commandPaletteFocus != CommandPaletteFocus::Query) return false;
            if (input.character == L'\b') {
                if (!state.commandPaletteQuery.empty()) state.commandPaletteQuery.pop_back();
                state.commandPaletteSelection = 0;
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.commandPaletteQuery.size() < 256) {
                state.commandPaletteQuery.push_back(input.character);
                state.commandPaletteSelection = 0;
                return true;
            }
            return false;
        }
        if (state.route == Route::Radio && state.radioCustomDialogOpen &&
            (state.radioCustomNameFocused || state.radioCustomUrlFocused)) {
            std::wstring& text = state.radioCustomNameFocused ? state.radioCustomName : state.radioCustomUrl;
            const std::size_t limit = state.radioCustomNameFocused ? 160 : 2048;
            if (input.character == L'\b') {
                if (!text.empty()) text.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && text.size() < limit) {
                text.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::Radio && state.radioSearchFocused) {
            if (input.character == L'\b') {
                if (!state.radioSearchQuery.empty()) state.radioSearchQuery.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.radioSearchQuery.size() < 128) {
                state.radioSearchQuery.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::SyncStudio && state.lyricsTextFocused) {
            if (input.character == L'\b') {
                if (!state.lyricsTextEntry.empty()) state.lyricsTextEntry.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.lyricsTextEntry.size() < 512) {
                state.lyricsTextEntry.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::Library && state.libraryFilterFocused) {
            if (input.character == L'\b') {
                if (!state.libraryFilter.empty()) state.libraryFilter.pop_back();
                state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.libraryFilter.size() < 128) {
                state.libraryFilter.push_back(input.character);
                state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
                return true;
            }
            return false;
        }
        if (state.route == Route::LocalFiles && state.localFilesFilterFocused) {
            if (input.character == L'\b') {
                if (!state.localFilesFilter.empty()) state.localFilesFilter.pop_back();
                state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.localFilesFilter.size() < 128) {
                state.localFilesFilter.push_back(input.character);
                state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
                return true;
            }
            return false;
        }
        if (state.route == Route::Library && state.listenBrainzUsernameFocused) {
            if (input.character == L'\b') {
                if (!state.listenBrainzUsername.empty()) state.listenBrainzUsername.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.listenBrainzUsername.size() < 128) {
                state.listenBrainzUsername.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::SmartLists && (state.smartListNameFocused || state.smartListValueFocused)) {
            std::wstring& text = state.smartListNameFocused ? state.smartListNameInput : state.smartListValueInput;
            const std::size_t limit = state.smartListNameFocused ? 100 : 80;
            if (input.character == L'\b') { if (!text.empty()) text.pop_back(); return true; }
            if (input.character >= L' ' && input.character != 0x7f && text.size() < limit) {
                text.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::StationMix &&
            (state.stationMixNameFocused || state.stationMixArtistFocused || state.stationMixTagsFocused ||
             state.stationMixEraFromFocused || state.stationMixEraToFocused)) {
            std::wstring& text = state.stationMixNameFocused ? state.stationMixName
                                   : state.stationMixArtistFocused ? state.stationMixArtist
                                   : state.stationMixTagsFocused ? state.stationMixTags
                                   : state.stationMixEraFromFocused ? state.stationMixEraFrom : state.stationMixEraTo;
            const bool eraField = state.stationMixEraFromFocused || state.stationMixEraToFocused;
            const std::size_t limit = state.stationMixNameFocused ? 80 : eraField ? 4 : 180;
            if (input.character == L'\b') {
                if (!text.empty()) text.pop_back();
                if (!state.stationMixNameFocused && !eraField) state.stationMixDraftSeedsDirty = true;
                if (state.stationMixArtistFocused) state.stationMixSearchResults.clear();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && text.size() < limit &&
                (!eraField || (input.character >= L'0' && input.character <= L'9'))) {
                text.push_back(input.character);
                if (!state.stationMixNameFocused && !eraField) state.stationMixDraftSeedsDirty = true;
                if (state.stationMixArtistFocused) state.stationMixSearchResults.clear();
                return true;
            }
            return false;
        }
        if (state.route == Route::Playlists && (state.playlistNameFocused || state.playlistDescriptionFocused)) {
            std::wstring& entry = state.playlistNameFocused ? state.playlistNameInput : state.playlistDescriptionInput;
            const std::size_t limit = state.playlistNameFocused ? 120 : 500;
            if (input.character == L'\b') {
                if (!entry.empty()) entry.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && entry.size() < limit) {
                entry.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::Playlists && state.playlistImportUrlFocused) {
            if (input.character == L'\b') {
                if (!state.playlistImportUrl.empty()) state.playlistImportUrl.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.playlistImportUrl.size() < 2048) {
                state.playlistImportUrl.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::Equalizer && state.autoEqSearchFocused) {
            if (input.character == L'\b') {
                if (!state.autoEqSearchQuery.empty()) state.autoEqSearchQuery.pop_back();
            } else if (input.character >= L' ' && input.character != 0x7f &&
                       state.autoEqSearchQuery.size() < 128) {
                state.autoEqSearchQuery.push_back(input.character);
            } else {
                return false;
            }
            state.autoEqResults.clear();
            state.autoEqSelection = 0;
            state.autoEqSearching = state.autoEqSearchQuery.size() >= 2;
            state.autoEqStatus = state.autoEqSearching ? L"Searching AutoEq…" : L"Type at least two characters to search.";
            state.requestAutoEqSearch = true;
            return true;
        }
        if (state.route == Route::Settings && anyProxyInputFocused(state)) {
            if (state.proxyPortFocused) {
                if (input.character == L'\b') {
                    if (!state.proxyPort.empty()) state.proxyPort.pop_back();
                    state.proxyInputsDirty = true;
                    state.proxyError.clear();
                    return true;
                }
                if (input.character >= L'0' && input.character <= L'9' && state.proxyPort.size() < 5) {
                    state.proxyPort.push_back(input.character);
                    state.proxyInputsDirty = true;
                    state.proxyError.clear();
                    return true;
                }
                return false;
            }
            std::wstring* target = state.proxyHostFocused ? &state.proxyHost
                                   : state.proxyUserFocused ? &state.proxyUser
                                                            : &state.proxyPassword;
            const std::size_t limit = state.proxyUserFocused ? 128u : 256u;
            if (input.character == L'\b') {
                if (!target->empty()) target->pop_back();
                state.proxyInputsDirty = true;
                state.proxyError.clear();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && target->size() < limit) {
                target->push_back(input.character);
                state.proxyInputsDirty = true;
                state.proxyError.clear();
                return true;
            }
            return false;
        }
        if (state.route == Route::Podcasts && state.podcastQueryFocused) {
            if (input.character == L'\b') {
                if (!state.podcastQuery.empty()) state.podcastQuery.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && state.podcastQuery.size() < 512) {
                state.podcastQuery.push_back(input.character);
                return true;
            }
            return false;
        }
        if (state.route == Route::Social && (state.jamInviteFocused || state.blendInviteFocused)) {
            std::wstring& entry = state.jamInviteFocused ? state.jamInviteInput : state.blendInviteInput;
            if (input.character == L'\b') {
                if (!entry.empty()) entry.pop_back();
                return true;
            }
            if (input.character >= L' ' && input.character != 0x7f && entry.size() < 2048) {
                entry.push_back(input.character);
                return true;
            }
            return false;
        }
        if (!state.searchFocused && !state.youtubeUrlFocused) {
            if (input.character == L'[' || input.character == L']') {
                state.requestLyricsOffsetDeltaMs += (input.character == L'[' ? -250 : 250);
                return true;
            }
            return false;
        }
        if (input.character == L'\b') {
            if (state.searchFocused && !state.query.empty()) {
                state.query.pop_back();
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                state.searchMoodPageActive = false;
                state.searchMoodShelves.clear();
                state.searchMoodError.clear();
            }
            if (state.youtubeUrlFocused && !state.youtubeUrl.empty()) state.youtubeUrl.pop_back();
            state.downloadInputError.clear();
            return true;
        }
        if (input.character >= L' ' && input.character != 0x7f) {
            if (state.searchFocused && state.query.size() < 256) {
                state.query.push_back(input.character);
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                state.searchMoodPageActive = false;
                state.searchMoodShelves.clear();
                state.searchMoodError.clear();
            }
            if (state.youtubeUrlFocused && state.youtubeUrl.size() < 2048) state.youtubeUrl.push_back(input.character);
            state.downloadInputError.clear();
            return true;
        }
        return false;
    }

    if (state.commandPaletteOpen) {
        if (input.kind != ShellInputKind::PointerUp) return true;
        const Rect panel = commandPalettePanelRect(state.windowWidth, state.windowHeight);
        if (commandPaletteQueryRect(panel).contains(input.x, input.y)) {
            state.commandPaletteFocus = CommandPaletteFocus::Query;
            return true;
        }
        const auto options = commandPaletteOptions(state);
        for (size_t i = 0; i < options.size(); ++i) {
            if (!commandPaletteRowRect(panel, static_cast<int>(i)).contains(input.x, input.y)) continue;
            choosePaletteEntry(state, options[i]);
            return true;
        }
        if (panel.contains(input.x, input.y)) return true;
        state.commandPaletteOpen = false;
        state.commandPaletteQuery.clear();
        state.commandPaletteSelection = 0;
        state.commandPaletteFocus = CommandPaletteFocus::Query;
        return true;
    }

    if (state.castPickerOpen) {
        if (input.kind != ShellInputKind::PointerUp) return true;
        const Rect panel = castPickerPanelRect(state.windowWidth, state.windowHeight);
        if (castPickerCloseRect(panel).contains(input.x, input.y)) {
            state.castPickerOpen = false;
            return true;
        }
        if (castPickerScanRect(panel).contains(input.x, input.y)) {
            state.requestCastDiscover = true;
            return true;
        }
        if (state.castConnected) {
            if (castPickerPlayPauseRect(panel).contains(input.x, input.y)) {
                state.requestCastTogglePause = true;
                return true;
            }
            if (castPickerVolDownRect(panel).contains(input.x, input.y)) {
                state.requestCastVolumeDelta -= 10;
                return true;
            }
            if (castPickerVolUpRect(panel).contains(input.x, input.y)) {
                state.requestCastVolumeDelta += 10;
                return true;
            }
            if (castPickerDisconnectRect(panel).contains(input.x, input.y)) {
                state.requestCastDisconnect = true;
                return true;
            }
        }
        const std::size_t maxShow = (std::min<std::size_t>)(4, state.castDevices.size());
        for (std::size_t idx = 0; idx < maxShow; ++idx) {
            if (!castPickerDeviceRowRect(panel, static_cast<int>(idx)).contains(input.x, input.y)) continue;
            if (state.castDevices[idx].active) state.requestCastDisconnect = true;
            else state.requestCastConnectId = state.castDevices[idx].id;
            return true;
        }
        if (panel.contains(input.x, input.y)) return true;
        state.castPickerOpen = false;
        return true;
    }

    if (state.remoteQrModalOpen) {
        if (input.kind != ShellInputKind::PointerUp) return true;
        const Rect panel = remoteQrPanelRect(state.windowWidth, state.windowHeight);
        if (remoteQrCloseRect(panel).contains(input.x, input.y)) {
            state.remoteQrModalOpen = false;
            return true;
        }
        if (remoteQrRotateRect(panel).contains(input.x, input.y)) {
            state.requestRemoteRotateSecret = true;
            return true;
        }
        if (panel.contains(input.x, input.y)) return true;
        state.remoteQrModalOpen = false;
        return true;
    }

    if (state.lyricsPickerOpen) {
        if (input.kind != ShellInputKind::PointerUp) return true;
        const Rect panel = lyricsPickerPanelRect(state.windowWidth, state.windowHeight);
        if (lyricsPickerCloseRect(panel).contains(input.x, input.y)) {
            state.lyricsPickerOpen = false;
            return true;
        }
        if (lyricsPickerAutoRect(panel).contains(input.x, input.y)) {
            state.requestLyricsAuto = true;
            state.lyricsPickerOpen = false;
            return true;
        }
        if (lyricsPickerNoneRect(panel).contains(input.x, input.y)) {
            state.requestLyricsSetNone = true;
            state.lyricsPickerOpen = false;
            return true;
        }
        const std::size_t maxShow = (std::min<std::size_t>)(5, state.lyricsPickerChoices.size());
        for (std::size_t idx = 0; idx < maxShow; ++idx) {
            if (!lyricsPickerRowRect(panel, static_cast<int>(idx)).contains(input.x, input.y)) continue;
            state.requestSelectLyricsHitIndex = static_cast<int>(idx);
            state.lyricsPickerOpen = false;
            return true;
        }
        if (panel.contains(input.x, input.y)) return true;
        state.lyricsPickerOpen = false;
        return true;
    }

    if (state.videoPickerOpen) {
        if (input.kind != ShellInputKind::PointerUp) return true;
        const Rect panel = videoPickerPanelRect(state.windowWidth, state.windowHeight);
        if (videoPickerCloseRect(panel).contains(input.x, input.y)) {
            state.videoPickerOpen = false;
            return true;
        }
        if (videoPickerOriginalRect(panel).contains(input.x, input.y)) {
            state.requestUseOriginalVideo = true;
            state.videoPickerOpen = false;
            return true;
        }
        if (videoPickerDisableRect(panel).contains(input.x, input.y)) {
            state.requestRejectOfficialVideo = true;
            state.videoPickerOpen = false;
            return true;
        }
        const std::size_t maxShow = (std::min<std::size_t>)(5, state.videoPickerChoices.size());
        for (std::size_t idx = 0; idx < maxShow; ++idx) {
            if (!videoPickerRowRect(panel, static_cast<int>(idx)).contains(input.x, input.y)) continue;
            state.requestSelectOfficialVideoId = state.videoPickerChoices[idx].videoId;
            state.videoPickerOpen = false;
            return true;
        }
        if (panel.contains(input.x, input.y)) return true;
        state.videoPickerOpen = false;
        return true;
    }

    if (state.lyricsFullscreenOpen) {
        if (input.kind == ShellInputKind::Wheel && input.wheelDelta != 0) {
            const int step = input.wheelDelta > 0 ? -1 : 1;
            const int maxLines = static_cast<int>(state.activeRichLyrics.lines.size());
            state.lyricsFullscreenScrollOffset = std::clamp(
                state.lyricsFullscreenScrollOffset + step, -(std::max)(4, maxLines), (std::max)(4, maxLines));
            return true;
        }
        if (input.kind != ShellInputKind::PointerUp) return true;
        const int w = state.windowWidth;
        const int h = state.windowHeight;
        if (lyricsFullscreenCloseRect(w).contains(input.x, input.y)) {
            state.lyricsFullscreenOpen = false;
            state.lyricsFullscreenScrollOffset = 0;
            return true;
        }
        if (lyricsFullscreenPickerRect(w).contains(input.x, input.y)) {
            state.requestOpenLyricsPicker = true;
            return true;
        }
        if (lyricsFullscreenRomanizeRect(w).contains(input.x, input.y)) {
            state.lyricsRomanize = !state.lyricsRomanize;
            state.requestToggleLyricsRomanize = true;
            state.requestLyricsSettingsChange = true;
            return true;
        }
        if (lyricsFullscreenSyncRect(w).contains(input.x, input.y)) {
            state.lyricsFullscreenOpen = false;
            state.route = Route::SyncStudio;
            return true;
        }
        if (lyricsFullscreenMinusRect(w).contains(input.x, input.y)) {
            state.requestLyricsOffsetDeltaMs -= 250;
            return true;
        }
        if (lyricsFullscreenResetRect(w).contains(input.x, input.y)) {
            state.requestLyricsResetOffset = true;
            return true;
        }
        if (lyricsFullscreenPlusRect(w).contains(input.x, input.y)) {
            state.requestLyricsOffsetDeltaMs += 250;
            return true;
        }
        if (lyricsFullscreenToggleRect(h).contains(input.x, input.y) && state.playbackActive) {
            state.requestTogglePlayback = true;
            return true;
        }
        const Rect fsSeek = lyricsFullscreenSeekRect(w, h);
        if (fsSeek.contains(input.x, input.y) && state.playbackDurationMs > 0) {
            const float ratio = std::clamp((input.x - fsSeek.left) / fsSeek.width(), 0.0f, 1.0f);
            state.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
            return true;
        }
        if (state.lyricsEnabled && !state.lyricsNoneChosen && state.activeRichLyrics.synced &&
            !state.activeRichLyrics.lines.empty()) {
            const int64_t adjPos = state.playbackPositionMs - static_cast<int64_t>(state.lyricsOffsetMs);
            const int activeIdx = ot::lyrics::activeRichLineIndex(state.activeRichLyrics, adjPos);
            constexpr std::size_t kFsSlots = 7;
            const std::size_t count = state.activeRichLyrics.lines.size();
            const int baseCenter = activeIdx >= 0 ? activeIdx : 0;
            const int shiftedCenter = std::clamp(baseCenter + state.lyricsFullscreenScrollOffset, 0,
                                                 static_cast<int>(count) - 1);
            const std::size_t center = static_cast<std::size_t>(shiftedCenter);
            const std::size_t first = count <= kFsSlots ? 0 : (std::min)(center > 3 ? center - 3 : 0, count - kFsSlots);
            const std::size_t shown = (std::min)(kFsSlots, count - first);
            for (std::size_t slot = 0; slot < shown; ++slot) {
                if (!lyricsFullscreenLineRect(w, h, slot, shown).contains(input.x, input.y)) continue;
                const auto& line = state.activeRichLyrics.lines[first + slot];
                if (line.timeMs >= 0 && state.playbackDurationMs > 0) {
                    state.lyricsFullscreenScrollOffset = 0;
                    state.requestSeekMs = std::clamp<int64_t>(
                        line.timeMs + static_cast<int64_t>(state.lyricsOffsetMs), 0, state.playbackDurationMs);
                    return true;
                }
            }
        }
        return true;
    }

    if (input.kind == ShellInputKind::Wheel) {
        if (state.queueDrawerOpen && queueDrawerPanelRect(state).contains(input.x, input.y) && input.wheelDelta != 0) {
            const ScrollMetrics metrics = scrollMetrics(state, ScrollSurface::Queue);
            if (!metrics.scrollable()) return true;
            const float notches = static_cast<float>(input.wheelDelta) / 120.0f;
            const float stride = (metrics.rowHeight + metrics.rowGap) * 3.0f;
            auto& scroll = state.scrolls[scrollIndex(ScrollSurface::Queue)];
            setScrollTarget(state, ScrollSurface::Queue, scroll.targetOffset - notches * stride);
            return true;
        }
        const Rect volume = playerBarVolumeRect(state);
        if (volume.contains(input.x, input.y) && input.x >= volume.left + 30.0f) {
            const float sliderLeft = volume.left + 30.0f;
            const float sliderRight = volume.left + 108.0f;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            state.volumeDragging = true;
            state.volumePercent = std::clamp(static_cast<int>(std::lround(
                ((input.x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
            if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
            state.requestAudioSettingsChange = true;
            return true;
        }
        const ScrollSurface surface = scrollSurfaceForRoute(state, state.route);
        if (surface == ScrollSurface::Count) return false;
        const ScrollMetrics metrics = scrollMetrics(state, surface);
        if (!metrics.scrollable() || !metrics.viewport.contains(input.x, input.y) || input.wheelDelta == 0)
            return false;
        const float notches = static_cast<float>(input.wheelDelta) / 120.0f;
        const float stride = metrics.rowHeight > 0.0f ? (metrics.rowHeight + metrics.rowGap) * 3.0f : 144.0f;
        auto& scroll = state.scrolls[scrollIndex(surface)];
        setScrollTarget(state, surface, scroll.targetOffset - notches * stride);
        return true;
    }

    if (input.kind == ShellInputKind::PointerUp &&
        (state.themeStudioHueDragging || state.themeStudioSvDragging)) {
        const Rect content = shellContentRect(state);
        HsvColor hsv = toHsv(state.theme.accent);
        if (state.themeStudioHueDragging) {
            const Rect hue = themeStudioHueRect(content);
            hsv.h = std::clamp((input.y - hue.top) / hue.height(), 0.0f, 1.0f) * 360.0f;
        } else {
            const Rect sv = themeStudioSvRect(content);
            hsv.s = std::clamp((input.x - sv.left) / sv.width(), 0.0f, 1.0f);
            hsv.v = 1.0f - std::clamp((input.y - sv.top) / sv.height(), 0.0f, 1.0f);
        }
        applyAccentColor(state, hsv);
        state.themeStudioHueDragging = false;
        state.themeStudioSvDragging = false;
        return true;
    }

    if (input.kind == ShellInputKind::PointerDown) {
        if (state.route == Route::ThemeStudio) {
            const Rect content = shellContentRect(state);
            const Rect hue = themeStudioHueRect(content);
            const Rect sv = themeStudioSvRect(content);
            if (hue.contains(input.x, input.y)) {
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                state.themeStudioHueDragging = true;
                HsvColor color = toHsv(state.theme.accent);
                color.h = std::clamp((input.y - hue.top) / hue.height(), 0.0f, 1.0f) * 360.0f;
                applyAccentColor(state, color);
                return true;
            }
            if (sv.contains(input.x, input.y)) {
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                state.themeStudioSvDragging = true;
                HsvColor color = toHsv(state.theme.accent);
                color.s = std::clamp((input.x - sv.left) / sv.width(), 0.0f, 1.0f);
                color.v = 1.0f - std::clamp((input.y - sv.top) / sv.height(), 0.0f, 1.0f);
                applyAccentColor(state, color);
                return true;
            }
        }
        if (state.route == Route::Playlists && !state.selectedPlaylistId.empty() && state.playlistStoreReady) {
            const Rect content = shellContentRect(state);
            const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                               [&](const auto& item) { return item.id == state.selectedPlaylistId; });
            if (playlist != state.localPlaylists.end()) {
                const VisibleRows range = visibleRows(state, ScrollSurface::PlaylistTracks);
                const float offset = state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)].offset;
                for (int rowIndex = range.first; rowIndex < range.first + range.count; ++rowIndex) {
                    const Rect row = playlistTrackRowRect(content, rowIndex, offset);
                    if (!row.contains(input.x, input.y) || input.x >= row.right - 18.0f ||
                        playlistTrackUpRect(row).contains(input.x, input.y) ||
                        playlistTrackDownRect(row).contains(input.x, input.y) ||
                        playlistTrackRemoveRect(row).contains(input.x, input.y))
                        continue;
                    state.playlistNameFocused = false;
                    state.playlistDescriptionFocused = false;
                    state.keyboardFocusActive = false;
                    state.keyboardFocusIndex = -1;
                    state.playlistTrackPressActive = true;
                    state.playlistTrackDragging = false;
                    state.playlistDragSource = static_cast<std::size_t>(rowIndex);
                    state.selectedPlaylistTrack = state.playlistDragSource;
                    state.playlistDragStartX = state.playlistDragX = input.x;
                    state.playlistDragStartY = state.playlistDragY = input.y;
                    return true;
                }
            }
        }
        if (state.queueDrawerOpen && queueDrawerPanelRect(state).contains(input.x, input.y)) {
            const ScrollMetrics qm = scrollMetrics(state, ScrollSurface::Queue);
            if (qm.scrollable() && qm.hitBounds.contains(input.x, input.y)) {
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                if (input.y >= qm.thumb.top && input.y < qm.thumb.bottom) {
                    state.scrollThumbDragging = true;
                    state.scrollDragSurface = ScrollSurface::Queue;
                    state.scrollDragGrabOffset = input.y - qm.thumb.top;
                    auto& scroll = state.scrolls[scrollIndex(ScrollSurface::Queue)];
                    scroll.targetOffset = scroll.offset;
                    scroll.velocity = 0.0f;
                } else {
                    auto& scroll = state.scrolls[scrollIndex(ScrollSurface::Queue)];
                    const float direction = input.y < qm.thumb.top ? -1.0f : 1.0f;
                    setScrollTarget(state, ScrollSurface::Queue, scroll.targetOffset + direction * qm.viewport.height());
                }
                return true;
            }
            return true;
        }
        const Rect volume = playerBarVolumeRect(state);
        if (volume.contains(input.x, input.y) && input.x >= volume.left + 30.0f) {
            const float sliderLeft = volume.left + 30.0f;
            const float sliderRight = volume.left + 108.0f;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            state.volumeDragging = true;
            state.volumePercent = std::clamp(static_cast<int>(std::lround(
                ((input.x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
            if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
            state.requestAudioSettingsChange = true;
            return true;
        }
        const ScrollSurface surface = scrollSurfaceForRoute(state, state.route);
        if (surface == ScrollSurface::Count) return false;
        const ScrollMetrics metrics = scrollMetrics(state, surface);
        if (!metrics.scrollable() || !metrics.hitBounds.contains(input.x, input.y)) return false;
        state.keyboardFocusActive = false;
        state.keyboardFocusIndex = -1;
        if (input.y >= metrics.thumb.top && input.y < metrics.thumb.bottom) {
            state.scrollThumbDragging = true;
            state.scrollDragSurface = surface;
            state.scrollDragGrabOffset = input.y - metrics.thumb.top;
            auto& scroll = state.scrolls[scrollIndex(surface)];
            scroll.targetOffset = scroll.offset;
            scroll.velocity = 0.0f;
        } else {
            auto& scroll = state.scrolls[scrollIndex(surface)];
            const float direction = input.y < metrics.thumb.top ? -1.0f : 1.0f;
            setScrollTarget(state, surface, scroll.targetOffset + direction * metrics.viewport.height());
        }
        return true;
    }

    if (input.kind == ShellInputKind::PointerUp && state.volumeDragging) {
        const Rect volume = playerBarVolumeRect(state);
        const float sliderLeft = volume.left + 30.0f;
        const float sliderRight = volume.left + 108.0f;
        state.volumeDragging = false;
        state.volumePercent = std::clamp(static_cast<int>(std::lround(
            ((input.x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
        if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
        state.requestAudioSettingsChange = true;
        return true;
    }

    if (input.kind == ShellInputKind::PointerUp && state.scrollThumbDragging) {
        state.scrollThumbDragging = false;
        return true;
    }

    if (input.kind == ShellInputKind::PointerUp && state.playlistTrackPressActive) {
        const bool dragged = state.playlistTrackDragging;
        const std::size_t source = state.playlistDragSource;
        state.playlistTrackPressActive = false;
        state.playlistTrackDragging = false;
        if (dragged) {
            const Rect content = shellContentRect(state);
            const ScrollMetrics metrics = scrollMetrics(state, ScrollSurface::PlaylistTracks);
            const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                               [&](const auto& item) { return item.id == state.selectedPlaylistId; });
            if (state.playlistStoreReady && playlist != state.localPlaylists.end() && !playlist->tracks.empty() &&
                source < playlist->tracks.size() && metrics.viewport.contains(input.x, input.y)) {
                const float offset = state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)].offset;
                const float firstRowTop = content.top + 270.0f - offset;
                const int target = static_cast<int>(std::lround((input.y - firstRowTop - 27.0f) / 62.0f));
                const std::size_t destination = static_cast<std::size_t>(std::clamp(
                    target, 0, static_cast<int>(playlist->tracks.size()) - 1));
                if (destination != source) {
                    state.playlistReorderSource = source;
                    state.playlistReorderTarget = destination;
                    state.requestReorderPlaylistTrack = true;
                }
            }
            return true;
        }
    }

    state.keyboardFocusActive = false;
    state.keyboardFocusIndex = -1;
    state.playlistNameFocused = false;
    state.playlistDescriptionFocused = false;
    const Rect content{kContentLeft, kTitleBarHeight + 8.0f,
                       static_cast<float>(state.windowWidth) - kContentRightInset,
                       static_cast<float>(state.windowHeight) - kPlayerHeight - 16.0f};
    const bool nowPlayingSeekHit = state.route == Route::NowPlaying && state.playbackActive &&
                                   state.playbackDurationMs > 0 &&
                                   nowPlayingSeekRect(content).contains(input.x, input.y);
    const bool playerSeekHit = state.playbackActive && state.playbackDurationMs > 0 &&
                               playerBarSeekRect(state).contains(input.x, input.y);
    if (!nowPlayingSeekHit && !playerSeekHit) {
        state.seekFocused = false;
        state.seekFocusedInPlayerBar = false;
    }

    if (state.queueDrawerOpen && queueDrawerPanelRect(state).contains(input.x, input.y)) {
        const Rect panel = queueDrawerPanelRect(state);
        if (queueDrawerCloseRect(panel).contains(input.x, input.y)) {
            state.queueDrawerOpen = false;
            return true;
        }
        const std::size_t tabCount = (std::min<std::size_t>)(3, state.queueNames.size());
        for (std::size_t q = 0; q < tabCount; ++q) {
            if (!queueDrawerTabRect(panel, q).contains(input.x, input.y)) continue;
            state.requestSwitchQueueIndex = static_cast<int>(q);
            state.scrolls[scrollIndex(ScrollSurface::Queue)] = {};
            return true;
        }
        if (queueDrawerAddButtonRect(panel).contains(input.x, input.y)) {
            state.requestCreateQueue = true;
            return true;
        }
        if (queueDrawerSmartOrderRect(panel).contains(input.x, input.y)) {
            state.requestSmartOrderQueue = true;
            return true;
        }
        if (queueDrawerClearRect(panel).contains(input.x, input.y)) {
            state.requestClearQueue = true;
            return true;
        }
        const VisibleRows range = visibleRows(state, ScrollSurface::Queue);
        const float offset = state.scrolls[scrollIndex(ScrollSurface::Queue)].offset;
        for (int i = range.first; i < range.first + range.count; ++i) {
            const Rect row = queueDrawerRowRect(panel, i, offset);
            if (!row.contains(input.x, input.y)) continue;
            if (queueDrawerRowUpRect(row).contains(input.x, input.y)) {
                if (i > 0) {
                    state.requestMoveQueueFrom = i;
                    state.requestMoveQueueTo = i - 1;
                }
                return true;
            }
            if (queueDrawerRowDownRect(row).contains(input.x, input.y)) {
                if (i + 1 < static_cast<int>(state.queueRows.size())) {
                    state.requestMoveQueueFrom = i;
                    state.requestMoveQueueTo = i + 1;
                }
                return true;
            }
            if (queueDrawerRowRemoveRect(row).contains(input.x, input.y)) {
                state.requestRemoveQueueIndex = i;
                return true;
            }
            state.requestPlayQueueIndex = i;
            return true;
        }
        return true;
    }

    const float windowWidth = static_cast<float>(state.windowWidth);
    if (input.y < kTitleBarHeight) {
        const Rect historyPrevious{142.0f, 7.0f, 168.0f, 33.0f};
        const Rect historyNext{170.0f, 7.0f, 196.0f, 33.0f};
        if (historyPrevious.contains(input.x, input.y)) {
            if (!state.routeBackStack.empty()) {
                state.routeForwardStack.push_back(state.route);
                state.route = state.routeBackStack.back();
                state.routeBackStack.pop_back();
                state.routeNavigatingFromHistory = true;
                markRouteBackNavigation(state);
            }
            return true;
        }
        if (historyNext.contains(input.x, input.y)) {
            if (!state.routeForwardStack.empty()) {
                state.routeBackStack.push_back(state.route);
                state.route = state.routeForwardStack.back();
                state.routeForwardStack.pop_back();
                state.routeNavigatingFromHistory = true;
            }
            return true;
        }
        const Rect catalog{204.0f, 5.0f, 434.0f, 35.0f};
        if (catalog.contains(input.x, input.y)) {
            state.route = Route::Search;
            state.searchFocused = true;
            return true;
        }
        if (Rect{windowWidth - 120.0f, 4.0f, windowWidth - 80.0f, 36.0f}.contains(input.x, input.y)) {
            state.requestWindowAction = WindowAction::Minimize;
            return true;
        }
        if (Rect{windowWidth - 80.0f, 4.0f, windowWidth - 40.0f, 36.0f}.contains(input.x, input.y)) {
            state.requestWindowAction = WindowAction::MaximizeRestore;
            return true;
        }
        if (Rect{windowWidth - 40.0f, 4.0f, windowWidth, 36.0f}.contains(input.x, input.y)) {
            state.requestWindowAction = WindowAction::Close;
            return true;
        }
    }

    const auto activateRoute = [&](Route route) {
        state.route = route;
        if (route == Route::StationMix) state.stationMixBackRoute = Route::Radio;
        if (state.route == Route::Profile && state.profileName.empty() && !state.profileLoading)
            state.requestLoadProfile = true;
        state.searchFocused = state.route == Route::Search;
        state.libraryFilterFocused = false;
        state.localFilesFilterFocused = false;
        state.youtubeUrlFocused = false;
        state.lyricsTextFocused = false;
        state.autoEqSearchFocused = false;
        state.podcastQueryFocused = false;
        state.jamInviteFocused = false;
        state.blendInviteFocused = false;
        clearProxyInputFocus(state, true);
    };
    for (std::size_t i = 0; i < kPrimaryNav.size(); ++i) {
        if (!primaryNavRow(i).contains(input.x, input.y)) continue;
        activateRoute(kPrimaryNav[i].route);
        return true;
    }
    if (moreToggleRow().contains(input.x, input.y)) {
        state.moreNavExpanded = !state.moreNavExpanded;
        return true;
    }
    const float playerTop = static_cast<float>(state.windowHeight) - kPlayerHeight;
    if (state.moreNavExpanded || moreNavActive(navigationContextRoute(state))) {
        for (std::size_t i = 0; i < kMoreNav.size(); ++i) {
            if (!moreNavRow(i, playerTop).contains(input.x, input.y)) continue;
            activateRoute(kMoreNav[i].route);
            return true;
        }
    }
    if (sidebarSettingsRow(playerTop).contains(input.x, input.y)) {
        activateRoute(Route::Settings);
        return true;
    }
    const bool showMore = state.moreNavExpanded || moreNavActive(navigationContextRoute(state));
    const float playlistTop = (showMore ? moreNavRow(kMoreNav.size() - 1, playerTop).bottom : moreToggleRow().bottom) + 12.0f;
    if (playlistTop + 40.0f <= sidebarSettingsRow(playerTop).top) {
        const Rect playlistHeader = sidebarPlaylistHeader(playlistTop);
        const Rect playlistAdd{playlistHeader.right - 26.0f, playlistHeader.top + 2.0f,
                               playlistHeader.right, playlistHeader.bottom - 2.0f};
        if (playlistAdd.contains(input.x, input.y)) {
            if (!state.playlistStoreReady) {
                state.playlistStatus = L"Playlist storage is read-only.";
            } else {
                state.playlistNameInput = L"Playlist " + std::to_wstring(state.localPlaylists.size() + 1);
                state.playlistDescriptionInput.clear();
                state.requestCreatePlaylist = true;
                state.route = Route::Playlists;
            }
            return true;
        }
        const Rect sidebarList{12.0f, playlistHeader.bottom, kSidebarWidth - 12.0f, sidebarSettingsRow(playerTop).top - 10.0f};
        if (sidebarLikedRow(sidebarList.top).contains(input.x, input.y)) {
            activateRoute(Route::LikedSongs);
            return true;
        }
        for (std::size_t i = 0; i < state.localPlaylists.size(); ++i) {
            if (!sidebarPlaylistRow(sidebarList.top, i).contains(input.x, input.y)) continue;
            state.selectedPlaylistId = state.localPlaylists[i].id;
            state.playlistNameInput = state.localPlaylists[i].name;
            state.playlistDescriptionInput = state.localPlaylists[i].description;
            state.selectedPlaylistTrack = 0;
            state.playlistStatus.clear();
            state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)] = {};
            activateRoute(Route::Playlists);
            return true;
        }
    }

    if (input.y >= playerTop) {
        if (playerBarTrackRect(state).contains(input.x, input.y)) {
            state.route = Route::NowPlaying;
            return true;
        }
        if (playerBarShuffleRect(state).contains(input.x, input.y)) {
            state.requestShuffleToggle = true;
            return true;
        }
        if (playerBarPreviousRect(state).contains(input.x, input.y)) {
            state.requestPreviousTrack = true;
            return true;
        }
        if (playerBarNextRect(state).contains(input.x, input.y)) {
            state.requestNextTrack = true;
            return true;
        }
        if (playerBarRepeatRect(state).contains(input.x, input.y)) {
            state.requestRepeatCycle = true;
            return true;
        }
        if (playerBarSocialRect(state).contains(input.x, input.y)) {
            state.route = Route::Social;
            return true;
        }
        if (playerBarVideoVisible(state) && playerBarVideoRect(state).contains(input.x, input.y)) {
            state.requestToggleVideoMode = true;
            return true;
        }
        if (playerBarLyricsRect(state).contains(input.x, input.y)) {
            state.lyricsFullscreenOpen = !state.lyricsFullscreenOpen;
            state.lyricsFullscreenScrollOffset = 0;
            state.requestToggleLyricsFullscreen = true;
            return true;
        }
        if (playerBarVisualizerRect(state).contains(input.x, input.y)) {
            state.route = Route::NowPlaying;
            return true;
        }
        if (playerBarExpandRect(state).contains(input.x, input.y)) {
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
            return true;
        }
        if (playerBarMiniPlayerRect(state).contains(input.x, input.y)) {
            state.requestMiniPlayer = true;
            return true;
        }
        if (playerBarVolumeRect(state).contains(input.x, input.y)) {
            const Rect volume = playerBarVolumeRect(state);
            const float sliderLeft = volume.left + 30.0f;
            const float sliderRight = volume.left + 108.0f;
            if (input.x < sliderLeft) {
                if (state.volumePercent > 0) {
                    state.volumeBeforeMute = state.volumePercent;
                    state.volumePercent = 0;
                } else {
                    state.volumePercent = (std::max)(1, state.volumeBeforeMute);
                }
            } else {
                state.volumePercent = std::clamp(static_cast<int>(std::lround(
                    ((input.x - sliderLeft) / (sliderRight - sliderLeft)) * 100.0f)), 0, 100);
                if (state.volumePercent > 0) state.volumeBeforeMute = state.volumePercent;
            }
            state.requestAudioSettingsChange = true;
            return true;
        }
        if (playerBarCastRect(state).contains(input.x, input.y)) {
            state.castPickerOpen = true;
            state.requestCastDiscover = true;
            return true;
        }
        if (playerBarQueueRect(state).contains(input.x, input.y)) {
            state.queueDrawerOpen = !state.queueDrawerOpen;
            return true;
        }
        if (playerBarLikeRect(state).contains(input.x, input.y) && state.playbackActive) {
            state.requestToggleLike = true;
            state.requestLikeFromPlayerBar = true;
            return true;
        }
        if (playerBarToggleRect(state).contains(input.x, input.y)) {
            if (state.playbackActive || state.playbackConnecting || !state.queueRows.empty() ||
                !state.libraryHistory.empty() || !state.likedTracks.empty()) {
                state.requestTogglePlayback = true;
                return true;
            }
            for (const auto& shelf : state.homeShelves) {
                for (const auto& card : shelf.items) {
                    if (card.isLocal() || card.kind == "song" || card.kind == "video") {
                        state.requestTogglePlayback = true;
                        return true;
                    }
                }
            }
        }
        const Rect playerSeek = playerBarSeekRect(state);
        if (playerSeek.contains(input.x, input.y) && state.playbackDurationMs > 0) {
            const float ratio = std::clamp((input.x - playerSeek.left) / playerSeek.width(), 0.0f, 1.0f);
            state.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
            state.seekFocused = true;
            state.seekFocusedInPlayerBar = true;
            return true;
        }
        if (state.searchFocused) {
            state.searchFocused = false;
            return true;
        }
        return false;
    }

    if (state.route == Route::SyncStudio) {
        state.lyricsTextFocused = false;
        for (std::size_t step = 0; step < 3; ++step) {
            if (!lyricsStepRect(content, step).contains(input.x, input.y)) continue;
            const std::size_t previous = static_cast<std::size_t>(state.lyricsEditor.step());
            setLyricsStep(state, step);
            if (step != previous) {
                state.lyricsHasFirstAnchor = false;
                state.lyricsHasSecondAnchor = false;
            }
            return true;
        }
        if (lyricsTextRect(content).contains(input.x, input.y)) {
            state.lyricsTextFocused = true;
            return true;
        }
        if (lyricsApplyRect(content).contains(input.x, input.y)) {
            if (!applyLyricsText(state)) state.lyricsStatus = L"Enter a lyric line before applying it.";
            return true;
        }
        if (lyricsAddRect(content).contains(input.x, input.y)) {
            if (!appendLyricsText(state)) state.lyricsStatus = L"Enter a lyric line before adding it.";
            return true;
        }
        if (lyricsActionRect(content).contains(input.x, input.y)) {
            if (state.lyricsEditor.step() == ot::lyrics::SyncStep::Timestamp) {
                if (!state.playbackActive || state.lyricsSelectedLine >= state.lyricsEditor.lines().size()) {
                    state.lyricsStatus = L"Select a lyric line and start playback before stamping.";
                    return true;
                }
                const auto previous = state.lyricsEditor.lines()[state.lyricsSelectedLine].timestampMs;
                if (!state.lyricsEditor.setTimestamp(state.lyricsSelectedLine, state.playbackPositionMs)) {
                    state.lyricsStatus = L"This timestamp would cross an adjacent lyric anchor.";
                    return true;
                }
                if (previous != state.playbackPositionMs) {
                    state.lyricsDirty = true;
                    state.lyricsStatus = L"Timestamp set from the playback position.";
                }
                if (!input.shiftPressed && state.lyricsSelectedLine + 1 < state.lyricsEditor.lines().size()) {
                    ++state.lyricsSelectedLine;
                    state.lyricsTextEntry = state.lyricsEditor.lines()[state.lyricsSelectedLine].text;
                }
            } else if (state.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate) {
                if (!state.lyricsHasFirstAnchor || !state.lyricsHasSecondAnchor) {
                    state.lyricsStatus = L"Shift-click two timed lyric rows to set interpolation anchors.";
                    return true;
                }
                const auto before = state.lyricsEditor.lines();
                if (!state.lyricsEditor.interpolateBetween(state.lyricsFirstAnchor, state.lyricsSecondAnchor)) {
                    state.lyricsStatus = L"Interpolation needs two ordered, timed anchors.";
                    return true;
                }
                const auto& after = state.lyricsEditor.lines();
                bool changed = before.size() != after.size();
                for (std::size_t index = 0; !changed && index < before.size(); ++index)
                    changed = before[index].timestampMs != after[index].timestampMs;
                if (changed) {
                    state.lyricsDirty = true;
                    state.lyricsStatus = L"Missing timestamps interpolated between the anchors.";
                }
            }
            return true;
        }
        if (lyricsUndoRect(content).contains(input.x, input.y)) {
            if (state.lyricsEditor.undo()) {
                state.lyricsDirty = true;
                state.lyricsStatus = L"Undid the last lyric edit. Save to update the local sidecar.";
                if (!state.lyricsEditor.lines().empty()) {
                    state.lyricsSelectedLine = std::min(state.lyricsSelectedLine,
                                                        state.lyricsEditor.lines().size() - 1);
                    state.lyricsTextEntry = state.lyricsEditor.lines()[state.lyricsSelectedLine].text;
                }
            }
            return true;
        }
        if (lyricsAlignClipboardRect(content).contains(input.x, input.y)) {
            state.requestSyncAlignClipboard = true;
            return true;
        }
        if (lyricsFetchOnlineRect(content).contains(input.x, input.y)) {
            state.requestSyncImportOnline = true;
            return true;
        }
        if (lyricsSaveRect(content).contains(input.x, input.y)) {
            if (state.currentTrackPath.empty()) {
                state.lyricsStatus = L"Play a local track before saving a lyric sidecar.";
                return true;
            }
            state.requestLyricsSave = true;
            return true;
        }
        const std::size_t first = lyricsFirstVisibleIndex(state);
        const std::size_t end = std::min(first + kLyricsVisibleLines, state.lyricsEditor.lines().size());
        for (std::size_t line = first; line < end; ++line) {
            if (!lyricsLineRect(content, line - first).contains(input.x, input.y)) continue;
            selectLyricsLine(state, line, input.shiftPressed);
            if (state.lyricsEditor.step() == ot::lyrics::SyncStep::Preview && state.playbackActive &&
                state.playbackDurationMs > 0) {
                if (const auto ts = state.lyricsEditor.lines()[line].timestampMs; ts.has_value()) {
                    state.requestSeekMs = std::clamp<int64_t>(
                        *ts + static_cast<int64_t>(state.lyricsOffsetMs), 0, state.playbackDurationMs);
                }
            }
            return true;
        }
        return false;
    }

    const Rect searchBox = searchBoxRect(content);
    if (state.route == Route::Search && searchBox.contains(input.x, input.y)) {
        state.searchFocused = true;
        return true;
    }
    if (state.route == Route::Search) {
        for (std::size_t p = 0; p < kSearchFilterModes.size(); ++p) {
            if (!searchFilterPillRect(content, p).contains(input.x, input.y)) continue;
            state.searchFocused = false;
            if (state.searchFilter != kSearchFilterModes[p].first) {
                state.searchFilter = kSearchFilterModes[p].first;
                state.searchResults.clear();
                state.searchError.clear();
                state.searchInProgress = false;
                state.searchLoadingMore = false;
                state.searchContinuation.clear();
                state.searchHasMore = false;
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                if (!state.query.empty()) state.requestSearchRefresh = true;
            }
            return true;
        }
        const ScrollMetrics searchMetrics = scrollMetrics(state, ScrollSurface::Search);
        const float searchScrollOffset = state.scrolls[scrollIndex(ScrollSurface::Search)].offset;
        if (state.searchMoodPageActive) {
            if (searchMoodBackRect(content).contains(input.x, input.y)) {
                state.searchFocused = false;
                state.searchMoodPageActive = false;
                state.searchMoodLoading = false;
                state.searchMoodShelves.clear();
                state.searchMoodError.clear();
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                return true;
            }
            if (!state.searchMoodError.empty() && searchMoodRetryRect(content, state).contains(input.x, input.y)) {
                state.searchFocused = false;
                state.requestSearchMoodParams = state.searchMoodParams;
                state.requestSearchMoodTitle = state.searchMoodTitle;
                state.requestOpenSearchMood = true;
                return true;
            }
            if (searchMetrics.viewport.contains(input.x, input.y) && !state.searchMoodLoading) {
                for (std::size_t si = 0; si < state.searchMoodShelves.size(); ++si) {
                    const auto& shelf = state.searchMoodShelves[si];
                    const std::size_t count = homeVisibleCardCount(content, shelf.items.size());
                    for (std::size_t ci = 0; ci < count; ++ci) {
                        if (!searchMoodShelfCardRect(content, si, ci, searchScrollOffset).contains(input.x, input.y))
                            continue;
                        const auto& cardItem = shelf.items[ci];
                        state.searchFocused = false;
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
                            state.artistBackRoute = Route::Search;
                            state.artistLoading = true;
                            state.artistStatus = L"Loading artist details…";
                            state.route = Route::Artist;
                        } else {
                            state.requestOpenShelfCardId = cardItem.id;
                            state.requestOpenShelfCardBrowseId = cardItem.browseId;
                            state.requestOpenShelfCardKind = cardItem.kind;
                        }
                        return true;
                    }
                }
            }
        } else if (state.query.empty() && searchMetrics.viewport.contains(input.x, input.y)) {
            if (!state.recentSearches.empty()) {
                const Rect clear = searchRecentClearRect(content);
                const Rect shiftedClear{clear.left, clear.top - searchScrollOffset, clear.right, clear.bottom - searchScrollOffset};
                if (shiftedClear.contains(input.x, input.y)) {
                    state.searchFocused = false;
                    state.recentSearches.clear();
                    state.requestSaveRecentSearches = true;
                    state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                    return true;
                }
                const auto chips = searchRecentChipRects(content, state, searchScrollOffset);
                const std::size_t count = (std::min)(chips.size(), state.recentSearches.size());
                for (std::size_t i = 0; i < count; ++i) {
                    if (searchRecentRemoveRect(chips[i]).contains(input.x, input.y)) {
                        state.searchFocused = false;
                        state.recentSearches.erase(state.recentSearches.begin() + static_cast<std::ptrdiff_t>(i));
                        state.requestSaveRecentSearches = true;
                        state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                        return true;
                    }
                    if (!searchRecentBodyRect(chips[i]).contains(input.x, input.y)) continue;
                    state.query = state.recentSearches[i].title;
                    state.searchMoodPageActive = false;
                    state.searchMoodShelves.clear();
                    state.searchMoodError.clear();
                    state.searchFilter = SearchFilterMode::YouTubeSongs;
                    state.searchResults.clear();
                    state.searchError.clear();
                    state.searchContinuation.clear();
                    state.searchHasMore = false;
                    state.searchFocused = true;
                    state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                    state.requestSearchRefresh = true;
                    return true;
                }
            }
            if (!state.searchMoodsError.empty()) {
                const Rect retry = searchMoodRetryRect(content, state);
                const Rect shiftedRetry{retry.left, retry.top - searchScrollOffset, retry.right, retry.bottom - searchScrollOffset};
                if (shiftedRetry.contains(input.x, input.y)) {
                    state.searchFocused = false;
                    state.searchMoodsLoaded = false;
                    state.requestLoadSearchMoods = true;
                    return true;
                }
            } else if (!state.searchMoodsLoading) {
                for (std::size_t i = 0; i < state.searchMoods.size(); ++i) {
                    if (!searchMoodTileRect(content, state, i, searchScrollOffset).contains(input.x, input.y)) continue;
                    state.searchFocused = false;
                    state.searchMoodPageActive = true;
                    state.searchMoodTitle = state.searchMoods[i].title;
                    state.searchMoodParams = state.searchMoods[i].params;
                    state.requestSearchMoodTitle = state.searchMoodTitle;
                    state.requestSearchMoodParams = state.searchMoodParams;
                    state.searchMoodLoading = true;
                    state.searchMoodShelves.clear();
                    state.searchMoodError.clear();
                    state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                    state.requestOpenSearchMood = true;
                    return true;
                }
            }
        }
        if (state.searchMoodPageActive || state.query.empty()) {
            if (searchMetrics.viewport.contains(input.x, input.y)) {
                state.searchFocused = false;
                return true;
            }
        } else if (!state.searchInProgress && !state.searchError.empty() &&
                   searchErrorRetryRect(content).contains(input.x, input.y)) {
            state.searchFocused = false;
            state.searchError.clear();
            state.searchResults.clear();
            state.searchHasMore = false;
            state.requestSearchRefresh = true;
            return true;
        } else {
        const auto vis = visibleSearchIndices(state);
        const int visible = visibleSearchResultCount(content, state);
        const int first = firstVisibleSearchResult(state);
        const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::Search)].offset;
        for (int i = 0; i < visible; ++i) {
            const int rowIndex = first + i;
            const Rect row = searchResultRowRect(content, rowIndex, scrollOffset);
            if (rowIndex == static_cast<int>(vis.size()) && state.searchHasMore) {
                if (row.contains(input.x, input.y)) {
                    if (!state.searchLoadingMore) state.requestSearchMore = true;
                    return true;
                }
                continue;
            }
            if (rowIndex < 0 || rowIndex >= static_cast<int>(vis.size())) continue;
            const std::size_t originalIndex = vis[static_cast<std::size_t>(rowIndex)];
            const auto& item = state.searchResults[originalIndex];
            if (!row.contains(input.x, input.y)) continue;
            const bool queueAction = searchResultQueueRect(row).contains(input.x, input.y);
            if (!queueAction && item.kind == "album") {
                openAlbumRoute(state, item.browseId, Route::Search, searchResultArtRect(row), item.coverSource);
                return true;
            }
            if (!queueAction && item.kind == "artist") {
                state.requestOpenArtistId = item.artistId.empty() ? item.browseId : item.artistId;
                state.artistBackRoute = Route::Search;
                state.artistLoading = true;
                state.artistStatus = L"Loading artist details…";
                state.route = Route::Artist;
                return true;
            }
            if (!queueAction && item.kind == "user") {
                state.profileId = item.browseId;
                state.profileName.clear();
                state.profileUsername.clear();
                state.profileImage.clear();
                state.profilePlaylists.clear();
                state.profileLoading = true;
                state.profileStatus = L"Loading Spotify profile…";
                state.requestLoadProfile = true;
                state.route = Route::Profile;
                return true;
            }
            if (!queueAction && item.kind == "playlist") {
                state.requestOpenSearchBrowseId = item.browseId;
                state.requestOpenSearchBrowseKind = item.kind;
                state.searchFocused = false;
                return true;
            }
            if (!queueAction) {
                if (!item.videoId.empty()) {
                    state.searchFocused = false;
                    state.requestPlayTrack = {};
                    state.requestPlayTrack.active = true;
                    state.requestPlayTrack.videoId = item.videoId;
                    state.requestPlayTrack.trackId = "yt:" + item.videoId;
                    state.requestPlayTrack.title = item.title;
                    state.requestPlayTrack.artist = item.artist;
                    state.requestPlayTrack.album = item.album;
                    state.requestPlayTrack.coverSource = item.coverSource;
                    state.requestPlayTrack.durationMs = item.durationMs;
                    return true;
                }
                continue;
            }
            if (item.kind == "album" || item.kind == "playlist") {
                state.requestOpenSearchBrowseId = item.browseId;
                state.requestOpenSearchBrowseKind = item.kind;
            } else if (item.kind == "artist") {
                state.requestOpenArtistId = item.artistId.empty() ? item.browseId : item.artistId;
                state.artistBackRoute = Route::Search;
                state.artistLoading = true;
                state.artistStatus = L"Loading artist details…";
                state.route = Route::Artist;
            } else if (item.kind == "user") {
                state.profileId = item.browseId;
                state.profileName.clear();
                state.profileUsername.clear();
                state.profileImage.clear();
                state.profilePlaylists.clear();
                state.profileLoading = true;
                state.profileStatus = L"Loading Spotify profile…";
                state.requestLoadProfile = true;
                state.route = Route::Profile;
            } else if (item.kind == "musicbrainz" || item.kind == "lyrics") {
                state.query = item.kind == "lyrics" && !item.artist.empty()
                                  ? (item.title + L" " + item.artist)
                                  : item.title;
                state.searchFilter = SearchFilterMode::YouTubeAll;
                state.searchContinuation.clear();
                state.searchHasMore = false;
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                state.requestSearchRefresh = true;
            } else {
                queueSearchResult(state, originalIndex);
            }
            return true;
        }
        }
    }
    if (state.route == Route::Home) {
        const float homeScroll = state.scrolls[scrollIndex(ScrollSurface::Home)].offset;
        if (homeHeroActionRect(content, homeScroll).contains(input.x, input.y)) {
            auto playHeroRow = [&](const std::string& id, std::wstring_view title, std::wstring_view artist,
                                   std::wstring_view album, std::wstring_view localPath, std::wstring_view cover,
                                   int64_t durationMs) {
                if (!localPath.empty()) {
                    state.requestPlaybackPath = std::wstring(localPath);
                    state.requestPlaybackTitle = std::wstring(title);
                    state.requestPlaybackArtist = std::wstring(artist);
                    state.requestPlaybackDurationMs = durationMs;
                } else {
                    state.requestPlayTrack = {};
                    state.requestPlayTrack.active = true;
                    state.requestPlayTrack.trackId = id;
                    if (id.rfind("yt:", 0) == 0) state.requestPlayTrack.videoId = id.substr(3);
                    state.requestPlayTrack.title = std::wstring(title);
                    state.requestPlayTrack.artist = std::wstring(artist);
                    state.requestPlayTrack.album = std::wstring(album);
                    state.requestPlayTrack.coverSource = std::wstring(cover);
                    state.requestPlayTrack.durationMs = durationMs;
                }
            };
            if (state.playbackActive) {
                state.requestTogglePlayback = true;
            } else if (!state.libraryHistory.empty()) {
                const auto& item = state.libraryHistory.front();
                playHeroRow(item.id, item.track, item.artist, item.album, item.localPath, item.coverSource,
                            item.durationMs);
            } else if (!state.likedTracks.empty()) {
                const auto& item = state.likedTracks.front();
                playHeroRow(item.id, item.title, item.artist, item.album, item.localPath, item.coverSource,
                            item.durationMs);
            } else if (!state.queueRows.empty()) {
                state.requestTogglePlayback = true;
            } else {
                bool foundPlayable = false;
                for (const auto& shelf : state.homeShelves) {
                    for (const auto& card : shelf.items) {
                        if (card.isLocal() || card.kind == "song" || card.kind == "video") {
                            state.requestTogglePlayback = true;
                            foundPlayable = true;
                            break;
                        }
                    }
                    if (foundPlayable) break;
                }
                if (!foundPlayable) {
                    state.route = Route::Search;
                    state.searchFocused = true;
                }
            }
            return true;
        }
        const auto shortcuts = homeShortcuts(state);
        for (std::size_t i = 0; i < shortcuts.size(); ++i) {
            if (!homeShortcutRect(content, i, homeScroll).contains(input.x, input.y)) continue;
            const auto& shortcut = shortcuts[i];
            state.route = shortcut.route;
            if (!shortcut.playlistId.empty()) {
                const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                    [&](const LocalPlaylistRowState& item) { return item.id == shortcut.playlistId; });
                if (playlist != state.localPlaylists.end()) {
                    state.selectedPlaylistId = playlist->id;
                    state.playlistNameInput = playlist->name;
                    state.playlistDescriptionInput = playlist->description;
                    state.selectedPlaylistTrack = 0;
                    state.playlistStatus.clear();
                    state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)] = {};
                }
            } else if (shortcut.route == Route::Library) {
                state.libraryTab = LibraryTab::Tracks;
                state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
            } else if (shortcut.route == Route::Search) {
                state.searchFocused = true;
            }
            return true;
        }
        if (!state.libraryHistory.empty() &&
            homeSectionActionRect(content, homeRecentTop(state, content) - homeScroll).contains(input.x, input.y)) {
            state.route = Route::Library;
            state.libraryTab = LibraryTab::History;
            state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
            return true;
        }
        if (homeSectionActionRect(content, homeMadeForYouTop(state, content) - homeScroll).contains(input.x, input.y)) {
            state.route = Route::SmartLists;
            return true;
        }
        if (homeCreateBlendCardRect(state, content, homeScroll).contains(input.x, input.y)) {
            state.route = Route::Social;
            return true;
        }
        const std::size_t playlistCards = homePlaylistCardCount(state);
        if (playlistCards > 0 &&
            homeSectionActionRect(content, homeYourPlaylistsTop(state, content) - homeScroll).contains(input.x, input.y)) {
            state.route = Route::Library;
            state.libraryTab = LibraryTab::Playlists;
            state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
            return true;
        }
        if (isSupportCardVisible(state)) {
            if (homeSupportGitHubRect(content, state, homeScroll).contains(input.x, input.y)) {
                state.requestOpenGitHub = true;
                return true;
            }
            if (homeSupportDismissRect(content, state, homeScroll).contains(input.x, input.y)) {
                state.requestDismissSupportCard = true;
                state.supportCardHiddenAt = state.nowUnixSeconds > 0 ? state.nowUnixSeconds : 1;
                return true;
            }
        }
        if (!state.libraryHistory.empty()) {
            const std::size_t count = homeVisibleCardCount(content, state.libraryHistory.size());
            for (std::size_t i = 0; i < count; ++i) {
                if (!homeHistoryCardRect(state, content, i, homeScroll).contains(input.x, input.y)) continue;
                const auto& item = state.libraryHistory[i];
                if (item.isLocal()) {
                    state.requestPlaybackPath = item.localPath;
                    state.requestPlaybackTitle = item.track;
                    state.requestPlaybackArtist = item.artist;
                    state.requestPlaybackDurationMs = item.durationMs;
                } else {
                    state.requestPlayTrack = {};
                    state.requestPlayTrack.active = true;
                    state.requestPlayTrack.trackId = item.id;
                    state.requestPlayTrack.title = item.track;
                    state.requestPlayTrack.artist = item.artist;
                    state.requestPlayTrack.album = item.album;
                    state.requestPlayTrack.coverSource = item.coverSource;
                    state.requestPlayTrack.durationMs = item.durationMs;
                }
                return true;
            }
        }
        for (std::size_t i = 0; i < homeVisibleCardCount(content, playlistCards); ++i) {
            if (!homePlaylistCardRect(state, content, i, homeScroll).contains(input.x, input.y)) continue;
            const bool hasLikedCard = (!state.likedTracks.empty() || state.localPlaylists.empty());
            if (hasLikedCard && i == 0) {
                state.route = Route::LikedSongs;
                return true;
            }
            const std::size_t playlistIndex = i - (hasLikedCard ? 1u : 0u);
            if (playlistIndex < state.localPlaylists.size()) {
                const auto& playlist = state.localPlaylists[playlistIndex];
                const Rect card = homePlaylistCardRect(state, content, i, homeScroll);
                armSharedCoverFlight(state, Route::Playlists, homeCardCoverRect(card),
                                     playlistCoverSource(playlist));
                state.route = Route::Playlists;
                state.selectedPlaylistId = playlist.id;
                state.playlistNameInput = playlist.name;
                state.playlistDescriptionInput = playlist.description;
                state.selectedPlaylistTrack = 0;
                state.playlistStatus.clear();
                state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)] = {};
            }
            return true;
        }
        for (std::size_t si = 0; si < state.homeShelves.size(); ++si) {
            const auto& shelf = state.homeShelves[si];
            const std::size_t maxCards = homeVisibleCardCount(content, shelf.items.size());
            for (std::size_t ci = 0; ci < maxCards; ++ci) {
                if (!homeShelfCardRect(state, content, si, ci, homeScroll).contains(input.x, input.y)) continue;
                const auto& cardItem = shelf.items[ci];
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
                } else {
                    if (cardItem.kind == "artist") {
                        state.requestOpenArtistId = !cardItem.browseId.empty() ? cardItem.browseId : cardItem.id;
                        state.artistBackRoute = Route::Home;
                        state.artistLoading = true;
                        state.artistStatus = L"Loading artist details…";
                        state.route = Route::Artist;
                    } else {
                        state.requestOpenShelfCardId = cardItem.id;
                        state.requestOpenShelfCardBrowseId = cardItem.browseId;
                        state.requestOpenShelfCardKind = cardItem.kind;
                    }
                }
                return true;
            }
        }
    }
    if (state.route == Route::Artist) {
        if (artistBackRect(content).contains(input.x, input.y)) {
            markRouteBackNavigation(state);
            state.route = state.artistBackRoute;
            return true;
        }
        if (artistQueueTopTracksRect(content).contains(input.x, input.y)) {
            if (!state.artistTopTracks.empty()) state.requestArtistQueueTopTracks = true;
            return true;
        }
        for (std::size_t index = 0; index < state.artistAlbums.size() && index < 3; ++index) {
            if (state.artistAlbums[index].id.empty() ||
                !artistReleaseRect(content, index, false, state.artistAlbums.size()).contains(input.x, input.y))
                continue;
            const auto& release = state.artistAlbums[index];
            openAlbumRoute(state, release.id, Route::Artist,
                           artistReleaseCoverRect(artistReleaseRect(content, index, false,
                                                                    state.artistAlbums.size())),
                           release.cover, 3.0f);
            return true;
        }
        for (std::size_t index = 0; index < state.artistSingles.size() && index < 3; ++index) {
            if (state.artistSingles[index].id.empty() ||
                !artistReleaseRect(content, index, true, state.artistAlbums.size()).contains(input.x, input.y))
                continue;
            const auto& release = state.artistSingles[index];
            openAlbumRoute(state, release.id, Route::Artist,
                           artistReleaseCoverRect(artistReleaseRect(content, index, true,
                                                                    state.artistAlbums.size())),
                           release.cover, 3.0f);
            return true;
        }
        for (std::size_t index = 0; index < state.artistSimilar.size() && index < 4; ++index) {
            if (!artistSimilarRect(content, index).contains(input.x, input.y)) continue;
            state.requestOpenArtistName = state.artistSimilar[index];
            state.artistName = state.artistSimilar[index];
            state.artistId.clear();
            state.artistLoading = true;
            state.artistStatus = L"Loading artist details…";
            return true;
        }
        return true;
    }
    if (state.route == Route::Profile) {
        for (std::size_t i = 0; i < state.profilePlaylists.size() && i < 6; ++i) {
            if (!profilePlaylistRect(content, i).contains(input.x, input.y)) continue;
            const auto& playlist = state.profilePlaylists[i];
            openAlbumRoute(state, playlist.id, Route::Profile,
                           profilePlaylistCoverRect(profilePlaylistRect(content, i)), playlist.cover);
            return true;
        }
        return true;
    }
    if (state.route == Route::Stats) {
        for (std::size_t index = 0; index < 3; ++index) {
            if (!listeningStatsRangeRect(content, index).contains(input.x, input.y)) continue;
            state.listeningStatsRange = static_cast<int>(index);
            return true;
        }
        if (listeningStatsYearReviewRect(content).contains(input.x, input.y)) {
            state.requestOpenYearReview = true;
            return true;
        }
        if (listeningStatsLastfmImportRect(content).contains(input.x, input.y)) {
            state.requestImportLastfmHistory = true;
            return true;
        }
        if (listeningStatsLastfmClearRect(content).contains(input.x, input.y)) {
            if (state.lastfmImportedCount > 0) state.requestClearLastfmHistory = true;
            return true;
        }
        if (listeningStatsListenBrainzImportRect(content).contains(input.x, input.y)) {
            state.requestImportListenBrainzHistory = true;
            return true;
        }
        if (listeningStatsListenBrainzClearRect(content).contains(input.x, input.y)) {
            if (state.listenBrainzImportedCount > 0) state.requestClearListenBrainzHistory = true;
            return true;
        }
        return true;
    }
    if (state.route == Route::LocalFiles) {
        const float offset = state.scrolls[scrollIndex(ScrollSurface::LocalFiles)].offset;
        if (localFilesAddFolderRect(content).contains(input.x, input.y)) {
            state.requestChooseLocalFilesFolder = true;
            return true;
        }
        if (localFilesRescanRect(content).contains(input.x, input.y)) {
            state.requestRescanLocalFiles = true;
            return true;
        }
        if (localFilesFilterRect(content).contains(input.x, input.y)) {
            state.localFilesFilterFocused = true;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            return true;
        }
        state.localFilesFilterFocused = false;
        constexpr std::array<LocalFilesTab, 4> tabs{{LocalFilesTab::Songs, LocalFilesTab::Albums,
                                                     LocalFilesTab::Artists, LocalFilesTab::Folders}};
        for (std::size_t tab = 0; tab < tabs.size(); ++tab) {
            if (!localFilesTabRect(content, tab).contains(input.x, input.y)) continue;
            if (state.localFilesTab != tabs[tab]) {
                state.localFilesTab = tabs[tab];
                state.localFilesSelectedGroup.clear();
                state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
                state.requestLocalFilesPreferencesChange = true;
            }
            return true;
        }
        for (std::size_t i = 0; i < state.localFilesFolders.size() && i < 3; ++i) {
            const Rect chip = localFilesFolderChipRect(content, i);
            if (!chip.contains(input.x, input.y)) continue;
            if (input.x >= chip.right - 30.0f) {
                state.requestRemoveLocalFilesFolder = state.localFilesFolders[i];
            } else {
                state.localFilesTab = LocalFilesTab::Folders;
                state.localFilesCurrentFolder = state.localFilesFolders[i];
                state.localFilesSelectedGroup.clear();
                state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
                state.requestLocalFilesPreferencesChange = true;
            }
            return true;
        }
        if (!state.localFilesSelectedGroup.empty() &&
            Rect{content.left, content.top + 218.0f, content.left + 220.0f, content.top + 244.0f}
                .contains(input.x, input.y)) {
            state.localFilesSelectedGroup.clear();
            state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
            return true;
        }
        const bool groupPage = (state.localFilesTab == LocalFilesTab::Albums ||
                                state.localFilesTab == LocalFilesTab::Artists) &&
                               state.localFilesSelectedGroup.empty();
        const auto groups = groupPage
            ? buildLocalFileGroups(state, state.localFilesTab == LocalFilesTab::Albums)
            : std::vector<LocalFileGroupSummary>{};
        if (groupPage) {
            for (std::size_t i = 0; i < groups.size(); ++i) {
                if (!localFilesCardRect(content, static_cast<int>(i), offset).contains(input.x, input.y)) continue;
                state.localFilesSelectedGroup = groups[i].name;
                state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
                return true;
            }
        }

        int rowOffset = 0;
        if (state.localFilesTab == LocalFilesTab::Folders) {
            const auto folders = localFileChildFolders(state);
            for (std::size_t i = 0; i < folders.size(); ++i) {
                if (!localFilesRowRect(content, static_cast<int>(i), offset).contains(input.x, input.y)) continue;
                state.localFilesCurrentFolder = folders[i];
                state.localFilesSelectedGroup.clear();
                state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
                state.requestLocalFilesPreferencesChange = true;
                return true;
            }
            rowOffset = static_cast<int>(folders.size());
        }
        const auto tracks = visibleLocalFileTrackIndices(state);
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const Rect row = groupPage ? localFilesCardRect(content, static_cast<int>(i), offset)
                                       : localFilesRowRect(content, rowOffset + static_cast<int>(i), offset);
            if (!row.contains(input.x, input.y)) continue;
            const auto& track = state.localFileTracks[tracks[i]];
            state.requestPlaybackPath = track.path;
            state.requestPlaybackTitle = track.title;
            state.requestPlaybackArtist = track.artist;
            state.requestPlaybackDurationMs = track.durationMs;
            return true;
        }
        if (state.localFilesTab == LocalFilesTab::Folders &&
            Rect{content.left, content.top + 218.0f, content.left + 220.0f, content.top + 244.0f}
                .contains(input.x, input.y)) {
            state.localFilesCurrentFolder.clear();
            state.scrolls[scrollIndex(ScrollSurface::LocalFiles)] = {};
            state.requestLocalFilesPreferencesChange = true;
            return true;
        }
        return true;
    }
    if (state.route == Route::Radio) {
        if (state.radioCustomDialogOpen) {
            const Rect panel = radioCustomPanelRect(content);
            if (radioCustomNameRect(panel).contains(input.x, input.y)) {
                state.radioCustomNameFocused = true;
                state.radioCustomUrlFocused = false;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (radioCustomUrlRect(panel).contains(input.x, input.y)) {
                state.radioCustomNameFocused = false;
                state.radioCustomUrlFocused = true;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (radioCustomCancelRect(panel).contains(input.x, input.y) || !panel.contains(input.x, input.y)) {
                state.radioCustomDialogOpen = false;
                state.radioCustomNameFocused = false;
                state.radioCustomUrlFocused = false;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (radioCustomSaveRect(panel).contains(input.x, input.y)) {
                std::wstring url = state.radioCustomUrl;
                std::transform(url.begin(), url.end(), url.begin(), [](wchar_t ch) { return std::towlower(ch); });
                if (state.radioCustomName.empty()) state.radioSearchStatus = L"Enter a name for this station.";
                else if (!(url.starts_with(L"http://") || url.starts_with(L"https://")))
                    state.radioSearchStatus = L"Use a valid HTTP or HTTPS stream URL.";
                else {
                    state.radioCustomDialogOpen = false;
                    state.radioCustomNameFocused = false;
                    state.radioCustomUrlFocused = false;
                    state.requestRadioSaveCustomStation = true;
                }
                return true;
            }
            return true;
        }
        if (state.radioCountryMenuOpen) {
            bool selected = false;
            for (std::size_t i = 0; i < kRadioCountries.size(); ++i) {
                if (!radioCountryOptionRect(state, content, i).contains(input.x, input.y)) continue;
                state.radioCountryCode = std::string(kRadioCountries[i].first);
                state.radioCountryMenuOpen = false;
                state.radioTab = RadioTab::Discover;
                state.radioSearchOffset = 0;
                state.scrolls[scrollIndex(ScrollSurface::Radio)] = {};
                if (!state.radioLoading) state.requestRadioSearch = true;
                selected = true;
                break;
            }
            if (!selected && !radioCountryRect(state, content).contains(input.x, input.y))
                state.radioCountryMenuOpen = false;
            if (selected) return true;
        }
        if (!state.savedStationMixes.empty()) {
            const int columns = radioStationMixColumnCount(content);
            const std::size_t pageCount = (state.savedStationMixes.size() + static_cast<std::size_t>(columns) - 1) /
                                          static_cast<std::size_t>(columns);
            const std::size_t page = std::min(static_cast<std::size_t>((std::max)(0, state.stationMixCarouselPage)),
                                              pageCount - 1);
            const std::size_t start = page * static_cast<std::size_t>(columns);
            const std::size_t end = (std::min)(state.savedStationMixes.size(), start + static_cast<std::size_t>(columns));
            if (pageCount > 1 && radioStationMixPreviousRect(content).contains(input.x, input.y)) {
                state.stationMixCarouselPage = static_cast<int>(page > 0 ? page - 1 : page);
                return true;
            }
            if (pageCount > 1 && radioStationMixNextRect(content).contains(input.x, input.y)) {
                state.stationMixCarouselPage = static_cast<int>((std::min)(page + 1, pageCount - 1));
                return true;
            }
            for (std::size_t i = start; i < end; ++i) {
                const Rect card = radioStationMixCardRect(content, i - start);
                if (radioStationMixEditRect(card).contains(input.x, input.y)) {
                    openStationMixDraft(state, state.savedStationMixes[i], Route::Radio, false);
                    return true;
                }
                if (card.contains(input.x, input.y)) {
                    openStationMixDraft(state, state.savedStationMixes[i], Route::Radio, true);
                    return true;
                }
            }
        }
        if (radioStationMixButtonRect(content).contains(input.x, input.y)) {
            state.radioSearchFocused = false;
            state.radioCountryMenuOpen = false;
            state.stationMixDraft = {};
            state.stationMixDraftSeedsDirty = false;
            state.stationMixSearchResults.clear();
            state.stationMixSearchLoading = false;
            state.stationMixSearchScheduledAtMs = 0;
            ++state.stationMixSearchRequestId;
            state.stationMixName.clear();
            state.stationMixArtist.clear();
            state.stationMixTags.clear();
            state.stationMixEraFrom.clear();
            state.stationMixEraTo.clear();
            state.stationMixDiscovery = 45;
            state.stationMixCarouselPage = 0;
            state.stationMixRecordings.clear();
            state.stationMixStatus.clear();
            state.stationMixQueueOnComplete = false;
            state.stationMixBackRoute = Route::Radio;
            state.route = Route::StationMix;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            return true;
        }
        if (radioCustomButtonRect(state, content).contains(input.x, input.y)) {
            state.radioSearchFocused = false;
            state.radioCustomNameFocused = true;
            state.radioCustomUrlFocused = false;
            state.radioCustomDialogOpen = true;
            state.radioCustomName.clear();
            state.radioCustomUrl.clear();
            state.radioSearchStatus.clear();
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            return true;
        }
        if (radioSearchRect(state, content).contains(input.x, input.y)) {
            state.radioSearchFocused = true;
            state.radioCountryMenuOpen = false;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            return true;
        }
        if (radioSearchButtonRect(state, content).contains(input.x, input.y)) {
            state.radioSearchFocused = false;
            state.radioCountryMenuOpen = false;
            if (!state.radioLoading) {
                state.radioSearchOffset = 0;
                state.scrolls[scrollIndex(ScrollSurface::Radio)] = {};
                state.requestRadioSearch = true;
            }
            return true;
        }
        if (radioCountryRect(state, content).contains(input.x, input.y)) {
            state.radioSearchFocused = false;
            state.radioCountryMenuOpen = !state.radioCountryMenuOpen;
            state.keyboardFocusActive = false;
            state.keyboardFocusIndex = -1;
            return true;
        }
        constexpr std::array<RadioTab, 3> tabs{{RadioTab::Discover, RadioTab::Favorites, RadioTab::Recent}};
        for (std::size_t i = 0; i < tabs.size(); ++i) {
            if (!radioTabRect(state, content, i).contains(input.x, input.y)) continue;
            state.radioSearchFocused = false;
            state.radioCountryMenuOpen = false;
            state.radioTab = tabs[i];
            state.scrolls[scrollIndex(ScrollSurface::Radio)] = {};
            if (state.radioTab == RadioTab::Discover && state.radioStations.empty() && !state.radioLoading &&
                state.radioSearchStatus.empty()) state.requestRadioSearch = true;
            return true;
        }
        for (std::size_t i = 0; i < kRadioGenres.size(); ++i) {
            if (!radioGenreRect(state, content, i).contains(input.x, input.y)) continue;
            state.radioActiveTag = state.radioActiveTag == kRadioGenres[i].first ? L"" : kRadioGenres[i].first;
            state.radioTab = RadioTab::Discover;
            state.radioSearchOffset = 0;
            state.scrolls[scrollIndex(ScrollSurface::Radio)] = {};
            if (!state.radioLoading) state.requestRadioSearch = true;
            return true;
        }
        const auto& stations = visibleRadioStations(state);
        const float offset = state.scrolls[scrollIndex(ScrollSurface::Radio)].offset;
        const VisibleRows range = visibleRows(state, ScrollSurface::Radio);
        const int stationColumns = radioColumnCount(content);
        const int firstStation = range.first * stationColumns;
        const int endStation = (std::min)(static_cast<int>(stations.size()),
                                          (range.first + range.count) * stationColumns);
        for (int i = firstStation; i < endStation; ++i) {
            const Rect card = radioStationCardRect(state, content, static_cast<std::size_t>(i), offset);
            if (radioStationFavoriteRect(card).contains(input.x, input.y)) {
                state.requestToggleRadioFavoriteIndex = i;
                return true;
            }
            if (card.contains(input.x, input.y)) {
                state.requestPlayRadioIndex = i;
                return true;
            }
        }
        if (state.radioTab == RadioTab::Discover && state.radioHasMore && !stations.empty()) {
            const int columns = radioColumnCount(content);
            const std::size_t rows = (stations.size() + static_cast<std::size_t>(columns) - 1) /
                                     static_cast<std::size_t>(columns);
            if (radioLoadMoreRect(state, content, rows, offset).contains(input.x, input.y)) {
                if (!state.radioLoading) state.requestRadioLoadMore = true;
                return true;
            }
        }
        return true;
    }
    if (state.route == Route::Album) {
        if (albumBackRect(content).contains(input.x, input.y)) {
            if (state.coverFlightArmed && !state.coverFlightSource.empty()) {
                state.coverFlightReverse = true;
                if (!state.albumCover.empty()) state.coverFlightSource = state.albumCover;
                state.coverFlightStartedAtMs = 0;
            }
            markRouteBackNavigation(state);
            state.route = state.albumBackRoute;
            return true;
        }
        if (albumQueueRect(content, state.albumIsPlaylist).contains(input.x, input.y)) {
            if (!state.albumLoading && !state.albumTracks.empty()) state.requestQueueAlbumAll = true;
            return true;
        }
        if (state.albumIsPlaylist && albumSpotifyOpenRect(content).contains(input.x, input.y)) {
            state.requestOpenSpotifyPlaylistId = state.albumId;
            return true;
        }
        const float offset = state.scrolls[scrollIndex(ScrollSurface::Album)].offset;
        const VisibleRows range = visibleRows(state, ScrollSurface::Album);
        for (int i = range.first; i < range.first + range.count; ++i) {
            const Rect row = albumTrackRowRect(content, i, offset);
            if (!row.contains(input.x, input.y)) continue;
            const auto& track = state.albumTracks[static_cast<std::size_t>(i)];
            if (!track.localPath.empty()) {
                state.requestPlaybackPath = track.localPath;
                state.requestPlaybackTitle = track.title;
                state.requestPlaybackArtist = track.artist;
                state.requestPlaybackDurationMs = track.durationMs;
            } else {
                state.requestPlayAlbumTrackIndex = i;
            }
            return true;
        }
        return true;
    }
    if (state.route == Route::NewReleases) {
        const float offset = state.scrolls[scrollIndex(ScrollSurface::NewReleases)].offset;
        for (std::size_t i = 0; i < state.newReleases.size(); ++i) {
            if (!newReleaseCardRect(content, i, offset).contains(input.x, input.y)) continue;
            const auto& release = state.newReleases[i];
            if (release.kind == "album") {
                openAlbumRoute(state, release.id, Route::NewReleases,
                               newReleaseArtRect(content, i, offset), release.coverSource);
            } else {
                state.query = release.searchQuery.empty() ? release.title : release.searchQuery;
                state.searchFilter = release.kind == "artist" ? SearchFilterMode::YouTubeArtists
                                   : release.kind == "playlist" ? SearchFilterMode::YouTubePlaylists
                                                                  : SearchFilterMode::YouTubeSongs;
                state.searchResults.clear();
                state.searchError.clear();
                state.searchHasMore = false;
                state.route = Route::Search;
            }
            return true;
        }
        return true;
    }
    if (state.route == Route::YearReview) {
        if (yearReviewBackRect(content).contains(input.x, input.y)) {
            markRouteBackNavigation(state);
            state.route = Route::Library;
            return true;
        }
        if (yearReviewPreviousRect(content).contains(input.x, input.y)) {
            if (!state.yearReviewSlides.empty()) {
                const int last = static_cast<int>(state.yearReviewSlides.size()) - 1;
                state.yearReviewSlide = (state.yearReviewSlide + last) % (last + 1);
                state.yearReviewSlideStartedAtMs = state.animationTimeMs;
            }
            return true;
        }
        if (yearReviewNextRect(content).contains(input.x, input.y)) {
            if (!state.yearReviewSlides.empty()) {
                const int last = static_cast<int>(state.yearReviewSlides.size()) - 1;
                state.yearReviewSlide = (state.yearReviewSlide + 1) % (last + 1);
                state.yearReviewSlideStartedAtMs = state.animationTimeMs;
            }
            return true;
        }
        if (yearReviewLocalExportRect(content).contains(input.x, input.y)) {
            if (!state.yearReviewTracks.empty()) state.requestYearReviewLocalExport = true;
            return true;
        }
        if (yearReviewSpotifyExportRect(content).contains(input.x, input.y)) {
            if (!state.yearReviewTracks.empty() && !state.yearReviewExportBusy)
                state.requestYearReviewSpotifyExport = true;
            return true;
        }
        return true;
    }
    if (state.route == Route::SmartLists) {
        if (smartListsBackRect(content).contains(input.x, input.y)) {
            markRouteBackNavigation(state);
            state.route = Route::Library;
            state.smartListNameFocused = false;
            state.smartListValueFocused = false;
            return true;
        }
        if (smartListsStationMixRect(content).contains(input.x, input.y)) {
            state.stationMixDraft = {};
            state.stationMixDraftSeedsDirty = false;
            state.stationMixSearchResults.clear();
            state.stationMixSearchLoading = false;
            state.stationMixSearchScheduledAtMs = 0;
            ++state.stationMixSearchRequestId;
            state.stationMixName.clear();
            state.stationMixArtist.clear();
            state.stationMixTags.clear();
            state.stationMixEraFrom.clear();
            state.stationMixEraTo.clear();
            state.stationMixDiscovery = 45;
            state.stationMixCarouselPage = 0;
            state.stationMixRecordings.clear();
            state.stationMixStatus.clear();
            state.stationMixQueueOnComplete = false;
            state.stationMixBackRoute = Route::SmartLists;
            state.route = Route::StationMix;
            return true;
        }
        if (smartListsCreateRect(content).contains(input.x, input.y)) {
            state.requestSmartListAdd = true;
            return true;
        }
        if (smartListsNameRect(content).contains(input.x, input.y)) {
            state.smartListNameFocused = true;
            state.smartListValueFocused = false;
            return true;
        }
        if (smartListsImportRect(content).contains(input.x, input.y)) {
            state.requestSmartListImport = true;
            return true;
        }
        if (smartListsExportRect(content).contains(input.x, input.y)) {
            state.requestSmartListExport = true;
            return true;
        }
        if (smartListsAddGroupRect(content).contains(input.x, input.y)) {
            state.smartListAnyGroup = !state.smartListAnyGroup;
            state.requestSmartListToggleGroup = true;
            return true;
        }
        if (smartListsAddRuleRect(content).contains(input.x, input.y)) {
            state.requestSmartListAddRule = true;
            return true;
        }
        if (smartListsFieldRect(content).contains(input.x, input.y)) {
            static constexpr std::array<std::string_view, 6> fields = {"plays", "title", "artist", "album", "year", "bpm"};
            const auto found = std::find(fields.begin(), fields.end(), state.smartListField);
            const std::size_t next = found == fields.end() ? 0 : (static_cast<std::size_t>(found - fields.begin()) + 1) % fields.size();
            state.smartListField = fields[next];
            return true;
        }
        if (smartListsOperatorRect(content).contains(input.x, input.y)) {
            static constexpr std::array<std::string_view, 6> ops = {"gt", "lt", "eq", "contains", "is", "known"};
            const auto found = std::find(ops.begin(), ops.end(), state.smartListOperator);
            const std::size_t next = found == ops.end() ? 0 : (static_cast<std::size_t>(found - ops.begin()) + 1) % ops.size();
            state.smartListOperator = ops[next];
            return true;
        }
        if (smartListsValueRect(content).contains(input.x, input.y)) {
            state.smartListNameFocused = false;
            state.smartListValueFocused = true;
            return true;
        }
        if (smartListsDeleteRect(content).contains(input.x, input.y) &&
            state.smartListSelectedIndex >= 0 && state.smartListSelectedIndex < static_cast<int>(state.smartRuleLists.size())) {
            state.requestSmartListDelete = true;
            return true;
        }
        const Rect listPane{content.left, content.top + 66.0f, content.left + smartListPaneWidth(content) + 12.0f, content.bottom - 14.0f};
        if (listPane.contains(input.x, input.y)) {
            const int index = static_cast<int>((input.y - (listPane.top + 52.0f)) / 48.0f);
            if (index >= 0 && index < static_cast<int>(state.smartRuleLists.size())) {
                state.smartListSelectedIndex = index;
                state.requestSmartListSave = true;
                return true;
            }
        }
        return true;
    }
    if (state.route == Route::StationMix) {
        state.stationMixNameFocused = false;
        state.stationMixArtistFocused = false;
        state.stationMixTagsFocused = false;
        state.stationMixEraFromFocused = false;
        state.stationMixEraToFocused = false;
        if (stationMixBackRect(content).contains(input.x, input.y)) {
            markRouteBackNavigation(state);
            state.route = state.stationMixBackRoute;
            return true;
        }
        if (stationMixNameRect(content).contains(input.x, input.y)) {
            state.stationMixNameFocused = true;
            return true;
        }
        if (stationMixArtistRect(content).contains(input.x, input.y)) {
            state.stationMixArtistFocused = true;
            return true;
        }
        if (stationMixTagsRect(content).contains(input.x, input.y)) {
            state.stationMixTagsFocused = true;
            return true;
        }
        if (stationMixSearchButtonRect(content).contains(input.x, input.y)) {
            if (!state.stationMixArtist.empty() && !state.stationMixSearchLoading) {
                state.stationMixSearchResults.clear();
                state.requestStationMixSearch = true;
            }
            return true;
        }
        for (std::size_t i = 0; i < stationMixSearchResultCount(state, content); ++i) {
            if (!stationMixSearchResultRect(content, i).contains(input.x, input.y)) continue;
            addStationMixSearchResult(state, i);
            return true;
        }
        const auto visibleSeeds = stationMixEffectiveSeeds(state);
        for (std::size_t i = 0; i < visibleSeeds.size(); ++i) {
            if (!stationMixSeedChipRect(content, i, visibleSeeds.size()).contains(input.x, input.y)) continue;
            removeStationMixSeed(state, i);
            return true;
        }
        for (std::size_t i = 0; i < kStationMixGenres.size(); ++i) {
            if (!stationMixGenreRect(content, i).contains(input.x, input.y)) continue;
            const auto currentSeeds = stationMixEffectiveSeeds(state);
            const auto existing = std::find_if(currentSeeds.begin(), currentSeeds.end(),
                [&](const StationMixSeedUiState& seed) {
                    return seed.kind == 2 && stationMixSameSeedName(seed.name, kStationMixGenres[i]);
                });
            if (existing != currentSeeds.end()) {
                removeStationMixSeed(state, static_cast<std::size_t>(existing - currentSeeds.begin()));
            } else if (currentSeeds.size() >= 5) {
                state.stationMixStatus = L"Maximum five seeds allowed.";
            } else {
                if (!state.stationMixTags.empty()) state.stationMixTags += L", ";
                state.stationMixTags += kStationMixGenres[i];
                state.stationMixDraftSeedsDirty = true;
                state.stationMixStatus.clear();
            }
            return true;
        }
        for (std::size_t i = 0; i < kStationMixMoods.size(); ++i) {
            if (!stationMixMoodRect(content, i).contains(input.x, input.y)) continue;
            const auto currentSeeds = stationMixEffectiveSeeds(state);
            const auto existing = std::find_if(currentSeeds.begin(), currentSeeds.end(),
                [&](const StationMixSeedUiState& seed) {
                    return seed.kind == 3 && stationMixSameSeedName(seed.name, kStationMixMoods[i]);
                });
            if (existing != currentSeeds.end()) {
                removeStationMixSeed(state, static_cast<std::size_t>(existing - currentSeeds.begin()));
            } else {
                if (currentSeeds.size() >= 5) {
                    state.stationMixStatus = L"Maximum five seeds allowed.";
                    return true;
                }
                StationMixSeedUiState mood;
                mood.kind = 3;
                mood.name = std::wstring(kStationMixMoods[i]);
                state.stationMixDraft.seeds.push_back(std::move(mood));
                state.stationMixDraftSeedsDirty = true;
                state.stationMixStatus.clear();
            }
            return true;
        }
        if (stationMixDiscoveryRect(content).contains(input.x, input.y)) {
            const Rect slider = stationMixDiscoveryRect(content);
            state.stationMixDiscovery = std::clamp(static_cast<int>(std::lround((input.x - slider.left) / slider.width() * 100.0f)), 0, 100);
            return true;
        }
        if (stationMixEraFromRect(content).contains(input.x, input.y)) {
            state.stationMixEraFromFocused = true;
            return true;
        }
        if (stationMixEraToRect(content).contains(input.x, input.y)) {
            state.stationMixEraToFocused = true;
            return true;
        }
        if (stationMixGenerateRect(content).contains(input.x, input.y)) {
            if (!state.stationMixLoading) state.requestStationMixGenerate = true;
            return true;
        }
        if (stationMixSaveRect(content).contains(input.x, input.y)) {
            state.requestSaveStationMix = true;
            return true;
        }
        if (!state.stationMixDraft.id.empty() && stationMixDeleteRect(content).contains(input.x, input.y)) {
            state.requestDeleteStationMix = true;
            return true;
        }
        if (stationMixQueueRect(content).contains(input.x, input.y)) {
            if (!state.stationMixRecordings.empty()) state.requestStationMixQueue = true;
            return true;
        }
        return true;
    }
    if (state.route == Route::Library) {
        state.libraryFilterFocused = false;
        if (libraryImportPlaylistRect(content).contains(input.x, input.y)) {
            state.route = Route::Playlists;
            state.selectedPlaylistId.clear();
            state.playlistImportUrlFocused = true;
            state.playlistNameFocused = false;
            state.playlistDescriptionFocused = false;
            state.scrolls[scrollIndex(ScrollSurface::Playlists)] = {};
            return true;
        }
        if (libraryNewPlaylistRect(content).contains(input.x, input.y)) {
            if (!state.playlistStoreReady) {
                state.playlistStatus = L"Playlist storage is read-only.";
            } else {
                state.playlistNameInput = L"Playlist " + std::to_wstring(state.localPlaylists.size() + 1);
                state.playlistDescriptionInput.clear();
                state.requestCreatePlaylist = true;
                state.playlistImportUrlFocused = false;
            }
            return true;
        }
        if (libraryFilterRect(content).contains(input.x, input.y)) {
            state.libraryFilterFocused = true;
            return true;
        }
        if (state.libraryTab == LibraryTab::Playlists && state.libraryFilter.empty() &&
            librarySmartMixesRect(content).contains(input.x, input.y)) {
            state.route = Route::SmartLists;
            return true;
        }
        if (state.libraryTab == LibraryTab::History) {
        state.listenBrainzUsernameFocused = false;
        if (libraryLastfmImportRect(content).contains(input.x, input.y)) {
            state.requestImportLastfmHistory = true;
            return true;
        }
        if (libraryLastfmClearRect(content).contains(input.x, input.y)) {
            if (state.lastfmImportedCount > 0) state.requestClearLastfmHistory = true;
            return true;
        }
        if (libraryListenBrainzImportRect(content).contains(input.x, input.y)) {
            state.requestImportListenBrainzHistory = true;
            return true;
        }
        if (libraryListenBrainzClearRect(content).contains(input.x, input.y)) {
            if (state.listenBrainzImportedCount > 0) state.requestClearListenBrainzHistory = true;
            return true;
        }
        if (libraryListenBrainzUsernameRect(content).contains(input.x, input.y)) {
            state.listenBrainzUsernameFocused = true;
            return true;
        }
        if (libraryListenBrainzUsernameImportRect(content).contains(input.x, input.y)) {
            if (!state.analyticsImportBusy) state.requestImportListenBrainzUsername = true;
            return true;
        }
        if (libraryYearReviewRect(content).contains(input.x, input.y)) {
            state.requestOpenYearReview = true;
            return true;
        }
        if (librarySmartListsRect(content).contains(input.x, input.y)) {
            state.route = Route::SmartLists;
            state.smartListNameInput.clear();
            state.requestSmartListSave = true;
            return true;
        }
        if (libraryAnalyseNowRect(content).contains(input.x, input.y)) {
            if (!state.analyseNowBusy) state.requestAnalyseNow = true;
            return true;
        }
        }
        for (std::size_t t = 0; t < kLibraryTabs.size(); ++t) {
            if (!libraryTabButtonRect(content, t).contains(input.x, input.y)) continue;
            if (state.libraryTab != kLibraryTabs[t].first) {
                state.libraryTab = kLibraryTabs[t].first;
                state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
            }
            return true;
        }
        if (libraryViewButtonRect(content).contains(input.x, input.y)) {
            state.libraryViewMode = state.libraryViewMode == LibraryViewMode::List ? LibraryViewMode::Grid
                                                                                     : LibraryViewMode::List;
            state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
            state.requestLibraryPreferencesChange = true;
            return true;
        }
        if (librarySortButtonRect(content).contains(input.x, input.y)) {
            switch (state.librarySortMode) {
                case LibrarySortMode::Recent: state.librarySortMode = LibrarySortMode::Track; break;
                case LibrarySortMode::Track: state.librarySortMode = LibrarySortMode::Artist; break;
                case LibrarySortMode::Artist: state.librarySortMode = LibrarySortMode::Recent; break;
            }
            state.requestLibraryPreferencesChange = true;
            return true;
        }
        if (state.libraryTab == LibraryTab::Playlists) {
            const float offset = state.scrolls[scrollIndex(ScrollSurface::Library)].offset;
            const auto playlistEntries = libraryPlaylistEntries(state);
            const std::size_t collectionCount = playlistEntries.size();
            for (std::size_t i = 0; i < collectionCount; ++i) {
                const Rect card = libraryPlaylistCardRect(content, static_cast<int>(i), offset,
                                                          state.smartRuleLists.size(),
                                                          !state.libraryFilter.empty());
                if (!card.contains(input.x, input.y)) continue;
                const std::size_t entry = playlistEntries[i];
                if (entry == kLikedPlaylistEntry) {
                    state.route = Route::LikedSongs;
                    state.libraryHighlightTrack.clear();
                } else {
                    const auto& playlist = state.localPlaylists[entry];
                    armSharedCoverFlight(state, Route::Playlists, libraryPlaylistCoverRect(card),
                                         playlistCoverSource(playlist));
                    state.selectedPlaylistId = playlist.id;
                    state.playlistNameInput = playlist.name;
                    state.playlistDescriptionInput = playlist.description;
                    state.selectedPlaylistTrack = 0;
                    state.playlistStatus.clear();
                    state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)] = {};
                    state.route = Route::Playlists;
                }
                return true;
            }
            if (!state.libraryFilter.empty()) return true;
            const float ruleTop = libraryRulePlaylistsTop(content, collectionCount, offset);
            const Rect builder{content.right - 190.0f, ruleTop, content.right, ruleTop + 24.0f};
            if (builder.contains(input.x, input.y)) {
                state.route = Route::SmartLists;
                return true;
            }
            for (std::size_t i = 0; i < state.smartRuleLists.size(); ++i) {
                if (!libraryRulePlaylistRect(content, i, ruleTop).contains(input.x, input.y)) continue;
                state.smartListSelectedIndex = static_cast<int>(i);
                state.route = Route::SmartLists;
                return true;
            }
            return true;
        }
        const VisibleRows range = visibleRows(state, ScrollSurface::Library);
        const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::Library)].offset;
        if (state.libraryTab == LibraryTab::History) {
            const std::vector<std::size_t> order = libraryHistoryOrder(state);
            if (state.libraryViewMode == LibraryViewMode::Grid) {
                for (int gridRow = range.first; gridRow < range.first + range.count; ++gridRow) {
                    for (int column = 0; column < 3; ++column) {
                        const int itemIndex = gridRow * 3 + column;
                        if (itemIndex >= static_cast<int>(order.size())) break;
                        if (!libraryTrackRect(content, itemIndex, scrollOffset, state.libraryViewMode,
                                              libraryItemsTop(state.libraryTab))
                                 .contains(input.x, input.y)) continue;
                        state.libraryHighlightTrack =
                            state.libraryHistory[order[static_cast<std::size_t>(itemIndex)]].track;
                        return true;
                    }
                }
            } else {
                for (int row = range.first; row < range.first + range.count; ++row) {
                    if (!libraryTrackRect(content, row, scrollOffset, state.libraryViewMode,
                                          libraryItemsTop(state.libraryTab)).contains(input.x, input.y))
                        continue;
                    state.libraryHighlightTrack = state.libraryHistory[order[static_cast<std::size_t>(row)]].track;
                    return true;
                }
            }
        } else if (state.libraryTab == LibraryTab::Tracks) {
            const auto tracks = buildLibraryTracks(state);
            const int cols = state.libraryViewMode == LibraryViewMode::Grid ? 3 : 1;
            for (int r = range.first; r < range.first + range.count; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const int itemIndex = r * cols + c;
                    if (itemIndex >= static_cast<int>(tracks.size())) break;
                    if (!libraryTrackRect(content, itemIndex, scrollOffset, state.libraryViewMode,
                                          libraryItemsTop(state.libraryTab))
                             .contains(input.x, input.y)) continue;
                    const auto& item = tracks[static_cast<std::size_t>(itemIndex)];
                    state.libraryHighlightTrack = item.title;
                    if (item.isLocal()) {
                        state.requestPlaybackPath = item.localPath;
                        state.requestPlaybackTitle = item.title;
                        state.requestPlaybackArtist = item.artist;
                        state.requestPlaybackDurationMs = item.durationMs;
                    } else {
                        state.requestPlayTrack = {};
                        state.requestPlayTrack.active = true;
                        state.requestPlayTrack.trackId = item.id;
                        state.requestPlayTrack.title = item.title;
                        state.requestPlayTrack.artist = item.artist;
                        state.requestPlayTrack.album = item.album;
                        state.requestPlayTrack.coverSource = item.coverSource;
                        state.requestPlayTrack.durationMs = item.durationMs;
                    }
                    return true;
                }
            }
        } else {
            const auto groups = buildLibraryGroups(state, state.libraryTab == LibraryTab::Albums);
            const int cols = state.libraryViewMode == LibraryViewMode::Grid ? 3 : 1;
            for (int r = range.first; r < range.first + range.count; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const int itemIndex = r * cols + c;
                    if (itemIndex >= static_cast<int>(groups.size())) break;
                    if (!libraryTrackRect(content, itemIndex, scrollOffset, state.libraryViewMode,
                                          libraryItemsTop(state.libraryTab))
                             .contains(input.x, input.y)) continue;
                    state.libraryHighlightTrack = groups[static_cast<std::size_t>(itemIndex)].name;
                    if (state.libraryTab == LibraryTab::Artists) {
                        state.requestOpenArtistName = groups[static_cast<std::size_t>(itemIndex)].name;
                        state.artistBackRoute = Route::Library;
                        state.artistName = groups[static_cast<std::size_t>(itemIndex)].name;
                        state.artistId.clear();
                        state.artistLoading = true;
                        state.artistStatus = L"Loading artist details…";
                        state.route = Route::Artist;
                        return true;
                    }
                    state.libraryTab = LibraryTab::Tracks;
                    state.scrolls[scrollIndex(ScrollSurface::Library)] = {};
                    return true;
                }
            }
        }
    }
    if (state.route == Route::LikedSongs) {
        if (likedSongsBackRect(content).contains(input.x, input.y)) {
            state.selectedTrackIds.clear();
            markRouteBackNavigation(state);
            state.route = Route::Library;
            return true;
        }
        if (likedToolbarColsRect(content).contains(input.x, input.y)) {
            if (state.trackColumnsMask == (1u | 2u | 8u)) state.trackColumnsMask = 1u | 16u | 32u;
            else if (state.trackColumnsMask == (1u | 16u | 32u)) state.trackColumnsMask = 63u;
            else if (state.trackColumnsMask == 63u) state.trackColumnsMask = 0u;
            else state.trackColumnsMask = 1u | 2u | 8u;
            state.requestTrackColumnsChange = true;
            return true;
        }
        if (likedToolbarBpmRect(content).contains(input.x, input.y)) {
            switch (state.bpmPresetFilter) {
                case BpmPresetFilter::All: state.bpmPresetFilter = BpmPresetFilter::Calm; break;
                case BpmPresetFilter::Calm: state.bpmPresetFilter = BpmPresetFilter::Walk; break;
                case BpmPresetFilter::Walk: state.bpmPresetFilter = BpmPresetFilter::Upbeat; break;
                case BpmPresetFilter::Upbeat: state.bpmPresetFilter = BpmPresetFilter::Run; break;
                case BpmPresetFilter::Run: state.bpmPresetFilter = BpmPresetFilter::All; break;
            }
            state.scrolls[scrollIndex(ScrollSurface::LikedSongs)] = {};
            return true;
        }
        if (likedToolbarKeyRect(content).contains(input.x, input.y)) {
            if (state.keyNotation == "camelot") state.keyNotation = "musical";
            else if (state.keyNotation == "musical") state.keyNotation = "both";
            else state.keyNotation = "camelot";
            state.requestTrackColumnsChange = true;
            return true;
        }
        if (!state.selectedTrackIds.empty()) {
            for (std::size_t b = 0; b < 4; ++b) {
                const Rect btn = likedBatchButtonRect(content, b);
                if (btn.width() < 28.0f || !btn.contains(input.x, input.y)) continue;
                state.requestBatchTrackIds = state.selectedTrackIds;
                if (b == 0) state.requestBatchPlayNext = true;
                else if (b == 1) state.requestBatchQueue = true;
                else if (b == 2) {
                    state.requestBatchSnooze = true;
                    for (const auto& id : state.selectedTrackIds) {
                        if (!isTrackSnoozed(state, id)) state.snoozedTrackIds.push_back(id);
                    }
                } else {
                    state.requestBatchUnsnooze = true;
                    for (const auto& id : state.selectedTrackIds) {
                        std::erase(state.snoozedTrackIds, id);
                    }
                }
                return true;
            }
        }
        for (const auto& h : richTrackColumnHeaders(content, state.trackColumnsMask)) {
            if (!h.bounds.contains(input.x, input.y)) continue;
            if (state.trackSortColumn == h.sortKey) {
                state.trackSortAscending = !state.trackSortAscending;
            } else {
                state.trackSortColumn = h.sortKey;
                state.trackSortAscending = true;
            }
            state.scrolls[scrollIndex(ScrollSurface::LikedSongs)] = {};
            return true;
        }
        const auto vis = visibleLikedTrackIndices(state);
        const VisibleRows range = visibleRows(state, ScrollSurface::LikedSongs);
        const int first = range.first;
        const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::LikedSongs)].offset;
        for (int i = 0; i < range.count; ++i) {
            const int visIndex = first + i;
            if (visIndex < 0 || visIndex >= static_cast<int>(vis.size())) continue;
            const Rect row = likedTrackRowRect(content, visIndex, scrollOffset);
            if (!row.contains(input.x, input.y)) continue;
            const std::size_t origIdx = vis[static_cast<std::size_t>(visIndex)];
            const auto& item = state.likedTracks[origIdx];
            const bool checkboxHit = likedTrackSelectRect(row).contains(input.x, input.y);
            if (input.shiftPressed && !state.selectionAnchorTrackId.empty()) {
                int anchorVis = -1;
                for (int v = 0; v < static_cast<int>(vis.size()); ++v) {
                    if (state.likedTracks[vis[static_cast<std::size_t>(v)]].id == state.selectionAnchorTrackId) {
                        anchorVis = v;
                        break;
                    }
                }
                if (anchorVis >= 0) {
                    const int lo = (std::min)(anchorVis, visIndex);
                    const int hi = (std::max)(anchorVis, visIndex);
                    state.selectedTrackIds.clear();
                    for (int v = lo; v <= hi; ++v) {
                        state.selectedTrackIds.push_back(state.likedTracks[vis[static_cast<std::size_t>(v)]].id);
                    }
                    return true;
                }
            }
            if (checkboxHit || input.controlPressed) {
                auto found = std::find(state.selectedTrackIds.begin(), state.selectedTrackIds.end(), item.id);
                if (found != state.selectedTrackIds.end()) state.selectedTrackIds.erase(found);
                else state.selectedTrackIds.push_back(item.id);
                state.selectionAnchorTrackId = item.id;
                return true;
            }
            state.selectedTrackIds.clear();
            state.selectionAnchorTrackId = item.id;
            requestLikedPlayback(state, origIdx);
            return true;
        }
    }
    if (state.route == Route::Playlists) {
        if (playlistsBackRect(content).contains(input.x, input.y)) {
            state.playlistNameFocused = false;
            state.playlistDescriptionFocused = false;
            state.playlistImportUrlFocused = false;
            if (!state.selectedPlaylistId.empty()) {
                const auto selected = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                                   [&](const auto& item) {
                                                       return item.id == state.selectedPlaylistId;
                                                   });
                if (selected != state.localPlaylists.end()) {
                    const auto index = static_cast<int>(std::distance(state.localPlaylists.begin(), selected));
                    const Rect row = playlistListRowRect(content, index, 0.0f);
                    const Rect cover = playlistListCoverRect(row);
                    armSharedCoverFlight(state, Route::Playlists, cover,
                                         playlistCoverSource(*selected), 6.0f, true);
                }
                state.selectedPlaylistId.clear();
                state.scrolls[scrollIndex(ScrollSurface::Playlists)] = {};
            } else {
                markRouteBackNavigation(state);
                state.route = Route::Library;
            }
            return true;
        }
        if (state.selectedPlaylistId.empty()) {
            if (playlistImportUrlRect(content).contains(input.x, input.y)) {
                state.playlistImportUrlFocused = true;
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = false;
                state.keyboardFocusActive = false;
                state.keyboardFocusIndex = -1;
                return true;
            }
            if (playlistImportLinkRect(content).contains(input.x, input.y)) {
                state.playlistImportUrlFocused = false;
                if (state.playlistImportBusy) return true;
                if (state.playlistImportUrl.empty()) state.playlistStatus = L"Paste a service playlist link first.";
                else state.requestImportPlaylistLink = true;
                return true;
            }
            if (playlistCreateRect(content).contains(input.x, input.y)) {
                if (!state.playlistStoreReady) {
                    state.playlistStatus = L"Playlist storage is read-only.";
                } else {
                    state.playlistNameInput = L"Playlist " + std::to_wstring(state.localPlaylists.size() + 1);
                    state.playlistDescriptionInput.clear();
                    state.requestCreatePlaylist = true;
                }
                return true;
            }
            const VisibleRows range = visibleRows(state, ScrollSurface::Playlists);
            const float offset = state.scrolls[scrollIndex(ScrollSurface::Playlists)].offset;
            for (int i = range.first; i < range.first + range.count; ++i) {
                if (!playlistListRowRect(content, i, offset).contains(input.x, input.y)) continue;
                const auto& playlist = state.localPlaylists[static_cast<std::size_t>(i)];
                const Rect row = playlistListRowRect(content, i, offset);
                armSharedCoverFlight(state, Route::Playlists, playlistListCoverRect(row),
                                     playlistCoverSource(playlist));
                state.selectedPlaylistId = playlist.id;
                state.playlistNameInput = playlist.name;
                state.playlistDescriptionInput = playlist.description;
                state.selectedPlaylistTrack = 0;
                state.playlistStatus.clear();
                state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)] = {};
                return true;
            }
        } else {
            if (playlistNameRect(content).contains(input.x, input.y)) {
                state.playlistNameFocused = true;
                state.playlistDescriptionFocused = false;
                state.playlistImportUrlFocused = false;
                return true;
            }
            if (playlistDescriptionRect(content).contains(input.x, input.y)) {
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = true;
                state.playlistImportUrlFocused = false;
                return true;
            }
            if (playlistSaveRect(content).contains(input.x, input.y)) {
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = false;
                state.playlistImportUrlFocused = false;
                if (state.playlistStoreReady) state.requestSavePlaylistDetails = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
                return true;
            }
            if (playlistDeleteRect(content).contains(input.x, input.y)) {
                if (state.playlistStoreReady) state.requestDeletePlaylist = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
                return true;
            }
            if (playlistAddCurrentRect(content).contains(input.x, input.y)) {
                if (!state.playbackActive) state.playlistStatus = L"Start a local track before adding it.";
                else if (state.playlistStoreReady) state.requestAddCurrentTrackToPlaylist = true;
                else state.playlistStatus = L"Playlist storage is read-only.";
                return true;
            }
            if (playlistUndoRect(content).contains(input.x, input.y)) {
                if (state.playlistUndoAvailable && state.playlistStoreReady) state.requestUndoPlaylistEdit = true;
                return true;
            }
            const auto playlist = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                               [&](const auto& item) { return item.id == state.selectedPlaylistId; });
            if (playlist != state.localPlaylists.end()) {
                if (playlistChooseCoverRect(content).contains(input.x, input.y)) {
                    if (state.playlistStoreReady) state.requestChoosePlaylistCover = true;
                    else state.playlistStatus = L"Playlist storage is read-only.";
                    return true;
                }
                if (playlistRemoveCoverRect(content).contains(input.x, input.y)) {
                    if (!playlist->coverPath.empty() && state.playlistStoreReady)
                        state.requestRemovePlaylistCover = true;
                    return true;
                }
                const VisibleRows range = visibleRows(state, ScrollSurface::PlaylistTracks);
                const float offset = state.scrolls[scrollIndex(ScrollSurface::PlaylistTracks)].offset;
                for (int i = range.first; i < range.first + range.count; ++i) {
                    const Rect row = playlistTrackRowRect(content, i, offset);
                    if (!row.contains(input.x, input.y)) continue;
                    const std::size_t index = static_cast<std::size_t>(i);
                    state.selectedPlaylistTrack = index;
                    if (playlistTrackUpRect(row).contains(input.x, input.y)) {
                        if (state.playlistStoreReady && index > 0) state.requestMovePlaylistTrackUp = true;
                    } else if (playlistTrackDownRect(row).contains(input.x, input.y)) {
                        if (state.playlistStoreReady && index + 1 < playlist->tracks.size())
                            state.requestMovePlaylistTrackDown = true;
                    } else if (playlistTrackRemoveRect(row).contains(input.x, input.y)) {
                        if (state.playlistStoreReady) state.requestRemovePlaylistTrack = true;
                    } else {
                        const auto& track = playlist->tracks[index];
                        if (!track.localPath.empty()) {
                            state.requestPlaybackPath = track.localPath;
                            state.requestPlaybackTitle = track.title;
                            state.requestPlaybackArtist = track.artist;
                            state.requestPlaybackDurationMs = track.durationMs;
                        } else if (!track.title.empty() || !track.id.empty()) {
                            state.requestPlayTrack = {};
                            state.requestPlayTrack.active = true;
                            state.requestPlayTrack.trackId = track.id;
                            state.requestPlayTrack.title = track.title;
                            state.requestPlayTrack.artist = track.artist;
                            state.requestPlayTrack.album = track.album;
                            state.requestPlayTrack.durationMs = track.durationMs;
                        } else {
                            state.playlistStatus = L"This playlist entry cannot be played.";
                        }
                    }
                    return true;
                }
            }
        }
    }
    if (state.route == Route::ThemeStudio) {
        const auto options = themePresets(state.theme.light);
        for (std::size_t i = 0; i < options.size(); ++i) {
            if (!themeStudioPresetRect(content, i).contains(input.x, input.y)) continue;
            if (state.theme.light) state.themeLight = std::string(options[i].key);
            else state.themeDark = std::string(options[i].key);
            state.requestThemeChange = true;
            return true;
        }
        for (std::size_t i = 0; i < kThemeStudioFonts.size(); ++i) {
            if (!themeStudioFontRect(content, i).contains(input.x, input.y)) continue;
            state.uiFont = std::wstring(kThemeStudioFonts[i]);
            state.requestThemeChange = true;
            return true;
        }
        if (themeStudioGrainRect(content).contains(input.x, input.y)) {
            state.grainEnabled = !state.grainEnabled;
            state.requestThemeChange = true;
            return true;
        }
        if (themeStudioReduceMotionRect(content).contains(input.x, input.y)) {
            state.reduceMotion = !state.reduceMotion;
            state.requestThemeChange = true;
            return true;
        }
    }
    if (state.route == Route::Settings) {
        if (settingsProfileButtonRect(content).contains(input.x, input.y)) {
            clearProxyInputFocus(state, true);
            state.route = Route::Profile;
            state.profileId.clear();
            state.profileName.clear();
            state.profileUsername.clear();
            state.profileImage.clear();
            state.profilePlaylists.clear();
            state.profileLoading = true;
            state.profileStatus = L"Loading Spotify profile…";
            state.requestLoadProfile = true;
            return true;
        }
        if (settingsMiniPlayerButtonRect(content).contains(input.x, input.y)) {
            clearProxyInputFocus(state, true);
            state.requestMiniPlayer = true;
            return true;
        }
        if (settingsSpotifyButtonRect(content).contains(input.x, input.y)) {
            clearProxyInputFocus(state, true);
            if (!state.spotifyLoginBusy && !state.spotifySwitchBusy) state.requestSpotifyLogin = true;
            return true;
        }
        if (settingsSpotifySwitchButtonRect(content).contains(input.x, input.y)) {
            clearProxyInputFocus(state, true);
            if (!state.spotifyLoginBusy && !state.spotifySwitchBusy && state.spotifyAccounts.size() > 1) {
                const auto active = std::find_if(state.spotifyAccounts.begin(), state.spotifyAccounts.end(),
                                                 [&](const auto& account) {
                                                     return account.id == state.activeSpotifyAccountId;
                                                 });
                const std::size_t currentIndex = active == state.spotifyAccounts.end()
                                                     ? state.spotifyAccounts.size() - 1
                                                     : static_cast<std::size_t>(active - state.spotifyAccounts.begin());
                const std::size_t nextIndex = (currentIndex + 1) % state.spotifyAccounts.size();
                state.requestSpotifySwitchAccountId = state.spotifyAccounts[nextIndex].id;
            }
            return true;
        }
        if (settingsThemeButtonRect(content).contains(input.x, input.y)) {
            clearProxyInputFocus(state, true);
            state.themeMode = (std::clamp(state.themeMode, 0, 2) + 1) % 3;
            state.requestThemeChange = true;
            return true;
        }
        if (settingsEqualizerButtonRect(content).contains(input.x, input.y)) {
            clearProxyInputFocus(state, true);
            state.route = Route::Equalizer;
            return true;
        }

        const ScrollMetrics metrics = scrollMetrics(state, ScrollSurface::Settings);
        const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::Settings)].offset;
        if (metrics.viewport.contains(input.x, input.y)) {
            if (isCustomProxyMode(state.proxyMode)) {
                if (settingsProxyHostRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    state.proxyHostFocused = true;
                    return true;
                }
                if (settingsProxyPortRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    state.proxyPortFocused = true;
                    return true;
                }
                if (settingsProxyUserRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    state.proxyUserFocused = true;
                    return true;
                }
                if (settingsProxyPasswordRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    state.proxyPasswordFocused = true;
                    return true;
                }
                if (settingsProxyClearPasswordRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    if (state.proxyPasswordSaved || !state.proxyPassword.empty()) {
                        state.proxyPassword.clear();
                        state.proxyError.clear();
                        state.requestClearProxyPassword = true;
                    }
                    return true;
                }
                if (settingsProxyApplyButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    state.proxyInputsDirty = false;
                    state.requestProxySettingsChange = true;
                    return true;
                }
                if (settingsProxyBypassButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                    clearProxyInputFocus(state, false);
                    state.proxyBypassLocal = !state.proxyBypassLocal;
                    state.proxyInputsDirty = false;
                    state.requestProxySettingsChange = true;
                    return true;
                }
            }
            for (std::size_t modeIndex = 0; modeIndex < kProxyModes.size(); ++modeIndex) {
                if (!settingsProxyModeButtonRect(content, modeIndex, scrollOffset).contains(input.x, input.y)) continue;
                clearProxyInputFocus(state, false);
                state.proxyMode = std::string(kProxyModes[modeIndex].first);
                state.proxyInputsDirty = false;
                state.proxyError.clear();
                state.requestProxySettingsChange = true;
                setScrollOffset(state, ScrollSurface::Settings,
                                state.scrolls[scrollIndex(ScrollSurface::Settings)].offset);
                return true;
            }
            if (settingsProxyTestButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                if (!state.proxyTestBusy) state.requestTestProxyConnection = true;
                return true;
            }
            if (settingsDownloadsDirectoryButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.requestChooseDownloadsDirectory = true;
                return true;
            }
            if (settingsOutputDeviceButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                const std::size_t optionCount = state.audioOutputDevices.size() + 1;
                const auto current = std::find_if(state.audioOutputDevices.begin(), state.audioOutputDevices.end(),
                                                   [&](const auto& device) { return device.id == state.outputDeviceId; });
                const std::size_t currentIndex = state.outputDeviceId.empty()
                                                     ? 0
                                                     : current == state.audioOutputDevices.end()
                                                           ? optionCount
                                                           : static_cast<std::size_t>(current - state.audioOutputDevices.begin()) + 1;
                const std::size_t nextIndex = currentIndex >= optionCount ? 0 : (currentIndex + 1) % optionCount;
                if (nextIndex == 0) {
                    state.outputDeviceId.clear();
                    state.outputDeviceName.clear();
                } else {
                    const auto& device = state.audioOutputDevices[nextIndex - 1];
                    state.outputDeviceId = device.id;
                    state.outputDeviceName = device.name;
                }
                state.requestAudioSettingsChange = true;
                return true;
            }
            const Rect volume = settingsVolumeSliderRect(content, scrollOffset);
            if (volume.contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.volumePercent = std::clamp(static_cast<int>(std::lround(
                                                       ((input.x - volume.left) / volume.width()) * 100.0f)),
                                                   0, 100);
                state.requestAudioSettingsChange = true;
                return true;
            }
            if (settingsExclusiveButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.exclusiveAudio = !state.exclusiveAudio;
                state.requestAudioSettingsChange = true;
                return true;
            }
            if (settingsBitrateButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                static constexpr int kBitrates[] = {320, 256, 192, 128, 0};
                const auto current = std::find(std::begin(kBitrates), std::end(kBitrates), state.downloadMp3Kbps);
                const std::size_t next = current == std::end(kBitrates)
                                             ? 0
                                             : (static_cast<std::size_t>(current - std::begin(kBitrates)) + 1) %
                                                   std::size(kBitrates);
                state.downloadMp3Kbps = kBitrates[next];
                state.requestDownloadSettingsChange = true;
                return true;
            }
            if (settingsSponsorButtonRect(content, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.sponsorBlockEnabled = !state.sponsorBlockEnabled;
                state.requestDownloadSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsVoiceBoostTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.podcastVoiceBoost = !state.podcastVoiceBoost;
                state.requestPodcastSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsTrimSilenceTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.podcastTrimSilence = !state.podcastTrimSilence;
                state.requestPodcastSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsSyncMeteredTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.syncOnMetered = !state.syncOnMetered;
                state.requestBehaviorSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsNewReleasesTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.newReleaseNotifications = !state.newReleaseNotifications;
                state.requestBehaviorSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsGenreLookupTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.genreLookup = !state.genreLookup;
                state.requestBehaviorSettingsChange = true;
                return true;
            }
            if (settingsRemoteAdapterButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                const std::size_t optionCount = state.lanAdapters.size() + 1;
                const auto current = std::find_if(state.lanAdapters.begin(), state.lanAdapters.end(),
                                                  [&](const auto& adapter) { return adapter.ip == state.remoteAddress; });
                const std::size_t currentIndex = state.remoteAddress.empty()
                                                     ? 0
                                                     : (current == state.lanAdapters.end()
                                                            ? optionCount
                                                            : static_cast<std::size_t>(current - state.lanAdapters.begin()) + 1);
                const std::size_t nextIndex = currentIndex >= optionCount ? 0 : (currentIndex + 1) % optionCount;
                if (nextIndex == 0) state.remoteAddress.clear();
                else state.remoteAddress = state.lanAdapters[nextIndex - 1].ip;
                state.requestRemoteSettingsChange = true;
                return true;
            }
            for (std::size_t aiIndex = 0; aiIndex < kAiFilterModes.size(); ++aiIndex) {
                if (!settingsAiFilterButtonRect(content, state, aiIndex, scrollOffset).contains(input.x, input.y))
                    continue;
                clearProxyInputFocus(state, true);
                state.aiFilter = std::string(kAiFilterModes[aiIndex].first);
                state.requestAiFilterChange = true;
                return true;
            }
            if (settingsAiListRefreshButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                if (!state.aiBlocklistBusy) state.requestRefreshAiBlocklist = true;
                return true;
            }
            if (settingsVideoQualityButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.videoQuality = nextVideoQuality(state.videoQuality);
                state.requestVideoSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsVideoOfficialTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.videoOfficial = !state.videoOfficial;
                state.requestVideoSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsRememberVideoTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.rememberVideoMode = !state.rememberVideoMode;
                state.requestVideoSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsLyricsEnabledTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.lyricsEnabled = !state.lyricsEnabled;
                state.requestLyricsSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsLyricsRomanizeTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.lyricsRomanize = !state.lyricsRomanize;
                state.requestToggleLyricsRomanize = true;
                state.requestLyricsSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsLyricsDownloadsTop(state), scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.lyricsInDownloads = !state.lyricsInDownloads;
                state.requestLyricsSettingsChange = true;
                return true;
            }
            if (settingsLyricsSourcesButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.lyricsSources = nextLyricsSourcesPreset(state.lyricsSources);
                state.requestLyricsSettingsChange = true;
                return true;
            }
            if (settingsRightToggleRect(content, settingsRemoteEnabledTop(state), scrollOffset)
                    .contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.remoteEnabled = !state.remoteEnabled;
                state.requestRemoteSettingsChange = true;
                return true;
            }
            if (settingsRemoteShowQrButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                ensureRemoteQrMatrix(state);
                state.remoteQrModalOpen = true;
                return true;
            }
            if (settingsRemoteNewCodeButtonRect(content, state, scrollOffset).contains(input.x, input.y)) {
                clearProxyInputFocus(state, true);
                state.requestRemoteRotateSecret = true;
                return true;
            }
            for (std::size_t idx = 0; idx < state.remotePairedDevices.size(); ++idx) {
                if (!settingsRemoteDeviceRevokeRect(content, state, idx, scrollOffset).contains(input.x, input.y))
                    continue;
                clearProxyInputFocus(state, true);
                state.requestRemoteRevokeDeviceId = state.remotePairedDevices[idx].id;
                return true;
            }
            if (settingsUpdateToggleRect(content, state, scrollOffset).contains(input.x, input.y)) {
                state.updateCheckEnabled = !state.updateCheckEnabled;
                state.requestUpdateCheckSettingChange = true;
                return true;
            }
            if (settingsUpdateActionRect(content, state, scrollOffset).contains(input.x, input.y)) {
                if (state.updateDownloading) state.requestUpdateCancel = true;
                else if (state.updateAvailable) state.requestUpdateDownload = true;
                else if (!state.updateBusy) state.requestUpdateCheck = true;
                return true;
            }
            if (state.updateAvailable && settingsUpdateSkipRect(content, state, scrollOffset).contains(input.x, input.y)) {
                state.requestUpdateSkip = true;
                return true;
            }
        }
        if (anyProxyInputFocused(state)) {
            clearProxyInputFocus(state, true);
            return true;
        }
    }
    if (state.route == Route::Equalizer) {
        if (settingsEqualizerButtonRect(content).contains(input.x, input.y)) {
            state.autoEqSearchFocused = false;
            markRouteBackNavigation(state);
            state.route = Route::Settings;
            return true;
        }
        if (autoEqImportButtonRect(content).contains(input.x, input.y)) {
            state.autoEqSearchFocused = false;
            state.requestImportAutoEqProfile = true;
            return true;
        }
        if (autoEqClearButtonRect(content).contains(input.x, input.y)) {
            state.autoEqSearchFocused = false;
            if (!state.autoEqActiveProfile.empty()) state.requestClearAutoEqProfile = true;
            return true;
        }
        if (equalizerPresetButtonRect(content).contains(input.x, input.y)) {
            state.autoEqSearchFocused = false;
            const std::size_t current = ot::audio::findEqPresetIndex(state.eqPreset);
            const std::size_t next = current >= ot::audio::kEqPresets.size()
                                         ? 0
                                         : (current + 1) % ot::audio::kEqPresets.size();
            state.eqPreset = ot::audio::kEqPresets[next].id;
            state.eqGainsDb = ot::audio::kEqPresets[next].gainsDb;
            state.requestEqSettingsChange = true;
            return true;
        }
        if (equalizerResetButtonRect(content).contains(input.x, input.y)) {
            state.autoEqSearchFocused = false;
            state.eqPreset = "flat";
            state.eqPreampDb = 0.0f;
            state.eqGainsDb.fill(0.0f);
            state.requestEqSettingsChange = true;
            return true;
        }
        if (autoEqSearchRect(content).contains(input.x, input.y)) {
            state.autoEqSearchFocused = true;
            state.autoEqSelection = 0;
            state.requestAutoEqSearch = true;
            return true;
        }
        if (state.autoEqSearchFocused) {
            const std::size_t visible = (std::min<std::size_t>)(3, state.autoEqResults.size());
            for (std::size_t index = 0; index < visible; ++index) {
                if (!autoEqResultRect(content, index).contains(input.x, input.y)) continue;
                requestAutoEqProfile(state, index);
                return true;
            }
        }
        state.autoEqSearchFocused = false;
        if (equalizerEnabledButtonRect(content).contains(input.x, input.y)) {
            state.eqEnabled = !state.eqEnabled;
            state.requestEqSettingsChange = true;
            return true;
        }
        const Rect preamp = equalizerPreampSliderRect(content);
        if (preamp.contains(input.x, input.y)) {
            const float ratio = std::clamp((input.x - preamp.left) / preamp.width(), 0.0f, 1.0f);
            state.eqPreampDb = std::round((-12.0f + ratio * 24.0f) * 2.0f) / 2.0f;
            state.eqPreset = "custom";
            state.requestEqSettingsChange = true;
            return true;
        }
        for (std::size_t index = 0; index < state.eqGainsDb.size(); ++index) {
            const Rect slider = equalizerBandSliderRect(content, index);
            if (!slider.contains(input.x, input.y)) continue;
            const float ratio = std::clamp((input.y - slider.top) / slider.height(), 0.0f, 1.0f);
            state.eqGainsDb[index] = std::round((12.0f - ratio * 24.0f) * 2.0f) / 2.0f;
            state.eqPreset = "custom";
            state.requestEqSettingsChange = true;
            return true;
        }
    }
    if (state.route == Route::Downloads) {
        if (youtubeUrlRect(content).contains(input.x, input.y)) {
            state.searchFocused = false;
            state.youtubeUrlFocused = true;
            return true;
        }
        if (queueVideoButtonRect(content).contains(input.x, input.y)) {
            state.youtubeUrlFocused = false;
            state.requestYouTubeDownload = true;
            return true;
        }
        if (addDownloadButtonRect(content).contains(input.x, input.y)) {
            state.youtubeUrlFocused = false;
            state.requestAddDownload = true;
            return true;
        }
        const int visible = visibleDownloadCount(content, state);
        const size_t first = static_cast<size_t>(firstVisibleDownload(state));
        const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::Downloads)].offset;
        for (int i = 0; i < visible; ++i) {
            const DownloadRowState& item = state.downloads[first + static_cast<size_t>(i)];
            if (!downloadActionRect(downloadRowRect(content, static_cast<int>(first) + i, scrollOffset))
                     .contains(input.x, input.y)) continue;
            if (item.canCancel) {
                state.cancelDownloadId = item.id;
                return true;
            }
            if (item.canPlay && !item.filePath.empty()) {
                state.requestPlaybackPath = item.filePath;
                state.requestPlaybackTitle = item.title;
                state.requestPlaybackArtist = item.artist;
                state.requestPlaybackDurationMs = item.durationMs;
                return true;
            }
        }
        if (state.youtubeUrlFocused) {
            state.youtubeUrlFocused = false;
            return true;
        }
    }
    if (state.route == Route::NowPlaying) {
        if (state.playbackConnecting && nowPlayingStopRect(content).contains(input.x, input.y)) {
            state.requestStopPlayback = true;
            return true;
        }
        if (state.playbackActive && !state.playbackIsRadio && !state.nowPlayingArtist.empty() &&
            nowPlayingArtistRect(content).contains(input.x, input.y)) {
            state.requestOpenArtistName = state.nowPlayingArtist;
            state.artistBackRoute = Route::NowPlaying;
            state.artistName = state.nowPlayingArtist;
            state.artistId.clear();
            state.artistLoading = true;
            state.artistStatus = L"Loading artist details…";
            state.route = Route::Artist;
            return true;
        }
        if (nowPlayingCreditsRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.trackInfoBackRoute = Route::NowPlaying;
            state.trackInfoTitle = state.nowPlayingTitle;
            state.trackInfoArtist = state.nowPlayingArtist;
            state.trackInfoAlbum = state.nowPlayingAlbum;
            state.trackInfoLoading = true;
            state.trackInfoStatus.clear();
            state.trackCredits.clear();
            state.geniusFacts.clear();
            state.requestOpenTrackInfo = true;
            state.route = Route::TrackInfo;
            return true;
        }
        if (nowPlayingQueueRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.queueDrawerOpen = !state.queueDrawerOpen;
            return true;
        }
        if (nowPlayingLikeRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestToggleLike = true;
            state.requestLikeFromPlayerBar = false;
            return true;
        }
        if (nowPlayingToggleRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestTogglePlayback = true;
            return true;
        }
        if (nowPlayingStopRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestStopPlayback = true;
            return true;
        }
        if (nowPlayingVideoToggleRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.requestToggleVideoMode = true;
            return true;
        }
        if (nowPlayingVideoWindowRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.requestToggleVideoWindow = true;
            return true;
        }
        if (nowPlayingVideoPickerRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.requestOpenVideoPicker = true;
            return true;
        }
        if (nowPlayingLyricsFullscreenRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.lyricsFullscreenOpen = !state.lyricsFullscreenOpen;
            state.lyricsFullscreenScrollOffset = 0;
            state.requestToggleLyricsFullscreen = true;
            return true;
        }
        if (nowPlayingLyricsPickerRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.requestOpenLyricsPicker = true;
            return true;
        }
        if (nowPlayingLyricsRomanizeRect(content).contains(input.x, input.y) && state.playbackActive &&
            !state.playbackIsRadio) {
            state.lyricsRomanize = !state.lyricsRomanize;
            state.requestToggleLyricsRomanize = true;
            state.requestLyricsSettingsChange = true;
            return true;
        }
        if (content.width() >= 440.0f && state.playbackActive) {
            if (nowPlayingLyricsMinusRect(content).contains(input.x, input.y)) {
                state.requestLyricsOffsetDeltaMs -= 250;
                return true;
            }
            if (nowPlayingLyricsOffsetRect(content).contains(input.x, input.y)) {
                state.requestLyricsResetOffset = true;
                return true;
            }
            if (nowPlayingLyricsPlusRect(content).contains(input.x, input.y)) {
                state.requestLyricsOffsetDeltaMs += 250;
                return true;
            }
        }
        if (state.playbackActive && (!state.videoModeActive || state.videoWindowOpen) && state.lyricsEnabled &&
            !state.lyricsNoneChosen && state.activeRichLyrics.synced && !state.activeRichLyrics.lines.empty() &&
            state.playbackDurationMs > 0) {
            const Rect stage = nowPlayingVideoStageRect(content);
            if (stage.contains(input.x, input.y)) {
                const int64_t adjPos = state.playbackPositionMs - static_cast<int64_t>(state.lyricsOffsetMs);
                const int activeIdx = ot::lyrics::activeRichLineIndex(state.activeRichLyrics, adjPos);
                constexpr std::size_t kInlineSlots = 5;
                const std::size_t count = state.activeRichLyrics.lines.size();
                const std::size_t center = activeIdx >= 0 ? static_cast<std::size_t>(activeIdx) : 0;
                const std::size_t first = count <= kInlineSlots ? 0
                                                                : (std::min)(center > 2 ? center - 2 : 0, count - kInlineSlots);
                const std::size_t shown = (std::min)(kInlineSlots, count - first);
                for (std::size_t slot = 0; slot < shown; ++slot) {
                    if (!nowPlayingInlineLyricsLineRect(stage, slot, shown).contains(input.x, input.y)) continue;
                    const auto& line = state.activeRichLyrics.lines[first + slot];
                    if (line.timeMs >= 0) {
                        state.requestSeekMs = std::clamp<int64_t>(
                            line.timeMs + static_cast<int64_t>(state.lyricsOffsetMs), 0, state.playbackDurationMs);
                        return true;
                    }
                }
            }
        }
        const Rect seek = nowPlayingSeekRect(content);
        if (seek.contains(input.x, input.y) && state.playbackDurationMs > 0) {
            const float ratio = std::clamp((input.x - seek.left) / seek.width(), 0.0f, 1.0f);
            state.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
            state.seekFocused = true;
            state.seekFocusedInPlayerBar = false;
            return true;
        }
    }
    if (state.route == Route::TrackInfo && trackInfoBackRect(content).contains(input.x, input.y)) {
        markRouteBackNavigation(state);
        state.route = state.trackInfoBackRoute;
        return true;
    }
    if (state.route == Route::Podcasts) {
        state.podcastQueryFocused = false;
        for (std::size_t t = 0; t < 3; ++t) {
            if (!podcastTabRect(content, t).contains(input.x, input.y)) continue;
            state.podcastTab = static_cast<int>(t);
            state.expandedChaptersEpisodeId.clear();
            state.scrolls[scrollIndex(ScrollSurface::Podcasts)] = {};
            return true;
        }
        if (podcastImportOpmlRect(content).contains(input.x, input.y)) {
            state.requestPodcastImportOpml = true;
            return true;
        }
        if (podcastExportOpmlRect(content).contains(input.x, input.y)) {
            state.requestPodcastExportOpml = true;
            return true;
        }
        if (podcastQueryRect(content).contains(input.x, input.y)) {
            state.podcastQueryFocused = true;
            return true;
        }
        if (podcastSearchBtnRect(content).contains(input.x, input.y)) {
            state.requestPodcastSearch = true;
            return true;
        }
        if (podcastChartsBtnRect(content).contains(input.x, input.y)) {
            state.podcastTab = 1;
            state.requestPodcastCharts = true;
            return true;
        }
        const auto& shows = visiblePodcastShows(state);
        const std::size_t showLimit = (std::min<std::size_t>)(6, shows.size());
        for (std::size_t i = 0; i < showLimit; ++i) {
            const Rect row = podcastShowRowRect(content, static_cast<int>(i));
            if (!row.contains(input.x, input.y)) continue;
            if (podcastShowSubRect(row).contains(input.x, input.y)) {
                state.requestPodcastToggleSubscribeUrl = shows[i].feedUrl;
                return true;
            }
            state.selectedPodcastFeedUrl = shows[i].feedUrl;
            state.expandedChaptersEpisodeId.clear();
            state.scrolls[scrollIndex(ScrollSurface::Podcasts)] = {};
            state.requestPodcastOpenFeedUrl = shows[i].feedUrl;
            return true;
        }
        if (!state.expandedChaptersEpisodeId.empty()) {
            const Rect panel = podcastChaptersPanelRect(content);
            if (panel.contains(input.x, input.y)) {
                for (const auto& ep : state.podcastEpisodes) {
                    if (ep.id != state.expandedChaptersEpisodeId) continue;
                    const std::size_t maxCh = (std::min<std::size_t>)(4, ep.chapters.size());
                    for (std::size_t c = 0; c < maxCh; ++c) {
                        if (!podcastChapterRowRect(panel, c).contains(input.x, input.y)) continue;
                        state.requestPodcastPlayEpisodeId = ep.id;
                        state.requestPodcastPlayStartMs = ep.chapters[c].startMs;
                        return true;
                    }
                    break;
                }
                return true;
            }
        }
        const Rect epVp = podcastEpisodesViewport(state, content);
        if (epVp.contains(input.x, input.y)) {
            const VisibleRows range = visibleRows(state, ScrollSurface::Podcasts);
            const float offset = state.scrolls[scrollIndex(ScrollSurface::Podcasts)].offset;
            for (int i = range.first; i < range.first + range.count; ++i) {
                const Rect row = podcastEpisodeRowRect(state, content, i, offset);
                if (!row.contains(input.x, input.y) || !epVp.contains(input.x, input.y)) continue;
                const auto& ep = state.podcastEpisodes[static_cast<std::size_t>(i)];
                if (podcastEpChaptersRect(row).contains(input.x, input.y) &&
                    (!ep.chapters.empty() || !ep.chaptersUrl.empty())) {
                    if (state.expandedChaptersEpisodeId == ep.id) {
                        state.expandedChaptersEpisodeId.clear();
                    } else {
                        state.expandedChaptersEpisodeId = ep.id;
                        if (ep.chapters.empty() && !ep.chaptersUrl.empty())
                            state.requestPodcastLoadChaptersEpisodeId = ep.id;
                    }
                    return true;
                }
                if (podcastEpPlayRect(row).contains(input.x, input.y)) {
                    state.requestPodcastPlayEpisodeId = ep.id;
                    state.requestPodcastPlayStartMs = ep.progressMs > 0 ? ep.progressMs : 0;
                    return true;
                }
                if (podcastEpDownloadRect(row).contains(input.x, input.y)) {
                    if (ep.downloaded) state.requestPodcastDeleteDownloadEpisodeId = ep.id;
                    else state.requestPodcastDownloadEpisodeId = ep.id;
                    return true;
                }
                if (podcastEpPlayedRect(row).contains(input.x, input.y)) {
                    state.requestPodcastTogglePlayedEpisodeId = ep.id;
                    return true;
                }
            }
        }
    }

    if (state.route == Route::Social) {
        state.jamInviteFocused = false;
        state.blendInviteFocused = false;
        const Rect leftPanel = socialLeftPanelRect(content);
        if (leftPanel.contains(input.x, input.y)) {
            if (!state.jamActive) {
                if (jamStartHostBtnRect(leftPanel).contains(input.x, input.y)) {
                    state.requestJamStartHost = true;
                    return true;
                }
                if (jamInviteInputRect(leftPanel).contains(input.x, input.y)) {
                    state.jamInviteFocused = true;
                    return true;
                }
                if (jamJoinBtnRect(leftPanel).contains(input.x, input.y)) {
                    state.requestJamJoin = true;
                    return true;
                }
            } else {
                if (jamCopyInviteRect(leftPanel).contains(input.x, input.y)) {
                    state.requestJamCopyInvite = true;
                    return true;
                }
                if (state.jamIsHost && jamRotateInviteRect(leftPanel).contains(input.x, input.y)) {
                    state.requestJamRotateInvite = true;
                    return true;
                }
                if (state.jamIsHost && jamGuestsControlRect(leftPanel).contains(input.x, input.y)) {
                    state.requestJamToggleGuestsControl = true;
                    return true;
                }
                if (jamLeaveBtnRect(leftPanel).contains(input.x, input.y)) {
                    state.requestJamLeave = true;
                    return true;
                }
                if (state.jamIsHost) {
                    const std::size_t maxM = (std::min<std::size_t>)(6, state.jamMembers.size());
                    for (std::size_t m = 0; m < maxM; ++m) {
                        if (state.jamMembers[m].host) continue;
                        const Rect row = jamMemberRowRect(leftPanel, static_cast<int>(m));
                        if (jamMemberKickRect(row).contains(input.x, input.y)) {
                            state.requestJamKickMemberId = state.jamMembers[m].deviceId;
                            return true;
                        }
                    }
                }
            }
        }
        const Rect rightPanel = socialRightPanelRect(content);
        if (rightPanel.contains(input.x, input.y)) {
            if (blendInviteInputRect(rightPanel).contains(input.x, input.y)) {
                state.blendInviteFocused = true;
                return true;
            }
            if (blendCreateBtnRect(rightPanel).contains(input.x, input.y)) {
                state.requestBlendCreate = true;
                return true;
            }
            if (blendJoinBtnRect(rightPanel).contains(input.x, input.y)) {
                state.requestBlendJoin = true;
                return true;
            }
            const std::size_t pillMax = (std::min<std::size_t>)(4, state.blendRecords.size());
            for (std::size_t b = 0; b < pillMax; ++b) {
                if (!blendRecordPillRect(rightPanel, b).contains(input.x, input.y)) continue;
                state.selectedBlendId = state.blendRecords[b].id;
                state.scrolls[scrollIndex(ScrollSurface::Social)] = {};
                return true;
            }
            if (const auto* active = activeBlendRecord(state)) {
                if (blendPlayMixBtnRect(rightPanel).contains(input.x, input.y)) {
                    state.requestBlendPlayId = active->id;
                    return true;
                }
                if (blendRefreshBtnRect(rightPanel).contains(input.x, input.y)) {
                    state.requestBlendRefreshId = active->id;
                    return true;
                }
                if (blendLeaveBtnRect(rightPanel).contains(input.x, input.y)) {
                    state.requestBlendLeaveId = active->id;
                    return true;
                }
            }
        }
    }

    if (state.searchFocused) {
        state.searchFocused = false;
        return true;
    }
    return false;
}

void paintLyricsFullscreenOverlay(ot::gfx::Renderer& r, const ShellState& s) {
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();
    const int iw = static_cast<int>(w);
    const int ih = static_cast<int>(h);

    r.fillRect({0.0f, 0.0f, w, h}, s.theme.bgBase);
    const float phase = s.reduceMotion ? 0.0f : static_cast<float>(s.animationTimeMs) * 0.00025f;
    const Color halo = s.coverAccentAvailable ? s.coverAccent : s.theme.accent;
    r.fillCircle(w * (0.28f + 0.07f * std::sin(phase)), h * (0.34f + 0.05f * std::cos(phase * 0.8f)),
                 (std::max)(w, h) * 0.42f, halo.withAlpha(s.theme.light ? 0.16f : 0.22f));
    r.fillCircle(w * (0.72f + 0.06f * std::cos(phase * 1.1f)), h * (0.64f + 0.06f * std::sin(phase * 0.7f)),
                 (std::max)(w, h) * 0.36f, s.theme.accent.withAlpha(s.theme.light ? 0.12f : 0.16f));

    const Rect coverBox{28.0f, 28.0f, 76.0f, 76.0f};
    if (!s.nowPlayingCoverSource.empty()) paintCoverArt(r, s, coverBox, s.nowPlayingCoverSource, 8.0f);
    else {
        r.fillRect(coverBox, s.theme.bgRaised, 8.0f);
        r.strokeRect(coverBox, s.theme.hairlineSubtle, 1.0f, 8.0f);
    }
    r.drawText(s.playbackActive
                   ? (s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle)
                   : L"No track playing",
               {88.0f, 28.0f, (std::max)(160.0f, w - 586.0f), 54.0f}, 17.0f, s.theme.fgPrimary, TextAlign::Left,
               true);
    std::wstring sub = s.nowPlayingArtist;
    if (!s.activeRichLyrics.source.empty()) {
        if (!sub.empty()) sub += L"   \u2022   ";
        sub += lyricsSourceUpperBadge(s.activeRichLyrics.source);
    }
    if (const std::string scriptName = ot::lyrics::scriptDisplayLabel(s.lyricsDetectedScript, s.activeRichLyrics.language);
        !scriptName.empty()) {
        sub += L"   \u2022   " + ot::core::toWide(scriptName);
    }
    r.drawText(sub, {88.0f, 54.0f, (std::max)(160.0f, w - 586.0f), 76.0f}, 12.0f, s.theme.fgSecondary);

    auto drawFsButton = [&](const Rect& rect, std::wstring_view label, bool active) {
        r.fillRect(rect, active ? s.theme.accent.withAlpha(0.20f) : s.theme.bgRaised.withAlpha(0.86f), 8.0f);
        r.strokeRect(rect, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(label, {rect.left + 4.0f, rect.top + 8.0f, rect.right - 4.0f, rect.bottom - 5.0f}, 11.5f,
                   active ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);
    };
    drawFsButton(lyricsFullscreenMinusRect(iw), L"-0.25", false);
    drawFsButton(lyricsFullscreenResetRect(iw), formatLyricsOffsetShort(s.lyricsOffsetMs), s.lyricsOffsetMs != 0);
    drawFsButton(lyricsFullscreenPlusRect(iw), L"+0.25", false);
    drawFsButton(lyricsFullscreenSyncRect(iw), L"Sync Studio", false);
    drawFsButton(lyricsFullscreenRomanizeRect(iw), L"Romanize", s.lyricsRomanize);
    drawFsButton(lyricsFullscreenPickerRect(iw), L"Wrong lyrics?", false);
    drawFsButton(lyricsFullscreenCloseRect(iw), L"Close (Esc)", false);

    const int64_t adjPos = s.playbackPositionMs - static_cast<int64_t>(s.lyricsOffsetMs);
    if (!s.lyricsEnabled) {
        r.drawText(L"Lyrics are turned off in Settings.", {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 18.0f,
                   s.theme.fgSecondary, TextAlign::Center);
    } else if (s.lyricsLoading) {
        r.drawText(L"Searching lyrics providers...", {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 18.0f,
                   s.theme.fgSecondary, TextAlign::Center);
    } else if (s.lyricsNoneChosen) {
        r.drawText(L"Lyrics muted for this track. Use Wrong lyrics? to pick a match.",
                   {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 16.0f, s.theme.fgTertiary, TextAlign::Center);
    } else if (s.activeRichLyrics.instrumental) {
        r.drawText(L"\u266A   Instrumental   \u266A", {56.0f, h * 0.44f, w - 56.0f, h * 0.56f}, 24.0f,
                   s.theme.fgSecondary, TextAlign::Center, true);
    } else if (s.activeRichLyrics.lines.empty()) {
        r.drawText(L"No lyrics available yet. Try Wrong lyrics? or Sync Studio.",
                   {56.0f, h * 0.45f, w - 56.0f, h * 0.55f}, 16.0f, s.theme.fgTertiary, TextAlign::Center);
    } else {
        const int activeIdx = s.activeRichLyrics.synced
                                  ? ot::lyrics::activeRichLineIndex(s.activeRichLyrics, adjPos)
                                  : -1;
        constexpr std::size_t kFsSlots = 7;
        const std::size_t count = s.activeRichLyrics.lines.size();
        const int baseCenter = activeIdx >= 0 ? activeIdx : 0;
        const int shifted = std::clamp(baseCenter + s.lyricsFullscreenScrollOffset, 0,
                                       static_cast<int>(count) - 1);
        const std::size_t center = static_cast<std::size_t>(shifted);
        const std::size_t first = count <= kFsSlots ? 0 : (std::min)(center > 3 ? center - 3 : 0, count - kFsSlots);
        const std::size_t shown = (std::min)(kFsSlots, count - first);
        for (std::size_t slot = 0; slot < shown; ++slot) {
            const std::size_t lineIdx = first + slot;
            const Rect row = lyricsFullscreenLineRect(iw, ih, slot, shown);
            const bool isActive = activeIdx >= 0 && lineIdx == static_cast<std::size_t>(activeIdx);
            paintRichLyricLine(r, row, s.activeRichLyrics, lineIdx, adjPos, s.lyricsRomanize, !s.reduceMotion,
                               s.theme, 26.0f, isActive);
        }
    }

    const Rect playBtn = lyricsFullscreenToggleRect(ih);
    drawFsButton(playBtn, s.playbackPlaying ? L"Pause" : L"Play", s.playbackPlaying);
    const Rect seek = lyricsFullscreenSeekRect(iw, ih);
    r.fillRect({seek.left, seek.top + 6.0f, seek.right, seek.bottom - 6.0f}, s.theme.hairlineDefault, 3.0f);
    if (s.playbackDurationMs > 0) {
        const float ratio = std::clamp(
            static_cast<float>(s.playbackPositionMs) / static_cast<float>(s.playbackDurationMs), 0.0f, 1.0f);
        const float fillR = seek.left + seek.width() * ratio;
        if (fillR > seek.left)
            r.fillRect({seek.left, seek.top + 6.0f, fillR, seek.bottom - 6.0f}, s.theme.accent, 3.0f);
        r.fillCircle(fillR, (seek.top + seek.bottom) * 0.5f, 6.0f, s.theme.accent);
    }
    r.drawText(formatPlaybackTime(s.playbackPositionMs) + L" / " + formatPlaybackTime(s.playbackDurationMs),
               {seek.right + 10.0f, static_cast<float>(ih) - 52.0f, w - 20.0f, static_cast<float>(ih) - 26.0f},
               11.0f, s.theme.fgTertiary, TextAlign::Right, false, false, TextFont::Monospace);
}

void paintPodcasts(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Podcasts", {content.left, content.top, content.left + 260.0f, content.top + 34.0f}, 24.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring savedLabel = formatSavedTimeLabel(s.podcastSavedTimeMs);
    std::wstring subtitle = savedLabel.empty() ? L"Subscriptions, chapters, and offline downloads"
                                               : savedLabel + L" via silence trimming";
    if (s.podcastMeteredConnection) subtitle += L"  \u2022  Metered connection";
    r.drawText(subtitle, {content.left, content.top + 36.0f, content.right - 220.0f, content.top + 56.0f}, 12.0f,
               s.theme.fgSecondary);
    if (!s.podcastStatus.empty()) {
        r.drawText(s.podcastStatus, {content.left + 260.0f, content.top + 8.0f, content.right, content.top + 30.0f},
                   11.5f, s.theme.fgTertiary, TextAlign::Right);
    }

    static constexpr std::array<const wchar_t*, 3> kTabs{{L"Subscriptions", L"Discover", L"Downloaded"}};
    for (std::size_t t = 0; t < kTabs.size(); ++t) {
        const Rect btn = podcastTabRect(content, t);
        const bool active = s.podcastTab == static_cast<int>(t);
        paintControlSurface(r, s, btn, 8.0f, active, false, false);
        paintButtonLabel(r, kTabs[t], btn, 11.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }
    const Rect impBtn = podcastImportOpmlRect(content);
    paintControlSurface(r, s, impBtn, 8.0f, false, false, false);
    paintButtonLabel(r, L"Import OPML", impBtn, 11.0f, s.theme.fgSecondary, true);
    const Rect expBtn = podcastExportOpmlRect(content);
    paintControlSurface(r, s, expBtn, 8.0f, false, false, false);
    paintButtonLabel(r, L"Export OPML", expBtn, 11.0f, s.theme.fgSecondary, true);

    const Rect qBox = podcastQueryRect(content);
    paintInputSurface(r, s, qBox, s.podcastQueryFocused, 10.0f);
    const std::wstring qDisplay = s.podcastQuery.empty() ? L"Search podcasts or paste an RSS feed URL..."
                                                       : s.podcastQuery;
    r.drawText(qDisplay, {qBox.left + 12.0f, qBox.top + 9.0f, qBox.right - 12.0f, qBox.bottom - 8.0f}, 12.5f,
               s.podcastQuery.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect searchBtn = podcastSearchBtnRect(content);
    paintControlSurface(r, s, searchBtn, 9.0f, false, true, false);
    paintButtonLabel(r, s.podcastLoading ? L"..." : L"Search", searchBtn, 12.0f, s.theme.onAccent, true);

    const Rect chartsBtn = podcastChartsBtnRect(content);
    paintControlSurface(r, s, chartsBtn, 9.0f, false, false, false);
    paintButtonLabel(r, L"Top Charts", chartsBtn, 11.5f, s.theme.fgPrimary, true);

    const auto& shows = visiblePodcastShows(s);
    if (shows.empty()) {
        const Rect emptyLeft{content.left, content.top + 158.0f, content.left + 278.0f, content.top + 240.0f};
        paintSurfaceCard(r, s, emptyLeft, 12.0f);
        r.drawText(s.podcastTab == 1 ? L"Search shows or open Top Charts." : L"No podcast subscriptions yet.",
                   {emptyLeft.left + 14.0f, emptyLeft.top + 24.0f, emptyLeft.right - 14.0f, emptyLeft.bottom - 14.0f},
                   12.0f, s.theme.fgTertiary, TextAlign::Center);
    } else {
        const std::size_t maxShows = (std::min<std::size_t>)(6, shows.size());
        for (std::size_t i = 0; i < maxShows; ++i) {
            const auto& show = shows[i];
            const Rect row = podcastShowRowRect(content, static_cast<int>(i));
            const bool selected = !s.selectedPodcastFeedUrl.empty() && s.selectedPodcastFeedUrl == show.feedUrl;
            paintRowSurface(r, s, row, 10.0f, selected, true);
            r.drawText(show.name, {row.left + 12.0f, row.top + 12.0f, row.right - 92.0f, row.top + 34.0f}, 13.0f,
                       s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(show.publisher.empty() ? L"Podcast" : show.publisher,
                       {row.left + 12.0f, row.top + 36.0f, row.right - 92.0f, row.bottom - 10.0f}, 11.0f,
                       s.theme.fgTertiary);
            const Rect subBtn = podcastShowSubRect(row);
            paintControlSurface(r, s, subBtn, 7.0f, show.subscribed, false, false);
            paintButtonLabel(r, show.subscribed ? L"Subbed" : L"+ Sub", subBtn, 10.5f,
                             show.subscribed ? s.theme.accent : s.theme.fgSecondary, true);
        }
    }

    const Rect epVp = podcastEpisodesViewport(s, content);
    if (s.podcastEpisodes.empty()) {
        paintSurfaceCard(r, s, epVp, 12.0f);
        r.drawText(L"Select a podcast show to inspect or download episodes.",
                   {epVp.left + 20.0f, epVp.top + 56.0f, epVp.right - 20.0f, epVp.top + 118.0f}, 13.0f,
                   s.theme.fgTertiary, TextAlign::Center, false, true);
    } else {
        const VisibleRows range = visibleRows(s, ScrollSurface::Podcasts);
        const float offset = s.scrolls[scrollIndex(ScrollSurface::Podcasts)].offset;
        r.pushClip(epVp);
        for (int i = range.first; i < range.first + range.count; ++i) {
            const auto& ep = s.podcastEpisodes[static_cast<std::size_t>(i)];
            const Rect row = podcastEpisodeRowRect(s, content, i, offset);
            paintRowSurface(r, s, row, 11.0f, s.expandedChaptersEpisodeId == ep.id, false);
            r.drawText(ep.title, {row.left + 14.0f, row.top + 10.0f, row.right - 112.0f, row.top + 32.0f}, 13.5f,
                       ep.completed ? s.theme.fgTertiary : s.theme.fgPrimary, TextAlign::Left, true);
            std::wstring meta = ep.showName;
            if (!ep.dateLabel.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + ep.dateLabel;
            if (!ep.durationLabel.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + ep.durationLabel;
            r.drawText(meta, {row.left + 14.0f, row.top + 33.0f, row.right - 256.0f, row.top + 52.0f}, 11.0f,
                       s.theme.fgTertiary);

            if (ep.durationMs > 0 && ep.progressMs > 0) {
                const float ratio = std::clamp(
                    static_cast<float>(ep.progressMs) / static_cast<float>(ep.durationMs), 0.0f, 1.0f);
                const float barW = (std::max)(80.0f, row.right - 270.0f - (row.left + 14.0f));
                r.fillRect({row.left + 14.0f, row.top + 62.0f, row.left + 14.0f + barW, row.top + 66.0f},
                           s.theme.hairlineDefault, 2.0f);
                r.fillRect({row.left + 14.0f, row.top + 62.0f, row.left + 14.0f + barW * ratio, row.top + 66.0f},
                           s.theme.accent, 2.0f);
            }

            if (!ep.chapters.empty() || !ep.chaptersUrl.empty()) {
                const Rect chBtn = podcastEpChaptersRect(row);
                const bool expanded = s.expandedChaptersEpisodeId == ep.id;
                r.fillRect(chBtn, expanded ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 7.0f);
                r.strokeRect(chBtn, expanded ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
                paintButtonLabel(r, expanded ? L"Hide ch." : L"Chapters", chBtn, 10.5f,
                                 expanded ? s.theme.accent : s.theme.fgSecondary, true);
            }
            const Rect playBtn = podcastEpPlayRect(row);
            r.fillRect(playBtn, s.theme.accent, 7.0f);
            paintButtonLabel(r, ep.progressMs > 0 ? L"Resume" : L"Play", playBtn, 11.0f, s.theme.bgBase, true);

            const Rect dlBtn = podcastEpDownloadRect(row);
            r.fillRect(dlBtn, ep.downloaded ? s.theme.accent.withAlpha(0.14f) : s.theme.bgElevated, 7.0f);
            r.strokeRect(dlBtn, ep.downloaded ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
            paintButtonLabel(r, ep.downloaded ? L"Delete" : L"Download", dlBtn, 10.5f,
                             ep.downloaded ? s.theme.accent : s.theme.fgSecondary, true);

            const Rect plBtn = podcastEpPlayedRect(row);
            r.fillRect(plBtn, ep.completed ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 7.0f);
            r.strokeRect(plBtn, ep.completed ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
            paintButtonLabel(r, ep.completed ? L"Played" : L"Mark done", plBtn, 10.5f,
                             ep.completed ? s.theme.fgPrimary : s.theme.fgSecondary, true);
        }
        r.popClip();
        paintScrollBar(r, s, ScrollSurface::Podcasts);
    }

    if (!s.expandedChaptersEpisodeId.empty()) {
        const Rect chPanel = podcastChaptersPanelRect(content);
        r.fillRect(chPanel, s.theme.bgRaised, 12.0f);
        r.strokeRect(chPanel, s.theme.accent.withAlpha(0.45f), 1.0f, 12.0f);
        r.drawText(L"Chapters (click to jump)",
                   {chPanel.left + 12.0f, chPanel.top + 8.0f, chPanel.right - 12.0f, chPanel.top + 28.0f}, 12.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        for (const auto& ep : s.podcastEpisodes) {
            if (ep.id != s.expandedChaptersEpisodeId) continue;
            if (ep.chapters.empty()) {
                r.drawText(L"No chapter timestamps found for this episode.",
                           {chPanel.left + 12.0f, chPanel.top + 48.0f, chPanel.right - 12.0f, chPanel.bottom - 12.0f},
                           11.5f, s.theme.fgTertiary);
            } else {
                const std::size_t maxCh = (std::min<std::size_t>)(4, ep.chapters.size());
                for (std::size_t c = 0; c < maxCh; ++c) {
                    const Rect cRow = podcastChapterRowRect(chPanel, c);
                    r.fillRect(cRow, s.theme.bgElevated, 6.0f);
                    r.drawText(formatPlaybackTime(ep.chapters[c].startMs),
                               {cRow.left + 8.0f, cRow.top + 3.0f, cRow.left + 64.0f, cRow.bottom - 2.0f}, 11.0f,
                               s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
                    r.drawText(ep.chapters[c].title,
                               {cRow.left + 72.0f, cRow.top + 3.0f, cRow.right - 8.0f, cRow.bottom - 2.0f}, 11.5f,
                               s.theme.fgPrimary);
                }
            }
            break;
        }
    }
}

void paintSocial(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Social", {content.left, content.top, content.left + 260.0f, content.top + 34.0f}, 24.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Encrypted Listen Together sessions & Taste Blend mixes",
               {content.left, content.top + 36.0f, content.right, content.top + 56.0f}, 12.0f, s.theme.fgSecondary);

    const Rect leftPanel = socialLeftPanelRect(content);
    paintSurfaceCard(r, s, leftPanel, 14.0f, false, s.jamActive);
    r.drawText(L"Listen Together",
               {leftPanel.left + 16.0f, leftPanel.top + 14.0f, leftPanel.right - 130.0f, leftPanel.top + 42.0f}, 16.5f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring jamBadge = s.jamActive
                                      ? (s.jamConnected ? L"CONNECTED" : L"CONNECTING")
                                      : L"IDLE";
    r.drawText(jamBadge, {leftPanel.right - 126.0f, leftPanel.top + 18.0f, leftPanel.right - 16.0f, leftPanel.top + 38.0f},
               10.5f, s.jamConnected ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right, true, false,
               TextFont::Monospace);

    if (!s.jamActive) {
        const Rect hostBtn = jamStartHostBtnRect(leftPanel);
        paintControlSurface(r, s, hostBtn, 9.0f, false, true, false);
        paintButtonLabel(r, L"Start Jam", hostBtn, 12.0f, s.theme.onAccent, true);

        const Rect invBox = jamInviteInputRect(leftPanel);
        paintInputSurface(r, s, invBox, s.jamInviteFocused, 9.0f);
        const std::wstring disp = s.jamInviteInput.empty()
            ? (invBox.width() < 210.0f ? L"Paste jam invite link\u2026" : L"Paste omnitune://jam/... invite link")
            : s.jamInviteInput;
        r.drawText(disp, {invBox.left + 10.0f, invBox.top + 9.0f, invBox.right - 10.0f, invBox.bottom - 8.0f}, 11.5f,
                   s.jamInviteInput.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

        const Rect joinBtn = jamJoinBtnRect(leftPanel);
        paintControlSurface(r, s, joinBtn, 9.0f, false, false, false);
        paintButtonLabel(r, L"Join Jam", joinBtn, 11.5f, s.theme.fgPrimary, true);
    } else {
        const std::wstring roomLine = L"Room " + (s.jamRoomCode.empty() ? L"\u2014" : s.jamRoomCode) + L"  \u2022  " +
                                      (s.jamIsHost ? L"Hosting" : L"Listening along");
        r.drawText(roomLine, {leftPanel.left + 16.0f, leftPanel.top + 52.0f, leftPanel.right - 16.0f, leftPanel.top + 74.0f},
                   13.0f, s.theme.fgPrimary, TextAlign::Left, true, false, TextFont::Monospace);
        if (!s.jamInviteLink.empty()) {
            r.drawText(s.jamInviteLink,
                       {leftPanel.left + 16.0f, leftPanel.top + 78.0f, leftPanel.right - 16.0f, leftPanel.top + 102.0f},
                       10.5f, s.theme.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
        }
        const Rect copyBtn = jamCopyInviteRect(leftPanel);
        r.fillRect(copyBtn, s.theme.accent, 8.0f);
        paintButtonLabel(r, L"Copy invite", copyBtn, 11.0f, s.theme.bgBase, true);

        if (s.jamIsHost) {
            const Rect rotBtn = jamRotateInviteRect(leftPanel);
            r.fillRect(rotBtn, s.theme.bgElevated, 8.0f);
            r.strokeRect(rotBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
            paintButtonLabel(r, L"New link", rotBtn, 11.0f, s.theme.fgSecondary, true);

            const Rect ctrlBtn = jamGuestsControlRect(leftPanel);
            r.fillRect(ctrlBtn, s.jamGuestsCanControl ? s.theme.accent.withAlpha(0.16f) : s.theme.bgElevated, 8.0f);
            r.strokeRect(ctrlBtn, s.jamGuestsCanControl ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
            paintButtonLabel(r, s.jamGuestsCanControl ? L"Guests control: On" : L"Guests control: Off", ctrlBtn,
                             11.0f, s.jamGuestsCanControl ? s.theme.fgPrimary : s.theme.fgSecondary, true);
        }

        const Rect leaveBtn = jamLeaveBtnRect(leftPanel);
        r.fillRect(leaveBtn, s.theme.bgElevated, 8.0f);
        r.strokeRect(leaveBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Leave", leaveBtn, 11.0f, s.theme.fgSecondary, true);

        const std::size_t maxM = (std::min<std::size_t>)(6, s.jamMembers.size());
        for (std::size_t m = 0; m < maxM; ++m) {
            const auto& mem = s.jamMembers[m];
            const Rect row = jamMemberRowRect(leftPanel, static_cast<int>(m));
            r.fillRect(row, s.theme.bgSunken, 8.0f);
            std::wstring label = mem.name + (mem.host ? L"  [HOST]" : (mem.online ? L"" : L"  (away)"));
            r.drawText(label, {row.left + 10.0f, row.top + 8.0f, row.right - 74.0f, row.bottom - 6.0f}, 12.0f,
                       mem.online ? s.theme.fgPrimary : s.theme.fgTertiary);
            if (s.jamIsHost && !mem.host) {
                const Rect kBtn = jamMemberKickRect(row);
                r.fillRect(kBtn, s.theme.bgElevated, 6.0f);
                r.strokeRect(kBtn, s.theme.hairlineDefault, 1.0f, 6.0f);
                paintButtonLabel(r, L"Kick", kBtn, 10.0f, s.theme.fgSecondary, true);
            }
        }
    }
    if (!s.jamSyncStatus.empty()) {
        r.drawText(s.jamSyncStatus,
                   {leftPanel.left + 16.0f, leftPanel.bottom - 34.0f, leftPanel.right - 16.0f, leftPanel.bottom - 12.0f},
                   11.0f, s.theme.fgTertiary);
    }

    const Rect rightPanel = socialRightPanelRect(content);
    paintSurfaceCard(r, s, rightPanel, 14.0f);
    r.drawText(L"Taste Blend",
               {rightPanel.left + 16.0f, rightPanel.top + 14.0f, rightPanel.right - 16.0f, rightPanel.top + 42.0f}, 16.5f,
               s.theme.fgPrimary, TextAlign::Left, true);

    const Rect bBox = blendInviteInputRect(rightPanel);
    paintInputSurface(r, s, bBox, s.blendInviteFocused, 9.0f);
    const std::wstring bDisp = s.blendInviteInput.empty()
        ? (bBox.width() < 210.0f ? L"Paste blend invite link\u2026" : L"Paste omnitune://blend/... invite")
        : s.blendInviteInput;
    r.drawText(bDisp, {bBox.left + 10.0f, bBox.top + 9.0f, bBox.right - 10.0f, bBox.bottom - 8.0f}, 11.5f,
               s.blendInviteInput.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect createBtn = blendCreateBtnRect(rightPanel);
    paintControlSurface(r, s, createBtn, 9.0f, false, true, false);
    paintButtonLabel(r, s.blendBusy ? L"..." : L"New Blend", createBtn, 11.5f, s.theme.onAccent, true);

    const Rect bJoinBtn = blendJoinBtnRect(rightPanel);
    paintControlSurface(r, s, bJoinBtn, 9.0f, false, false, false);
    paintButtonLabel(r, L"Join Blend", bJoinBtn, 11.5f, s.theme.fgPrimary, true);

    const auto* active = activeBlendRecord(s);
    const std::size_t pillMax = (std::min<std::size_t>)(4, s.blendRecords.size());
    for (std::size_t b = 0; b < pillMax; ++b) {
        const Rect pill = blendRecordPillRect(rightPanel, b);
        const bool sel = active && active->id == s.blendRecords[b].id;
        paintControlSurface(r, s, pill, 7.0f, sel, false, false);
        paintButtonLabel(r, s.blendRecords[b].membersLabel.empty() ? L"Blend" : s.blendRecords[b].membersLabel, pill,
                         10.5f, sel ? s.theme.fgPrimary : s.theme.fgSecondary, sel);
    }

    if (active) {
        const std::wstring matchText =
            active->matchPercent >= 0
                ? std::to_wstring(active->matchPercent) + L"% Taste Match  \u2022  " +
                      std::to_wstring(active->sharedCount) + L" shared"
                : L"Waiting for friend profile sync...";
        r.drawText(matchText,
                   {rightPanel.left + 16.0f,
                    rightPanel.top + (socialCompactRightPanel(rightPanel) ? 192.0f : 148.0f),
                    rightPanel.right - 256.0f,
                    rightPanel.top + (socialCompactRightPanel(rightPanel) ? 216.0f : 172.0f)},
                   12.5f, active->matchPercent >= 0 ? s.theme.accent : s.theme.fgSecondary, TextAlign::Left, true);

        const Rect playMixBtn = blendPlayMixBtnRect(rightPanel);
        r.fillRect(playMixBtn, s.theme.accent, 8.0f);
        paintButtonLabel(r, L"Play Mix", playMixBtn, 11.0f, s.theme.bgBase, true);

        const Rect refBtn = blendRefreshBtnRect(rightPanel);
        r.fillRect(refBtn, s.theme.bgElevated, 8.0f);
        r.strokeRect(refBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Refresh", refBtn, 11.0f, s.theme.fgSecondary, true);

        const Rect lvBtn = blendLeaveBtnRect(rightPanel);
        r.fillRect(lvBtn, s.theme.bgElevated, 8.0f);
        r.strokeRect(lvBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Leave", lvBtn, 11.0f, s.theme.fgSecondary, true);

        const Rect vp = blendTracksViewport(rightPanel);
        if (active->rows.empty()) {
            r.drawText(L"Share your blend invite or click Refresh to compute the blended playlist.",
                       {vp.left + 16.0f, vp.top + 40.0f, vp.right - 16.0f, vp.top + 96.0f}, 12.0f, s.theme.fgTertiary,
                       TextAlign::Center, false, true);
        } else {
            const VisibleRows range = visibleRows(s, ScrollSurface::Social);
            const float offset = s.scrolls[scrollIndex(ScrollSurface::Social)].offset;
            r.pushClip(vp);
            for (int i = range.first; i < range.first + range.count; ++i) {
                const auto& rowData = active->rows[static_cast<std::size_t>(i)];
                const Rect row = blendTrackRowRect(rightPanel, i, offset);
                r.fillRect(row, s.theme.bgSunken, 9.0f);
                r.drawText(rowData.title, {row.left + 12.0f, row.top + 7.0f, row.right - 88.0f, row.top + 27.0f}, 12.5f,
                           s.theme.fgPrimary, TextAlign::Left, true);
                std::wstring sub = rowData.artist;
                if (!rowData.subtitle.empty()) sub += (sub.empty() ? L"" : L"  \u2022  ") + rowData.subtitle;
                r.drawText(sub, {row.left + 12.0f, row.top + 28.0f, row.right - 88.0f, row.bottom - 5.0f}, 10.5f,
                           s.theme.fgTertiary);
                if (rowData.shared) {
                    r.drawText(L"SHARED", {row.right - 82.0f, row.top + 16.0f, row.right - 10.0f, row.bottom - 10.0f},
                               10.0f, s.theme.accent, TextAlign::Right, true, false, TextFont::Monospace);
                }
            }
            r.popClip();
            paintScrollBar(r, s, ScrollSurface::Social);
        }
    } else {
        r.drawText(L"Create a Taste Blend and swap the encrypted invite link with a friend.",
                   {rightPanel.left + 20.0f, rightPanel.top + (socialCompactRightPanel(rightPanel) ? 190.0f : 160.0f),
                    rightPanel.right - 20.0f, rightPanel.top + 260.0f},
                   12.5f, s.theme.fgTertiary, TextAlign::Center, false, true);
    }
}

void paintCastPickerModal(ot::gfx::Renderer& r, const ShellState& s, float w, float h) {
    r.fillRect({0.0f, 0.0f, w, h}, s.theme.scrim, 0.0f);
    const Rect panel = castPickerPanelRect(s.windowWidth, s.windowHeight);
    paintElevatedPanel(r, s, panel, 14.0f);

    r.drawText(L"Cast to device", {panel.left + 20.0f, panel.top + 18.0f, panel.right - 210.0f, panel.top + 46.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect scanBtn = castPickerScanRect(panel);
    paintControlSurface(r, s, scanBtn, 8.0f, false, false, false);
    paintButtonLabel(r, s.castDiscovering ? L"Scanning..." : L"Scan LAN", scanBtn, 11.0f, s.theme.fgPrimary, true);

    const Rect closeBtn = castPickerCloseRect(panel);
    paintControlSurface(r, s, closeBtn, 8.0f, false, true, false);
    paintButtonLabel(r, L"Close", closeBtn, 11.0f, s.theme.onAccent, true);

    const std::wstring sub = s.castConnected
                                 ? (L"Active: " + s.castActiveDeviceName + L" (" + s.castActiveKind + L")")
                                 : (s.castDiscovering ? L"Searching Chromecast, Sonos, and DLNA speakers on your LAN..."
                                                      : L"Pick a Chromecast, Sonos, or DLNA renderer");
    r.drawText(sub, {panel.left + 20.0f, panel.top + 52.0f, panel.right - 20.0f, panel.top + 76.0f}, 11.5f,
               s.theme.fgSecondary);

    const std::size_t maxShow = (std::min<std::size_t>)(4, s.castDevices.size());
    for (std::size_t i = 0; i < maxShow; ++i) {
        const auto& dev = s.castDevices[i];
        const Rect row = castPickerDeviceRowRect(panel, static_cast<int>(i));
        r.fillRect(row, dev.active ? s.theme.accent.withAlpha(0.16f) : s.theme.bgRaised, 9.0f);
        r.strokeRect(row, dev.active ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 9.0f);
        r.drawText(dev.name, {row.left + 12.0f, row.top + 7.0f, row.right - 108.0f, row.top + 28.0f}, 13.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring meta = std::wstring(dev.kind.begin(), dev.kind.end()) + L"  \u2022  " + dev.address;
        r.drawText(meta, {row.left + 12.0f, row.top + 30.0f, row.right - 108.0f, row.bottom - 6.0f}, 10.5f,
                   s.theme.fgTertiary);
        r.drawText(dev.active ? L"CONNECTED" : L"CONNECT",
                   {row.right - 104.0f, row.top + 18.0f, row.right - 12.0f, row.bottom - 10.0f}, 10.0f,
                   dev.active ? s.theme.accent : s.theme.fgSecondary, TextAlign::Right, true, false,
                   TextFont::Monospace);
    }
    if (s.castDevices.empty() && !s.castDiscovering) {
        r.drawText(L"No cast speakers discovered on local adapters yet.",
                   {panel.left + 20.0f, panel.top + 170.0f, panel.right - 20.0f, panel.top + 204.0f}, 12.5f,
                   s.theme.fgTertiary, TextAlign::Center);
    }

    if (s.castConnected) {
        const Rect pp = castPickerPlayPauseRect(panel);
        r.fillRect(pp, s.theme.accent, 8.0f);
        paintButtonLabel(r, s.castPlaying ? L"Pause" : L"Play", pp, 11.5f, s.theme.bgBase, true);

        const Rect vd = castPickerVolDownRect(panel);
        r.fillRect(vd, s.theme.bgElevated, 8.0f);
        r.strokeRect(vd, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Vol -", vd, 11.0f, s.theme.fgSecondary, true);

        const Rect vu = castPickerVolUpRect(panel);
        r.fillRect(vu, s.theme.bgElevated, 8.0f);
        r.strokeRect(vu, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Vol +", vu, 11.0f, s.theme.fgSecondary, true);

        const std::wstring volText = std::to_wstring(s.castVolumePercent) + L"%  " + s.castStateText;
        r.drawText(volText, {vu.right + 10.0f, panel.bottom - 44.0f, panel.right - 128.0f, panel.bottom - 20.0f},
                   11.0f, s.theme.fgSecondary, TextAlign::Left, false, false, TextFont::Monospace);

        const Rect dc = castPickerDisconnectRect(panel);
        r.fillRect(dc, s.theme.bgElevated, 8.0f);
        r.strokeRect(dc, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Disconnect", dc, 11.0f, s.theme.fgPrimary, true);
    }
}

void paintLyricsPickerModal(ot::gfx::Renderer& r, const ShellState& s, float w, float h) {
    const Rect scrim{0.0f, 0.0f, w, h};
    r.fillRect(scrim, s.theme.scrim, 0.0f);
    const Rect panel = lyricsPickerPanelRect(s.windowWidth, s.windowHeight);
    paintElevatedPanel(r, s, panel, 14.0f);
    r.drawText(L"Wrong lyrics?", {panel.left + 20.0f, panel.top + 18.0f, panel.right - 20.0f, panel.top + 46.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring sub = s.lyricsPickerSearching
                                 ? L"Searching LRCLIB, Better Lyrics, Apple Music, KuGou & NetEase..."
                                 : (!s.lyricsPickerError.empty()
                                        ? s.lyricsPickerError
                                        : L"Pick a synced, word-level, or plain match for this track");
    r.drawText(sub, {panel.left + 20.0f, panel.top + 50.0f, panel.right - 20.0f, panel.top + 74.0f}, 12.0f,
               s.theme.fgSecondary);
    const std::size_t maxShow = (std::min<std::size_t>)(5, s.lyricsPickerChoices.size());
    for (std::size_t i = 0; i < maxShow; ++i) {
        const auto& hit = s.lyricsPickerChoices[i];
        const Rect row = lyricsPickerRowRect(panel, static_cast<int>(i));
        const bool active = s.activeRichLyrics.source == hit.source &&
                            (hit.id == 0 || hit.id == s.activeRichLyrics.lrclibId);
        r.fillRect(row, active ? s.theme.accent.withAlpha(0.16f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(row, active ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 8.0f);
        std::wstring title = ot::core::toWide(hit.title);
        if (!hit.artist.empty()) title += L"  \u2022  " + ot::core::toWide(hit.artist);
        r.drawText(title, {row.left + 12.0f, row.top + 6.0f, row.right - 134.0f, row.top + 26.0f}, 12.5f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(ot::core::toWide(hit.preview),
                   {row.left + 12.0f, row.top + 27.0f, row.right - 134.0f, row.bottom - 5.0f}, 10.5f,
                   s.theme.fgTertiary);
        const wchar_t* kindBadge = hit.lyrics.wordSynced ? L"WORD" : (hit.synced ? L"SYNCED" : L"PLAIN");
        r.drawText(lyricsSourceUpperBadge(hit.source) + L" \u2022 " + kindBadge,
                   {row.right - 132.0f, row.top + 16.0f, row.right - 10.0f, row.bottom - 10.0f}, 9.5f,
                   hit.lyrics.wordSynced ? s.theme.accent : s.theme.fgSecondary, TextAlign::Right, true, false,
                   TextFont::Monospace);
    }
    if (!s.lyricsPickerSearching && s.lyricsPickerChoices.empty()) {
        r.drawText(L"No lyric candidates matched this track yet.",
                   {panel.left + 20.0f, panel.top + 150.0f, panel.right - 20.0f, panel.top + 180.0f}, 13.0f,
                   s.theme.fgTertiary, TextAlign::Center);
    }
    const Rect autoBtn = lyricsPickerAutoRect(panel);
    r.fillRect(autoBtn, s.theme.bgRaised, 8.0f);
    r.strokeRect(autoBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Auto match", {autoBtn.left + 4.0f, autoBtn.top + 8.0f, autoBtn.right - 4.0f, autoBtn.bottom - 5.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect noneBtn = lyricsPickerNoneRect(panel);
    r.fillRect(noneBtn, s.theme.bgRaised, 8.0f);
    r.strokeRect(noneBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"No lyrics", {noneBtn.left + 4.0f, noneBtn.top + 8.0f, noneBtn.right - 4.0f, noneBtn.bottom - 5.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect closeBtn = lyricsPickerCloseRect(panel);
    r.fillRect(closeBtn, s.theme.accent, 8.0f);
    r.drawText(L"Close", {closeBtn.left + 4.0f, closeBtn.top + 8.0f, closeBtn.right - 4.0f, closeBtn.bottom - 5.0f},
               11.5f, s.theme.bgBase, TextAlign::Center, true);
}

void paintRemoteQrModal(ot::gfx::Renderer& r, const ShellState& s, float w, float h) {
    const Rect scrim{0.0f, 0.0f, w, h};
    r.fillRect(scrim, s.theme.scrim, 0.0f);
    const Rect panel = remoteQrPanelRect(s.windowWidth, s.windowHeight);
    paintElevatedPanel(r, s, panel, 14.0f);
    r.drawText(L"Pair your phone", {panel.left + 20.0f, panel.top + 18.0f, panel.right - 20.0f, panel.top + 46.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Scan with your phone's camera on the same Wi-Fi, or enter the code below.",
               {panel.left + 20.0f, panel.top + 48.0f, panel.right - 20.0f, panel.top + 74.0f}, 11.5f,
               s.theme.fgSecondary);

    const float boxSide = 256.0f;
    const float boxLeft = panel.left + (panel.width() - boxSide) * 0.5f;
    const float boxTop = panel.top + 86.0f;
    const Rect qrCard{boxLeft, boxTop, boxLeft + boxSide, boxTop + boxSide};
    r.fillRect(qrCard, Color{0.99f, 0.99f, 0.99f, 1.0f}, 12.0f);
    r.strokeRect(qrCard, s.theme.hairlineDefault, 1.0f, 12.0f);

    if (!s.remoteQrMatrix.empty()) {
        const int sz = s.remoteQrMatrix.size;
        constexpr int kQuiet = 4;
        const float cell = std::floor((boxSide - 16.0f) / static_cast<float>(sz + 2 * kQuiet));
        const float gridSide = cell * static_cast<float>(sz);
        const float originX = std::floor(qrCard.left + (boxSide - gridSide) * 0.5f);
        const float originY = std::floor(qrCard.top + (boxSide - gridSide) * 0.5f);
        const Color darkModule{0.05f, 0.06f, 0.08f, 1.0f};
        for (int y = 0; y < sz; ++y) {
            for (int x = 0; x < sz; ++x) {
                if (!s.remoteQrMatrix.at(x, y)) continue;
                const float rx = originX + static_cast<float>(x) * cell;
                const float ry = originY + static_cast<float>(y) * cell;
                r.fillRect({rx, ry, rx + cell, ry + cell}, darkModule, 0.0f);
            }
        }
    } else {
        r.drawText(!s.remoteError.empty() ? s.remoteError
                                          : L"Enable Phone remote server in Settings to generate the LAN QR code.",
                   {qrCard.left + 16.0f, qrCard.top + 96.0f, qrCard.right - 16.0f, qrCard.bottom - 16.0f}, 12.0f,
                   Color{0.25f, 0.27f, 0.30f, 1.0f}, TextAlign::Center);
    }

    const std::wstring urlText = s.remoteUrl.empty() ? L"Not listening" : s.remoteUrl;
    r.drawText(urlText, {panel.left + 20.0f, boxTop + boxSide + 16.0f, panel.right - 20.0f, boxTop + boxSide + 38.0f},
               12.5f, s.theme.fgPrimary, TextAlign::Center, true, false, TextFont::Monospace);
    const std::wstring codeText = s.remotePairingSecret.empty() ? L"Code: \u2014" : L"Code: " + s.remotePairingSecret;
    r.drawText(codeText, {panel.left + 20.0f, boxTop + boxSide + 40.0f, panel.right - 20.0f, boxTop + boxSide + 64.0f},
               12.0f, s.theme.accent, TextAlign::Center, true, false, TextFont::Monospace);

    std::size_t activeCount = 0;
    for (const auto& dev : s.remotePairedDevices) {
        if (dev.connected) ++activeCount;
    }
    const std::wstring statusText = std::to_wstring(s.remotePairedDevices.size()) + L" paired  \u2022  " +
                                    std::to_wstring(activeCount) + L" connected";
    r.drawText(statusText,
               {panel.left + 20.0f, boxTop + boxSide + 68.0f, panel.right - 20.0f, boxTop + boxSide + 90.0f}, 11.0f,
               s.theme.fgTertiary, TextAlign::Center);

    const Rect rotBtn = remoteQrRotateRect(panel);
    r.fillRect(rotBtn, s.theme.bgRaised, 8.0f);
    r.strokeRect(rotBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"New code", {rotBtn.left + 4.0f, rotBtn.top + 8.0f, rotBtn.right - 4.0f, rotBtn.bottom - 5.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);
    const Rect closeBtn = remoteQrCloseRect(panel);
    r.fillRect(closeBtn, s.theme.accent, 8.0f);
    r.drawText(L"Close", {closeBtn.left + 4.0f, closeBtn.top + 8.0f, closeBtn.right - 4.0f, closeBtn.bottom - 5.0f},
               12.0f, s.theme.bgBase, TextAlign::Center, true);
}

namespace {

void paintRouteContent(ot::gfx::Renderer& r, const ShellState& state, const Rect& content) {
    switch (state.route) {
        case Route::Home: paintHome(r, state, content); break;
        case Route::Search: paintSearch(r, state, content); break;
        case Route::Library: paintLibrary(r, state, content); break;
        case Route::Album: paintAlbumPage(r, state, content); break;
        case Route::LocalFiles: paintLocalFiles(r, state, content); break;
        case Route::Stats: paintListeningStats(r, state, content); break;
        case Route::NewReleases: paintNewReleases(r, state, content); break;
        case Route::YearReview: paintYearReview(r, state, content); break;
        case Route::Artist: paintArtistPage(r, state, content); break;
        case Route::TrackInfo: paintTrackInfo(r, state, content); break;
        case Route::Profile: paintProfilePage(r, state, content); break;
        case Route::SmartLists: paintSmartLists(r, state, content); break;
        case Route::Radio: paintRadio(r, state, content); break;
        case Route::StationMix: paintStationMix(r, state, content); break;
        case Route::LikedSongs: paintLikedSongs(r, state, content); break;
        case Route::Playlists: paintPlaylists(r, state, content); break;
        case Route::Downloads: paintDownloads(r, state, content); break;
        case Route::Settings: paintSettings(r, state, content); break;
        case Route::NowPlaying: paintNowPlaying(r, state, content); break;
        case Route::Equalizer: paintEqualizer(r, state, content); break;
        case Route::ThemeStudio: paintThemeStudio(r, state, content); break;
        case Route::SyncStudio: paintSyncStudio(r, state, content); break;
        case Route::Podcasts: paintPodcasts(r, state, content); break;
        case Route::Social: paintSocial(r, state, content); break;
    }
}

void paintRouteInteractionFeedback(ot::gfx::Renderer& r, const ShellState& state, const Rect& content) {
    const bool hoverAnimating = state.pointerHoverAnimationUntilMs != 0 &&
                                state.animationTimeMs < state.pointerHoverAnimationUntilMs;
    const bool pressAnimating = state.pointerPressAnimationUntilMs != 0 &&
                                state.animationTimeMs < state.pointerPressAnimationUntilMs;
    if ((!state.pointerInside && !state.pointerPressActive && !hoverAnimating && !pressAnimating) ||
        state.commandPaletteOpen || state.lyricsFullscreenOpen || state.videoPickerOpen ||
        state.lyricsPickerOpen || state.remoteQrModalOpen || state.castPickerOpen)
        return;

    r.pushClip(content);
    for (const FocusTarget& target : keyboardFocusTargets(state)) {
        const Rect& bounds = target.bounds;
        if (bounds.right <= content.left || bounds.left >= content.right ||
            bounds.bottom <= content.top || bounds.top >= content.bottom)
            continue;

        const float hover = pointerHoverOpacity(state, bounds);
        const float press = pointerPressOpacity(state, bounds);
        if (hover <= 0.001f && press <= 0.001f) continue;

        const float radius = std::clamp(bounds.height() * 0.14f, 6.0f, 10.0f);
        if (press > 0.001f)
            r.fillRect(bounds, state.theme.overlayPressed.withAlpha(state.theme.overlayPressed.a * 1.2f * press),
                       radius);
        if (hover > 0.001f)
            r.fillRect(bounds, state.theme.overlayHover.withAlpha(state.theme.overlayHover.a * 0.85f * hover),
                       radius);
    }
    r.popClip();
}

void paintSharedCoverFlight(ot::gfx::Renderer& r, const ShellState& state, const Rect& content) {
    if (!state.coverFlightArmed || state.reduceMotion || state.coverFlightSource.empty() ||
        state.coverFlightStartedAtMs == 0)
        return;
    const bool enteringTarget = state.route == state.coverFlightTargetRoute && !state.coverFlightReverse;
    const bool returningFromTarget = state.coverFlightReverse &&
                                     (state.route == state.coverFlightTargetRoute ||
                                      state.coverFlightTargetRoute == Route::Album);
    if (!enteringTarget && !returningFromTarget) return;

    const uint64_t elapsed = state.animationTimeMs >= state.coverFlightStartedAtMs
                                 ? state.animationTimeMs - state.coverFlightStartedAtMs : 0;
    const float linear = std::clamp(static_cast<float>(elapsed) / 240.0f, 0.0f, 1.0f);
    if (linear >= 1.0f) return;
    const float eased = 1.0f - std::pow(1.0f - linear, 3.0f);
    const Rect targetCover = state.coverFlightTargetRoute == Route::Album
                                 ? albumCoverRect(content)
                                 : playlistDetailCoverRect(content);
    const Rect from = state.coverFlightReverse ? targetCover : state.coverFlightOriginRect;
    const Rect to = state.coverFlightReverse ? state.coverFlightOriginRect : targetCover;
    const auto mix = [eased](float a, float b) { return a + (b - a) * eased; };
    const Rect current{mix(from.left, to.left), mix(from.top, to.top),
                       mix(from.right, to.right), mix(from.bottom, to.bottom)};
    const float targetRadius = state.coverFlightTargetRoute == Route::Album ? 10.0f : 8.0f;
    const float radius = mix(state.coverFlightReverse ? targetRadius : state.coverFlightOriginRadius,
                             state.coverFlightReverse ? state.coverFlightOriginRadius : targetRadius);
    const float edgeAlpha = 0.18f * (1.0f - eased);

    r.pushClip(content);
    r.fillRect({current.left - 3.0f, current.top - 3.0f, current.right + 3.0f, current.bottom + 3.0f},
               state.theme.bgBase.withAlpha(0.30f * (1.0f - eased)), radius + 3.0f);
    paintCoverArt(r, state, current, state.coverFlightSource, radius, L"\u266B");
    if (edgeAlpha > 0.001f) r.strokeRect(current, state.theme.accent.withAlpha(edgeAlpha), 1.0f, radius);
    r.popClip();
}

} // namespace

bool hasFocusedTextInput(const ShellState& state) {
    if (state.commandPaletteOpen || state.searchFocused || state.libraryFilterFocused) return true;
    switch (state.route) {
        case Route::Radio:
            return state.radioSearchFocused || state.radioCustomNameFocused || state.radioCustomUrlFocused;
        case Route::LocalFiles:
            return state.localFilesFilterFocused;
        case Route::SmartLists:
            return state.smartListNameFocused || state.smartListValueFocused;
        case Route::StationMix:
            return state.stationMixArtistFocused || state.stationMixTagsFocused || state.stationMixNameFocused ||
                   state.stationMixEraFromFocused || state.stationMixEraToFocused;
        case Route::Stats:
            return state.listenBrainzUsernameFocused;
        case Route::Downloads:
            return state.youtubeUrlFocused;
        case Route::Equalizer:
            return state.autoEqSearchFocused;
        case Route::SyncStudio:
            return state.lyricsTextFocused;
        case Route::Playlists:
            return state.playlistNameFocused || state.playlistDescriptionFocused || state.playlistImportUrlFocused;
        case Route::Settings:
            return state.proxyHostFocused || state.proxyPortFocused || state.proxyUserFocused ||
                   state.proxyPasswordFocused;
        case Route::Podcasts:
            return state.podcastQueryFocused;
        case Route::Social:
            return state.jamInviteFocused || state.blendInviteFocused;
        default:
            return false;
    }
}

void paint(ot::gfx::Renderer& r, const ShellState& state, const ShellState* transitionFrom) {
    r.setInterfaceFont(state.uiFont);
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();

    g_hoverTracker.rects.clear();
    g_hoverTracker.hasFrame = true;
    g_hoverTracker.recording = true;
    r.fillRect({0, 0, w, h}, state.theme.bgBase);
    paintSidebar(r, state);

    const Rect content{kContentLeft, kTitleBarHeight + 8, w - kContentRightInset,
                       h - kPlayerHeight - 16};
    constexpr uint64_t kPageTransitionDurationMs = 220;
    float transitionProgress = 1.0f;
    if (!state.reduceMotion && state.routeTransitionStartedAtMs != 0 &&
        state.animationTimeMs >= state.routeTransitionStartedAtMs) {
        transitionProgress = std::clamp(
            static_cast<float>(state.animationTimeMs - state.routeTransitionStartedAtMs) /
                static_cast<float>(kPageTransitionDurationMs),
            0.0f, 1.0f);
    }
    const float easedProgress = 1.0f - std::pow(1.0f - transitionProgress, 3.0f);
    const bool pageTransitionActive = transitionProgress < 1.0f;
    const bool hasOutgoingPage = pageTransitionActive && transitionFrom &&
                                 transitionFrom->route != state.route && !state.reduceMotion;
    const float direction = static_cast<float>(state.routeTransitionDirection >= 0 ? 1 : -1);
    if (hasOutgoingPage) {
        g_hoverTracker.recording = false;
        const float outgoingProgress = std::clamp(transitionProgress / 0.40f, 0.0f, 1.0f);
        const float outgoingEase = outgoingProgress * outgoingProgress;
        const float outgoingOffset = -direction * outgoingEase * 12.0f;
        r.pushClip(content);
        r.pushTranslation(outgoingOffset, 0.0f);
        r.pushOpacityLayer(content, 1.0f - outgoingEase);
        paintRouteContent(r, *transitionFrom, content);
        r.popOpacityLayer();
        r.popTransform();
        r.popClip();
        g_hoverTracker.recording = true;
    }
    if (pageTransitionActive) {
        const float offset = (1.0f - easedProgress) * 24.0f * direction;
        r.pushClip(content);
        r.pushTranslation(offset, 0.0f);
        if (hasOutgoingPage) {
            constexpr float kIncomingFadeDelay = 0.28f;
            const float fadeProgress = std::clamp((transitionProgress - kIncomingFadeDelay) /
                                                       (1.0f - kIncomingFadeDelay),
                                                   0.0f, 1.0f);
            const float incomingOpacity = 1.0f - std::pow(1.0f - fadeProgress, 3.0f);
            r.pushOpacityLayer(content, incomingOpacity);
            paintRouteContent(r, state, content);
            paintRouteInteractionFeedback(r, state, content);
            r.popOpacityLayer();
        } else {
            paintRouteContent(r, state, content);
            r.fillRect(content, state.theme.bgBase.withAlpha((1.0f - easedProgress) * 0.34f));
            paintRouteInteractionFeedback(r, state, content);
        }
        r.popTransform();
        r.popClip();
    } else {
        paintRouteContent(r, state, content);
        paintRouteInteractionFeedback(r, state, content);
    }

    paintSharedCoverFlight(r, state, content);
    paintPlayerBar(r, state);
    if (state.queueDrawerOpen) paintQueueDrawer(r, state);
    paintTitleBar(r, state);
    paintKeyboardFocusRing(r, state);
    if (state.lyricsFullscreenOpen) paintLyricsFullscreenOverlay(r, state);
    if (state.videoPickerOpen) {
        const Rect scrim{0.0f, 0.0f, w, h};
        r.fillRect(scrim, state.theme.scrim, 0.0f);
        const Rect panel = videoPickerPanelRect(state.windowWidth, state.windowHeight);
        paintElevatedPanel(r, state, panel, 14.0f);
        r.drawText(L"Music video match", {panel.left + 20.0f, panel.top + 18.0f, panel.right - 20.0f, panel.top + 46.0f},
                   18.0f, state.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring sub = state.videoPickerSearching
                                     ? L"Searching YouTube music video candidates..."
                                     : (!state.videoPickerError.empty() ? state.videoPickerError
                                                                        : L"Pick an official video to align against playback");
        r.drawText(sub, {panel.left + 20.0f, panel.top + 50.0f, panel.right - 20.0f, panel.top + 74.0f}, 12.0f,
                   state.theme.fgSecondary);
        const std::size_t maxShow = (std::min<std::size_t>)(5, state.videoPickerChoices.size());
        for (std::size_t i = 0; i < maxShow; ++i) {
            const auto& c = state.videoPickerChoices[i];
            const Rect row = videoPickerRowRect(panel, static_cast<int>(i));
            const bool active = !state.videoPickerCurrentId.empty() && state.videoPickerCurrentId == c.videoId;
            r.fillRect(row, active ? state.theme.accent.withAlpha(0.16f) : state.theme.bgRaised, 8.0f);
            r.strokeRect(row, active ? state.theme.accent : state.theme.hairlineSubtle, 1.0f, 8.0f);
            r.drawText(c.title, {row.left + 12.0f, row.top + 6.0f, row.right - 92.0f, row.top + 26.0f}, 12.5f,
                       state.theme.fgPrimary, TextAlign::Left, true);
            std::wstring meta = c.channel;
            if (!c.duration.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + c.duration;
            r.drawText(meta, {row.left + 12.0f, row.top + 27.0f, row.right - 92.0f, row.bottom - 5.0f}, 10.5f,
                       state.theme.fgTertiary);
            if (c.officialHint || active) {
                r.drawText(active ? L"ACTIVE" : L"OFFICIAL",
                           {row.right - 88.0f, row.top + 16.0f, row.right - 10.0f, row.bottom - 10.0f}, 10.0f,
                           state.theme.accent, TextAlign::Right, true, false, TextFont::Monospace);
            }
        }
        if (!state.videoPickerSearching && state.videoPickerChoices.empty()) {
            r.drawText(L"No video candidates found for this track.",
                       {panel.left + 20.0f, panel.top + 140.0f, panel.right - 20.0f, panel.top + 170.0f}, 13.0f,
                       state.theme.fgTertiary, TextAlign::Center);
        }
        const Rect origBtn = videoPickerOriginalRect(panel);
        r.fillRect(origBtn, state.theme.bgRaised, 8.0f);
        r.strokeRect(origBtn, state.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(L"Use track upload",
                   {origBtn.left + 4.0f, origBtn.top + 8.0f, origBtn.right - 4.0f, origBtn.bottom - 5.0f},
                   11.5f, state.theme.fgSecondary, TextAlign::Center, true);
        const Rect offBtn = videoPickerDisableRect(panel);
        r.fillRect(offBtn, state.theme.bgRaised, 8.0f);
        r.strokeRect(offBtn, state.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(L"Cover only",
                   {offBtn.left + 4.0f, offBtn.top + 8.0f, offBtn.right - 4.0f, offBtn.bottom - 5.0f},
                   11.5f, state.theme.fgSecondary, TextAlign::Center, true);
        const Rect closeBtn = videoPickerCloseRect(panel);
        r.fillRect(closeBtn, state.theme.accent, 8.0f);
        r.drawText(L"Close",
                   {closeBtn.left + 4.0f, closeBtn.top + 8.0f, closeBtn.right - 4.0f, closeBtn.bottom - 5.0f},
                   11.5f, state.theme.bgBase, TextAlign::Center, true);
    }
    if (state.lyricsPickerOpen) paintLyricsPickerModal(r, state, w, h);
    if (state.remoteQrModalOpen) paintRemoteQrModal(r, state, w, h);
    if (state.castPickerOpen) paintCastPickerModal(r, state, w, h);
    if (state.commandPaletteOpen) paintCommandPalette(r, state);
    paintToastHost(r, state);
    g_hoverTracker.recording = false;
    if (state.grainEnabled) r.drawEmbeddedTiledImage(L"textures/noise-tile.png", {0.0f, 0.0f, w, h}, 0.04f);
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
    r.fillVerticalGradient({0.0f, 0.0f, width, height},
                           mixColor(state.theme.bgRaised, state.theme.bgOverlay, 0.45f), state.theme.bgSunken, 10.0f);
    r.fillRect({8.0f, 0.0f, width - 8.0f, 1.0f}, state.theme.surfaceTopHighlight);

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
        r.fillRect(cover, state.theme.accent.withAlpha(0.18f), 12.0f);
        if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, 12.0f)) {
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
            r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, 10.0f);
            paintButtonLabel(r, state.playbackConnecting ? L"Cancel" : state.playbackPlaying ? L"Pause" : L"Play", play,
                             compactSq ? 10.0f : 11.0f,
                             state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, true);
            const Rect like = miniPlayerLikeRect("square", width, height);
            r.fillRect(like, state.theme.bgRaised, 9.0f);
            r.drawText(savedCurrent ? L"\u2665" : L"\u2661", like, compactSq ? 16.0f : 19.0f,
                       savedCurrent ? state.theme.accent : state.theme.fgSecondary,
                       TextAlign::Center, true);
            const Rect close = miniPlayerCloseRect("square", width, height);
            r.fillRect(close, state.theme.bgRaised, 8.0f);
            r.drawText(L"\u00d7", close, 16.0f, state.theme.fgTertiary, TextAlign::Center, true);
        }
        if (state.miniPlayerVolumeHudVisible) {
            const float hw = (std::min)(128.0f, width - 32.0f);
            const Rect hud{center - hw * 0.5f, height * 0.5f - 23.0f, center + hw * 0.5f, height * 0.5f + 23.0f};
            r.fillRect(hud, state.theme.bgElevated, 8.0f);
            r.drawText(L"Volume  " + std::to_wstring(state.volumePercent) + L"%", hud, 12.0f,
                       state.theme.fgPrimary, TextAlign::Center, true);
        }
        return;
    }

    if (state.miniPlayerMode == "wide") {
        const Rect cover{16.0f, 16.0f, 62.0f, 62.0f};
        r.fillRect(cover, state.theme.accent.withAlpha(0.18f), 8.0f);
        if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, 8.0f)) {
            r.fillCircle(cover.left + 23.0f, cover.top + 23.0f, 12.0f, state.theme.accent);
            r.fillCircle(cover.left + 23.0f, cover.top + 23.0f, 4.0f, state.theme.bgSunken);
        }
        r.drawText(title, {76.0f, 18.0f, 398.0f, 42.0f}, 13.0f,
                   state.playbackActive ? state.theme.fgPrimary : state.theme.fgTertiary, TextAlign::Left, true);
        r.drawText(artist, {76.0f, 42.0f, 398.0f, 62.0f}, 11.0f, state.theme.fgTertiary);
        const Rect play = miniPlayerPlayRect("wide");
        r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, 9.0f);
        paintButtonLabel(r, state.playbackConnecting ? L"Cancel" : state.playbackPlaying ? L"Pause" : L"Play", play,
                         10.0f, state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, true);
        const Rect like = miniPlayerLikeRect("wide");
        r.fillRect(like, state.theme.bgRaised, 9.0f);
            r.drawText(savedCurrent ? L"\u2665" : L"\u2661", like, 18.0f,
                       savedCurrent ? state.theme.accent : state.theme.fgSecondary,
                   TextAlign::Center, true);
        const Rect close = miniPlayerCloseRect("wide");
        r.fillRect(close, state.theme.bgRaised, 8.0f);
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
            r.fillRect(hud, state.theme.bgElevated, 8.0f);
            r.drawText(L"Volume  " + std::to_wstring(state.volumePercent) + L"%", hud, 12.0f,
                       state.theme.fgPrimary, TextAlign::Center, true);
        }
        return;
    }

    const Rect cover{10.0f, 10.0f, 46.0f, 46.0f};
    r.fillRect(cover, state.theme.accent.withAlpha(0.18f), 7.0f);
    if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, 7.0f)) {
        r.fillCircle(cover.left + 18.0f, cover.top + 18.0f, 4.0f, state.theme.accent);
        r.fillCircle(cover.left + 18.0f, cover.top + 18.0f, 1.6f, state.theme.bgSunken);
    }
    r.drawText(title,
               {56.0f, 8.0f, 254.0f, 29.0f}, 12.0f,
               state.playbackActive ? state.theme.fgPrimary : state.theme.fgTertiary, TextAlign::Left, true);
    r.drawText(artist, {56.0f, 29.0f, 254.0f, 47.0f}, 10.5f, state.theme.fgTertiary);

    const Rect play = miniPlayerPlayRect();
    r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, 8.0f);
    r.drawText(state.playbackConnecting ? L"Cancel" : state.playbackPlaying ? L"Pause" : L"Play",
               {play.left + 2.0f, play.top + 13.0f,
                   play.right - 2.0f, play.bottom - 10.0f}, 10.0f,
               state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, TextAlign::Center, true);
    const Rect like = miniPlayerLikeRect();
    r.fillRect(like, state.theme.bgRaised, 8.0f);
    r.drawText(savedCurrent ? L"\u2665" : L"\u2661", like, 18.0f,
               savedCurrent ? state.theme.accent : state.theme.fgSecondary, TextAlign::Center, true);
    const Rect close = miniPlayerCloseRect();
    r.fillRect(close, state.theme.bgRaised, 8.0f);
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
        r.fillRect(hud, state.theme.bgElevated, 8.0f);
        r.strokeRect(hud, state.theme.hairlineDefault, 1.0f, 8.0f);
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
            r.fillRect(pill, Color{0.04f, 0.04f, 0.05f, 0.78f}, 6.0f);
            r.drawText(L"OFFICIAL", {pill.left + 6.0f, pill.top + 5.0f, pill.right - 6.0f, pill.bottom - 4.0f},
                       10.0f, state.theme.fgPrimary, TextAlign::Center, true, false, TextFont::Monospace);
        }
    } else {
        const float artSide = (std::min)(w * 0.42f, h * 0.56f);
        const Rect art{(w - artSide) * 0.5f, (h - artSide) * 0.42f, (w + artSide) * 0.5f, (h + artSide) * 0.42f};
        paintCoverArt(r, state, art, state.nowPlayingCoverSource, 12.0f);
        const std::wstring msg = state.videoStatusText.empty()
                                     ? (state.playbackActive ? L"No video picture for this track" : L"Nothing playing")
                                     : state.videoStatusText;
        r.drawText(msg, {24.0f, art.bottom + 18.0f, w - 24.0f, art.bottom + 46.0f}, 13.0f, state.theme.fgSecondary,
                   TextAlign::Center);
    }
}

} // namespace ot::ui
