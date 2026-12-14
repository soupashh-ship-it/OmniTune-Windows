#include "ui/Shell.h"

#include "audio/EqPresets.h"
#include "core/Util.h"
#include "lyrics/LyricsCache.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <iomanip>
#include <limits>
#include <span>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace ot::ui {

namespace {

using ot::gfx::Color;
using ot::gfx::Rect;
using ot::gfx::TextAlign;
using ot::gfx::TextFont;

constexpr float kSidebarWidth = 232.0f;
constexpr float kTitleBarHeight = 34.0f;
constexpr float kPlayerHeight = 88.0f;
constexpr float kContentLeft = kSidebarWidth + 32.0f;
constexpr Color kErrorColor{0.94f, 0.35f, 0.35f, 1.0f};

struct NavItem {
    Route route;
    const wchar_t* label;
};

constexpr std::array<NavItem, 11> kNav{{
    {Route::Home, L"Home"},
    {Route::Search, L"Search"},
    {Route::Library, L"Library"},
    {Route::Downloads, L"Downloads"},
    {Route::Settings, L"Settings"},
    {Route::NowPlaying, L"Now Playing"},
    {Route::Equalizer, L"Equalizer"},
    {Route::ThemeStudio, L"Theme Studio"},
    {Route::SyncStudio, L"Sync Studio"},
    {Route::Podcasts, L"Podcasts"},
    {Route::Social, L"Social"},
}};

struct ThemePresetOption {
    std::string_view key;
    const wchar_t* label;
    Color accent;
};

constexpr std::array<ThemePresetOption, 6> kDarkThemePresets{{
    {"dark", L"Default", {0.910f, 0.910f, 0.922f, 1.0f}},
    {"amoled", L"AMOLED", {0.867f, 1.0f, 0.278f, 1.0f}},
    {"graphite", L"Graphite", {1.0f, 0.820f, 0.404f, 1.0f}},
    {"nocturne-volt", L"Nocturne Volt", {0.867f, 1.0f, 0.278f, 1.0f}},
    {"nord", L"Nord", {0.533f, 0.753f, 0.816f, 1.0f}},
    {"sepia", L"Sepia", {0.890f, 0.659f, 0.341f, 1.0f}},
}};

constexpr std::array<ThemePresetOption, 3> kLightThemePresets{{
    {"light", L"Default", {0.118f, 0.125f, 0.141f, 1.0f}},
    {"pastel", L"Pastel", {0.416f, 0.294f, 0.769f, 1.0f}},
    {"snow", L"Snow", {0.275f, 0.412f, 0.604f, 1.0f}},
}};

constexpr std::array<const wchar_t*, 10> kEqBandLabels{{L"31 Hz", L"62 Hz", L"125 Hz", L"250 Hz", L"500 Hz",
                                                        L"1 kHz", L"2 kHz", L"4 kHz", L"8 kHz", L"16 kHz"}};

constexpr float kDownloadRowHeight = 72.0f;
constexpr float kDownloadRowGap = 10.0f;
constexpr float kDownloadRowsTop = 214.0f;
constexpr float kSearchRowHeight = 56.0f;
constexpr float kSearchRowGap = 8.0f;
constexpr float kSearchRowsTop = 202.0f;

std::wstring upper(std::wstring value) {
    for (auto& c : value) c = static_cast<wchar_t>(std::towupper(c));
    return value;
}

void paintTitleBar(ot::gfx::Renderer& r, const ShellState& s) {
    r.fillRect({0, 0, static_cast<float>(r.width()) / r.dpiScale(), kTitleBarHeight}, s.theme.bgSunken);

    r.fillCircle(22, kTitleBarHeight * 0.5f, 6.0f, s.theme.accent);
    r.drawText(L"OmniTune", {38, 8, 200, kTitleBarHeight - 6}, 12.5f, s.theme.fgSecondary);

    const float right = static_cast<float>(r.width()) / r.dpiScale();
    const float closeX = right - 22.0f;
    r.fillCircle(closeX, kTitleBarHeight * 0.5f, 5.5f, s.theme.fgTertiary.withAlpha(0.5f));
}

void paintSidebar(ot::gfx::Renderer& r, const ShellState& s) {
    const float height = static_cast<float>(r.height()) / r.dpiScale();
    r.fillRect({0, kTitleBarHeight, kSidebarWidth, height}, s.theme.bgSunken);
    r.fillRect({kSidebarWidth - 1, kTitleBarHeight, kSidebarWidth, height}, s.theme.hairlineSubtle);

    float y = kTitleBarHeight + 26.0f;
    for (const auto& item : kNav) {
        const bool active = item.route == s.route ||
                            (item.route == Route::Library &&
                             (s.route == Route::LikedSongs || s.route == Route::Playlists));
        const Rect row{14, y, kSidebarWidth - 14, y + 40};
        if (active) {
            r.fillRect(row, s.theme.accent.withAlpha(0.10f), 10.0f);
            r.fillRect({row.left, y + 10, row.left + 3, y + 30}, s.theme.accent, 2.0f);
        }
        r.fillCircle(row.left + 24, y + 20, 7.0f,
                     active ? s.theme.accent : s.theme.fgTertiary.withAlpha(0.7f));
        r.drawText(item.label, {row.left + 42, y + 9, row.right - 12, y + 32}, 14.0f,
                   active ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Left, active);
        y += 46.0f;
    }

    const float playerTop = height - kPlayerHeight;
    r.fillRect({14, playerTop - 44, kSidebarWidth - 14, playerTop - 8}, s.theme.bgRaised, 10.0f);
    r.drawText(s.playbackActive && !s.nowPlayingTitle.empty() ? s.nowPlayingTitle : L"Nothing playing",
               {28, playerTop - 36, kSidebarWidth - 20, playerTop - 12}, 12.0f,
               s.playbackActive ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Left, s.playbackActive);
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
    r.drawText(glyph, bounds, fontSize, s.theme.accent.withAlpha(opacity), TextAlign::Center, true);
}

void paintCard(ot::gfx::Renderer& r, const ShellState& s, const Rect& card, const wchar_t* title,
               const wchar_t* subtitle, std::wstring_view coverSource = {}) {
    r.fillRect(card, s.theme.bgRaised, 14.0f);
    r.strokeRect(card, s.theme.hairlineSubtle, 1.0f, 14.0f);
    const Rect art{card.left + 16, card.top + 16, card.right - 16, card.top + 16 + (card.width() - 32) * 0.52f};
    r.fillRect(art, s.theme.bgElevated, 10.0f);
    if (!coverSource.empty()) r.drawCachedCover(coverSource, art, 1.0f, 10.0f);
    r.drawText(title, {card.left + 16, card.bottom - 48, card.right - 16, card.bottom - 28}, 14.0f, s.theme.fgPrimary,
               TextAlign::Left, true);
    r.drawText(subtitle, {card.left + 16, card.bottom - 28, card.right - 16, card.bottom - 10}, 12.0f,
               s.theme.fgTertiary);
}

Rect homeLikedCardRect(const Rect& content, float scrollOffset = 0.0f) {
    constexpr float gap = 16.0f;
    const int columns = content.width() > 900.0f ? 4 : (content.width() > 600.0f ? 3 : 2);
    const float cardWidth = (content.width() - gap * (columns - 1)) / columns;
    const float cardHeight = cardWidth * 0.82f;
    const int column = 1;
    const float top = content.top + 164.0f - scrollOffset;
    return {content.left + column * (cardWidth + gap), top,
            content.left + column * (cardWidth + gap) + cardWidth,
            top + cardHeight};
}

float homeJumpGridBottom(const Rect& content) {
    constexpr float gap = 16.0f;
    const int columns = content.width() > 900.0f ? 4 : (content.width() > 600.0f ? 3 : 2);
    const float cardWidth = (content.width() - gap * (columns - 1)) / columns;
    const float cardHeight = cardWidth * 0.82f;
    const int rows = (4 + columns - 1) / columns;
    return content.top + 164.0f + rows * cardHeight + (rows - 1) * gap;
}

Rect homeSupportCardRect(const Rect& content, float scrollOffset = 0.0f) {
    const float top = homeJumpGridBottom(content) + 20.0f - scrollOffset;
    return {content.left, top, content.right, top + 92.0f};
}

Rect homeSupportGitHubRect(const Rect& content, float scrollOffset = 0.0f) {
    const Rect card = homeSupportCardRect(content, scrollOffset);
    return {card.right - 304.0f, card.top + 26.0f, card.right - 160.0f, card.top + 66.0f};
}

Rect homeSupportDismissRect(const Rect& content, float scrollOffset = 0.0f) {
    const Rect card = homeSupportCardRect(content, scrollOffset);
    return {card.right - 148.0f, card.top + 26.0f, card.right - 16.0f, card.top + 66.0f};
}

float homeShelvesTop(const ShellState& state, const Rect& content) {
    float top = homeJumpGridBottom(content) + 24.0f;
    if (isSupportCardVisible(state)) top += 112.0f;
    return top;
}

Rect homeShelfCardRect(const ShellState& state, const Rect& content, std::size_t shelfIndex,
                       std::size_t cardIndex, float scrollOffset = 0.0f) {
    constexpr float gap = 16.0f;
    constexpr float shelfStride = 224.0f;
    const int columns = content.width() > 900.0f ? 4 : (content.width() > 600.0f ? 3 : 2);
    const float cardWidth = (content.width() - gap * (columns - 1)) / columns;
    const float shelfTop = homeShelvesTop(state, content) + static_cast<float>(shelfIndex) * shelfStride - scrollOffset;
    const int col = static_cast<int>(cardIndex % static_cast<std::size_t>(columns));
    const float left = content.left + static_cast<float>(col) * (cardWidth + gap);
    return {left, shelfTop + 30.0f, left + cardWidth, shelfTop + 206.0f};
}

float homeContentHeight(const ShellState& state, const Rect& content) {
    float bottom = homeShelvesTop(state, content);
    if (!state.homeShelves.empty()) {
        bottom += static_cast<float>(state.homeShelves.size()) * 224.0f;
    } else if (state.homeShelvesLoading) {
        bottom += 56.0f;
    }
    return (std::max)(0.0f, bottom - (content.top + 126.0f));
}

void paintHome(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(upper(s.greeting), {content.left, content.top + 26, content.right, content.top + 52}, 12.0f,
               s.theme.accent, TextAlign::Left, true);
    r.drawText(s.subtitle, {content.left, content.top + 56, content.right, content.top + 104}, 32.0f,
               s.theme.fgPrimary, TextAlign::Left, true);

    const float scrollOffset = s.scrolls[static_cast<std::size_t>(ScrollSurface::Home)].offset;
    const Rect viewport{content.left, content.top + 126.0f, content.right, content.bottom};
    r.pushClip(viewport);

    r.drawText(L"JUMP BACK IN",
               {content.left, content.top + 130.0f - scrollOffset, content.right, content.top + 150.0f - scrollOffset},
               11.5f, s.theme.fgTertiary, TextAlign::Left, true, false, ot::gfx::TextFont::Monospace);

    const float gap = 16.0f;
    const float available = content.width();
    const int columns = available > 900 ? 4 : (available > 600 ? 3 : 2);
    const float cardWidth = (available - gap * (columns - 1)) / columns;
    const float cardHeight = cardWidth * 0.82f;
    const std::array<const wchar_t*, 4> titles{{L"Daily Mix 1", L"Liked Songs", L"Discover Weekly", L"Focus Flow"}};
    const std::array<const wchar_t*, 4> subtitles{{L"Made for you", L"128 tracks", L"Updated Monday", L"Deep work"}};
    for (int i = 0; i < 4; ++i) {
        const int column = i % columns;
        const int row = i / columns;
        const float cardTop = content.top + 164.0f + row * (cardHeight + gap) - scrollOffset;
        const Rect card{content.left + column * (cardWidth + gap), cardTop,
                        content.left + column * (cardWidth + gap) + cardWidth, cardTop + cardHeight};
        if (i == 1) {
            const std::wstring likedSubtitle = std::to_wstring(s.likedTracks.size()) + L" tracks";
            const std::wstring_view cover = (!s.likedTracks.empty() ? std::wstring_view(s.likedTracks.front().coverSource)
                                                                    : std::wstring_view{});
            paintCard(r, s, card, titles[static_cast<std::size_t>(i)], likedSubtitle.c_str(), cover);
        } else {
            paintCard(r, s, card, titles[static_cast<std::size_t>(i)], subtitles[static_cast<std::size_t>(i)]);
        }
    }
    if (isSupportCardVisible(s)) {
        const Rect card = homeSupportCardRect(content, scrollOffset);
        r.fillRect(card, s.theme.bgRaised, 14.0f);
        r.strokeRect(card, s.theme.accent.withAlpha(0.35f), 1.0f, 14.0f);
        r.drawText(L"OmniTune is free & open source",
                   {card.left + 18.0f, card.top + 18.0f, card.right - 320.0f, card.top + 42.0f}, 14.5f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Enjoying native playback? Star the project on GitHub or dismiss this reminder for 30 days.",
                   {card.left + 18.0f, card.top + 46.0f, card.right - 320.0f, card.bottom - 14.0f}, 11.5f,
                   s.theme.fgSecondary, TextAlign::Left, false, true);
        const Rect gh = homeSupportGitHubRect(content, scrollOffset);
        r.fillRect(gh, s.theme.accent, 8.0f);
        paintButtonLabel(r, L"View on GitHub", gh, 11.5f, s.theme.bgBase, true);
        const Rect dismiss = homeSupportDismissRect(content, scrollOffset);
        r.fillRect(dismiss, s.theme.bgElevated, 8.0f);
        r.strokeRect(dismiss, s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, L"Remind me later", dismiss, 11.5f, s.theme.fgSecondary, true);
    }

    if (s.homeShelvesLoading && s.homeShelves.empty()) {
        const float top = homeShelvesTop(s, content) - scrollOffset;
        r.drawText(L"Loading YouTube Music shelves...", {content.left, top, content.right, top + 28.0f}, 12.0f,
                   s.theme.fgTertiary);
    }
    for (std::size_t si = 0; si < s.homeShelves.size(); ++si) {
        const auto& shelf = s.homeShelves[si];
        const float shelfTop = homeShelvesTop(s, content) + static_cast<float>(si) * 224.0f - scrollOffset;
        r.drawText(upper(shelf.title), {content.left, shelfTop, content.right, shelfTop + 22.0f}, 11.5f,
                   s.theme.fgTertiary, TextAlign::Left, true, false, ot::gfx::TextFont::Monospace);
        const std::size_t maxCards = (std::min<std::size_t>)(shelf.items.size(), static_cast<std::size_t>(columns));
        for (std::size_t ci = 0; ci < maxCards; ++ci) {
            const auto& cardItem = shelf.items[ci];
            const Rect card = homeShelfCardRect(s, content, si, ci, scrollOffset);
            r.fillRect(card, s.theme.bgRaised, 12.0f);
            r.strokeRect(card, s.theme.hairlineSubtle, 1.0f, 12.0f);
            const Rect art{card.left + 12.0f, card.top + 12.0f, card.right - 12.0f, card.bottom - 56.0f};
            paintCoverArt(r, s, art, cardItem.coverSource, 8.0f);
            r.drawText(cardItem.title, {card.left + 12.0f, card.bottom - 48.0f, card.right - 12.0f, card.bottom - 28.0f},
                       13.0f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(cardItem.subtitle,
                       {card.left + 12.0f, card.bottom - 26.0f, card.right - 12.0f, card.bottom - 10.0f},
                       11.0f, s.theme.fgTertiary);
        }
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
    return {content.left, content.top + 136.0f, (std::min)(content.right, content.left + 620.0f), content.top + 184.0f};
}

constexpr std::array<std::pair<SearchFilterMode, const wchar_t*>, 6> kSearchFilterModes{{
    {SearchFilterMode::YouTubeSongs, L"Songs"},
    {SearchFilterMode::YouTubeAlbums, L"Albums"},
    {SearchFilterMode::YouTubeArtists, L"Artists"},
    {SearchFilterMode::YouTubePlaylists, L"Lists"},
    {SearchFilterMode::MusicBrainz, L"MB"},
    {SearchFilterMode::Lyrics, L"Lyrics"},
}};

Rect searchFilterPillRect(const Rect& content, std::size_t index) {
    const Rect box = searchBoxRect(content);
    const float leftStart = box.right + 12.0f;
    const float available = (std::max)(180.0f, content.right - leftStart);
    constexpr float gap = 4.0f;
    const float pillW = (available - gap * 5.0f) / 6.0f;
    const float left = leftStart + static_cast<float>(index) * (pillW + gap);
    return {left, box.top + 4.0f, left + pillW, box.bottom - 4.0f};
}

Rect searchResultRowRect(const Rect& content, int rowIndex, float scrollOffset = 0.0f) {
    const float top = content.top + kSearchRowsTop + rowIndex * (kSearchRowHeight + kSearchRowGap) - scrollOffset;
    return {content.left, top, content.right, top + kSearchRowHeight};
}

Rect searchResultQueueRect(const Rect& row) {
    return {row.right - 108.0f, row.top + 11.0f, row.right - 14.0f, row.bottom - 11.0f};
}

constexpr std::array<std::pair<LibraryTab, const wchar_t*>, 4> kLibraryTabs{{
    {LibraryTab::History, L"History"},
    {LibraryTab::Tracks, L"Tracks"},
    {LibraryTab::Albums, L"Albums"},
    {LibraryTab::Artists, L"Artists"},
}};

Rect libraryTabButtonRect(const Rect& content, std::size_t index) {
    const float left = content.left + static_cast<float>(index) * 80.0f;
    return {left, content.top + 132.0f, left + 74.0f, content.top + 166.0f};
}

Rect librarySortButtonRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 128.0f, content.right - 14.0f, content.top + 170.0f};
}

Rect libraryViewButtonRect(const Rect& content) {
    return {content.right - 626.0f, content.top + 128.0f, content.right - 506.0f, content.top + 170.0f};
}

Rect libraryLikedButtonRect(const Rect& content) {
    return {content.right - 330.0f, content.top + 128.0f, content.right - 178.0f, content.top + 170.0f};
}

Rect libraryPlaylistsButtonRect(const Rect& content) {
    return {content.right - 494.0f, content.top + 128.0f, content.right - 342.0f, content.top + 170.0f};
}

Rect libraryLastfmImportRect(const Rect& content) {
    return {content.left, content.top + 176.0f, content.left + 150.0f, content.top + 212.0f};
}

Rect libraryLastfmClearRect(const Rect& content) {
    return {content.left + 158.0f, content.top + 176.0f, content.left + 290.0f, content.top + 212.0f};
}

Rect libraryListenBrainzImportRect(const Rect& content) {
    return {content.left + 298.0f, content.top + 176.0f, content.left + 486.0f, content.top + 212.0f};
}

Rect libraryListenBrainzClearRect(const Rect& content) {
    return {content.left + 494.0f, content.top + 176.0f, content.left + 652.0f, content.top + 212.0f};
}

Rect libraryListenBrainzUsernameRect(const Rect& content) {
    return {content.left, content.top + 220.0f, content.left + 270.0f, content.top + 256.0f};
}

Rect libraryListenBrainzUsernameImportRect(const Rect& content) {
    return {content.left + 278.0f, content.top + 220.0f, content.left + 464.0f, content.top + 256.0f};
}

Rect libraryYearReviewRect(const Rect& content) {
    return {content.right - 170.0f, content.top + 176.0f, content.right, content.top + 212.0f};
}

Rect librarySmartListsRect(const Rect& content) {
    return {content.right - 170.0f, content.top + 220.0f, content.right, content.top + 256.0f};
}

Rect libraryAnalyseNowRect(const Rect& content) {
    return {content.right - 340.0f, content.top + 220.0f, content.right - 180.0f, content.top + 256.0f};
}

Rect smartListsBackRect(const Rect& content) { return {content.left, content.top + 14.0f, content.left + 126.0f, content.top + 52.0f}; }
Rect smartListsStationMixRect(const Rect& content) { return {content.right - 160.0f, content.top + 14.0f, content.right, content.top + 52.0f}; }
Rect smartListsCreateRect(const Rect& content) { return {content.left, content.top + 68.0f, content.left + 270.0f, content.top + 108.0f}; }
Rect smartListsNameRect(const Rect& content) { return {content.left + 300.0f, content.top + 68.0f, content.left + 545.0f, content.top + 108.0f}; }
Rect smartListsImportRect(const Rect& content) { return {content.left + 556.0f, content.top + 68.0f, content.left + 652.0f, content.top + 108.0f}; }
Rect smartListsExportRect(const Rect& content) { return {content.left + 660.0f, content.top + 68.0f, content.left + 756.0f, content.top + 108.0f}; }
Rect smartListsAddGroupRect(const Rect& content) { return {content.left + 764.0f, content.top + 68.0f, content.left + 862.0f, content.top + 108.0f}; }
Rect smartListsAddRuleRect(const Rect& content) { return {content.left + 870.0f, content.top + 68.0f, content.right, content.top + 108.0f}; }
Rect smartListsFieldRect(const Rect& content) { return {content.left + 300.0f, content.top + 122.0f, content.left + 456.0f, content.top + 160.0f}; }
Rect smartListsOperatorRect(const Rect& content) { return {content.left + 468.0f, content.top + 122.0f, content.left + 624.0f, content.top + 160.0f}; }
Rect smartListsValueRect(const Rect& content) { return {content.left + 636.0f, content.top + 122.0f, content.right - 164.0f, content.top + 160.0f}; }
Rect smartListsDeleteRect(const Rect& content) { return {content.right - 154.0f, content.top + 122.0f, content.right, content.top + 160.0f}; }
Rect stationMixBackRect(const Rect& content) { return {content.left, content.top + 14.0f, content.left + 126.0f, content.top + 52.0f}; }
Rect stationMixArtistRect(const Rect& content) { return {content.left, content.top + 112.0f, content.left + 380.0f, content.top + 152.0f}; }
Rect stationMixTagsRect(const Rect& content) { return {content.left + 398.0f, content.top + 112.0f, content.left + 758.0f, content.top + 152.0f}; }
Rect stationMixDiscoveryRect(const Rect& content) { return {content.left, content.top + 178.0f, content.left + 500.0f, content.top + 202.0f}; }
Rect stationMixGenerateRect(const Rect& content) { return {content.right - 180.0f, content.top + 164.0f, content.right, content.top + 208.0f}; }
Rect stationMixQueueRect(const Rect& content) { return {content.right - 180.0f, content.top + 214.0f, content.right, content.top + 258.0f}; }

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

Rect artistBackRect(const Rect& content) {
    return {content.left, content.top + 20.0f, content.left + 142.0f, content.top + 58.0f};
}

Rect artistQueueTopTracksRect(const Rect& content) {
    return {content.right - 190.0f, content.top + 20.0f, content.right, content.top + 58.0f};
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

Rect libraryTrackRect(const Rect& content, int itemIndex, float scrollOffset, LibraryViewMode viewMode) {
    if (viewMode == LibraryViewMode::Grid) {
        constexpr int columns = 3;
        constexpr float gap = 12.0f;
        constexpr float rowHeight = 132.0f;
        const float tileWidth = (content.width() - gap * (columns - 1)) / columns;
        const int row = itemIndex / columns;
        const int column = itemIndex % columns;
        const float left = content.left + column * (tileWidth + gap);
        const float top = content.top + 274.0f + row * (rowHeight + gap) - scrollOffset;
        return {left, top, left + tileWidth, top + rowHeight};
    }
    const float top = content.top + 274.0f + static_cast<float>(itemIndex) * 62.0f - scrollOffset;
    return {content.left, top, content.right, top + 54.0f};
}

Rect likedSongsBackRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 80.0f, content.right - 14.0f, content.top + 118.0f};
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

Rect playlistNameRect(const Rect& content) {
    return {content.left, content.top + 80.0f, content.right - 178.0f, content.top + 122.0f};
}

Rect playlistSaveRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 80.0f, content.right - 14.0f, content.top + 122.0f};
}

Rect playlistDescriptionRect(const Rect& content) {
    return {content.left, content.top + 132.0f, content.right, content.top + 178.0f};
}

Rect playlistDeleteRect(const Rect& content) {
    return {content.left, content.top + 190.0f, content.left + 132.0f, content.top + 230.0f};
}

Rect playlistAddCurrentRect(const Rect& content) {
    return {content.left + 144.0f, content.top + 190.0f, content.left + 310.0f, content.top + 230.0f};
}

Rect playlistUndoRect(const Rect& content) {
    return {content.left + 322.0f, content.top + 190.0f, content.left + 458.0f, content.top + 230.0f};
}

Rect playlistChooseCoverRect(const Rect& content) {
    return {content.left + 470.0f, content.top + 190.0f, content.left + 610.0f, content.top + 230.0f};
}

Rect playlistRemoveCoverRect(const Rect& content) {
    return {content.left + 622.0f, content.top + 190.0f, content.left + 762.0f, content.top + 230.0f};
}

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
    if (track.localPath.empty()) return;
    state.requestPlaybackPath = track.localPath;
    state.requestPlaybackTitle = track.title;
    state.requestPlaybackArtist = track.artist;
    state.requestPlaybackDurationMs = track.durationMs;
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

Rect settingsEqualizerButtonRect(const Rect& content) {
    return {content.right - 174.0f, content.top + 26.0f, content.right - 24.0f, content.top + 72.0f};
}

Rect settingsThemeButtonRect(const Rect& content) {
    return {content.right - 334.0f, content.top + 26.0f, content.right - 184.0f, content.top + 72.0f};
}

Rect settingsSpotifyButtonRect(const Rect& content) {
    return {content.right - 654.0f, content.top + 26.0f, content.right - 504.0f, content.top + 72.0f};
}

Rect settingsSpotifySwitchButtonRect(const Rect& content) {
    return {content.right - 494.0f, content.top + 26.0f, content.right - 344.0f, content.top + 72.0f};
}

Rect settingsMiniPlayerButtonRect(const Rect& content) {
    return {content.right - 814.0f, content.top + 26.0f, content.right - 664.0f, content.top + 72.0f};
}

Rect settingsProfileButtonRect(const Rect& content) {
    return {content.right - 150.0f, content.top + 84.0f, content.right, content.top + 124.0f};
}

Rect miniPlayerPlayRect() { return {264.0f, 7.0f, 302.0f, 49.0f}; }
Rect miniPlayerLikeRect() { return {307.0f, 7.0f, 341.0f, 49.0f}; }
Rect miniPlayerCloseRect() { return {346.0f, 7.0f, 374.0f, 49.0f}; }
Rect miniPlayerPlayRect(std::string_view mode) {
    if (mode == "square") return {110.0f, 238.0f, 178.0f, 282.0f};
    if (mode == "wide") return {406.0f, 34.0f, 452.0f, 78.0f};
    return miniPlayerPlayRect();
}
Rect miniPlayerLikeRect(std::string_view mode) {
    if (mode == "square") return {44.0f, 244.0f, 92.0f, 282.0f};
    if (mode == "wide") return {460.0f, 34.0f, 506.0f, 78.0f};
    return miniPlayerLikeRect();
}
Rect miniPlayerCloseRect(std::string_view mode) {
    if (mode == "square") return {248.0f, 8.0f, 280.0f, 40.0f};
    if (mode == "wide") return {488.0f, 4.0f, 516.0f, 32.0f};
    return miniPlayerCloseRect();
}

Rect themeStudioPresetPanelRect(const Rect& content) {
    return {content.left, content.top + 116.0f, content.left + 420.0f, content.bottom - 8.0f};
}

Rect themeStudioPresetRect(const Rect& content, std::size_t index) {
    const Rect panel = themeStudioPresetPanelRect(content);
    const float left = panel.left + 16.0f + static_cast<float>(index % 2) * 196.0f;
    const float top = panel.top + 76.0f + static_cast<float>(index / 2) * 82.0f;
    return {left, top, left + 188.0f, top + 70.0f};
}

Rect themeStudioPickerPanelRect(const Rect& content) {
    return {content.left + 436.0f, content.top + 116.0f, content.right, content.bottom - 8.0f};
}

Rect themeStudioSvRect(const Rect& content) {
    const Rect panel = themeStudioPickerPanelRect(content);
    return {panel.left + 18.0f, panel.top + 76.0f, panel.left + 348.0f, panel.top + 320.0f};
}

Rect themeStudioHueRect(const Rect& content) {
    const Rect panel = themeStudioPickerPanelRect(content);
    return {panel.left + 364.0f, panel.top + 76.0f, panel.left + 390.0f, panel.top + 320.0f};
}

Rect themeStudioFontRect(const Rect& content, std::size_t index) {
    const Rect panel = themeStudioPresetPanelRect(content);
    const float top = panel.top + 340.0f + static_cast<float>(index) * 52.0f;
    return {panel.left + 16.0f, top, panel.right - 16.0f, top + 50.0f};
}

Rect themeStudioGrainRect(const Rect& content) {
    const Rect panel = themeStudioPresetPanelRect(content);
    return {panel.left + 16.0f, panel.top + 444.0f, panel.right - 16.0f, panel.top + 486.0f};
}

Rect themeStudioReduceMotionRect(const Rect& content) {
    const Rect panel = themeStudioPresetPanelRect(content);
    return {panel.left + 16.0f, panel.top + 488.0f, panel.right - 16.0f, panel.top + 530.0f};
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

Rect equalizerEnabledButtonRect(const Rect& content) {
    return {content.right - 170.0f, content.top + 102.0f, content.right - 24.0f, content.top + 144.0f};
}

Rect equalizerPresetButtonRect(const Rect& content) {
    return {content.right - 422.0f, content.top + 102.0f, content.right - 252.0f, content.top + 144.0f};
}

Rect equalizerResetButtonRect(const Rect& content) {
    return {content.right - 244.0f, content.top + 102.0f, content.right - 178.0f, content.top + 144.0f};
}

Rect equalizerPreampSliderRect(const Rect& content) {
    return {content.left + 190.0f, content.top + 230.0f, content.right - 24.0f, content.top + 242.0f};
}

Rect autoEqSearchRect(const Rect& content) {
    return {content.left, content.top + 157.0f, content.left + content.width() * 0.48f, content.top + 195.0f};
}

Rect autoEqImportButtonRect(const Rect& content) {
    return {content.right - 182.0f, content.top + 157.0f, content.right - 88.0f, content.top + 195.0f};
}

Rect autoEqClearButtonRect(const Rect& content) {
    return {content.right - 80.0f, content.top + 157.0f, content.right, content.top + 195.0f};
}

Rect autoEqResultsPanelRect(const Rect& content) {
    return {content.left, content.top + 196.0f, content.right, content.top + 300.0f};
}

Rect autoEqResultRect(const Rect& content, std::size_t index) {
    const Rect panel = autoEqResultsPanelRect(content);
    const float top = panel.top + 4.0f + static_cast<float>(index) * 32.0f;
    return {panel.left + 5.0f, top, panel.right - 5.0f, top + 29.0f};
}

Rect equalizerPlotRect(const Rect& content) {
    return {content.left, content.top + 278.0f, content.right, content.top + 386.0f};
}

Rect equalizerBandCardRect(const Rect& content, std::size_t index) {
    const float gap = 10.0f;
    const float cardWidth = (content.width() - gap * 4.0f) / 5.0f;
    const float rowTop = content.top + 400.0f + (index / 5) * 116.0f;
    const float left = content.left + (index % 5) * (cardWidth + gap);
    return {left, rowTop, left + cardWidth, rowTop + 106.0f};
}

Rect equalizerBandSliderRect(const Rect& content, std::size_t index) {
    const Rect card = equalizerBandCardRect(content, index);
    return {card.left + card.width() * 0.5f - 16.0f, card.top + 28.0f,
            card.left + card.width() * 0.5f + 16.0f, card.top + 78.0f};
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
    return {content.left, content.top + 176.0f, content.left + 126.0f, content.top + 224.0f};
}

Rect nowPlayingStopRect(const Rect& content) {
    return {content.left + 140.0f, content.top + 176.0f, content.left + 254.0f, content.top + 224.0f};
}

Rect nowPlayingLikeRect(const Rect& content) {
    return {content.left + 276.0f, content.top + 176.0f, content.left + 330.0f, content.top + 224.0f};
}

Rect nowPlayingQueueRect(const Rect& content) {
    return {content.left + 344.0f, content.top + 176.0f, content.left + 462.0f, content.top + 224.0f};
}

Rect nowPlayingCreditsRect(const Rect& content) {
    return {content.left + 474.0f, content.top + 176.0f, content.left + 634.0f, content.top + 224.0f};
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
    return {content.left + 374.0f, content.top + 316.0f, content.left + 468.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsPickerRect(const Rect& content) {
    return {content.left + 476.0f, content.top + 316.0f, content.left + 574.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsRomanizeRect(const Rect& content) {
    return {content.left + 582.0f, content.top + 316.0f, content.left + 654.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsMinusRect(const Rect& content) {
    return {content.right - 134.0f, content.top + 316.0f, content.right - 92.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsOffsetRect(const Rect& content) {
    return {content.right - 90.0f, content.top + 316.0f, content.right - 44.0f, content.top + 352.0f};
}

Rect nowPlayingLyricsPlusRect(const Rect& content) {
    return {content.right - 42.0f, content.top + 316.0f, content.right, content.top + 352.0f};
}

Rect nowPlayingVideoStageRect(const Rect& content) {
    const float top = content.top + 366.0f;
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

Rect lyricsActionRect(const Rect& content) {
    return {content.left, content.top + 232.0f, content.left + 180.0f, content.top + 270.0f};
}

Rect lyricsAlignClipboardRect(const Rect& content) {
    return {content.left + 190.0f, content.top + 232.0f, content.left + 356.0f, content.top + 270.0f};
}

Rect lyricsFetchOnlineRect(const Rect& content) {
    return {content.left + 366.0f, content.top + 232.0f, content.left + 518.0f, content.top + 270.0f};
}

Rect lyricsUndoRect(const Rect& content) {
    return {content.right - 218.0f, content.top + 232.0f, content.right - 108.0f, content.top + 270.0f};
}

Rect lyricsSaveRect(const Rect& content) {
    return {content.right - 100.0f, content.top + 232.0f, content.right, content.top + 270.0f};
}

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

Rect playerBarSeekRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = (kSidebarWidth + static_cast<float>(state.windowWidth)) * 0.5f;
    return {centerX - 170.0f, top + 62.0f, centerX + 170.0f, top + 79.0f};
}

Rect playerBarToggleRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = (kSidebarWidth + static_cast<float>(state.windowWidth)) * 0.5f;
    return {centerX - 22.0f, top + 26.0f, centerX + 22.0f, top + 60.0f};
}

Rect playerBarLikeRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = (kSidebarWidth + static_cast<float>(state.windowWidth)) * 0.5f;
    return {centerX + 40.0f, top + 26.0f, centerX + 76.0f, top + 62.0f};
}

Rect playerBarCastRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 322.0f, top + 24.0f, w - 254.0f, top + 54.0f};
}

Rect playerBarQueueRect(const ShellState& state) {
    const float top = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float w = static_cast<float>(state.windowWidth);
    return {w - 246.0f, top + 24.0f, w - 166.0f, top + 54.0f};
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

Rect blendInviteInputRect(const Rect& rightPanel) {
    return {rightPanel.left + 16.0f, rightPanel.top + 56.0f, rightPanel.right - 224.0f, rightPanel.top + 94.0f};
}

Rect blendCreateBtnRect(const Rect& rightPanel) {
    return {rightPanel.right - 216.0f, rightPanel.top + 56.0f, rightPanel.right - 114.0f, rightPanel.top + 94.0f};
}

Rect blendJoinBtnRect(const Rect& rightPanel) {
    return {rightPanel.right - 106.0f, rightPanel.top + 56.0f, rightPanel.right - 16.0f, rightPanel.top + 94.0f};
}

Rect blendRecordPillRect(const Rect& rightPanel, std::size_t idx) {
    const float left = rightPanel.left + 16.0f + static_cast<float>(idx) * 116.0f;
    return {left, rightPanel.top + 104.0f, (std::min)(rightPanel.right - 16.0f, left + 110.0f),
            rightPanel.top + 132.0f};
}

Rect blendPlayMixBtnRect(const Rect& rightPanel) {
    return {rightPanel.right - 248.0f, rightPanel.top + 144.0f, rightPanel.right - 162.0f, rightPanel.top + 174.0f};
}

Rect blendRefreshBtnRect(const Rect& rightPanel) {
    return {rightPanel.right - 156.0f, rightPanel.top + 144.0f, rightPanel.right - 84.0f, rightPanel.top + 174.0f};
}

Rect blendLeaveBtnRect(const Rect& rightPanel) {
    return {rightPanel.right - 78.0f, rightPanel.top + 144.0f, rightPanel.right - 16.0f, rightPanel.top + 174.0f};
}

Rect blendTracksViewport(const Rect& rightPanel) {
    return {rightPanel.left + 16.0f, rightPanel.top + 190.0f, rightPanel.right - 10.0f, rightPanel.bottom - 14.0f};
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
    r.drawText(s.currentTrackLiked ? L"\u2665" : L"\u2661", bounds, inPlayerBar ? 21.0f : 24.0f,
               s.currentTrackLiked ? s.theme.accent : s.theme.fgTertiary, TextAlign::Center, true);
}

enum class FocusTargetKind {
    Button,
    SearchInput,
    DownloadInput,
    VolumeSlider,
    EqPreamp,
    EqBand,
    AutoEqSearchInput,
    AutoEqResult,
    NowPlayingSeek,
    PlayerSeek,
    SearchResult,
    LibraryTrack,
    LikedTrack,
    PlaylistNameInput,
    PlaylistDescriptionInput,
    PlaylistImportInput,
    PlaylistRow,
    PlaylistTrackRow,
    DownloadAction,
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
    StationArtistInput,
    StationTagsInput
};

struct FocusTarget {
    Rect bounds;
    FocusTargetKind kind = FocusTargetKind::Button;
    std::size_t index = 0;
    bool scrollable = false;
};

Rect shellContentRect(const ShellState& state) {
    return {kContentLeft, kTitleBarHeight + 8.0f, static_cast<float>(state.windowWidth) - 32.0f,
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
        rows.push_back({t.id, t.title, t.artist, t.album, t.coverSource, t.localPath, t.durationMs,
                        t.bpm, t.camelotKey, t.musicalKey, t.playCount});
    }
    for (const auto& h : state.libraryHistory) {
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

ScrollMetrics scrollMetrics(const ShellState& state, ScrollSurface surface) {
    const Rect content = shellContentRect(state);
    ScrollMetrics metrics;
    switch (surface) {
        case ScrollSurface::Home:
            metrics.viewport = {content.left, content.top + 126.0f, content.right, content.bottom};
            metrics.contentHeight = homeContentHeight(state, content);
            break;
        case ScrollSurface::Search: {
            metrics.viewport = {content.left, content.top + kSearchRowsTop, content.right, content.bottom};
            metrics.rowHeight = kSearchRowHeight;
            metrics.rowGap = kSearchRowGap;
            const auto vis = visibleSearchIndices(state);
            metrics.itemCount = state.searchInProgress
                                    ? 0
                                    : static_cast<int>(vis.size() + (state.searchHasMore ? 1 : 0));
            break;
        }
        case ScrollSurface::Library: {
            metrics.viewport = {content.left, content.top + 274.0f, content.right, content.bottom};
            int count = static_cast<int>(state.libraryHistory.size());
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
        metrics.track = {metrics.viewport.right - 6.0f, metrics.viewport.top,
                         metrics.viewport.right - 2.0f, metrics.viewport.bottom};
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
    const float navTop = kTitleBarHeight + 26.0f;
    for (std::size_t i = 0; i < kNav.size(); ++i) {
        const float top = navTop + static_cast<float>(i) * 46.0f;
        targets.push_back({{14.0f, top, kSidebarWidth - 14.0f, top + 40.0f}, FocusTargetKind::Button});
    }

    const Rect content = shellContentRect(state);
    switch (state.route) {
        case Route::Search: {
            targets.push_back({searchBoxRect(content), FocusTargetKind::SearchInput});
            const auto vis = visibleSearchIndices(state);
            const int visCount = state.searchInProgress ? 0 : static_cast<int>(vis.size());
            for (int rowIndex = 0; rowIndex < visCount; ++rowIndex) {
                targets.push_back({searchResultQueueRect(searchResultRowRect(
                                       content, rowIndex, state.scrolls[scrollIndex(ScrollSurface::Search)].offset)),
                                   FocusTargetKind::SearchResult, static_cast<std::size_t>(rowIndex)});
            }
            if (!state.searchInProgress && state.searchHasMore) {
                targets.push_back({searchResultRowRect(
                                       content, visCount, state.scrolls[scrollIndex(ScrollSurface::Search)].offset),
                                   FocusTargetKind::SearchResult, static_cast<std::size_t>(visCount)});
            }
            break;
        }
        case Route::Library: {
            targets.push_back({libraryViewButtonRect(content), FocusTargetKind::Button});
            targets.push_back({librarySortButtonRect(content), FocusTargetKind::Button});
            targets.push_back({libraryLikedButtonRect(content), FocusTargetKind::Button});
            targets.push_back({libraryLastfmImportRect(content), FocusTargetKind::Button});
            targets.push_back({libraryLastfmClearRect(content), FocusTargetKind::Button});
            targets.push_back({libraryListenBrainzImportRect(content), FocusTargetKind::Button});
            targets.push_back({libraryListenBrainzClearRect(content), FocusTargetKind::Button});
            targets.push_back({libraryListenBrainzUsernameRect(content), FocusTargetKind::Button});
            targets.push_back({libraryListenBrainzUsernameImportRect(content), FocusTargetKind::Button});
            targets.push_back({libraryYearReviewRect(content), FocusTargetKind::Button});
            targets.push_back({librarySmartListsRect(content), FocusTargetKind::Button});
            targets.push_back({libraryAnalyseNowRect(content), FocusTargetKind::Button});
            int itemCount = static_cast<int>(state.libraryHistory.size());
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
                                       state.libraryViewMode),
                                   FocusTargetKind::LibraryTrack, static_cast<std::size_t>(rowIndex)});
            }
            targets.push_back({libraryPlaylistsButtonRect(content), FocusTargetKind::Button});
            break;
        }
        case Route::YearReview:
            targets.push_back({yearReviewBackRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewPreviousRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewNextRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewLocalExportRect(content), FocusTargetKind::Button});
            targets.push_back({yearReviewSpotifyExportRect(content), FocusTargetKind::Button});
            break;
        case Route::Artist:
            targets.push_back({artistBackRect(content), FocusTargetKind::Button});
            targets.push_back({artistQueueTopTracksRect(content), FocusTargetKind::Button});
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
        case Route::StationMix:
            targets.push_back({stationMixBackRect(content), FocusTargetKind::Button});
            targets.push_back({stationMixArtistRect(content), FocusTargetKind::StationArtistInput});
            targets.push_back({stationMixTagsRect(content), FocusTargetKind::StationTagsInput});
            targets.push_back({stationMixGenerateRect(content), FocusTargetKind::Button});
            targets.push_back({stationMixQueueRect(content), FocusTargetKind::Button});
            break;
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
                if (!state.nowPlayingArtist.empty())
                    targets.push_back({nowPlayingArtistRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingToggleRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingStopRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingLikeRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingCreditsRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingVideoToggleRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingVideoWindowRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingVideoPickerRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingLyricsFullscreenRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingLyricsPickerRect(content), FocusTargetKind::Button});
                targets.push_back({nowPlayingLyricsRomanizeRect(content), FocusTargetKind::Button});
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
        case Route::Home:
            targets.push_back({homeLikedCardRect(content, state.scrolls[scrollIndex(ScrollSurface::Home)].offset),
                               FocusTargetKind::Button});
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
    if (state.playbackActive) {
        targets.push_back({playerBarToggleRect(state), FocusTargetKind::Button});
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
        case FocusTargetKind::LibraryTrack: surface = ScrollSurface::Library; break;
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
        state.stationMixArtistFocused = false;
        state.stationMixTagsFocused = false;
        clearProxyInputFocus(state, true);
        return;
    }
    state.keyboardFocusActive = true;
    state.keyboardFocusIndex = index;
    const FocusTarget& target = targets[static_cast<std::size_t>(index)];
    revealFocusedScrollRow(state, target);
    const FocusTargetKind kind = target.kind;
    state.searchFocused = kind == FocusTargetKind::SearchInput;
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
    state.stationMixArtistFocused = kind == FocusTargetKind::StationArtistInput;
    state.stationMixTagsFocused = kind == FocusTargetKind::StationTagsInput;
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
                   12.0f, kErrorColor, TextAlign::Left, false, true);

    if (!s.playbackActive) {
        const Rect empty{content.left, content.top + 142.0f, content.right, content.top + 280.0f};
        r.fillRect(empty, s.theme.bgRaised, 12.0f);
        r.strokeRect(empty, s.theme.hairlineSubtle, 1.0f, 12.0f);
        r.drawText(L"Nothing playing", {empty.left + 20.0f, empty.top + 28.0f, empty.right - 20.0f,
                                           empty.top + 58.0f},
                   17.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Play a completed item from Downloads to start listening.",
                   {empty.left + 20.0f, empty.top + 66.0f, empty.right - 20.0f, empty.top + 94.0f}, 13.0f,
                   s.theme.fgSecondary);
        return;
    }

    const Rect backdrop{content.left, content.top + 78.0f, content.right, content.top + 250.0f};
    r.fillRect(backdrop, s.theme.bgSunken.withAlpha(0.74f), 14.0f);
    const Color accent = s.coverAccentAvailable ? s.coverAccent : s.theme.accent;
    r.pushClip(backdrop);
    for (const CoverBackdropPoint& point : coverBackdropPoints(backdrop, s.reduceMotion ? 0 : s.coverBackdropTimeMs))
        r.fillCircle(point.x, point.y, point.radius, accent.withAlpha(point.opacity));
    r.drawEmbeddedImage(L"textures/noise-tile.png", backdrop, 0.04f);
    r.popClip();
    r.strokeRect(backdrop, s.theme.hairlineSubtle, 1.0f, 14.0f);

    r.drawText(s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle,
               {content.left + 16.0f, content.top + 96.0f, content.right - 178.0f, content.top + 132.0f},
               20.0f, s.theme.fgPrimary, TextAlign::Left, true);
    if (!s.nowPlayingArtist.empty())
        r.drawText(s.nowPlayingArtist, nowPlayingArtistRect(content), 13.0f, s.theme.accent);
    if (!s.nowPlayingAlbum.empty())
        r.drawText(s.nowPlayingAlbum,
                   {content.left + 16.0f, content.top + 156.0f, content.right - 178.0f, content.top + 174.0f},
                   11.0f, s.theme.fgTertiary);
    paintCoverArt(r, s, nowPlayingCoverRect(content), s.nowPlayingCoverSource, 12.0f);

    const Rect toggle = nowPlayingToggleRect(content);
    r.fillRect(toggle, s.theme.accent, 8.0f);
    r.drawText(s.playbackPlaying ? L"Pause" : L"Play",
               {toggle.left + 6.0f, toggle.top + 14.0f, toggle.right - 6.0f, toggle.bottom - 8.0f}, 13.0f,
               s.theme.bgBase, TextAlign::Center, true);
    const Rect stop = nowPlayingStopRect(content);
    r.fillRect(stop, s.theme.bgRaised, 8.0f);
    r.strokeRect(stop, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Stop", {stop.left + 6.0f, stop.top + 14.0f, stop.right - 6.0f, stop.bottom - 8.0f}, 13.0f,
               s.theme.fgSecondary, TextAlign::Center, true);
    paintLikeButton(r, s, nowPlayingLikeRect(content), false);
    const Rect queueBtn = nowPlayingQueueRect(content);
    r.fillRect(queueBtn, s.queueDrawerOpen ? s.theme.accent.withAlpha(0.16f) : s.theme.bgRaised, 8.0f);
    r.strokeRect(queueBtn, s.queueDrawerOpen ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Queue \u00B7 " + std::to_wstring(s.queueRows.size()),
               {queueBtn.left + 4.0f, queueBtn.top + 14.0f, queueBtn.right - 4.0f, queueBtn.bottom - 8.0f}, 12.5f,
               s.queueDrawerOpen ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect creditsBtn = nowPlayingCreditsRect(content);
    r.fillRect(creditsBtn, s.theme.bgRaised, 8.0f);
    r.strokeRect(creditsBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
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
    r.fillRect(vBtn, s.videoModeActive ? s.theme.accent : s.theme.bgRaised, 8.0f);
    r.strokeRect(vBtn, s.videoModeActive ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(s.videoModeActive ? L"Video: On" : L"Video mode",
               {vBtn.left + 4.0f, vBtn.top + 9.0f, vBtn.right - 4.0f, vBtn.bottom - 6.0f}, 12.0f,
               s.videoModeActive ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect popBtn = nowPlayingVideoWindowRect(content);
    r.fillRect(popBtn, s.videoWindowOpen ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
    r.strokeRect(popBtn, s.videoWindowOpen ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(s.videoWindowOpen ? L"Close window" : L"Pop-out video",
               {popBtn.left + 4.0f, popBtn.top + 9.0f, popBtn.right - 4.0f, popBtn.bottom - 6.0f}, 12.0f,
               s.videoWindowOpen ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect pickBtn = nowPlayingVideoPickerRect(content);
    r.fillRect(pickBtn, s.theme.bgRaised, 8.0f);
    r.strokeRect(pickBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Video match...",
               {pickBtn.left + 4.0f, pickBtn.top + 9.0f, pickBtn.right - 4.0f, pickBtn.bottom - 6.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect fsBtn = nowPlayingLyricsFullscreenRect(content);
    r.fillRect(fsBtn, s.lyricsFullscreenOpen ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
    r.strokeRect(fsBtn, s.lyricsFullscreenOpen ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Lyrics", {fsBtn.left + 4.0f, fsBtn.top + 9.0f, fsBtn.right - 4.0f, fsBtn.bottom - 6.0f},
               12.0f, s.lyricsFullscreenOpen ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect lPickBtn = nowPlayingLyricsPickerRect(content);
    r.fillRect(lPickBtn, s.theme.bgRaised, 8.0f);
    r.strokeRect(lPickBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Wrong lyrics?", {lPickBtn.left + 4.0f, lPickBtn.top + 9.0f, lPickBtn.right - 4.0f, lPickBtn.bottom - 6.0f},
               11.0f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect romBtn = nowPlayingLyricsRomanizeRect(content);
    r.fillRect(romBtn, s.lyricsRomanize ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
    r.strokeRect(romBtn, s.lyricsRomanize ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Rom", {romBtn.left + 4.0f, romBtn.top + 9.0f, romBtn.right - 4.0f, romBtn.bottom - 6.0f},
               11.5f, s.lyricsRomanize ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, true);

    if (content.width() >= 790.0f) {
        const Rect minusBtn = nowPlayingLyricsMinusRect(content);
        r.fillRect(minusBtn, s.theme.bgRaised, 7.0f);
        r.strokeRect(minusBtn, s.theme.hairlineSubtle, 1.0f, 7.0f);
        r.drawText(L"-0.25", {minusBtn.left + 2.0f, minusBtn.top + 9.0f, minusBtn.right - 2.0f, minusBtn.bottom - 6.0f},
                   10.5f, s.theme.fgSecondary, TextAlign::Center, true, false, TextFont::Monospace);

        const Rect offBtn = nowPlayingLyricsOffsetRect(content);
        r.fillRect(offBtn, s.lyricsOffsetMs != 0 ? s.theme.accent.withAlpha(0.14f) : s.theme.bgElevated, 7.0f);
        r.drawText(formatLyricsOffsetShort(s.lyricsOffsetMs),
                   {offBtn.left + 2.0f, offBtn.top + 9.0f, offBtn.right - 2.0f, offBtn.bottom - 6.0f},
                   10.0f, s.lyricsOffsetMs != 0 ? s.theme.accent : s.theme.fgTertiary, TextAlign::Center, true, false,
                   TextFont::Monospace);

        const Rect plusBtn = nowPlayingLyricsPlusRect(content);
        r.fillRect(plusBtn, s.theme.bgRaised, 7.0f);
        r.strokeRect(plusBtn, s.theme.hairlineSubtle, 1.0f, 7.0f);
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
            r.fillRect(stage, s.theme.bgRaised.withAlpha(0.84f), 12.0f);
            r.strokeRect(stage, s.theme.hairlineSubtle, 1.0f, 12.0f);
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
        r.fillRect(step, active ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(step, active ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 8.0f);
        r.drawText(labels[index], {step.left + 6.0f, step.top + 10.0f, step.right - 6.0f, step.bottom - 6.0f}, 12.0f,
                   active ? s.theme.fgPrimary : s.theme.fgSecondary, TextAlign::Center, active);
    }

    if (s.lyricsEditor.step() == ot::lyrics::SyncStep::Preview) {
        const Rect previewCard{content.left, content.top + 178.0f, content.right, content.top + 220.0f};
        r.fillRect(previewCard, s.theme.bgRaised, 8.0f);
        r.strokeRect(previewCard, s.theme.accent.withAlpha(0.55f), 1.0f, 8.0f);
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
        r.fillRect(text, s.theme.bgRaised, 8.0f);
        r.strokeRect(text, s.lyricsTextFocused ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(s.lyricsTextEntry.empty() ? L"Type or edit one lyric line" : s.lyricsTextEntry,
                   {text.left + 14.0f, text.top + 10.0f, text.right - 12.0f, text.bottom - 8.0f}, 13.0f,
                   s.lyricsTextEntry.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
        const Rect apply = lyricsApplyRect(content);
        r.fillRect(apply, s.theme.bgRaised, 8.0f);
        r.strokeRect(apply, s.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(L"Apply text", {apply.left + 4.0f, apply.top + 11.0f, apply.right - 4.0f, apply.bottom - 6.0f},
                   12.0f, s.theme.fgSecondary, TextAlign::Center, true);
        const Rect add = lyricsAddRect(content);
        r.fillRect(add, s.theme.bgRaised, 8.0f);
        r.strokeRect(add, s.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(L"Add line", {add.left + 4.0f, add.top + 11.0f, add.right - 4.0f, add.bottom - 6.0f}, 12.0f,
                   s.theme.fgSecondary, TextAlign::Center, true);
    }

    const Rect alignClip = lyricsAlignClipboardRect(content);
    r.fillRect(alignClip, s.theme.bgRaised, 8.0f);
    r.strokeRect(alignClip, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Align clipboard",
               {alignClip.left + 6.0f, alignClip.top + 10.0f, alignClip.right - 6.0f, alignClip.bottom - 6.0f}, 11.5f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect fetchOnline = lyricsFetchOnlineRect(content);
    r.fillRect(fetchOnline, s.theme.bgRaised, 8.0f);
    r.strokeRect(fetchOnline, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Fetch online",
               {fetchOnline.left + 6.0f, fetchOnline.top + 10.0f, fetchOnline.right - 6.0f, fetchOnline.bottom - 6.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect action = lyricsActionRect(content);
    const bool hasLines = !s.lyricsEditor.lines().empty();
    if (s.lyricsEditor.step() == ot::lyrics::SyncStep::Timestamp) {
        r.fillRect(action, hasLines && s.playbackActive ? s.theme.accent : s.theme.bgRaised, 8.0f);
        r.drawText(L"Stamp at playhead",
                   {action.left + 6.0f, action.top + 10.0f, action.right - 6.0f, action.bottom - 6.0f}, 12.0f,
                   hasLines && s.playbackActive ? s.theme.bgBase : s.theme.fgTertiary, TextAlign::Center, true);
    } else if (s.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate) {
        const bool anchors = s.lyricsHasFirstAnchor && s.lyricsHasSecondAnchor;
        r.fillRect(action, anchors ? s.theme.accent : s.theme.bgRaised, 8.0f);
        r.drawText(anchors ? L"Interpolate anchors" : L"Shift-click two anchors",
                   {action.left + 6.0f, action.top + 10.0f, action.right - 6.0f, action.bottom - 6.0f}, 11.5f,
                   anchors ? s.theme.bgBase : s.theme.fgTertiary, TextAlign::Center, true);
    }
    const Rect undo = lyricsUndoRect(content);
    r.fillRect(undo, s.theme.bgRaised, 8.0f);
    r.strokeRect(undo, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Undo", {undo.left + 4.0f, undo.top + 10.0f, undo.right - 4.0f, undo.bottom - 6.0f}, 12.0f,
               s.lyricsEditor.undoCount() > 0 ? s.theme.fgSecondary : s.theme.fgTertiary,
               TextAlign::Center, true);
    const Rect save = lyricsSaveRect(content);
    const bool canSave = !s.currentTrackPath.empty();
    r.fillRect(save, canSave && s.lyricsDirty ? s.theme.accent : s.theme.bgRaised, 8.0f);
    r.strokeRect(save, canSave && s.lyricsDirty ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Save", {save.left + 4.0f, save.top + 10.0f, save.right - 4.0f, save.bottom - 6.0f}, 12.0f,
               !canSave ? s.theme.fgTertiary : s.lyricsDirty ? s.theme.bgBase : s.theme.fgSecondary,
               TextAlign::Center, true);

    const auto& lines = s.lyricsEditor.lines();
    if (lines.empty()) {
        const Rect empty = lyricsLineRect(content, 0);
        r.fillRect(empty, s.theme.bgRaised, 8.0f);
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
        r.fillRect(row, selected ? s.theme.accent.withAlpha(0.14f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(row, selected ? s.theme.accent : current ? s.theme.accent.withAlpha(0.55f)
                                                              : s.theme.hairlineSubtle,
                     1.0f, 8.0f);
        r.drawText(formatLyricsTime(lines[line].timestampMs),
                   {row.left + 12.0f, row.top + 12.0f, row.left + 98.0f, row.bottom - 8.0f},
                   11.0f, s.theme.accent, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(lines[line].text, {row.left + 106.0f, row.top + 10.0f, row.right - 14.0f, row.bottom - 8.0f},
                   13.0f, s.theme.fgPrimary, TextAlign::Left, selected, true);
    }
}

void paintSearch(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Search", {content.left, content.top + 26, content.right, content.top + 72}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Find videos by song or artist, then add them to your queue.",
               {content.left, content.top + 84, content.right, content.top + 112}, 14.0f, s.theme.fgSecondary);

    const Rect box = searchBoxRect(content);
    r.fillRect(box, s.theme.bgRaised, 8.0f);
    r.strokeRect(box, s.searchFocused ? s.theme.accent.withAlpha(0.75f) : s.theme.hairlineDefault,
                 s.searchFocused ? 1.5f : 1.0f, 8.0f);
    const std::wstring_view text = s.query.empty() ? std::wstring_view(L"Search YouTube Music & MusicBrainz")
                                                   : std::wstring_view(s.query);
    r.drawText(text, {box.left + 16, box.top + 12, box.right - 16, box.bottom - 10}, 14.0f,
               s.query.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    for (std::size_t p = 0; p < kSearchFilterModes.size(); ++p) {
        const Rect pill = searchFilterPillRect(content, p);
        const bool active = s.searchFilter == kSearchFilterModes[p].first;
        r.fillRect(pill, active ? s.theme.accent.withAlpha(0.16f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(pill, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, kSearchFilterModes[p].second, pill, 10.5f,
                         active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }

    if (s.searchInProgress) {
        const float phase = s.reduceMotion ? 0.5f : searchShimmerPhase(s.animationTimeMs);
        for (int i = 0; i < 3; ++i) {
            const Rect row = searchResultRowRect(content, i);
            r.fillRect(row, s.theme.bgRaised, 10.0f);
            r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
        r.drawText(s.searchError, {content.left, content.top + 198.0f, content.right, content.top + 224.0f},
                   12.5f, kErrorColor);
        return;
    }
    const auto vis = visibleSearchIndices(s);
    if (vis.empty() && !s.searchHasMore) {
        const wchar_t* message = s.query.empty() ? L"Type a song or artist to start searching."
                                 : s.query.size() < 2 ? L"Enter at least two characters to search."
                                 : (!s.searchResults.empty() && s.aiFilter == "hide")
                                     ? L"All matching results were hidden by the AI artist filter."
                                     : L"No matching results found.";
        r.drawText(message, {content.left, content.top + 198.0f, content.right, content.top + 224.0f}, 12.5f,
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
            r.fillRect(row, s.theme.bgRaised, 10.0f);
            r.strokeRect(row, s.theme.hairlineDefault, 1.0f, 10.0f);
            r.drawText(s.searchLoadingMore ? L"Loading more results..." : L"Load more results",
                       row, 12.5f, s.theme.accent, TextAlign::Center, true);
            continue;
        }
        const auto& item = s.searchResults[vis[static_cast<size_t>(i)]];
        r.fillRect(row, s.theme.bgRaised, 10.0f);
        r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 10.0f);
        const Rect art{row.left + 10.0f, row.top + 9.0f, row.left + 48.0f, row.top + 47.0f};
        paintCoverArt(r, s, art, item.coverSource, 6.0f);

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
            const wchar_t* tag = item.kind == "lyrics"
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
        const wchar_t* actionLabel = L"Queue";
        if (item.kind == "album" || item.kind == "artist" || item.kind == "playlist") actionLabel = L"Open";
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
    r.fillRect({0, 0, width, height}, Color{0.015f, 0.02f, 0.03f, 0.76f});

    const Rect panel = commandPalettePanelRect(static_cast<int>(width), static_cast<int>(height));
    r.fillRect(panel, s.theme.bgRaised, 16.0f);
    r.strokeRect(panel, s.theme.hairlineDefault, 1.0f, 16.0f);
    r.drawText(L"COMMAND PALETTE", {panel.left + 24.0f, panel.top + 20.0f, panel.right - 24.0f, panel.top + 42.0f},
               11.0f, s.theme.accent, TextAlign::Left, true, false, ot::gfx::TextFont::Monospace);

    const Rect query = commandPaletteQueryRect(panel);
    r.fillRect(query, s.theme.bgElevated, 9.0f);
    r.strokeRect(query, s.commandPaletteFocus == CommandPaletteFocus::Query ? s.theme.accent
                                                                            : s.theme.hairlineDefault,
                 s.commandPaletteFocus == CommandPaletteFocus::Query ? 1.75f : 1.0f, 9.0f);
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
    r.drawText(L"Library", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Recently played tracks from your local listening history.",
               {content.left, content.top + 84.0f, content.right, content.top + 112.0f}, 14.0f,
               s.theme.fgSecondary);

    for (std::size_t t = 0; t < kLibraryTabs.size(); ++t) {
        const Rect tab = libraryTabButtonRect(content, t);
        const bool active = s.libraryTab == kLibraryTabs[t].first;
        r.fillRect(tab, active ? s.theme.accent.withAlpha(0.16f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(tab, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, kLibraryTabs[t].second, tab, 11.0f,
                         active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }

    const Rect view = libraryViewButtonRect(content);
    r.fillRect(view, s.theme.bgRaised, 8.0f);
    r.strokeRect(view, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(s.libraryViewMode == LibraryViewMode::Grid ? L"View: Grid" : L"View: List",
               {view.left + 4.0f, view.top + 10.0f, view.right - 4.0f, view.bottom - 7.0f}, 11.5f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect playlists = libraryPlaylistsButtonRect(content);
    r.fillRect(playlists, s.theme.bgRaised, 8.0f);
    r.strokeRect(playlists, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Playlists · " + std::to_wstring(s.localPlaylists.size()),
               {playlists.left + 4.0f, playlists.top + 10.0f, playlists.right - 4.0f, playlists.bottom - 7.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect sort = librarySortButtonRect(content);
    r.fillRect(sort, s.theme.bgRaised, 8.0f);
    r.strokeRect(sort, s.theme.hairlineDefault, 1.0f, 8.0f);
    const wchar_t* sortLabel = L"Sort: Recent";
    if (s.librarySortMode == LibrarySortMode::Track) sortLabel = L"Sort: Track A-Z";
    else if (s.librarySortMode == LibrarySortMode::Artist) sortLabel = L"Sort: Artist A-Z";
    r.drawText(sortLabel,
               {sort.left + 4.0f, sort.top + 10.0f, sort.right - 4.0f, sort.bottom - 7.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);
    const Rect liked = libraryLikedButtonRect(content);
    r.fillRect(liked, s.theme.bgRaised, 8.0f);
    r.strokeRect(liked, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Liked Songs \u00B7 " + std::to_wstring(s.likedTracks.size()),
               {liked.left + 4.0f, liked.top + 10.0f, liked.right - 4.0f, liked.bottom - 7.0f}, 11.5f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const auto paintAnalyticsButton = [&](const Rect& bounds, const std::wstring& label, bool enabled = true) {
        r.fillRect(bounds, s.theme.bgRaised, 8.0f);
        r.strokeRect(bounds, enabled ? s.theme.hairlineDefault : s.theme.hairlineSubtle, 1.0f, 8.0f);
        paintButtonLabel(r, label, bounds, 10.5f, enabled ? s.theme.fgSecondary : s.theme.fgTertiary, enabled);
    };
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

    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Library);
    if (metrics.itemCount <= 0) {
        const Rect empty{content.left, content.top + 274.0f, content.right, content.top + 400.0f};
        r.fillRect(empty, s.theme.bgRaised, 12.0f);
        r.strokeRect(empty, s.theme.hairlineSubtle, 1.0f, 12.0f);
        r.drawText(L"No listening history yet", {empty.left + 20.0f, empty.top + 24.0f, empty.right - 20.0f,
                                                      empty.top + 52.0f}, 16.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Play music or import a history file to see recent tracks here.",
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
                    const Rect tile = libraryTrackRect(content, itemIndex, scrollOffset, s.libraryViewMode);
                    r.fillRect(tile, s.theme.bgRaised, 10.0f);
                    const bool highlighted = item.track == s.libraryHighlightTrack;
                    r.strokeRect(tile, highlighted ? s.theme.accent.withAlpha(0.82f) : s.theme.hairlineSubtle,
                                 highlighted ? 1.5f : 1.0f, 10.0f);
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
                const Rect row = libraryTrackRect(content, i, scrollOffset, s.libraryViewMode);
                r.fillRect(row, s.theme.bgRaised, 9.0f);
                const bool highlighted = item.track == s.libraryHighlightTrack;
                r.strokeRect(row, highlighted ? s.theme.accent.withAlpha(0.82f) : s.theme.hairlineSubtle,
                             highlighted ? 1.5f : 1.0f, 9.0f);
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
                    const Rect tile = libraryTrackRect(content, itemIndex, scrollOffset, s.libraryViewMode);
                    r.fillRect(tile, s.theme.bgRaised, 10.0f);
                    r.strokeRect(tile, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
                const Rect row = libraryTrackRect(content, i, scrollOffset, s.libraryViewMode);
                r.fillRect(row, s.theme.bgRaised, 9.0f);
                r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 9.0f);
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
                    const Rect tile = libraryTrackRect(content, itemIndex, scrollOffset, s.libraryViewMode);
                    r.fillRect(tile, s.theme.bgRaised, 10.0f);
                    r.strokeRect(tile, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
                const Rect row = libraryTrackRect(content, i, scrollOffset, s.libraryViewMode);
                r.fillRect(row, s.theme.bgRaised, 9.0f);
                r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 9.0f);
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

void paintYearReview(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Your Year in Music", {content.left, content.top + 20.0f, content.right, content.top + 58.0f},
               28.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(s.yearReviewYear > 0 ? std::to_wstring(s.yearReviewYear) + L" · a look back at your listening"
                                    : L"A look back at your listening",
               {content.left, content.top + 62.0f, content.right, content.top + 86.0f}, 12.5f,
               s.theme.fgSecondary);

    const Rect card{content.left, content.top + 106.0f, content.right, content.bottom - 82.0f};
    r.fillRect(card, s.theme.bgRaised, 18.0f);
    r.strokeRect(card, s.theme.hairlineSubtle, 1.0f, 18.0f);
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
        const float inset = 36.0f;
        const Rect cover{card.left + inset, card.top + inset, card.left + 232.0f, card.bottom - inset};
        r.fillRect(cover, s.theme.accent.withAlpha(0.22f), 14.0f);
        r.strokeRect(cover, s.theme.accent.withAlpha(0.48f), 1.0f, 14.0f);
        r.drawText(L"OT", {cover.left + 8.0f, cover.top + 20.0f, cover.right - 8.0f, cover.top + 82.0f},
                   50.0f, s.theme.accent.withAlpha(fade), TextAlign::Center, true, false,
                   ot::gfx::TextFont::Monospace);
        r.drawText(std::to_wstring(index + 1) + L" / " + std::to_wstring(s.yearReviewSlides.size()),
                   {cover.left + 8.0f, cover.bottom - 48.0f, cover.right - 8.0f, cover.bottom - 20.0f},
                   11.0f, s.theme.fgSecondary, TextAlign::Center, true, false,
                   ot::gfx::TextFont::Monospace);
        const float textLeft = cover.right + 48.0f;
        const float textRight = card.right - inset;
        r.drawText(slide.eyebrow, {textLeft, card.top + 72.0f, textRight, card.top + 98.0f},
                   12.0f, s.theme.accent.withAlpha(fade), TextAlign::Left, true, false,
                   ot::gfx::TextFont::Monospace);
        r.drawText(slide.headline, {textLeft, card.top + 112.0f, textRight, card.top + 236.0f},
                   36.0f, s.theme.fgPrimary.withAlpha(fade), TextAlign::Left, true);
        r.drawText(slide.detail, {textLeft, card.top + 246.0f, textRight, card.top + 312.0f},
                   16.0f, s.theme.fgSecondary.withAlpha(fade));
        const float dotGap = 14.0f;
        const float dotStart = (card.left + card.right - static_cast<float>(s.yearReviewSlides.size() - 1) * dotGap) * 0.5f;
        for (std::size_t i = 0; i < s.yearReviewSlides.size(); ++i) {
            const float x = dotStart + static_cast<float>(i) * dotGap;
            r.fillRect({x, card.bottom - 24.0f, x + 6.0f, card.bottom - 18.0f},
                       i == index ? s.theme.accent : s.theme.fgTertiary.withAlpha(0.42f), 3.0f);
        }
    }

    const auto paintButton = [&](const Rect& bounds, std::wstring_view text, bool primary = false) {
        r.fillRect(bounds, primary ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(bounds, primary ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, text, bounds, 11.0f, primary ? s.theme.fgPrimary : s.theme.fgSecondary, primary);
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
    const auto paintReleases = [&](const std::vector<ArtistReleaseUiState>& list, std::wstring_view label) {
        if (list.empty()) return;
        r.drawText(label, {releases.left + 16.0f, releaseY, releases.right - 16.0f, releaseY + 20.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        releaseY += 22.0f;
        for (std::size_t i = 0; i < list.size() && i < 3; ++i) {
            const std::wstring text = list[i].title + (list[i].year.empty() ? L"" : L"  •  " + list[i].year);
            r.drawText(text, {releases.left + 16.0f, releaseY, releases.right - 16.0f, releaseY + 20.0f},
                       10.5f, s.theme.fgPrimary, TextAlign::Left, true);
            releaseY += 22.0f;
        }
    };
    paintReleases(s.artistAlbums, L"ALBUMS");
    paintReleases(s.artistSingles, L"SINGLES & EPS");
    if (!s.artistSimilar.empty()) {
        r.drawText(L"SIMILAR ARTISTS", {releases.left + 16.0f, releases.bottom - 51.0f,
                                        releases.right - 16.0f, releases.bottom - 33.0f},
                   9.0f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
        for (std::size_t i = 0; i < s.artistSimilar.size() && i < 4; ++i) {
            const Rect item = artistSimilarRect(content, i);
            r.fillRect(item, s.theme.bgElevated, 6.0f);
            r.strokeRect(item, s.theme.hairlineDefault, 1.0f, 6.0f);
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
        paintCoverArt(r, s, {row.left + 8.0f, row.top + 7.0f, row.left + 49.0f, row.bottom - 7.0f},
                      item.cover, 6.0f);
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
    r.fillRect(trackInfoBackRect(content), s.theme.bgRaised, 8.0f);
    r.strokeRect(trackInfoBackRect(content), s.theme.hairlineDefault, 1.0f, 8.0f);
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
    r.fillRect(left, s.theme.bgRaised, 12.0f);
    r.fillRect(right, s.theme.bgRaised, 12.0f);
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
        r.fillRect(rect, active ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(rect, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, label, rect, 10.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    };
    button(smartListsBackRect(content), L"Back to Library");
    r.drawText(L"Smart Lists & Rule Builder", {content.left + 144.0f, content.top + 12.0f,
               content.right - 180.0f, content.top + 48.0f}, 22.0f, s.theme.fgPrimary, TextAlign::Left, true);
    button(smartListsStationMixRect(content), L"StationMix");

    const Rect listPane{content.left, content.top + 66.0f, content.left + 282.0f, content.bottom - 14.0f};
    const Rect editorPane{content.left + 298.0f, content.top + 66.0f, content.right, content.bottom - 14.0f};
    r.fillRect(listPane, s.theme.bgRaised, 12.0f);
    r.fillRect(editorPane, s.theme.bgRaised, 12.0f);
    button(smartListsCreateRect(content), L"+ Create smart list");
    const Rect name = smartListsNameRect(content);
    r.fillRect(name, s.theme.bgSunken, 8.0f);
    r.strokeRect(name, s.smartListNameFocused ? s.theme.accent : s.theme.hairlineDefault,
                 s.smartListNameFocused ? 1.5f : 1.0f, 8.0f);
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
        float y = editorPane.top + 104.0f;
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

void paintStationMix(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    const auto button = [&](const Rect& rect, std::wstring_view label, bool active = false) {
        r.fillRect(rect, active ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(rect, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, label, rect, 11.0f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    };
    button(stationMixBackRect(content), L"Back to Smart Lists");
    r.drawText(L"ListenBrainz StationMix", {content.left + 142.0f, content.top + 12.0f,
               content.right, content.top + 48.0f}, 24.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Build a discovery radio from an artist seed or comma separated tags.",
               {content.left, content.top + 62.0f, content.right, content.top + 88.0f}, 12.0f, s.theme.fgSecondary);
    const Rect artist = stationMixArtistRect(content);
    r.fillRect(artist, s.theme.bgRaised, 8.0f);
    r.strokeRect(artist, s.stationMixArtistFocused ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(s.stationMixArtist.empty() && !s.stationMixArtistFocused ? L"Artist name or MBID seed" : s.stationMixArtist,
               {artist.left + 10.0f, artist.top + 10.0f, artist.right - 8.0f, artist.bottom - 6.0f},
               11.0f, s.stationMixArtist.empty() && !s.stationMixArtistFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    const Rect tags = stationMixTagsRect(content);
    r.fillRect(tags, s.theme.bgRaised, 8.0f);
    r.strokeRect(tags, s.stationMixTagsFocused ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(s.stationMixTags.empty() && !s.stationMixTagsFocused ? L"Tags, e.g. dream pop, shoegaze" : s.stationMixTags,
               {tags.left + 10.0f, tags.top + 10.0f, tags.right - 8.0f, tags.bottom - 6.0f},
               11.0f, s.stationMixTags.empty() && !s.stationMixTagsFocused ? s.theme.fgTertiary : s.theme.fgPrimary);
    r.drawText(L"Familiar", {content.left, content.top + 156.0f, content.left + 88.0f, content.top + 174.0f},
               10.0f, s.theme.fgTertiary);
    r.drawText(L"More discovery", {content.left + 408.0f, content.top + 156.0f, content.left + 520.0f, content.top + 174.0f},
               10.0f, s.theme.fgTertiary, TextAlign::Right);
    const Rect slider = stationMixDiscoveryRect(content);
    r.fillRect(slider, s.theme.hairlineDefault, 4.0f);
    r.fillRect({slider.left, slider.top + 3.0f, slider.left + slider.width() * s.stationMixDiscovery / 100.0f,
                slider.bottom - 3.0f}, s.theme.accent, 3.0f);
    r.fillCircle(slider.left + slider.width() * s.stationMixDiscovery / 100.0f,
                 (slider.top + slider.bottom) * 0.5f, 7.0f, s.theme.accent);
    button(stationMixGenerateRect(content), s.stationMixLoading ? L"Building radio…" : L"Generate station", true);
    button(stationMixQueueRect(content), L"Queue station", !s.stationMixRecordings.empty());
    const Rect list{content.left, content.top + 226.0f, content.right - 196.0f, content.bottom - 8.0f};
    r.fillRect(list, s.theme.bgRaised, 12.0f);
    if (s.stationMixRecordings.empty())
        r.drawText(L"Your generated recordings will appear here.",
                   {list.left + 18.0f, list.top + 18.0f, list.right - 18.0f, list.top + 44.0f},
                   11.0f, s.theme.fgTertiary);
    for (std::size_t i = 0; i < s.stationMixRecordings.size() && i < 9; ++i) {
        const auto& row = s.stationMixRecordings[i];
        const float y = list.top + 8.0f + static_cast<float>(i) * 48.0f;
        r.drawText(row.title, {list.left + 14.0f, y, list.right - 12.0f, y + 21.0f},
                   11.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(row.artist + (row.year.empty() ? L"" : L"  ·  " + row.year),
                   {list.left + 14.0f, y + 21.0f, list.right - 12.0f, y + 39.0f},
                   9.5f, s.theme.fgTertiary);
    }
    if (!s.stationMixStatus.empty())
        r.drawText(s.stationMixStatus, {content.right - 184.0f, content.top + 274.0f, content.right, content.bottom - 8.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Left, false, true);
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
    r.fillRect(back, s.theme.bgRaised, 8.0f);
    r.strokeRect(back, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Back to Library", {back.left + 4.0f, back.top + 10.0f, back.right - 4.0f, back.bottom - 6.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect colsBtn = likedToolbarColsRect(content);
    r.fillRect(colsBtn, s.theme.bgRaised, 6.0f);
    r.strokeRect(colsBtn, s.theme.hairlineDefault, 1.0f, 6.0f);
    paintButtonLabel(r, L"Cols", colsBtn, 10.5f, s.theme.fgSecondary, true);

    const Rect bpmBtn = likedToolbarBpmRect(content);
    const bool bpmActive = s.bpmPresetFilter != BpmPresetFilter::All;
    r.fillRect(bpmBtn, bpmActive ? s.theme.accent.withAlpha(0.16f) : s.theme.bgRaised, 6.0f);
    r.strokeRect(bpmBtn, bpmActive ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 6.0f);
    paintButtonLabel(r, bpmFilterLabel(s.bpmPresetFilter), bpmBtn, 10.0f,
                     bpmActive ? s.theme.fgPrimary : s.theme.fgSecondary, bpmActive);

    const Rect keyBtn = likedToolbarKeyRect(content);
    r.fillRect(keyBtn, s.theme.bgRaised, 6.0f);
    r.strokeRect(keyBtn, s.theme.hairlineDefault, 1.0f, 6.0f);
    paintButtonLabel(r, keyNotationLabel(s.keyNotation), keyBtn, 10.0f, s.theme.fgSecondary, false);

    if (!s.selectedTrackIds.empty()) {
        constexpr std::array<const wchar_t*, 4> kBatchLabels{{L"Play Next", L"Queue", L"Snooze", L"Unsnooze"}};
        for (std::size_t b = 0; b < kBatchLabels.size(); ++b) {
            const Rect btn = likedBatchButtonRect(content, b);
            if (btn.width() < 28.0f) continue;
            r.fillRect(btn, b == 0 ? s.theme.accent : s.theme.bgRaised, 6.0f);
            r.strokeRect(btn, b == 0 ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 6.0f);
            paintButtonLabel(r, kBatchLabels[b], btn, 9.5f, b == 0 ? s.theme.bgBase : s.theme.fgPrimary, true);
        }
    }

    const auto headers = richTrackColumnHeaders(content, s.trackColumnsMask);
    for (const auto& h : headers) {
        const bool sorted = s.trackSortColumn == h.sortKey;
        std::wstring label = h.label;
        if (sorted) label += s.trackSortAscending ? L" \u2191" : L" \u2193";
        r.drawText(label, h.bounds, 10.0f, sorted ? s.theme.accent : s.theme.fgTertiary,
                   h.rightAligned ? TextAlign::Right : TextAlign::Left, sorted, false,
                   ot::gfx::TextFont::Monospace);
    }

    const auto vis = visibleLikedTrackIndices(s);
    if (vis.empty()) {
        const Rect empty{content.left, content.top + 154.0f, content.right, content.top + 280.0f};
        r.fillRect(empty, s.theme.bgRaised, 12.0f);
        r.strokeRect(empty, s.theme.hairlineSubtle, 1.0f, 12.0f);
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

        r.fillRect(row, selected ? s.theme.accent.withAlpha(0.14f) : s.theme.bgRaised, 9.0f);
        const bool highlighted = item.title == s.libraryHighlightTrack;
        r.strokeRect(row, (selected || highlighted) ? s.theme.accent.withAlpha(0.82f) : s.theme.hairlineSubtle,
                     (selected || highlighted) ? 1.5f : 1.0f, 9.0f);

        const Rect chk = likedTrackSelectRect(row);
        r.fillRect(chk, selected ? s.theme.accent : s.theme.bgBase, 4.0f);
        r.strokeRect(chk, selected ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 4.0f);
        if (selected) r.drawText(L"\u2713", chk, 10.0f, s.theme.bgBase, TextAlign::Center, true);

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
        r.fillRect(back, s.theme.bgRaised, 8.0f);
        r.strokeRect(back, s.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(L"Back to Library", {back.left + 4.0f, back.top + 10.0f, back.right - 4.0f, back.bottom - 6.0f},
                   11.5f, s.theme.fgSecondary, TextAlign::Center, true);
        const Rect importUrl = playlistImportUrlRect(content);
        r.fillRect(importUrl, s.theme.bgSunken, 8.0f);
        r.strokeRect(importUrl, s.playlistImportUrlFocused ? s.theme.accent : s.theme.hairlineDefault,
                     s.playlistImportUrlFocused ? 1.5f : 1.0f, 8.0f);
        const std::wstring importText = s.playlistImportUrl.empty() && !s.playlistImportUrlFocused
            ? L"Paste YouTube Music, Deezer, Apple Music, or TIDAL link"
            : s.playlistImportUrl;
        r.drawText(importText, {importUrl.left + 12.0f, importUrl.top + 11.0f, importUrl.right - 10.0f,
                                importUrl.bottom - 7.0f}, 11.0f,
                   s.playlistImportUrl.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
        const Rect importButton = playlistImportLinkRect(content);
        r.fillRect(importButton, s.theme.bgRaised, 8.0f);
        r.strokeRect(importButton, s.theme.hairlineDefault, 1.0f, 8.0f);
        r.drawText(s.playlistImportBusy ? L"Fetching…" : L"Fetch & Import",
                   {importButton.left + 4.0f, importButton.top + 11.0f,
                    importButton.right - 4.0f, importButton.bottom - 6.0f},
                   11.0f, s.theme.accent, TextAlign::Center, true);
        const Rect create = playlistCreateRect(content);
        r.fillRect(create, s.playlistStoreReady ? s.theme.accent : s.theme.bgBase, 8.0f);
        r.drawText(L"Create Playlist", {create.left + 4.0f, create.top + 10.0f, create.right - 4.0f,
                                            create.bottom - 6.0f},
                   11.5f, s.playlistStoreReady ? s.theme.bgBase : s.theme.fgTertiary, TextAlign::Center, true);
        if (s.localPlaylists.empty()) {
            const Rect empty{content.left, content.top + 190.0f, content.right, content.top + 316.0f};
            r.fillRect(empty, s.theme.bgRaised, 12.0f);
            r.strokeRect(empty, s.theme.hairlineSubtle, 1.0f, 12.0f);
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
                r.fillRect(row, s.theme.bgRaised, 9.0f);
                r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 9.0f);
                const Rect cover{row.left + 8.0f, row.top + 7.0f, row.left + 60.0f, row.bottom - 7.0f};
                r.fillRect(cover, s.theme.accent.withAlpha(0.20f), 6.0f);
                if (!playlist.coverPath.empty()) r.drawFileImage(playlist.coverPath, cover);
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

    const Rect editorCover{content.left, content.top + 23.0f, content.left + 50.0f, content.top + 73.0f};
    r.fillRect(editorCover, s.theme.accent.withAlpha(0.20f), 8.0f);
    if (!selected->coverPath.empty()) r.drawFileImage(selected->coverPath, editorCover);
    r.drawText(L"Playlist", {content.left + 62.0f, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const Rect back = playlistsBackRect(content);
    r.fillRect(back, s.theme.bgRaised, 8.0f);
    r.strokeRect(back, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"All Playlists", {back.left + 4.0f, back.top + 10.0f, back.right - 4.0f, back.bottom - 6.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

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
    r.drawText(L"Save Details", {save.left + 4.0f, save.top + 10.0f, save.right - 4.0f, save.bottom - 6.0f},
               11.5f, s.playlistStoreReady ? s.theme.bgBase : s.theme.fgTertiary, TextAlign::Center, true);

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
    r.drawText(L"Delete Playlist", {remove.left + 4.0f, remove.top + 10.0f, remove.right - 4.0f,
                                    remove.bottom - 6.0f}, 11.0f, kErrorColor, TextAlign::Center, true);
    const Rect add = playlistAddCurrentRect(content);
    r.fillRect(add, s.playbackActive && s.playlistStoreReady ? s.theme.accent : s.theme.bgRaised, 8.0f);
    r.drawText(L"Add Current Track", {add.left + 4.0f, add.top + 10.0f, add.right - 4.0f, add.bottom - 6.0f},
               11.0f, s.playbackActive && s.playlistStoreReady ? s.theme.bgBase : s.theme.fgTertiary,
               TextAlign::Center, true);
    const Rect undo = playlistUndoRect(content);
    r.fillRect(undo, s.playlistUndoAvailable ? s.theme.bgRaised : s.theme.bgBase, 8.0f);
    r.drawText(L"Undo", {undo.left + 4.0f, undo.top + 10.0f, undo.right - 4.0f, undo.bottom - 6.0f},
               11.0f, s.playlistUndoAvailable ? s.theme.fgSecondary : s.theme.fgTertiary,
               TextAlign::Center, true);
    const Rect chooseCover = playlistChooseCoverRect(content);
    r.fillRect(chooseCover, s.playlistStoreReady ? s.theme.bgRaised : s.theme.bgBase, 8.0f);
    r.drawText(L"Choose JPEG", {chooseCover.left + 4.0f, chooseCover.top + 10.0f,
                                chooseCover.right - 4.0f, chooseCover.bottom - 6.0f},
               10.5f, s.playlistStoreReady ? s.theme.fgSecondary : s.theme.fgTertiary, TextAlign::Center, true);
    const Rect removeCover = playlistRemoveCoverRect(content);
    r.fillRect(removeCover, selected->coverPath.empty() ? s.theme.bgBase : s.theme.bgRaised, 8.0f);
    r.drawText(L"Remove Cover", {removeCover.left + 4.0f, removeCover.top + 10.0f,
                                 removeCover.right - 4.0f, removeCover.bottom - 6.0f},
               10.5f, selected->coverPath.empty() ? s.theme.fgTertiary : s.theme.fgSecondary,
               TextAlign::Center, true);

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
            r.fillRect(row, s.theme.bgRaised, 9.0f);
            const bool active = s.selectedPlaylistTrack == static_cast<std::size_t>(i);
            r.strokeRect(row, active ? s.theme.accent.withAlpha(0.82f) : s.theme.hairlineSubtle,
                         active ? 1.5f : 1.0f, 9.0f);
            r.drawText(track.title, {row.left + 14.0f, row.top + 6.0f, row.right - 188.0f, row.top + 27.0f},
                       12.5f, s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(track.artist + (track.album.empty() ? L"" : L"  ·  " + track.album),
                       {row.left + 14.0f, row.top + 29.0f, row.right - 188.0f, row.bottom - 5.0f},
                       10.5f, s.theme.fgTertiary);
            for (const auto& [rect, label] : std::array<std::pair<Rect, const wchar_t*>, 3>{{
                     {playlistTrackUpRect(row), L"↑"}, {playlistTrackDownRect(row), L"↓"},
                     {playlistTrackRemoveRect(row), L"Remove"}}}) {
                r.fillRect(rect, s.theme.bgElevated, 6.0f);
                r.drawText(label, {rect.left + 2.0f, rect.top + 4.0f, rect.right - 2.0f, rect.bottom - 3.0f},
                           10.5f, label[0] == L'R' ? kErrorColor : s.theme.fgSecondary, TextAlign::Center, true);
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
    r.fillRect(profileButton, s.theme.bgRaised, 8.0f);
    r.strokeRect(profileButton, s.theme.hairlineDefault, 1.0f, 8.0f);
    paintButtonLabel(r, L"My Profile", profileButton, 11.5f, s.theme.fgSecondary, true);
    const Rect miniPlayerButton = settingsMiniPlayerButtonRect(content);
    r.fillRect(miniPlayerButton, s.theme.bgRaised, 8.0f);
    r.drawText(L"Mini player", {miniPlayerButton.left + 4.0f, miniPlayerButton.top + 12.0f,
                                    miniPlayerButton.right - 4.0f, miniPlayerButton.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect spotifyButton = settingsSpotifyButtonRect(content);
    const bool spotifyBusy = s.spotifyLoginBusy || s.spotifySwitchBusy;
    r.fillRect(spotifyButton, spotifyBusy ? s.theme.accent : s.theme.bgRaised, 8.0f);
    const std::wstring spotifyLabel = s.spotifyLoginBusy ? L"Signing in..."
                                         : s.spotifySwitchBusy ? L"Verifying..."
                                         : s.spotifyAccountName.empty() ? L"Connect Spotify"
                                                                        : L"Add account";
    r.drawText(spotifyLabel, {spotifyButton.left + 4.0f, spotifyButton.top + 12.0f,
                                  spotifyButton.right - 4.0f, spotifyButton.bottom - 8.0f},
               11.5f, spotifyBusy ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect spotifySwitchButton = settingsSpotifySwitchButtonRect(content);
    const bool canSwitchSpotifyAccount = s.spotifyAccounts.size() > 1;
    r.fillRect(spotifySwitchButton,
               spotifyBusy ? s.theme.accent : (canSwitchSpotifyAccount ? s.theme.bgRaised : s.theme.bgBase), 8.0f);
    r.drawText(s.spotifySwitchBusy ? L"Verifying..." : s.spotifyLoginBusy ? L"Signing in..." : L"Switch account",
               {spotifySwitchButton.left + 4.0f, spotifySwitchButton.top + 12.0f,
                spotifySwitchButton.right - 4.0f, spotifySwitchButton.bottom - 8.0f},
               11.5f, spotifyBusy ? s.theme.bgBase : (canSwitchSpotifyAccount ? s.theme.fgSecondary : s.theme.fgTertiary),
               TextAlign::Center, true);
    const Rect themeButton = settingsThemeButtonRect(content);
    r.fillRect(themeButton, s.theme.bgRaised, 8.0f);
    r.drawText(themeModeLabel(s.themeMode), {themeButton.left + 4.0f, themeButton.top + 12.0f,
                                                themeButton.right - 4.0f, themeButton.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect equalizerButton = settingsEqualizerButtonRect(content);
    r.fillRect(equalizerButton, s.theme.bgRaised, 8.0f);
    r.drawText(L"Equalizer", {equalizerButton.left + 4.0f, equalizerButton.top + 12.0f,
                                  equalizerButton.right - 4.0f, equalizerButton.bottom - 8.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);
    r.drawText(L"Manage playback, output and download options.",
               {content.left, content.top + 84.0f, content.right, content.top + 108.0f}, 14.0f,
               s.theme.fgSecondary);
    const std::wstring spotifyStatus = !s.spotifyLoginError.empty()
                                           ? s.spotifyLoginError
                                           : (s.spotifySwitchBusy ? L"Verifying the saved Spotify account..."
                                              : (!s.spotifyAccountName.empty()
                                                  ? L"Saved Spotify account: " + s.spotifyAccountName
                                                  : (s.spotifyLoginBusy ? L"Complete sign-in in the Spotify window." : L"")));
    if (!spotifyStatus.empty())
        r.drawText(spotifyStatus, {content.left, content.top + 108.0f, content.right - 160.0f, content.top + 130.0f}, 11.0f,
                   s.spotifyLoginError.empty() ? s.theme.accent : ot::gfx::Color{0.85f, 0.28f, 0.28f, 1.0f});

    const ScrollMetrics metrics = scrollMetrics(s, ScrollSurface::Settings);
    const float scrollOffset = s.scrolls[scrollIndex(ScrollSurface::Settings)].offset;
    r.pushClip(metrics.viewport);

    const Rect bitrateRow{content.left, content.top + 132.0f - scrollOffset,
                          content.right, content.top + 218.0f - scrollOffset};
    r.fillRect(bitrateRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(bitrateRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"MP3 output quality", {bitrateRow.left + 18.0f, bitrateRow.top + 15.0f,
                                          bitrateRow.right - 254.0f, bitrateRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Applies to the next download", {bitrateRow.left + 18.0f, bitrateRow.top + 44.0f,
                                                     bitrateRow.right - 254.0f, bitrateRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect bitrate = settingsBitrateButtonRect(content, scrollOffset);
    r.fillRect(bitrate, s.theme.bgElevated, 8.0f);
    const std::wstring bitrateLabel = s.downloadMp3Kbps > 0
                                          ? std::to_wstring(s.downloadMp3Kbps) + L" kbps"
                                          : L"Original audio";
    r.drawText(bitrateLabel, {bitrate.left + 6.0f, bitrate.top + 13.0f, bitrate.right - 6.0f,
                                  bitrate.bottom - 8.0f}, 12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect sponsorRow{content.left, content.top + 224.0f - scrollOffset,
                          content.right, content.top + 310.0f - scrollOffset};
    r.fillRect(sponsorRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(sponsorRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Skip SponsorBlock segments", {sponsorRow.left + 18.0f, sponsorRow.top + 15.0f,
                                                  sponsorRow.right - 254.0f, sponsorRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Remove marked segments from MP3 output", {sponsorRow.left + 18.0f, sponsorRow.top + 44.0f,
                                                             sponsorRow.right - 254.0f, sponsorRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect sponsor = settingsSponsorButtonRect(content, scrollOffset);
    r.fillRect(sponsor, s.sponsorBlockEnabled ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.sponsorBlockEnabled ? L"On" : L"Off", {sponsor.left + 6.0f, sponsor.top + 13.0f,
                                                            sponsor.right - 6.0f, sponsor.bottom - 8.0f}, 12.0f,
               s.sponsorBlockEnabled ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect downloadsFolderRow{content.left, content.top + 314.0f - scrollOffset,
                                  content.right, content.top + 356.0f - scrollOffset};
    r.fillRect(downloadsFolderRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(downloadsFolderRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Download folder", {downloadsFolderRow.left + 18.0f, downloadsFolderRow.top + 10.0f,
                                         downloadsFolderRow.right - 446.0f, downloadsFolderRow.bottom - 8.0f},
               13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect downloadsFolder = settingsDownloadsDirectoryButtonRect(content, scrollOffset);
    r.fillRect(downloadsFolder, s.theme.bgElevated, 8.0f);
    std::wstring folderLabel = s.downloadsDirectory;
    constexpr std::size_t kMaxFolderLabel = 46;
    if (folderLabel.size() > kMaxFolderLabel)
        folderLabel = L"…" + folderLabel.substr(folderLabel.size() - (kMaxFolderLabel - 1));
    r.drawText(folderLabel.empty() ? L"Choose folder" : folderLabel,
               {downloadsFolder.left + 10.0f, downloadsFolder.top + 11.0f,
                downloadsFolder.right - 10.0f, downloadsFolder.bottom - 7.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect outputRow{content.left, content.top + 360.0f - scrollOffset,
                         content.right, content.top + 446.0f - scrollOffset};
    r.fillRect(outputRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(outputRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Output device", {outputRow.left + 18.0f, outputRow.top + 16.0f,
                                      outputRow.right - 360.0f, outputRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(s.outputDeviceFormatText.empty() ? std::wstring_view(L"Used the next time playback starts")
                                                : std::wstring_view(s.outputDeviceFormatText),
               {outputRow.left + 18.0f, outputRow.top + 45.0f,
                outputRow.right - 360.0f, outputRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect outputButton = settingsOutputDeviceButtonRect(content, scrollOffset);
    r.fillRect(outputButton, s.theme.bgElevated, 8.0f);
    r.drawText(selectedOutputDeviceName(s), {outputButton.left + 8.0f, outputButton.top + 12.0f,
                                                outputButton.right - 8.0f, outputButton.bottom - 8.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect volumeRow{content.left, content.top + 450.0f - scrollOffset,
                         content.right, content.top + 536.0f - scrollOffset};
    r.fillRect(volumeRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(volumeRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Playback volume", {volumeRow.left + 18.0f, volumeRow.top + 16.0f,
                                        volumeRow.left + 172.0f, volumeRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(std::to_wstring(s.volumePercent) + L"%", {volumeRow.left + 18.0f, volumeRow.top + 45.0f,
                                                             volumeRow.left + 172.0f, volumeRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect volume = settingsVolumeSliderRect(content, scrollOffset);
    r.fillRect(volume, s.theme.hairlineDefault, 3.0f);
    const float volumeFraction = std::clamp(static_cast<float>(s.volumePercent) / 100.0f, 0.0f, 1.0f);
    r.fillRect({volume.left, volume.top, volume.left + volume.width() * volumeFraction, volume.bottom}, s.theme.accent,
               3.0f);

    const Rect exclusiveRow{content.left, content.top + 540.0f - scrollOffset,
                            content.right, content.top + 626.0f - scrollOffset};
    r.fillRect(exclusiveRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(exclusiveRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"WASAPI exclusive mode", {exclusiveRow.left + 18.0f, exclusiveRow.top + 16.0f,
                                              exclusiveRow.right - 220.0f, exclusiveRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Used the next time playback starts", {exclusiveRow.left + 18.0f, exclusiveRow.top + 45.0f,
                                                            exclusiveRow.right - 220.0f, exclusiveRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect exclusive = settingsExclusiveButtonRect(content, scrollOffset);
    r.fillRect(exclusive, s.exclusiveAudio ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.exclusiveAudio ? L"On" : L"Off", {exclusive.left + 6.0f, exclusive.top + 13.0f,
                                                       exclusive.right - 6.0f, exclusive.bottom - 8.0f}, 12.0f,
               s.exclusiveAudio ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);

    r.drawText(L"NETWORK & PROXY", {content.left, content.top + 640.0f - scrollOffset,
                                    content.right - 24.0f, content.top + 664.0f - scrollOffset},
               11.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);

    const Rect proxyModeRow{content.left, content.top + 672.0f - scrollOffset,
                            content.right, content.top + 758.0f - scrollOffset};
    r.fillRect(proxyModeRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(proxyModeRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
        r.fillRect(button, selected ? s.theme.accent : s.theme.bgElevated, 8.0f);
        r.drawText(kProxyModes[modeIndex].second,
                   {button.left + 4.0f, button.top + 13.0f, button.right - 4.0f, button.bottom - 8.0f}, 11.5f,
                   selected ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    }

    const auto paintProxyTextBox = [&](const Rect& box, bool focused, const std::wstring& value,
                                       const std::wstring& placeholder) {
        r.fillRect(box, s.theme.bgElevated, 8.0f);
        r.strokeRect(box, focused ? s.theme.accent : s.theme.hairlineDefault, focused ? 1.5f : 1.0f, 8.0f);
        r.pushClip({box.left + 8.0f, box.top + 4.0f, box.right - 8.0f, box.bottom - 4.0f});
        r.drawText(value.empty() ? placeholder : value,
                   {box.left + 12.0f, box.top + 13.0f, box.right - 12.0f, box.bottom - 8.0f}, 12.0f,
                   value.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
        r.popClip();
    };

    if (isCustomProxyMode(activeProxyMode)) {
        const Rect serverRow{content.left, content.top + 764.0f - scrollOffset,
                             content.right, content.top + 850.0f - scrollOffset};
        r.fillRect(serverRow, s.theme.bgRaised, 10.0f);
        r.strokeRect(serverRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
        r.fillRect(credsRow, s.theme.bgRaised, 10.0f);
        r.strokeRect(credsRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
        r.fillRect(clearPassword, canClearPassword ? s.theme.bgElevated : s.theme.bgBase, 8.0f);
        r.drawText(L"Clear", {clearPassword.left + 4.0f, clearPassword.top + 13.0f,
                              clearPassword.right - 4.0f, clearPassword.bottom - 8.0f},
                   11.5f, canClearPassword ? s.theme.fgSecondary : s.theme.fgTertiary, TextAlign::Center, true);

        const Rect bypassRow{content.left, content.top + 948.0f - scrollOffset,
                             content.right, content.top + 1034.0f - scrollOffset};
        r.fillRect(bypassRow, s.theme.bgRaised, 10.0f);
        r.strokeRect(bypassRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
        r.drawText(L"Bypass proxy for local addresses", {bypassRow.left + 18.0f, bypassRow.top + 15.0f,
                                                         bypassRow.right - 232.0f, bypassRow.top + 39.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Connect directly to localhost and intranet names",
                   {bypassRow.left + 18.0f, bypassRow.top + 44.0f,
                    bypassRow.right - 232.0f, bypassRow.bottom - 12.0f},
                   11.5f, s.theme.fgTertiary);
        const Rect apply = settingsProxyApplyButtonRect(content, scrollOffset);
        r.fillRect(apply, s.proxyInputsDirty ? s.theme.accent : s.theme.bgElevated, 8.0f);
        r.drawText(L"Apply", {apply.left + 4.0f, apply.top + 13.0f, apply.right - 4.0f, apply.bottom - 8.0f},
                   11.5f, s.proxyInputsDirty ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
        const Rect bypass = settingsProxyBypassButtonRect(content, scrollOffset);
        r.fillRect(bypass, s.proxyBypassLocal ? s.theme.accent : s.theme.bgElevated, 8.0f);
        r.drawText(s.proxyBypassLocal ? L"On" : L"Off",
                   {bypass.left + 4.0f, bypass.top + 13.0f, bypass.right - 4.0f, bypass.bottom - 8.0f}, 11.5f,
                   s.proxyBypassLocal ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    }

    const float testTop = settingsProxyTestTop(s);
    const Rect testRow{content.left, content.top + testTop - scrollOffset,
                       content.right, content.top + testTop + 86.0f - scrollOffset};
    r.fillRect(testRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(testRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Connection test", {testRow.left + 18.0f, testRow.top + 15.0f,
                                    testRow.right - 200.0f, testRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring testDetail = !s.proxyError.empty() ? s.proxyError
                                    : (!s.proxyTestStatus.empty() ? s.proxyTestStatus
                                                                  : L"Sends a request to YouTube with this setting.");
    const Color testDetailColor = !s.proxyError.empty() ? kErrorColor
                                  : (!s.proxyTestStatus.empty()
                                         ? (s.proxyTestBusy ? s.theme.fgSecondary
                                                            : (s.proxyTestOk ? s.theme.accent : kErrorColor))
                                         : s.theme.fgTertiary);
    r.drawText(testDetail, {testRow.left + 18.0f, testRow.top + 44.0f,
                            testRow.right - 200.0f, testRow.bottom - 12.0f},
               11.5f, testDetailColor);
    const Rect testBtn = settingsProxyTestButtonRect(content, s, scrollOffset);
    r.fillRect(testBtn, s.proxyTestBusy ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.proxyTestBusy ? L"Testing..." : L"Test connection",
               {testBtn.left + 6.0f, testBtn.top + 13.0f, testBtn.right - 6.0f, testBtn.bottom - 8.0f}, 11.5f,
               s.proxyTestBusy ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);

    const float afterProxy = settingsAfterProxyTop(s);
    const auto paintSectionTitle = [&](float topOffset, const wchar_t* title) {
        r.drawText(title, {content.left, content.top + topOffset - scrollOffset,
                           content.right - 24.0f, content.top + topOffset + 24.0f - scrollOffset},
                   11.5f, s.theme.fgTertiary, TextAlign::Left, true, false, TextFont::Monospace);
    };
    const auto paintToggleRow = [&](float topOffset, const wchar_t* title, std::wstring_view detail, bool enabled) {
        const Rect row{content.left, content.top + topOffset - scrollOffset,
                       content.right, content.top + topOffset + 86.0f - scrollOffset};
        r.fillRect(row, s.theme.bgRaised, 10.0f);
        r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 10.0f);
        r.drawText(title, {row.left + 18.0f, row.top + 15.0f, row.right - 220.0f, row.top + 39.0f}, 14.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(detail, {row.left + 18.0f, row.top + 44.0f, row.right - 220.0f, row.bottom - 12.0f}, 11.5f,
                   s.theme.fgTertiary);
        const Rect toggle = settingsRightToggleRect(content, topOffset, scrollOffset);
        r.fillRect(toggle, enabled ? s.theme.accent : s.theme.bgElevated, 8.0f);
        r.drawText(enabled ? L"On" : L"Off", {toggle.left + 6.0f, toggle.top + 13.0f,
                                              toggle.right - 6.0f, toggle.bottom - 8.0f},
                   12.0f, enabled ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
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
    r.fillRect(aiListRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(aiListRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Community AI blocklist", {aiListRow.left + 18.0f, aiListRow.top + 15.0f,
                                            aiListRow.right - 200.0f, aiListRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const std::wstring aiDetail = s.aiBlocklistStatus.empty() ? std::wstring(L"CennoxX / loved.music weekly cache")
                                                             : s.aiBlocklistStatus;
    r.drawText(aiDetail, {aiListRow.left + 18.0f, aiListRow.top + 44.0f,
                          aiListRow.right - 200.0f, aiListRow.bottom - 12.0f},
               11.5f, s.aiBlocklistBusy ? s.theme.fgSecondary : s.theme.fgTertiary);
    const Rect aiRefreshBtn = settingsAiListRefreshButtonRect(content, s, scrollOffset);
    r.fillRect(aiRefreshBtn, s.aiBlocklistBusy ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.aiBlocklistBusy ? L"Updating..." : L"Update now",
               {aiRefreshBtn.left + 6.0f, aiRefreshBtn.top + 13.0f,
                aiRefreshBtn.right - 6.0f, aiRefreshBtn.bottom - 8.0f},
               11.5f, s.aiBlocklistBusy ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);

    paintSectionTitle(afterProxy + 902.0f, L"VIDEO PLAYBACK");
    const Rect vQualRow{content.left, content.top + settingsVideoQualityTop(s) - scrollOffset,
                        content.right, content.top + settingsVideoQualityTop(s) + 86.0f - scrollOffset};
    r.fillRect(vQualRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(vQualRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Video quality ceiling", {vQualRow.left + 18.0f, vQualRow.top + 15.0f,
                                          vQualRow.right - 220.0f, vQualRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Maximum picture height selected for synced music videos",
               {vQualRow.left + 18.0f, vQualRow.top + 44.0f,
                vQualRow.right - 220.0f, vQualRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect vQualBtn = settingsVideoQualityButtonRect(content, s, scrollOffset);
    r.fillRect(vQualBtn, s.theme.bgElevated, 8.0f);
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
    r.fillRect(srcRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(srcRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Lyrics source priority", {srcRow.left + 18.0f, srcRow.top + 15.0f,
                                           srcRow.right - 240.0f, srcRow.top + 39.0f},
               14.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Order used when matching word-timed and community lyrics",
               {srcRow.left + 18.0f, srcRow.top + 44.0f,
                srcRow.right - 240.0f, srcRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect srcBtn = settingsLyricsSourcesButtonRect(content, s, scrollOffset);
    r.fillRect(srcBtn, s.theme.bgElevated, 8.0f);
    r.drawText(lyricsSourcesLabel(s.lyricsSources),
               {srcBtn.left + 6.0f, srcBtn.top + 13.0f, srcBtn.right - 6.0f, srcBtn.bottom - 8.0f},
               12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    paintSectionTitle(settingsRemoteServerHeaderTop(s), L"PHONE REMOTE SERVER & PAIRING");
    paintToggleRow(settingsRemoteEnabledTop(s), L"Phone remote server",
                   L"Control playback, queue, and search from your phone on local Wi-Fi", s.remoteEnabled);

    const Rect pairRow{content.left, content.top + settingsRemotePairingTop(s) - scrollOffset,
                       content.right, content.top + settingsRemotePairingTop(s) + 86.0f - scrollOffset};
    r.fillRect(pairRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(pairRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
               !s.remoteError.empty() ? Color{0.94f, 0.38f, 0.38f, 1.0f}
                                      : (s.remoteRunning ? s.theme.accent : s.theme.fgTertiary),
               TextAlign::Left, false, false, s.remoteRunning ? TextFont::Monospace : TextFont::Interface);
    const Rect qrBtn = settingsRemoteShowQrButtonRect(content, s, scrollOffset);
    r.fillRect(qrBtn, s.remoteRunning ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(L"Show QR code",
               {qrBtn.left + 6.0f, qrBtn.top + 13.0f, qrBtn.right - 6.0f, qrBtn.bottom - 8.0f},
               12.0f, s.remoteRunning ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect rotBtn = settingsRemoteNewCodeButtonRect(content, s, scrollOffset);
    r.fillRect(rotBtn, s.theme.bgElevated, 8.0f);
    r.drawText(L"New code",
               {rotBtn.left + 6.0f, rotBtn.top + 13.0f, rotBtn.right - 6.0f, rotBtn.bottom - 8.0f},
               12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    for (std::size_t idx = 0; idx < s.remotePairedDevices.size(); ++idx) {
        const auto& dev = s.remotePairedDevices[idx];
        const float top = settingsRemoteDeviceRowTop(s, idx);
        const Rect devRow{content.left, content.top + top - scrollOffset,
                          content.right, content.top + top + 70.0f - scrollOffset};
        r.fillRect(devRow, s.theme.bgRaised, 10.0f);
        r.strokeRect(devRow, dev.connected ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 10.0f);
        r.drawText(dev.name.empty() ? L"Paired phone" : dev.name,
                   {devRow.left + 18.0f, devRow.top + 12.0f, devRow.right - 140.0f, devRow.top + 36.0f},
                   13.5f, s.theme.fgPrimary, TextAlign::Left, true);
        const std::wstring sub = dev.connected ? L"Connected now" : dev.seenText;
        r.drawText(sub, {devRow.left + 18.0f, devRow.top + 38.0f, devRow.right - 140.0f, devRow.bottom - 10.0f},
                   11.0f, dev.connected ? s.theme.accent : s.theme.fgTertiary);
        const Rect revBtn = settingsRemoteDeviceRevokeRect(content, s, idx, scrollOffset);
        r.fillRect(revBtn, s.theme.bgElevated, 8.0f);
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
    r.fillRect(updateRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(updateRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
    r.fillRect(updateToggle, s.updateCheckEnabled ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.updateCheckEnabled ? L"Auto-check: On" : L"Auto-check: Off",
               {updateToggle.left + 4.0f, updateToggle.top + 11.0f, updateToggle.right - 4.0f,
                updateToggle.bottom - 7.0f}, 11.0f,
               s.updateCheckEnabled ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect updateAction = settingsUpdateActionRect(content, s, scrollOffset);
    r.fillRect(updateAction, s.updateBusy ? s.theme.bgElevated : s.theme.accent, 8.0f);
    r.drawText(s.updateBusy ? (s.updateDownloading ? L"Cancel download" : L"Checking…")
                            : (s.updateAvailable ? L"Download and install" : L"Check now"),
               {updateAction.left + 4.0f, updateAction.top + 11.0f,
                updateAction.right - 4.0f, updateAction.bottom - 7.0f}, 11.0f,
               s.updateBusy ? s.theme.fgSecondary : s.theme.bgBase, TextAlign::Center, true);
    if (s.updateAvailable) {
        const Rect skip = settingsUpdateSkipRect(content, s, scrollOffset);
        r.fillRect(skip, s.theme.bgElevated, 8.0f);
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
    r.fillRect(presetPanel, s.theme.bgRaised, 12.0f);
    r.strokeRect(presetPanel, s.theme.hairlineSubtle, 1.0f, 12.0f);
    r.drawText(s.theme.light ? L"Light palettes" : L"Dark palettes",
               {presetPanel.left + 16.0f, presetPanel.top + 18.0f, presetPanel.right - 16.0f,
                presetPanel.top + 42.0f}, 15.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Saved separately for light and dark mode",
               {presetPanel.left + 16.0f, presetPanel.top + 44.0f, presetPanel.right - 16.0f,
                presetPanel.top + 64.0f}, 11.0f, s.theme.fgTertiary);

    const auto options = themePresets(s.theme.light);
    const std::string& selectedPreset = s.theme.light ? s.themeLight : s.themeDark;
    for (std::size_t index = 0; index < options.size(); ++index) {
        const auto& option = options[index];
        const Rect card = themeStudioPresetRect(content, index);
        const bool selected = option.key == selectedPreset;
        r.fillRect(card, selected ? s.theme.bgElevated : s.theme.bgOverlay, 9.0f);
        r.strokeRect(card, selected ? s.theme.accent : s.theme.hairlineSubtle, selected ? 1.6f : 1.0f, 9.0f);
        r.fillCircle(card.left + 22.0f, card.top + 24.0f, 8.0f, option.accent);
        r.drawText(option.label, {card.left + 40.0f, card.top + 12.0f, card.right - 8.0f, card.top + 36.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(selected ? L"Selected" : L"Select palette",
                   {card.left + 40.0f, card.top + 38.0f, card.right - 8.0f, card.top + 59.0f},
                   10.0f, selected ? s.theme.accent : s.theme.fgTertiary);
    }

    r.drawText(L"Interface fonts",
               {presetPanel.left + 16.0f, presetPanel.top + 312.0f, presetPanel.right - 16.0f,
                presetPanel.top + 336.0f}, 13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    for (std::size_t index = 0; index < kThemeStudioFonts.size(); ++index) {
        const Rect card = themeStudioFontRect(content, index);
        const bool selected = s.uiFont == kThemeStudioFonts[index] || (index == 0 && s.uiFont.empty());
        r.fillRect(card, selected ? s.theme.bgElevated : s.theme.bgOverlay, 8.0f);
        r.strokeRect(card, selected ? s.theme.accent : s.theme.hairlineSubtle, selected ? 1.5f : 1.0f, 8.0f);
        r.drawText(kThemeStudioFonts[index], {card.left + 14.0f, card.top + 13.0f,
                                                  card.right - 96.0f, card.bottom - 8.0f},
                   12.0f, s.theme.fgPrimary, TextAlign::Left, true,
                   false, index == 1 ? TextFont::Monospace : TextFont::EmbeddedDisplay);
        r.drawText(selected ? L"Selected" : L"Use",
                   {card.right - 92.0f, card.top + 14.0f, card.right - 12.0f, card.bottom - 8.0f},
                   10.5f, selected ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right);
    }
    const Rect grain = themeStudioGrainRect(content);
    r.fillRect(grain, s.theme.bgOverlay, 8.0f);
    r.strokeRect(grain, s.theme.hairlineSubtle, 1.0f, 8.0f);
    r.drawText(L"Film grain  |  4% texture", {grain.left + 12.0f, grain.top + 12.0f,
                                                   grain.right - 96.0f, grain.bottom - 8.0f},
               11.0f, s.theme.fgSecondary, TextAlign::Left, true);
    r.drawText(s.grainEnabled ? L"On" : L"Off", {grain.right - 84.0f, grain.top + 12.0f,
                                                        grain.right - 12.0f, grain.bottom - 8.0f},
               11.0f, s.grainEnabled ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right, true);

    const Rect reduceMotion = themeStudioReduceMotionRect(content);
    r.fillRect(reduceMotion, s.theme.bgOverlay, 8.0f);
    r.strokeRect(reduceMotion, s.theme.hairlineSubtle, 1.0f, 8.0f);
    r.drawText(L"Reduce motion  |  Disable moving UI effects", {reduceMotion.left + 12.0f, reduceMotion.top + 12.0f,
                                                                    reduceMotion.right - 96.0f, reduceMotion.bottom - 8.0f},
               11.0f, s.theme.fgSecondary, TextAlign::Left, true);
    r.drawText(s.reduceMotion ? L"On" : L"Off", {reduceMotion.right - 84.0f, reduceMotion.top + 12.0f,
                                                     reduceMotion.right - 12.0f, reduceMotion.bottom - 8.0f},
               11.0f, s.reduceMotion ? s.theme.accent : s.theme.fgTertiary, TextAlign::Right, true);

    const Rect pickerPanel = themeStudioPickerPanelRect(content);
    r.fillRect(pickerPanel, s.theme.bgRaised, 12.0f);
    r.strokeRect(pickerPanel, s.theme.hairlineSubtle, 1.0f, 12.0f);
    r.drawText(L"Custom accent", {pickerPanel.left + 18.0f, pickerPanel.top + 18.0f,
                                       pickerPanel.right - 18.0f, pickerPanel.top + 42.0f},
               15.0f, s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Saturation and value", {pickerPanel.left + 18.0f, pickerPanel.top + 50.0f,
                                              pickerPanel.left + 240.0f, pickerPanel.top + 68.0f},
               10.5f, s.theme.fgTertiary);
    r.drawText(L"Hue", {pickerPanel.left + 364.0f, pickerPanel.top + 50.0f,
                             pickerPanel.left + 410.0f, pickerPanel.top + 68.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Center);

    const HsvColor hsv = toHsv(s.theme.accent);
    const Rect sv = themeStudioSvRect(content);
    constexpr int kSvColumns = 14;
    constexpr int kSvRows = 12;
    for (int row = 0; row < kSvRows; ++row) {
        for (int column = 0; column < kSvColumns; ++column) {
            const float sat = static_cast<float>(column) / static_cast<float>(kSvColumns - 1);
            const float value = 1.0f - static_cast<float>(row) / static_cast<float>(kSvRows - 1);
            const float left = sv.left + sv.width() * column / kSvColumns;
            const float top = sv.top + sv.height() * row / kSvRows;
            r.fillRect({left, top, sv.left + sv.width() * (column + 1) / kSvColumns + 0.25f,
                        sv.top + sv.height() * (row + 1) / kSvRows + 0.25f},
                       fromHsv({hsv.h, sat, value}));
        }
    }
    r.strokeRect(sv, s.theme.fgPrimary.withAlpha(0.72f), 1.0f, 2.0f);
    const float markerX = sv.left + hsv.s * sv.width();
    const float markerY = sv.top + (1.0f - hsv.v) * sv.height();
    r.fillCircle(markerX, markerY, 7.0f, {0.0f, 0.0f, 0.0f, 0.82f});
    r.fillCircle(markerX, markerY, 4.5f, {1.0f, 1.0f, 1.0f, 1.0f});

    const Rect hue = themeStudioHueRect(content);
    constexpr int kHueSegments = 36;
    for (int segment = 0; segment < kHueSegments; ++segment) {
        const float top = hue.top + hue.height() * segment / kHueSegments;
        const float bottom = hue.top + hue.height() * (segment + 1) / kHueSegments + 0.3f;
        r.fillRect({hue.left, top, hue.right, bottom}, fromHsv({360.0f * segment / kHueSegments, 1.0f, 1.0f}), 1.0f);
    }
    r.strokeRect(hue, s.theme.fgPrimary.withAlpha(0.72f), 1.0f, 2.0f);
    const float hueY = hue.top + std::clamp(hsv.h / 360.0f, 0.0f, 1.0f) * hue.height();
    r.strokeRect({hue.left - 3.0f, hueY - 3.0f, hue.right + 3.0f, hueY + 3.0f},
                 s.theme.fgPrimary, 2.0f, 3.0f);

    const Rect preview{pickerPanel.left + 18.0f, pickerPanel.top + 342.0f,
                       pickerPanel.right - 18.0f, pickerPanel.top + 400.0f};
    r.fillRect(preview, s.theme.accent, 9.0f);
    r.drawText(L"Readable accent text", {preview.left + 14.0f, preview.top + 18.0f,
                                               preview.right - 14.0f, preview.bottom - 12.0f},
               14.0f, s.theme.onAccent, TextAlign::Left, true);
    const std::string hex = colorHex(s.theme.accent);
    const std::wstring hexLabel(hex.begin(), hex.end());
    const double contrast = ot::gfx::Theme::contrastRatio(s.theme.accent, s.theme.onAccent);
    r.drawText(hexLabel + L"   |   contrast " + std::to_wstring(contrast).substr(0, 4) + L":1",
               {pickerPanel.left + 18.0f, pickerPanel.top + 414.0f,
                pickerPanel.right - 18.0f, pickerPanel.top + 440.0f},
               11.5f, contrast >= 4.5 ? s.theme.fgSecondary : kErrorColor);
    r.drawText(L"Use Tab to reach the palette and picker; arrow keys adjust the focused control.",
               {pickerPanel.left + 18.0f, pickerPanel.top + 456.0f,
                pickerPanel.right - 18.0f, pickerPanel.bottom - 14.0f},
               10.5f, s.theme.fgTertiary, TextAlign::Left, true, true);
}

void paintEqualizer(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Equalizer", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    const Rect back = settingsEqualizerButtonRect(content);
    r.fillRect(back, s.theme.bgRaised, 8.0f);
    r.drawText(L"Back to Settings", {back.left + 4.0f, back.top + 12.0f, back.right - 4.0f,
                                        back.bottom - 8.0f}, 11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect enabledRow{content.left, content.top + 88.0f, content.right, content.top + 152.0f};
    r.fillRect(enabledRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(enabledRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"10-band equalizer", {enabledRow.left + 18.0f, enabledRow.top + 13.0f,
                                          enabledRow.right - 434.0f, enabledRow.top + 36.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"For " + selectedOutputDeviceName(s),
               {enabledRow.left + 18.0f, enabledRow.top + 38.0f, enabledRow.right - 434.0f,
                enabledRow.bottom - 8.0f}, 11.5f, s.theme.fgTertiary);
    const Rect presetBtn = equalizerPresetButtonRect(content);
    r.fillRect(presetBtn, s.theme.bgElevated, 8.0f);
    r.drawText(L"Preset: " + eqPresetDisplayLabel(s.eqPreset),
               {presetBtn.left + 6.0f, presetBtn.top + 12.0f, presetBtn.right - 6.0f, presetBtn.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect resetBtn = equalizerResetButtonRect(content);
    r.fillRect(resetBtn, s.theme.bgElevated, 8.0f);
    r.drawText(L"Reset", {resetBtn.left + 4.0f, resetBtn.top + 12.0f, resetBtn.right - 4.0f, resetBtn.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect enabled = equalizerEnabledButtonRect(content);
    r.fillRect(enabled, s.eqEnabled ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.eqEnabled ? L"On" : L"Off", {enabled.left + 6.0f, enabled.top + 12.0f,
                                                  enabled.right - 6.0f, enabled.bottom - 8.0f}, 12.0f,
               s.eqEnabled ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);

    const Rect search = autoEqSearchRect(content);
    r.fillRect(search, s.theme.bgRaised, 8.0f);
    r.strokeRect(search, s.autoEqSearchFocused ? s.theme.accent.withAlpha(0.8f) : s.theme.hairlineDefault,
                 s.autoEqSearchFocused ? 1.5f : 1.0f, 8.0f);
    const std::wstring_view query = s.autoEqSearchQuery.empty()
                                        ? std::wstring_view(L"Search 8,800+ AutoEq profiles")
                                        : std::wstring_view(s.autoEqSearchQuery);
    r.drawText(query, {search.left + 14.0f, search.top + 9.0f, search.right - 12.0f, search.bottom - 7.0f},
               12.0f, s.autoEqSearchQuery.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);
    const Rect applied{search.right + 12.0f, search.top, content.right - 190.0f, search.bottom};
    const std::wstring appliedLabel = s.autoEqActiveProfile.empty()
                                          ? L"No correction profile selected"
                                          : L"Applied: " + s.autoEqActiveProfile;
    r.drawText(appliedLabel, {applied.left + 6.0f, applied.top + 9.0f, applied.right - 6.0f, applied.bottom - 7.0f},
               11.0f, s.autoEqActiveProfile.empty() ? s.theme.fgTertiary : s.theme.accent);
    const Rect importBtn = autoEqImportButtonRect(content);
    r.fillRect(importBtn, s.theme.bgElevated, 8.0f);
    r.drawText(L"Import .txt", {importBtn.left + 4.0f, importBtn.top + 10.0f, importBtn.right - 4.0f,
                                 importBtn.bottom - 7.0f}, 11.0f, s.theme.fgSecondary, TextAlign::Center, true);
    const Rect clearBtn = autoEqClearButtonRect(content);
    const bool hasAutoEq = !s.autoEqActiveProfile.empty();
    r.fillRect(clearBtn, hasAutoEq ? s.theme.bgElevated : s.theme.bgBase, 8.0f);
    r.drawText(L"Clear", {clearBtn.left + 4.0f, clearBtn.top + 10.0f, clearBtn.right - 4.0f, clearBtn.bottom - 7.0f},
               11.0f, hasAutoEq ? s.theme.fgSecondary : s.theme.fgTertiary, TextAlign::Center, true);

    const Rect preampRow{content.left, content.top + 204.0f, content.right, content.top + 266.0f};
    r.fillRect(preampRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(preampRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    const std::wstring preampLabel = L"Preamp  " + formatDb(s.eqPreampDb);
    r.drawText(preampLabel, {preampRow.left + 18.0f,
                             s.eqAutoHeadroomDb > 0.05f ? preampRow.top + 10.0f : preampRow.top + 18.0f,
                             preampRow.left + 178.0f,
                             s.eqAutoHeadroomDb > 0.05f ? preampRow.top + 34.0f : preampRow.bottom - 12.0f},
               13.0f, s.theme.fgPrimary, TextAlign::Left, true);
    if (s.eqAutoHeadroomDb > 0.05f) {
        r.drawText(L"Auto cut " + formatDb(-s.eqAutoHeadroomDb),
                   {preampRow.left + 18.0f, preampRow.top + 36.0f, preampRow.left + 178.0f, preampRow.bottom - 8.0f},
                   10.5f, s.theme.fgTertiary, TextAlign::Left);
    }
    const Rect preamp = equalizerPreampSliderRect(content);
    r.fillRect(preamp, s.theme.hairlineDefault, 3.0f);
    const float preampFraction = std::clamp((s.eqPreampDb + 12.0f) / 24.0f, 0.0f, 1.0f);
    const float preampCenter = preamp.left + preamp.width() * 0.5f;
    const float preampX = preamp.left + preamp.width() * preampFraction;
    r.fillRect({(std::min)(preampCenter, preampX), preamp.top,
                (std::max)(preampCenter, preampX), preamp.bottom}, s.theme.accent, 3.0f);

    const Rect plot = equalizerPlotRect(content);
    r.fillRect(plot, s.theme.bgRaised, 10.0f);
    r.strokeRect(plot, s.theme.hairlineSubtle, 1.0f, 10.0f);
    const float zeroY = plot.top + plot.height() * 0.5f;
    r.fillRect({plot.left + 12.0f, zeroY, plot.right - 12.0f, zeroY + 1.0f}, s.theme.hairlineDefault);
    const auto drawCurve = [&](const std::vector<float>& curve) {
        const std::size_t segments = curve.size() - 1;
        for (std::size_t i = 0; i < segments; ++i) {
            const float x1 = plot.left + 20.0f + (plot.width() - 40.0f) * static_cast<float>(i) /
                                                   static_cast<float>(segments);
            const float x2 = plot.left + 20.0f + (plot.width() - 40.0f) * static_cast<float>(i + 1) /
                                                   static_cast<float>(segments);
            const float y1 = zeroY - std::clamp(curve[i] / 12.0f, -1.0f, 1.0f) * (plot.height() * 0.42f);
            const float y2 = zeroY - std::clamp(curve[i + 1] / 12.0f, -1.0f, 1.0f) * (plot.height() * 0.42f);
            const int steps = (std::max)(1, static_cast<int>((x2 - x1) / 2.5f));
            for (int step = 0; step <= steps; ++step) {
                const float t = static_cast<float>(step) / steps;
                const float x = x1 + (x2 - x1) * t;
                const float y = y1 + (y2 - y1) * t;
                r.fillRect({x, y, x + 3.0f, y + 3.0f}, s.theme.accent);
            }
        }
    };
    if (s.autoEqResponseDb.size() >= 2) {
        drawCurve(s.autoEqResponseDb);
    } else if (s.eqResponseDb.size() >= 2) {
        drawCurve(s.eqResponseDb);
    } else {
        for (int step = 0; step < 9; ++step) {
            const float x1 = plot.left + 20.0f + (plot.width() - 40.0f) * step / 9.0f;
            const float x2 = plot.left + 20.0f + (plot.width() - 40.0f) * (step + 1) / 9.0f;
            const float y1 = zeroY - std::clamp(s.eqGainsDb[static_cast<std::size_t>(step)] / 12.0f, -1.0f, 1.0f) *
                                          (plot.height() * 0.42f);
            const float y2 = zeroY - std::clamp(s.eqGainsDb[static_cast<std::size_t>(step + 1)] / 12.0f, -1.0f, 1.0f) *
                                          (plot.height() * 0.42f);
            const int segments = (std::max)(1, static_cast<int>((x2 - x1) / 3.0f));
            for (int segment = 0; segment <= segments; ++segment) {
                const float t = static_cast<float>(segment) / segments;
                const float x = x1 + (x2 - x1) * t;
                const float y = y1 + (y2 - y1) * t;
                r.fillRect({x, y, x + 4.0f, y + 3.0f}, s.theme.accent);
            }
        }
    }
    r.drawText(L"+12 dB", {plot.left + 12.0f, plot.top + 3.0f, plot.left + 70.0f, plot.top + 19.0f},
               9.5f, s.theme.fgTertiary);
    r.drawText(L"-12 dB", {plot.left + 12.0f, plot.bottom - 18.0f, plot.left + 70.0f, plot.bottom - 3.0f},
               9.5f, s.theme.fgTertiary);

    for (std::size_t index = 0; index < kEqBandLabels.size(); ++index) {
        const Rect card = equalizerBandCardRect(content, index);
        r.fillRect(card, s.theme.bgRaised, 9.0f);
        r.strokeRect(card, s.theme.hairlineSubtle, 1.0f, 9.0f);
        r.drawText(kEqBandLabels[index], {card.left + 5.0f, card.top + 7.0f, card.right - 5.0f, card.top + 24.0f},
                   10.0f, s.theme.fgSecondary, TextAlign::Center, true);
        const Rect slider = equalizerBandSliderRect(content, index);
        const float middle = slider.top + slider.height() * 0.5f;
        r.fillRect({slider.left + 13.0f, slider.top, slider.right - 13.0f, slider.bottom},
                   s.theme.hairlineDefault, 2.0f);
        r.fillRect({slider.left, middle - 1.0f, slider.right, middle + 1.0f}, s.theme.fgTertiary);
        const float value = std::clamp(s.eqGainsDb[index], -12.0f, 12.0f);
        const float markerY = middle - value / 12.0f * (slider.height() * 0.5f);
        r.fillCircle((slider.left + slider.right) * 0.5f, markerY, 6.0f, s.theme.accent);
        const std::wstring valueLabel = formatDb(value);
        r.drawText(valueLabel, {card.left + 5.0f, card.bottom - 24.0f, card.right - 5.0f, card.bottom - 5.0f},
                   10.0f, s.theme.fgTertiary, TextAlign::Center);
    }

    if (s.autoEqSearchFocused) {
        const Rect panel = autoEqResultsPanelRect(content);
        r.fillRect(panel, s.theme.bgElevated, 10.0f);
        r.strokeRect(panel, s.theme.hairlineDefault, 1.0f, 10.0f);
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
    r.fillRect(urlBox, s.theme.bgRaised, 8.0f);
    r.strokeRect(urlBox, s.youtubeUrlFocused ? s.theme.accent.withAlpha(0.75f) : s.theme.hairlineDefault,
                 s.youtubeUrlFocused ? 1.5f : 1.0f, 8.0f);
    const std::wstring_view urlText = s.youtubeUrl.empty() ? std::wstring_view(L"YouTube URL or video ID")
                                                           : std::wstring_view(s.youtubeUrl);
    r.drawText(urlText, {urlBox.left + 14.0f, urlBox.top + 11.0f, urlBox.right - 12.0f, urlBox.bottom - 8.0f},
               12.5f, s.youtubeUrl.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect queueVideo = queueVideoButtonRect(content);
    r.fillRect(queueVideo, s.theme.accent, 8.0f);
    r.drawText(L"Queue link", {queueVideo.left + 4.0f, queueVideo.top + 11.0f, queueVideo.right - 4.0f,
                                  queueVideo.bottom - 8.0f},
               12.0f, s.theme.bgBase, TextAlign::Center, true);

    const Rect add = addDownloadButtonRect(content);
    r.fillRect(add, s.theme.bgRaised, 8.0f);
    r.strokeRect(add, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(L"Add local file", {add.left + 5.0f, add.top + 11.0f, add.right - 5.0f, add.bottom - 8.0f},
               11.5f, s.theme.fgSecondary, TextAlign::Center, true);

    if (!s.downloadInputError.empty())
        r.drawText(s.downloadInputError, {content.left, content.top + 181.0f, content.right, content.top + 201.0f},
                   11.0f, kErrorColor);

    if (s.downloads.empty()) {
        const Rect empty{content.left, content.top + 208.0f, content.right, content.top + 326.0f};
        r.fillRect(empty, s.theme.bgRaised, 12.0f);
        r.strokeRect(empty, s.theme.hairlineSubtle, 1.0f, 12.0f);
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
        r.fillRect(row, s.theme.bgRaised, 10.0f);
        r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 10.0f);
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
    const float centerX = (kSidebarWidth + w) * 0.5f;
    r.fillRect({kSidebarWidth, top, w, h}, s.theme.bgRaised);
    r.fillRect({kSidebarWidth, top, w, top + 1}, s.theme.hairlineDefault);

    paintCoverArt(r, s, {kSidebarWidth + 20, top + 20, kSidebarWidth + 68, top + 68}, s.nowPlayingCoverSource,
                  8.0f);
    r.drawText(s.playbackActive && !s.nowPlayingTitle.empty() ? s.nowPlayingTitle : L"Nothing playing",
               {kSidebarWidth + 80, top + 21, centerX - 190, top + 43}, 11.0f,
               s.playbackActive ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Left, true);
    r.drawText(s.playbackActive ? s.nowPlayingArtist : L"",
               {kSidebarWidth + 80, top + 45, centerX - 190, top + 63}, 10.0f, s.theme.fgTertiary);

    r.fillCircle(centerX, top + 44, 15.0f, s.theme.accent);
    r.drawText(s.playbackPlaying ? L"||" : L">", {centerX - 12, top + 30, centerX + 12, top + 58}, 15.0f,
               s.theme.bgBase, TextAlign::Center, true);
    paintLikeButton(r, s, playerBarLikeRect(s), true);

    paintWaveSeekBar(r, s, {centerX - 170, top + 62, centerX + 170, top + 79}, true);

    const Rect castBtn = playerBarCastRect(s);
    r.fillRect(castBtn, s.castConnected ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 7.0f);
    r.strokeRect(castBtn, s.castConnected ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
    paintButtonLabel(r, s.castConnected ? L"Casting" : L"Cast", castBtn, 10.5f,
                     s.castConnected ? s.theme.fgPrimary : s.theme.fgSecondary, true);

    const Rect queueBtn = playerBarQueueRect(s);
    r.fillRect(queueBtn, s.queueDrawerOpen ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 7.0f);
    r.strokeRect(queueBtn, s.queueDrawerOpen ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
    paintButtonLabel(r, L"Queue (" + std::to_wstring(s.queueRows.size()) + L")", queueBtn, 10.5f,
                     s.queueDrawerOpen ? s.theme.fgPrimary : s.theme.fgSecondary, true);

    r.fillRect({w - 150, top + 36, w - 30, top + 40}, s.theme.hairlineDefault, 2.0f);
    r.fillCircle(w - 150, top + 38, 5.0f, s.theme.fgSecondary);
}

void paintQueueDrawer(ot::gfx::Renderer& r, const ShellState& s) {
    const Rect panel = queueDrawerPanelRect(s);
    r.fillRect(panel, s.theme.bgSunken, 14.0f);
    r.strokeRect(panel, s.theme.hairlineDefault, 1.2f, 14.0f);

    r.drawText(L"Queues", {panel.left + 16.0f, panel.top + 14.0f, panel.right - 90.0f, panel.top + 42.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect closeBtn = queueDrawerCloseRect(panel);
    r.fillRect(closeBtn, s.theme.bgRaised, 7.0f);
    r.strokeRect(closeBtn, s.theme.hairlineDefault, 1.0f, 7.0f);
    paintButtonLabel(r, L"Close", closeBtn, 10.5f, s.theme.fgSecondary, true);

    const std::size_t tabCount = (std::min<std::size_t>)(3, s.queueNames.size());
    for (std::size_t q = 0; q < tabCount; ++q) {
        const Rect tab = queueDrawerTabRect(panel, q);
        const bool active = static_cast<int>(q) == s.activeQueueIndex;
        r.fillRect(tab, active ? s.theme.accent.withAlpha(0.18f) : s.theme.bgRaised, 7.0f);
        r.strokeRect(tab, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
        const std::string& raw = s.queueNames[q];
        const std::wstring wide(raw.begin(), raw.end());
        paintButtonLabel(r, wide, tab, 10.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }
    const Rect addQ = queueDrawerAddButtonRect(panel);
    r.fillRect(addQ, s.theme.bgRaised, 7.0f);
    r.strokeRect(addQ, s.theme.hairlineDefault, 1.0f, 7.0f);
    paintButtonLabel(r, L"+ Queue", addQ, 10.5f, s.theme.accent, true);

    const Rect smartBtn = queueDrawerSmartOrderRect(panel);
    r.fillRect(smartBtn, s.theme.bgRaised, 7.0f);
    r.strokeRect(smartBtn, s.theme.hairlineDefault, 1.0f, 7.0f);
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
    r.fillRect(clearBtn, s.theme.bgRaised, 7.0f);
    r.strokeRect(clearBtn, s.theme.hairlineDefault, 1.0f, 7.0f);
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
        r.fillRect(row, rowItem.current ? s.theme.accent.withAlpha(0.14f) : s.theme.bgRaised, 8.0f);
        r.strokeRect(row, rowItem.current ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 8.0f);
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
                                 ? kErrorColor
                                 : toast.kind == ToastKind::Success ? Color{0.32f, 0.78f, 0.56f, 1.0f}
                                                                    : s.theme.accent;
        r.fillRect(card, s.theme.bgElevated, 9.0f);
        r.strokeRect(card, s.theme.hairlineDefault, 1.0f, 9.0f);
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
    std::vector<std::size_t> order(state.libraryHistory.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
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
            if (value == "grid") result.view = LibraryViewMode::Grid;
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
    if (name == "album" || name == "localfiles" || name == "local-files" || name == "newreleases" ||
        name == "new-releases") return Route::Library;
    if (name == "stats") return Route::YearReview;
    if (name == "year-review" || name == "yearreview" || name == "wrapped") return Route::YearReview;
    if (name == "artist") return Route::Artist;
    if (name == "credits" || name == "track-info" || name == "facts") return Route::TrackInfo;
    if (name == "profile" || name == "my-profile") return Route::Profile;
    if (name == "smart-lists" || name == "smartlists" || name == "rule-lists" || name == "rulelists")
        return Route::SmartLists;
    if (name == "station-mix" || name == "listenbrainz-radio" || name == "lb-radio" || name == "radio")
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
        case Route::YearReview: return "year-review";
        case Route::Artist: return "artist";
        case Route::TrackInfo: return "track-info";
        case Route::Profile: return "profile";
        case Route::SmartLists: return "smart-lists";
        case Route::StationMix: return "station-mix";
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

bool handleInput(ShellState& state, const ShellInput& input) {
    if (input.kind == ShellInputKind::Key) {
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
        if (state.route == Route::StationMix && (state.stationMixArtistFocused || state.stationMixTagsFocused) &&
            input.key == ShellKey::Enter) {
            state.stationMixArtistFocused = false;
            state.stationMixTagsFocused = false;
            state.requestStationMixGenerate = true;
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
            if (input.key == ShellKey::Tab && state.playlistImportUrlFocused) {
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
                            target.kind == FocusTargetKind::DownloadAction || target.kind == FocusTargetKind::LikedTrack ||
                            target.kind == FocusTargetKind::LibraryTrack ||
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
        return changed;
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
            const Rect content{kContentLeft, kTitleBarHeight + 8.0f, static_cast<float>(state.windowWidth) - 32.0f,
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
        return wasActive != state.seekHoverActive || wasPlayerBar != state.seekHoverInPlayerBar ||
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
        if (state.route == Route::StationMix && (state.stationMixArtistFocused || state.stationMixTagsFocused)) {
            std::wstring& text = state.stationMixArtistFocused ? state.stationMixArtist : state.stationMixTags;
            if (input.character == L'\b') { if (!text.empty()) text.pop_back(); return true; }
            if (input.character >= L' ' && input.character != 0x7f && text.size() < 180) {
                text.push_back(input.character);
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
            }
            if (state.youtubeUrlFocused && !state.youtubeUrl.empty()) state.youtubeUrl.pop_back();
            state.downloadInputError.clear();
            return true;
        }
        if (input.character >= L' ' && input.character != 0x7f) {
            if (state.searchFocused && state.query.size() < 256) {
                state.query.push_back(input.character);
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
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
    const Rect content{kContentLeft, kTitleBarHeight + 8.0f, static_cast<float>(state.windowWidth) - 32.0f,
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

    const float navTop = kTitleBarHeight + 26.0f;
    for (std::size_t i = 0; i < kNav.size(); ++i) {
        const float top = navTop + static_cast<float>(i) * 46.0f;
        const Rect row{14.0f, top, kSidebarWidth - 14.0f, top + 40.0f};
        if (!row.contains(input.x, input.y)) continue;
        state.route = kNav[i].route;
        if (state.route == Route::Profile && state.profileName.empty() && !state.profileLoading)
            state.requestLoadProfile = true;
        state.searchFocused = state.route == Route::Search;
        state.youtubeUrlFocused = false;
        state.lyricsTextFocused = false;
        state.autoEqSearchFocused = false;
        state.podcastQueryFocused = false;
        state.jamInviteFocused = false;
        state.blendInviteFocused = false;
        clearProxyInputFocus(state, true);
        return true;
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
                state.searchContinuation.clear();
                state.searchHasMore = false;
                state.scrolls[scrollIndex(ScrollSurface::Search)] = {};
                state.requestSearchRefresh = true;
            }
            return true;
        }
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
            if (!searchResultQueueRect(row).contains(input.x, input.y)) continue;
            const std::size_t originalIndex = vis[static_cast<std::size_t>(rowIndex)];
            const auto& item = state.searchResults[originalIndex];
            if (item.kind == "album" || item.kind == "playlist") {
                state.requestOpenSearchBrowseId = item.browseId;
            } else if (item.kind == "artist") {
                state.requestOpenArtistId = item.artistId.empty() ? item.browseId : item.artistId;
                state.artistBackRoute = Route::Search;
                state.artistLoading = true;
                state.artistStatus = L"Loading artist details…";
                state.route = Route::Artist;
            } else if (item.kind == "musicbrainz" || item.kind == "lyrics") {
                state.query = item.kind == "lyrics" && !item.artist.empty()
                                  ? (item.title + L" " + item.artist)
                                  : item.title;
                state.searchFilter = SearchFilterMode::YouTubeSongs;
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
    if (state.route == Route::Home) {
        const float homeScroll = state.scrolls[scrollIndex(ScrollSurface::Home)].offset;
        if (homeLikedCardRect(content, homeScroll).contains(input.x, input.y)) {
            state.route = Route::LikedSongs;
            state.libraryHighlightTrack.clear();
            return true;
        }
        if (isSupportCardVisible(state)) {
            if (homeSupportGitHubRect(content, homeScroll).contains(input.x, input.y)) {
                state.requestOpenGitHub = true;
                return true;
            }
            if (homeSupportDismissRect(content, homeScroll).contains(input.x, input.y)) {
                state.requestDismissSupportCard = true;
                state.supportCardHiddenAt = state.nowUnixSeconds > 0 ? state.nowUnixSeconds : 1;
                return true;
            }
        }
        const int columns = content.width() > 900.0f ? 4 : (content.width() > 600.0f ? 3 : 2);
        for (std::size_t si = 0; si < state.homeShelves.size(); ++si) {
            const auto& shelf = state.homeShelves[si];
            const std::size_t maxCards = (std::min<std::size_t>)(shelf.items.size(), static_cast<std::size_t>(columns));
            for (std::size_t ci = 0; ci < maxCards; ++ci) {
                if (!homeShelfCardRect(state, content, si, ci, homeScroll).contains(input.x, input.y)) continue;
                const auto& cardItem = shelf.items[ci];
                if (cardItem.isLocal()) {
                    state.requestPlaybackPath = cardItem.localPath;
                    state.requestPlaybackTitle = cardItem.title;
                    state.requestPlaybackArtist = cardItem.subtitle;
                    state.requestPlaybackDurationMs = cardItem.durationMs;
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
            state.route = state.artistBackRoute;
            return true;
        }
        if (artistQueueTopTracksRect(content).contains(input.x, input.y)) {
            if (!state.artistTopTracks.empty()) state.requestArtistQueueTopTracks = true;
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
            state.requestOpenProfilePlaylistId = state.profilePlaylists[i].id;
            return true;
        }
        return true;
    }
    if (state.route == Route::YearReview) {
        if (yearReviewBackRect(content).contains(input.x, input.y)) {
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
            state.route = Route::Library;
            state.smartListNameFocused = false;
            state.smartListValueFocused = false;
            return true;
        }
        if (smartListsStationMixRect(content).contains(input.x, input.y)) {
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
        const Rect listPane{content.left, content.top + 66.0f, content.left + 282.0f, content.bottom - 14.0f};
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
        state.stationMixArtistFocused = false;
        state.stationMixTagsFocused = false;
        if (stationMixBackRect(content).contains(input.x, input.y)) {
            state.route = Route::SmartLists;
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
        if (stationMixDiscoveryRect(content).contains(input.x, input.y)) {
            const Rect slider = stationMixDiscoveryRect(content);
            state.stationMixDiscovery = std::clamp(static_cast<int>(std::lround((input.x - slider.left) / slider.width() * 100.0f)), 0, 100);
            return true;
        }
        if (stationMixGenerateRect(content).contains(input.x, input.y)) {
            if (!state.stationMixLoading) state.requestStationMixGenerate = true;
            return true;
        }
        if (stationMixQueueRect(content).contains(input.x, input.y)) {
            if (!state.stationMixRecordings.empty()) state.requestStationMixQueue = true;
            return true;
        }
        return true;
    }
    if (state.route == Route::Library) {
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
        if (libraryPlaylistsButtonRect(content).contains(input.x, input.y)) {
            state.route = Route::Playlists;
            state.selectedPlaylistId.clear();
            state.playlistStatus.clear();
            state.scrolls[scrollIndex(ScrollSurface::Playlists)] = {};
            return true;
        }
        if (libraryLikedButtonRect(content).contains(input.x, input.y)) {
            state.route = Route::LikedSongs;
            state.libraryHighlightTrack.clear();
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
        const VisibleRows range = visibleRows(state, ScrollSurface::Library);
        const float scrollOffset = state.scrolls[scrollIndex(ScrollSurface::Library)].offset;
        if (state.libraryTab == LibraryTab::History) {
            const std::vector<std::size_t> order = libraryHistoryOrder(state);
            if (state.libraryViewMode == LibraryViewMode::Grid) {
                for (int gridRow = range.first; gridRow < range.first + range.count; ++gridRow) {
                    for (int column = 0; column < 3; ++column) {
                        const int itemIndex = gridRow * 3 + column;
                        if (itemIndex >= static_cast<int>(order.size())) break;
                        if (!libraryTrackRect(content, itemIndex, scrollOffset, state.libraryViewMode)
                                 .contains(input.x, input.y)) continue;
                        state.libraryHighlightTrack =
                            state.libraryHistory[order[static_cast<std::size_t>(itemIndex)]].track;
                        return true;
                    }
                }
            } else {
                for (int row = range.first; row < range.first + range.count; ++row) {
                    if (!libraryTrackRect(content, row, scrollOffset, state.libraryViewMode).contains(input.x, input.y))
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
                    if (!libraryTrackRect(content, itemIndex, scrollOffset, state.libraryViewMode)
                             .contains(input.x, input.y)) continue;
                    const auto& item = tracks[static_cast<std::size_t>(itemIndex)];
                    state.libraryHighlightTrack = item.title;
                    if (item.isLocal()) {
                        state.requestPlaybackPath = item.localPath;
                        state.requestPlaybackTitle = item.title;
                        state.requestPlaybackArtist = item.artist;
                        state.requestPlaybackDurationMs = item.durationMs;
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
                    if (!libraryTrackRect(content, itemIndex, scrollOffset, state.libraryViewMode)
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
                state.selectedPlaylistId.clear();
                state.scrolls[scrollIndex(ScrollSurface::Playlists)] = {};
            } else {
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
                return true;
            }
            if (playlistDescriptionRect(content).contains(input.x, input.y)) {
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = true;
                return true;
            }
            if (playlistSaveRect(content).contains(input.x, input.y)) {
                state.playlistNameFocused = false;
                state.playlistDescriptionFocused = false;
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
                        if (track.localPath.empty()) state.playlistStatus = L"This playlist entry has no local audio file.";
                        else {
                            state.requestPlaybackPath = track.localPath;
                            state.requestPlaybackTitle = track.title;
                            state.requestPlaybackArtist = track.artist;
                            state.requestPlaybackDurationMs = track.durationMs;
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
            if (state.profileName.empty() && !state.profileLoading) state.requestLoadProfile = true;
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
        if (state.playbackActive && !state.nowPlayingArtist.empty() &&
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
        if (nowPlayingCreditsRect(content).contains(input.x, input.y) && state.playbackActive) {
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
        if (nowPlayingQueueRect(content).contains(input.x, input.y) && state.playbackActive) {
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
        if (nowPlayingVideoToggleRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestToggleVideoMode = true;
            return true;
        }
        if (nowPlayingVideoWindowRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestToggleVideoWindow = true;
            return true;
        }
        if (nowPlayingVideoPickerRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestOpenVideoPicker = true;
            return true;
        }
        if (nowPlayingLyricsFullscreenRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.lyricsFullscreenOpen = !state.lyricsFullscreenOpen;
            state.lyricsFullscreenScrollOffset = 0;
            state.requestToggleLyricsFullscreen = true;
            return true;
        }
        if (nowPlayingLyricsPickerRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestOpenLyricsPicker = true;
            return true;
        }
        if (nowPlayingLyricsRomanizeRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.lyricsRomanize = !state.lyricsRomanize;
            state.requestToggleLyricsRomanize = true;
            state.requestLyricsSettingsChange = true;
            return true;
        }
        if (content.width() >= 790.0f && state.playbackActive) {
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
    if (playerBarToggleRect(state).contains(input.x, input.y) &&
        state.playbackActive) {
        state.requestTogglePlayback = true;
        return true;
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
    r.drawText(s.nowPlayingTitle.empty() ? L"No track playing" : s.nowPlayingTitle,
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
        r.fillRect(btn, active ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 8.0f);
        r.strokeRect(btn, active ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 8.0f);
        paintButtonLabel(r, kTabs[t], btn, 11.5f, active ? s.theme.fgPrimary : s.theme.fgSecondary, active);
    }
    const Rect impBtn = podcastImportOpmlRect(content);
    r.fillRect(impBtn, s.theme.bgElevated, 8.0f);
    r.strokeRect(impBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    paintButtonLabel(r, L"Import OPML", impBtn, 11.0f, s.theme.fgSecondary, true);
    const Rect expBtn = podcastExportOpmlRect(content);
    r.fillRect(expBtn, s.theme.bgElevated, 8.0f);
    r.strokeRect(expBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    paintButtonLabel(r, L"Export OPML", expBtn, 11.0f, s.theme.fgSecondary, true);

    const Rect qBox = podcastQueryRect(content);
    r.fillRect(qBox, s.theme.bgRaised, 10.0f);
    r.strokeRect(qBox, s.podcastQueryFocused ? s.theme.accent : s.theme.hairlineDefault, 1.2f, 10.0f);
    const std::wstring qDisplay = s.podcastQuery.empty() ? L"Search podcasts or paste an RSS feed URL..."
                                                       : s.podcastQuery;
    r.drawText(qDisplay, {qBox.left + 12.0f, qBox.top + 9.0f, qBox.right - 12.0f, qBox.bottom - 8.0f}, 12.5f,
               s.podcastQuery.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect searchBtn = podcastSearchBtnRect(content);
    r.fillRect(searchBtn, s.theme.accent, 9.0f);
    paintButtonLabel(r, s.podcastLoading ? L"..." : L"Search", searchBtn, 12.0f, s.theme.bgBase, true);

    const Rect chartsBtn = podcastChartsBtnRect(content);
    r.fillRect(chartsBtn, s.theme.bgElevated, 9.0f);
    r.strokeRect(chartsBtn, s.theme.hairlineDefault, 1.0f, 9.0f);
    paintButtonLabel(r, L"Top Charts", chartsBtn, 11.5f, s.theme.fgPrimary, true);

    const auto& shows = visiblePodcastShows(s);
    if (shows.empty()) {
        const Rect emptyLeft{content.left, content.top + 158.0f, content.left + 278.0f, content.top + 240.0f};
        r.fillRect(emptyLeft, s.theme.bgRaised, 12.0f);
        r.strokeRect(emptyLeft, s.theme.hairlineSubtle, 1.0f, 12.0f);
        r.drawText(s.podcastTab == 1 ? L"Search shows or open Top Charts." : L"No podcast subscriptions yet.",
                   {emptyLeft.left + 14.0f, emptyLeft.top + 24.0f, emptyLeft.right - 14.0f, emptyLeft.bottom - 14.0f},
                   12.0f, s.theme.fgTertiary, TextAlign::Center);
    } else {
        const std::size_t maxShows = (std::min<std::size_t>)(6, shows.size());
        for (std::size_t i = 0; i < maxShows; ++i) {
            const auto& show = shows[i];
            const Rect row = podcastShowRowRect(content, static_cast<int>(i));
            const bool selected = !s.selectedPodcastFeedUrl.empty() && s.selectedPodcastFeedUrl == show.feedUrl;
            r.fillRect(row, selected ? s.theme.accent.withAlpha(0.14f) : s.theme.bgRaised, 10.0f);
            r.strokeRect(row, selected ? s.theme.accent : s.theme.hairlineSubtle, 1.0f, 10.0f);
            r.drawText(show.name, {row.left + 12.0f, row.top + 12.0f, row.right - 92.0f, row.top + 34.0f}, 13.0f,
                       s.theme.fgPrimary, TextAlign::Left, true);
            r.drawText(show.publisher.empty() ? L"Podcast" : show.publisher,
                       {row.left + 12.0f, row.top + 36.0f, row.right - 92.0f, row.bottom - 10.0f}, 11.0f,
                       s.theme.fgTertiary);
            const Rect subBtn = podcastShowSubRect(row);
            r.fillRect(subBtn, show.subscribed ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 7.0f);
            r.strokeRect(subBtn, show.subscribed ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
            paintButtonLabel(r, show.subscribed ? L"Subbed" : L"+ Sub", subBtn, 10.5f,
                             show.subscribed ? s.theme.accent : s.theme.fgSecondary, true);
        }
    }

    const Rect epVp = podcastEpisodesViewport(s, content);
    if (s.podcastEpisodes.empty()) {
        r.fillRect(epVp, s.theme.bgRaised, 12.0f);
        r.strokeRect(epVp, s.theme.hairlineSubtle, 1.0f, 12.0f);
        r.drawText(L"Select a podcast show to inspect or download episodes.",
                   {epVp.left + 20.0f, epVp.top + 60.0f, epVp.right - 20.0f, epVp.top + 96.0f}, 13.0f,
                   s.theme.fgTertiary, TextAlign::Center);
    } else {
        const VisibleRows range = visibleRows(s, ScrollSurface::Podcasts);
        const float offset = s.scrolls[scrollIndex(ScrollSurface::Podcasts)].offset;
        r.pushClip(epVp);
        for (int i = range.first; i < range.first + range.count; ++i) {
            const auto& ep = s.podcastEpisodes[static_cast<std::size_t>(i)];
            const Rect row = podcastEpisodeRowRect(s, content, i, offset);
            r.fillRect(row, s.theme.bgRaised, 11.0f);
            r.strokeRect(row, s.expandedChaptersEpisodeId == ep.id ? s.theme.accent : s.theme.hairlineSubtle, 1.0f,
                         11.0f);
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
    r.fillRect(leftPanel, s.theme.bgRaised, 14.0f);
    r.strokeRect(leftPanel, s.jamActive ? s.theme.accent.withAlpha(0.5f) : s.theme.hairlineSubtle, 1.0f, 14.0f);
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
        r.fillRect(hostBtn, s.theme.accent, 9.0f);
        paintButtonLabel(r, L"Start Jam", hostBtn, 12.0f, s.theme.bgBase, true);

        const Rect invBox = jamInviteInputRect(leftPanel);
        r.fillRect(invBox, s.theme.bgSunken, 9.0f);
        r.strokeRect(invBox, s.jamInviteFocused ? s.theme.accent : s.theme.hairlineDefault, 1.2f, 9.0f);
        const std::wstring disp = s.jamInviteInput.empty() ? L"Paste omnitune://jam/... invite link" : s.jamInviteInput;
        r.drawText(disp, {invBox.left + 10.0f, invBox.top + 9.0f, invBox.right - 10.0f, invBox.bottom - 8.0f}, 11.5f,
                   s.jamInviteInput.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

        const Rect joinBtn = jamJoinBtnRect(leftPanel);
        r.fillRect(joinBtn, s.theme.bgElevated, 9.0f);
        r.strokeRect(joinBtn, s.theme.hairlineDefault, 1.0f, 9.0f);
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
    r.fillRect(rightPanel, s.theme.bgRaised, 14.0f);
    r.strokeRect(rightPanel, s.theme.hairlineSubtle, 1.0f, 14.0f);
    r.drawText(L"Taste Blend",
               {rightPanel.left + 16.0f, rightPanel.top + 14.0f, rightPanel.right - 16.0f, rightPanel.top + 42.0f}, 16.5f,
               s.theme.fgPrimary, TextAlign::Left, true);

    const Rect bBox = blendInviteInputRect(rightPanel);
    r.fillRect(bBox, s.theme.bgSunken, 9.0f);
    r.strokeRect(bBox, s.blendInviteFocused ? s.theme.accent : s.theme.hairlineDefault, 1.2f, 9.0f);
    const std::wstring bDisp = s.blendInviteInput.empty() ? L"Paste omnitune://blend/... invite" : s.blendInviteInput;
    r.drawText(bDisp, {bBox.left + 10.0f, bBox.top + 9.0f, bBox.right - 10.0f, bBox.bottom - 8.0f}, 11.5f,
               s.blendInviteInput.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    const Rect createBtn = blendCreateBtnRect(rightPanel);
    r.fillRect(createBtn, s.theme.accent, 9.0f);
    paintButtonLabel(r, s.blendBusy ? L"..." : L"New Blend", createBtn, 11.5f, s.theme.bgBase, true);

    const Rect bJoinBtn = blendJoinBtnRect(rightPanel);
    r.fillRect(bJoinBtn, s.theme.bgElevated, 9.0f);
    r.strokeRect(bJoinBtn, s.theme.hairlineDefault, 1.0f, 9.0f);
    paintButtonLabel(r, L"Join Blend", bJoinBtn, 11.5f, s.theme.fgPrimary, true);

    const auto* active = activeBlendRecord(s);
    const std::size_t pillMax = (std::min<std::size_t>)(4, s.blendRecords.size());
    for (std::size_t b = 0; b < pillMax; ++b) {
        const Rect pill = blendRecordPillRect(rightPanel, b);
        const bool sel = active && active->id == s.blendRecords[b].id;
        r.fillRect(pill, sel ? s.theme.accent.withAlpha(0.18f) : s.theme.bgElevated, 7.0f);
        r.strokeRect(pill, sel ? s.theme.accent : s.theme.hairlineDefault, 1.0f, 7.0f);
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
                   {rightPanel.left + 16.0f, rightPanel.top + 148.0f, rightPanel.right - 256.0f, rightPanel.top + 172.0f},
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
                       {vp.left + 16.0f, vp.top + 40.0f, vp.right - 16.0f, vp.top + 80.0f}, 12.0f, s.theme.fgTertiary,
                       TextAlign::Center);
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
                   {rightPanel.left + 20.0f, rightPanel.top + 160.0f, rightPanel.right - 20.0f, rightPanel.top + 210.0f},
                   12.5f, s.theme.fgTertiary, TextAlign::Center);
    }
}

void paintCastPickerModal(ot::gfx::Renderer& r, const ShellState& s, float w, float h) {
    r.fillRect({0.0f, 0.0f, w, h}, Color{0.0f, 0.0f, 0.0f, 0.58f}, 0.0f);
    const Rect panel = castPickerPanelRect(s.windowWidth, s.windowHeight);
    r.fillRect(panel, s.theme.bgOverlay, 14.0f);
    r.strokeRect(panel, s.theme.hairlineDefault, 1.0f, 14.0f);

    r.drawText(L"Cast to device", {panel.left + 20.0f, panel.top + 18.0f, panel.right - 210.0f, panel.top + 46.0f},
               18.0f, s.theme.fgPrimary, TextAlign::Left, true);
    const Rect scanBtn = castPickerScanRect(panel);
    r.fillRect(scanBtn, s.theme.bgElevated, 8.0f);
    r.strokeRect(scanBtn, s.theme.hairlineDefault, 1.0f, 8.0f);
    paintButtonLabel(r, s.castDiscovering ? L"Scanning..." : L"Scan LAN", scanBtn, 11.0f, s.theme.fgPrimary, true);

    const Rect closeBtn = castPickerCloseRect(panel);
    r.fillRect(closeBtn, s.theme.accent, 8.0f);
    paintButtonLabel(r, L"Close", closeBtn, 11.0f, s.theme.bgBase, true);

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
    r.fillRect(scrim, Color{0.0f, 0.0f, 0.0f, 0.58f}, 0.0f);
    const Rect panel = lyricsPickerPanelRect(s.windowWidth, s.windowHeight);
    r.fillRect(panel, s.theme.bgOverlay, 14.0f);
    r.strokeRect(panel, s.theme.hairlineDefault, 1.0f, 14.0f);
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
    r.fillRect(scrim, Color{0.0f, 0.0f, 0.0f, 0.62f}, 0.0f);
    const Rect panel = remoteQrPanelRect(s.windowWidth, s.windowHeight);
    r.fillRect(panel, s.theme.bgOverlay, 14.0f);
    r.strokeRect(panel, s.theme.hairlineDefault, 1.0f, 14.0f);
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

void paint(ot::gfx::Renderer& r, const ShellState& state) {
    r.setInterfaceFont(state.uiFont);
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();

    r.fillRect({0, 0, w, h}, state.theme.bgBase);
    paintSidebar(r, state);

    const Rect content{kSidebarWidth + 32, kTitleBarHeight + 8, w - 32, h - kPlayerHeight - 16};
    switch (state.route) {
        case Route::Home: paintHome(r, state, content); break;
        case Route::Search: paintSearch(r, state, content); break;
        case Route::Library: paintLibrary(r, state, content); break;
        case Route::YearReview: paintYearReview(r, state, content); break;
        case Route::Artist: paintArtistPage(r, state, content); break;
        case Route::TrackInfo: paintTrackInfo(r, state, content); break;
        case Route::Profile: paintProfilePage(r, state, content); break;
        case Route::SmartLists: paintSmartLists(r, state, content); break;
        case Route::StationMix: paintStationMix(r, state, content); break;
        case Route::LikedSongs: paintLikedSongs(r, state, content); break;
        case Route::Playlists: paintPlaylists(r, state, content); break;
        case Route::Downloads: paintDownloads(r, state, content); break;
        case Route::Settings:
            paintSettings(r, state, content);
            break;
        case Route::NowPlaying: paintNowPlaying(r, state, content); break;
        case Route::Equalizer: paintEqualizer(r, state, content); break;
        case Route::ThemeStudio: paintThemeStudio(r, state, content); break;
        case Route::SyncStudio: paintSyncStudio(r, state, content); break;
        case Route::Podcasts: paintPodcasts(r, state, content); break;
        case Route::Social: paintSocial(r, state, content); break;
    }

    paintPlayerBar(r, state);
    if (state.queueDrawerOpen) paintQueueDrawer(r, state);
    paintTitleBar(r, state);
    paintKeyboardFocusRing(r, state);
    if (state.lyricsFullscreenOpen) paintLyricsFullscreenOverlay(r, state);
    if (state.videoPickerOpen) {
        const Rect scrim{0.0f, 0.0f, w, h};
        r.fillRect(scrim, Color{0.0f, 0.0f, 0.0f, 0.56f}, 0.0f);
        const Rect panel = videoPickerPanelRect(state.windowWidth, state.windowHeight);
        r.fillRect(panel, state.theme.bgOverlay, 14.0f);
        r.strokeRect(panel, state.theme.hairlineDefault, 1.0f, 14.0f);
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
    if (state.grainEnabled) r.drawEmbeddedTiledImage(L"textures/noise-tile.png", {0.0f, 0.0f, w, h}, 0.04f);
}

MiniPlayerSize miniPlayerSize(std::string_view mode) {
    if (mode == "square") return {288, 288};
    if (mode == "wide") return {520, 168};
    return {380, 56};
}

MiniPlayerAction miniPlayerActionAt(float x, float y, std::string_view mode) {
    if (mode == "wide" && y >= 150.0f && y <= 166.0f && x >= 16.0f && x <= 504.0f)
        return MiniPlayerAction::Seek;
    if (miniPlayerPlayRect(mode).contains(x, y)) return MiniPlayerAction::TogglePlayback;
    if (miniPlayerLikeRect(mode).contains(x, y)) return MiniPlayerAction::ToggleLike;
    if (miniPlayerCloseRect(mode).contains(x, y)) return MiniPlayerAction::Close;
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
    r.fillRect({0.0f, 0.0f, width, height}, state.theme.bgSunken, 10.0f);
    r.fillRect({0.0f, 0.0f, width, 2.0f}, state.theme.hairlineSubtle);

    const std::wstring title = state.playbackActive && !state.nowPlayingTitle.empty()
                                   ? state.nowPlayingTitle : L"Nothing playing";
    const std::wstring artist = state.playbackActive && !state.nowPlayingArtist.empty()
                                    ? state.nowPlayingArtist : L"OmniTune";
    if (state.miniPlayerMode == "square") {
        const float center = width * 0.5f;
        const Rect cover{center - 72.0f, 22.0f, center + 72.0f, 166.0f};
        r.fillRect(cover, state.theme.accent.withAlpha(0.18f), 12.0f);
        if (state.nowPlayingCoverSource.empty() || !r.drawCachedCover(state.nowPlayingCoverSource, cover, 1.0f, 12.0f)) {
            r.fillCircle(center, 94.0f, 38.0f, state.theme.accent.withAlpha(0.8f));
            r.fillCircle(center, 94.0f, 11.0f, state.theme.bgSunken);
        }
        r.drawText(title, {20.0f, 174.0f, width - 20.0f, 202.0f}, 14.0f,
                   state.playbackActive ? state.theme.fgPrimary : state.theme.fgTertiary,
                   TextAlign::Center, true);
        r.drawText(artist, {20.0f, 201.0f, width - 20.0f, 224.0f}, 11.0f,
                   state.theme.fgTertiary, TextAlign::Center, true);
        r.fillRect({22.0f, 230.0f, width - 22.0f, 232.0f}, state.theme.hairlineDefault, 1.0f);
        if (state.playbackDurationMs > 0) {
            const float progress = std::clamp(static_cast<float>(state.playbackPositionMs) /
                                                  static_cast<float>(state.playbackDurationMs), 0.0f, 1.0f);
            r.fillRect({22.0f, 230.0f, 22.0f + (width - 44.0f) * progress, 232.0f}, state.theme.accent, 1.0f);
        }
        if (state.miniPlayerHovered) {
            const Rect play = miniPlayerPlayRect("square");
            r.fillRect(play, state.playbackActive ? state.theme.accent : state.theme.bgRaised, 10.0f);
            r.drawText(state.playbackPlaying ? L"Pause" : L"Play", play, 11.0f,
                       state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, TextAlign::Center, true);
            const Rect like = miniPlayerLikeRect("square");
            r.fillRect(like, state.theme.bgRaised, 9.0f);
            r.drawText(state.currentTrackLiked ? L"\u2665" : L"\u2661", like, 19.0f,
                       state.currentTrackLiked ? state.theme.accent : state.theme.fgSecondary,
                       TextAlign::Center, true);
            const Rect close = miniPlayerCloseRect("square");
            r.fillRect(close, state.theme.bgRaised, 8.0f);
            r.drawText(L"\u00d7", close, 16.0f, state.theme.fgTertiary, TextAlign::Center, true);
        }
        if (state.miniPlayerVolumeHudVisible) {
            const Rect hud{80.0f, 100.0f, 208.0f, 146.0f};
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
        r.drawText(state.playbackPlaying ? L"Pause" : L"Play", play, 10.0f,
                   state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary,
                   TextAlign::Center, true);
        const Rect like = miniPlayerLikeRect("wide");
        r.fillRect(like, state.theme.bgRaised, 9.0f);
        r.drawText(state.currentTrackLiked ? L"\u2665" : L"\u2661", like, 18.0f,
                   state.currentTrackLiked ? state.theme.accent : state.theme.fgSecondary,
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
    r.drawText(state.playbackPlaying ? L"Pause" : L"Play", {play.left + 2.0f, play.top + 13.0f,
                   play.right - 2.0f, play.bottom - 10.0f}, 10.0f,
               state.playbackActive ? state.theme.bgBase : state.theme.fgTertiary, TextAlign::Center, true);
    const Rect like = miniPlayerLikeRect();
    r.fillRect(like, state.theme.bgRaised, 8.0f);
    r.drawText(state.currentTrackLiked ? L"\u2665" : L"\u2661", like, 18.0f,
               state.currentTrackLiked ? state.theme.accent : state.theme.fgSecondary, TextAlign::Center, true);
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
