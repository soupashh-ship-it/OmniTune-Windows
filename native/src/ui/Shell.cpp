#include "ui/Shell.h"

#include <algorithm>
#include <array>
#include <cwctype>

namespace ot::ui {

namespace {

using ot::gfx::Color;
using ot::gfx::Rect;
using ot::gfx::TextAlign;

constexpr float kSidebarWidth = 232.0f;
constexpr float kTitleBarHeight = 34.0f;
constexpr float kPlayerHeight = 88.0f;
constexpr float kContentLeft = kSidebarWidth + 32.0f;
constexpr Color kErrorColor{0.94f, 0.35f, 0.35f, 1.0f};

struct NavItem {
    Route route;
    const wchar_t* label;
};

constexpr std::array<NavItem, 6> kNav{{
    {Route::Home, L"Home"},
    {Route::Search, L"Search"},
    {Route::Library, L"Library"},
    {Route::Downloads, L"Downloads"},
    {Route::Settings, L"Settings"},
    {Route::NowPlaying, L"Now Playing"},
}};

constexpr float kDownloadRowHeight = 72.0f;
constexpr float kDownloadRowGap = 10.0f;
constexpr float kDownloadRowsTop = 214.0f;
constexpr int kMaxVisibleDownloads = 5;
constexpr float kSearchRowHeight = 56.0f;
constexpr float kSearchRowGap = 8.0f;
constexpr float kSearchRowsTop = 202.0f;
constexpr int kMaxVisibleSearchResults = 6;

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
        const bool active = item.route == s.route;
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

void paintCard(ot::gfx::Renderer& r, const ShellState& s, const Rect& card, const wchar_t* title,
               const wchar_t* subtitle) {
    r.fillRect(card, s.theme.bgRaised, 14.0f);
    r.strokeRect(card, s.theme.hairlineSubtle, 1.0f, 14.0f);
    r.fillRect({card.left + 16, card.top + 16, card.right - 16, card.top + 16 + (card.width() - 32) * 0.52f},
               s.theme.bgElevated, 10.0f);
    r.drawText(title, {card.left + 16, card.bottom - 48, card.right - 16, card.bottom - 28}, 14.0f, s.theme.fgPrimary,
               TextAlign::Left, true);
    r.drawText(subtitle, {card.left + 16, card.bottom - 28, card.right - 16, card.bottom - 10}, 12.0f,
               s.theme.fgTertiary);
}

void paintHome(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(upper(s.greeting), {content.left, content.top + 26, content.right, content.top + 52}, 12.0f,
               s.theme.accent, TextAlign::Left, true);
    r.drawText(s.subtitle, {content.left, content.top + 56, content.right, content.top + 104}, 32.0f,
               s.theme.fgPrimary, TextAlign::Left, true);

    r.drawText(L"JUMP BACK IN", {content.left, content.top + 130, content.right, content.top + 150}, 11.5f,
               s.theme.fgTertiary, TextAlign::Left, true, false, ot::gfx::TextFont::Monospace);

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
        const Rect card{content.left + column * (cardWidth + gap), content.top + 164 + row * (cardHeight + gap),
                        content.left + column * (cardWidth + gap) + cardWidth,
                        content.top + 164 + row * (cardHeight + gap) + cardHeight};
        paintCard(r, s, card, titles[static_cast<std::size_t>(i)], subtitles[static_cast<std::size_t>(i)]);
    }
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

int visibleSearchResultCount(const Rect& content, const ShellState& state) {
    const float room = content.bottom - (content.top + kSearchRowsTop);
    const int byHeight = static_cast<int>((room + kSearchRowGap) / (kSearchRowHeight + kSearchRowGap));
    return std::clamp((std::min)(byHeight, kMaxVisibleSearchResults), 0,
                      static_cast<int>(state.searchResults.size()));
}

Rect searchResultRowRect(const Rect& content, int visibleIndex) {
    const float top = content.top + kSearchRowsTop + visibleIndex * (kSearchRowHeight + kSearchRowGap);
    return {content.left, top, content.right, top + kSearchRowHeight};
}

Rect searchResultQueueRect(const Rect& row) {
    return {row.right - 108.0f, row.top + 11.0f, row.right - 14.0f, row.bottom - 11.0f};
}

Rect librarySortButtonRect(const Rect& content) {
    return {content.right - 166.0f, content.top + 128.0f, content.right - 14.0f, content.top + 170.0f};
}

Rect settingsBitrateButtonRect(const Rect& content) {
    return {content.right - 238.0f, content.top + 152.0f, content.right - 24.0f, content.top + 198.0f};
}

Rect settingsSponsorButtonRect(const Rect& content) {
    return {content.right - 238.0f, content.top + 244.0f, content.right - 24.0f, content.top + 290.0f};
}

Rect settingsOutputDeviceButtonRect(const Rect& content) {
    return {content.right - 340.0f, content.top + 378.0f, content.right - 24.0f, content.top + 422.0f};
}

Rect settingsVolumeSliderRect(const Rect& content) {
    return {content.left + 190.0f, content.top + 484.0f, content.right - 24.0f, content.top + 496.0f};
}

Rect settingsExclusiveButtonRect(const Rect& content) {
    return {content.right - 200.0f, content.top + 554.0f, content.right - 24.0f, content.top + 598.0f};
}

std::wstring selectedOutputDeviceName(const ShellState& s) {
    if (s.outputDeviceId.empty()) return L"Windows Default Output";
    const auto found = std::find_if(s.audioOutputDevices.begin(), s.audioOutputDevices.end(), [&](const auto& device) {
        return device.id == s.outputDeviceId;
    });
    if (found != s.audioOutputDevices.end()) return found->name;
    return (s.outputDeviceName.empty() ? L"Previous output device" : s.outputDeviceName) + L" (Disconnected)";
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

int visibleDownloadCount(const Rect& content, const ShellState& state) {
    const float room = content.bottom - (content.top + kDownloadRowsTop);
    const int byHeight = static_cast<int>((room + kDownloadRowGap) / (kDownloadRowHeight + kDownloadRowGap));
    return std::clamp((std::min)(byHeight, kMaxVisibleDownloads), 0, static_cast<int>(state.downloads.size()));
}

Rect downloadRowRect(const Rect& content, int visibleIndex) {
    const float top = content.top + kDownloadRowsTop + visibleIndex * (kDownloadRowHeight + kDownloadRowGap);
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

Rect nowPlayingSeekRect(const Rect& content) {
    return {content.left, content.top + 264.0f, content.right, content.top + 282.0f};
}

std::wstring formatPlaybackTime(int64_t milliseconds) {
    const int64_t seconds = (std::max<int64_t>)(0, milliseconds) / 1000;
    return std::to_wstring(seconds / 60) + (seconds % 60 < 10 ? L":0" : L":") +
           std::to_wstring(seconds % 60);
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

    r.drawText(s.nowPlayingTitle.empty() ? L"Unknown track" : s.nowPlayingTitle,
               {content.left, content.top + 96.0f, content.right, content.top + 132.0f}, 20.0f, s.theme.fgPrimary,
               TextAlign::Left, true);
    if (!s.nowPlayingArtist.empty())
        r.drawText(s.nowPlayingArtist, {content.left, content.top + 136.0f, content.right, content.top + 158.0f},
                   13.0f, s.theme.fgSecondary);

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

    const Rect seek = nowPlayingSeekRect(content);
    r.fillRect(seek, s.theme.hairlineDefault, 3.0f);
    const float progress = s.playbackDurationMs > 0
                               ? std::clamp(static_cast<float>(s.playbackPositionMs) /
                                                static_cast<float>(s.playbackDurationMs),
                                            0.0f, 1.0f)
                               : 0.0f;
    r.fillRect({seek.left, seek.top, seek.left + seek.width() * progress, seek.bottom}, s.theme.accent, 3.0f);
    const std::wstring elapsed = formatPlaybackTime(s.playbackPositionMs);
    const std::wstring duration = s.playbackDurationMs > 0 ? formatPlaybackTime(s.playbackDurationMs) : L"--:--";
    r.drawText(elapsed, {seek.left, seek.bottom + 8.0f, seek.left + 100.0f, seek.bottom + 30.0f}, 11.0f,
               s.theme.fgTertiary);
    r.drawText(duration, {seek.right - 100.0f, seek.bottom + 8.0f, seek.right, seek.bottom + 30.0f}, 11.0f,
               s.theme.fgTertiary, TextAlign::Right);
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
    const std::wstring_view text = s.query.empty() ? std::wstring_view(L"Search YouTube videos")
                                                   : std::wstring_view(s.query);
    r.drawText(text, {box.left + 16, box.top + 12, box.right - 16, box.bottom - 10}, 14.0f,
               s.query.empty() ? s.theme.fgTertiary : s.theme.fgPrimary);

    if (s.searchInProgress) {
        r.drawText(L"Searching YouTube...", {content.left, content.top + 198.0f, content.right, content.top + 224.0f},
                   12.5f, s.theme.fgTertiary);
        return;
    }
    if (!s.searchError.empty()) {
        r.drawText(s.searchError, {content.left, content.top + 198.0f, content.right, content.top + 224.0f},
                   12.5f, kErrorColor);
        return;
    }
    if (s.searchResults.empty()) {
        const wchar_t* message = s.query.empty() ? L"Type a song or artist to start searching."
                                 : s.query.size() < 2 ? L"Enter at least two characters to search."
                                                     : L"No videos found for this search.";
        r.drawText(message, {content.left, content.top + 198.0f, content.right, content.top + 224.0f}, 12.5f,
                   s.theme.fgTertiary);
        return;
    }

    const int count = visibleSearchResultCount(content, s);
    for (int i = 0; i < count; ++i) {
        const auto& item = s.searchResults[static_cast<size_t>(i)];
        const Rect row = searchResultRowRect(content, i);
        r.fillRect(row, s.theme.bgRaised, 10.0f);
        r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 10.0f);
        const Rect queue = searchResultQueueRect(row);
        r.drawText(item.title, {row.left + 16.0f, row.top + 8.0f, queue.left - 12.0f, row.top + 29.0f}, 13.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        std::wstring byline = item.artist;
        if (!item.duration.empty()) byline += L"  |  " + item.duration;
        r.drawText(byline, {row.left + 16.0f, row.top + 31.0f, queue.left - 12.0f, row.bottom - 8.0f}, 11.0f,
                   s.theme.fgTertiary);
        r.fillRect(queue, s.theme.bgElevated, 7.0f);
        r.drawText(L"Queue", {queue.left + 2.0f, queue.top + 5.0f, queue.right - 2.0f, queue.bottom - 4.0f}, 11.0f,
                   s.theme.fgSecondary, TextAlign::Center, true);
    }
}

void paintLibrary(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Library", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Recently played tracks from your local listening history.",
               {content.left, content.top + 84.0f, content.right, content.top + 112.0f}, 14.0f,
               s.theme.fgSecondary);

    const Rect sort = librarySortButtonRect(content);
    r.fillRect(sort, s.theme.bgRaised, 8.0f);
    r.strokeRect(sort, s.theme.hairlineDefault, 1.0f, 8.0f);
    r.drawText(s.librarySortByName ? L"Sort: A-Z" : L"Sort: Recent",
               {sort.left + 4.0f, sort.top + 10.0f, sort.right - 4.0f, sort.bottom - 7.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);

    if (s.libraryHistory.empty()) {
        const Rect empty{content.left, content.top + 190.0f, content.right, content.top + 316.0f};
        r.fillRect(empty, s.theme.bgRaised, 12.0f);
        r.strokeRect(empty, s.theme.hairlineSubtle, 1.0f, 12.0f);
        r.drawText(L"No listening history yet", {empty.left + 20.0f, empty.top + 24.0f, empty.right - 20.0f,
                                                      empty.top + 52.0f}, 16.0f, s.theme.fgPrimary, TextAlign::Left, true);
        r.drawText(L"Play music or import a history file to see recent tracks here.",
                   {empty.left + 20.0f, empty.top + 58.0f, empty.right - 20.0f, empty.top + 88.0f}, 13.0f,
                   s.theme.fgSecondary);
        return;
    }

    std::vector<std::size_t> order(s.libraryHistory.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    if (s.librarySortByName) {
        std::stable_sort(order.begin(), order.end(), [&](std::size_t first, std::size_t second) {
            const auto& a = s.libraryHistory[first].track;
            const auto& b = s.libraryHistory[second].track;
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](wchar_t left, wchar_t right) {
                return std::towlower(left) < std::towlower(right);
            });
        });
    } else {
        std::reverse(order.begin(), order.end());
    }
    const std::size_t count = (std::min)(order.size(), static_cast<std::size_t>(7));
    for (std::size_t i = 0; i < count; ++i) {
        const float top = content.top + 190.0f + static_cast<float>(i) * 62.0f;
        const Rect row{content.left, top, content.right, top + 54.0f};
        const auto& item = s.libraryHistory[order[i]];
        r.fillRect(row, s.theme.bgRaised, 9.0f);
        r.strokeRect(row, s.theme.hairlineSubtle, 1.0f, 9.0f);
        r.drawText(item.track, {row.left + 16.0f, row.top + 8.0f, row.right - 16.0f, row.top + 29.0f}, 13.0f,
                   s.theme.fgPrimary, TextAlign::Left, true);
        std::wstring byline = item.artist;
        if (!item.album.empty()) byline += L"  |  " + item.album;
        r.drawText(byline, {row.left + 16.0f, row.top + 31.0f, row.right - 16.0f, row.bottom - 7.0f}, 11.0f,
                   s.theme.fgTertiary);
    }
}

void paintSettings(ot::gfx::Renderer& r, const ShellState& s, const Rect& content) {
    r.drawText(L"Settings", {content.left, content.top + 26.0f, content.right, content.top + 72.0f}, 30.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Manage playback, output and download options.",
               {content.left, content.top + 84.0f, content.right, content.top + 112.0f}, 14.0f,
               s.theme.fgSecondary);

    const Rect bitrateRow{content.left, content.top + 132.0f, content.right, content.top + 218.0f};
    r.fillRect(bitrateRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(bitrateRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"MP3 output quality", {bitrateRow.left + 18.0f, bitrateRow.top + 15.0f,
                                          bitrateRow.right - 254.0f, bitrateRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Applies to the next download", {bitrateRow.left + 18.0f, bitrateRow.top + 44.0f,
                                                     bitrateRow.right - 254.0f, bitrateRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect bitrate = settingsBitrateButtonRect(content);
    r.fillRect(bitrate, s.theme.bgElevated, 8.0f);
    const std::wstring bitrateLabel = s.downloadMp3Kbps > 0
                                          ? std::to_wstring(s.downloadMp3Kbps) + L" kbps"
                                          : L"Original audio";
    r.drawText(bitrateLabel, {bitrate.left + 6.0f, bitrate.top + 13.0f, bitrate.right - 6.0f,
                                  bitrate.bottom - 8.0f}, 12.0f, s.theme.fgSecondary, TextAlign::Center, true);

    const Rect sponsorRow{content.left, content.top + 224.0f, content.right, content.top + 310.0f};
    r.fillRect(sponsorRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(sponsorRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Skip SponsorBlock segments", {sponsorRow.left + 18.0f, sponsorRow.top + 15.0f,
                                                  sponsorRow.right - 254.0f, sponsorRow.top + 39.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Remove marked segments from MP3 output", {sponsorRow.left + 18.0f, sponsorRow.top + 44.0f,
                                                             sponsorRow.right - 254.0f, sponsorRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect sponsor = settingsSponsorButtonRect(content);
    r.fillRect(sponsor, s.sponsorBlockEnabled ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.sponsorBlockEnabled ? L"On" : L"Off", {sponsor.left + 6.0f, sponsor.top + 13.0f,
                                                            sponsor.right - 6.0f, sponsor.bottom - 8.0f}, 12.0f,
               s.sponsorBlockEnabled ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    const Rect outputRow{content.left, content.top + 360.0f, content.right, content.top + 446.0f};
    r.fillRect(outputRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(outputRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Output device", {outputRow.left + 18.0f, outputRow.top + 16.0f,
                                      outputRow.right - 360.0f, outputRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Used the next time playback starts", {outputRow.left + 18.0f, outputRow.top + 45.0f,
                                                            outputRow.right - 360.0f, outputRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect outputButton = settingsOutputDeviceButtonRect(content);
    r.fillRect(outputButton, s.theme.bgElevated, 8.0f);
    r.drawText(selectedOutputDeviceName(s), {outputButton.left + 8.0f, outputButton.top + 12.0f,
                                                outputButton.right - 8.0f, outputButton.bottom - 8.0f}, 12.0f,
               s.theme.fgSecondary, TextAlign::Center, true);

    const Rect volumeRow{content.left, content.top + 450.0f, content.right, content.top + 536.0f};
    r.fillRect(volumeRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(volumeRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"Playback volume", {volumeRow.left + 18.0f, volumeRow.top + 16.0f,
                                        volumeRow.left + 172.0f, volumeRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(std::to_wstring(s.volumePercent) + L"%", {volumeRow.left + 18.0f, volumeRow.top + 45.0f,
                                                             volumeRow.left + 172.0f, volumeRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect volume = settingsVolumeSliderRect(content);
    r.fillRect(volume, s.theme.hairlineDefault, 3.0f);
    const float volumeFraction = std::clamp(static_cast<float>(s.volumePercent) / 100.0f, 0.0f, 1.0f);
    r.fillRect({volume.left, volume.top, volume.left + volume.width() * volumeFraction, volume.bottom}, s.theme.accent,
               3.0f);

    const Rect exclusiveRow{content.left, content.top + 540.0f, content.right, content.top + 626.0f};
    r.fillRect(exclusiveRow, s.theme.bgRaised, 10.0f);
    r.strokeRect(exclusiveRow, s.theme.hairlineSubtle, 1.0f, 10.0f);
    r.drawText(L"WASAPI exclusive mode", {exclusiveRow.left + 18.0f, exclusiveRow.top + 16.0f,
                                              exclusiveRow.right - 220.0f, exclusiveRow.top + 40.0f}, 14.0f,
               s.theme.fgPrimary, TextAlign::Left, true);
    r.drawText(L"Used the next time playback starts", {exclusiveRow.left + 18.0f, exclusiveRow.top + 45.0f,
                                                            exclusiveRow.right - 220.0f, exclusiveRow.bottom - 12.0f},
               11.5f, s.theme.fgTertiary);
    const Rect exclusive = settingsExclusiveButtonRect(content);
    r.fillRect(exclusive, s.exclusiveAudio ? s.theme.accent : s.theme.bgElevated, 8.0f);
    r.drawText(s.exclusiveAudio ? L"On" : L"Off", {exclusive.left + 6.0f, exclusive.top + 13.0f,
                                                       exclusive.right - 6.0f, exclusive.bottom - 8.0f}, 12.0f,
               s.exclusiveAudio ? s.theme.bgBase : s.theme.fgSecondary, TextAlign::Center, true);
    r.drawText(L"Settings are saved automatically.", {content.left, content.top + 630.0f, content.right,
                                                           content.top + 652.0f}, 11.0f, s.theme.fgTertiary);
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

    const int count = visibleDownloadCount(content, s);
    const size_t first = s.downloads.size() - static_cast<size_t>(count);
    for (int i = 0; i < count; ++i) {
        const DownloadRowState& item = s.downloads[first + static_cast<size_t>(i)];
        const Rect row = downloadRowRect(content, i);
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
}

void paintPlayerBar(ot::gfx::Renderer& r, const ShellState& s) {
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();
    const float top = h - kPlayerHeight;
    const float centerX = (kSidebarWidth + w) * 0.5f;
    r.fillRect({kSidebarWidth, top, w, h}, s.theme.bgRaised);
    r.fillRect({kSidebarWidth, top, w, top + 1}, s.theme.hairlineDefault);

    r.fillRect({kSidebarWidth + 20, top + 20, kSidebarWidth + 68, top + 68}, s.theme.bgElevated, 8.0f);
    r.drawText(s.playbackActive && !s.nowPlayingTitle.empty() ? s.nowPlayingTitle : L"Nothing playing",
               {kSidebarWidth + 80, top + 21, centerX - 190, top + 43}, 11.0f,
               s.playbackActive ? s.theme.fgPrimary : s.theme.fgTertiary, TextAlign::Left, true);
    r.drawText(s.playbackActive ? s.nowPlayingArtist : L"",
               {kSidebarWidth + 80, top + 45, centerX - 190, top + 63}, 10.0f, s.theme.fgTertiary);

    r.fillCircle(centerX, top + 44, 15.0f, s.theme.accent);
    r.drawText(s.playbackPlaying ? L"||" : L">", {centerX - 12, top + 30, centerX + 12, top + 58}, 15.0f,
               s.theme.bgBase, TextAlign::Center, true);

    const float progress = s.playbackDurationMs > 0
                               ? std::clamp(static_cast<float>(s.playbackPositionMs) /
                                                static_cast<float>(s.playbackDurationMs),
                                            0.0f, 1.0f)
                               : 0.0f;
    r.fillRect({centerX - 170, top + 66, centerX + 170, top + 70}, s.theme.hairlineDefault, 2.0f);
    r.fillRect({centerX - 170, top + 66, centerX - 170 + 340.0f * progress, top + 70}, s.theme.accent, 2.0f);

    r.fillRect({w - 150, top + 36, w - 30, top + 40}, s.theme.hairlineDefault, 2.0f);
    r.fillCircle(w - 150, top + 38, 5.0f, s.theme.fgSecondary);
}

} // namespace

Route routeFromName(std::string_view name, bool* recognized) {
    if (recognized) *recognized = true;
    if (name == "home") return Route::Home;
    if (name == "search") return Route::Search;
    if (name == "library") return Route::Library;
    if (name == "downloads" || name == "download") return Route::Downloads;
    if (name == "settings") return Route::Settings;
    if (name == "nowplaying" || name == "now-playing") return Route::NowPlaying;
    if (recognized) *recognized = false;
    return Route::Home;
}

std::string_view routeName(Route route) {
    switch (route) {
        case Route::Search: return "search";
        case Route::Library: return "library";
        case Route::Downloads: return "downloads";
        case Route::Settings: return "settings";
        case Route::NowPlaying: return "now-playing";
        default: return "home";
    }
}

bool handleInput(ShellState& state, const ShellInput& input) {
    if (input.kind == ShellInputKind::Key) {
        switch (input.key) {
            case ShellKey::Search:
                state.route = Route::Search;
                state.searchFocused = true;
                return true;
            case ShellKey::Enter:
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
                return false;
            case ShellKey::Escape:
                if (state.searchFocused) {
                    state.searchFocused = false;
                    return true;
                }
                if (state.youtubeUrlFocused) {
                    state.youtubeUrlFocused = false;
                    return true;
                }
                return false;
            default: return false;
        }
    }

    if (input.kind == ShellInputKind::Character) {
        if (!state.searchFocused && !state.youtubeUrlFocused) return false;
        if (input.character == L'\b') {
            if (state.searchFocused && !state.query.empty()) state.query.pop_back();
            if (state.youtubeUrlFocused && !state.youtubeUrl.empty()) state.youtubeUrl.pop_back();
            state.downloadInputError.clear();
            return true;
        }
        if (input.character >= L' ' && input.character != 0x7f) {
            if (state.searchFocused && state.query.size() < 256) state.query.push_back(input.character);
            if (state.youtubeUrlFocused && state.youtubeUrl.size() < 2048) state.youtubeUrl.push_back(input.character);
            state.downloadInputError.clear();
            return true;
        }
        return false;
    }

    const float navTop = kTitleBarHeight + 26.0f;
    for (std::size_t i = 0; i < kNav.size(); ++i) {
        const float top = navTop + static_cast<float>(i) * 46.0f;
        const Rect row{14.0f, top, kSidebarWidth - 14.0f, top + 40.0f};
        if (!row.contains(input.x, input.y)) continue;
        state.route = kNav[i].route;
        state.searchFocused = state.route == Route::Search;
        state.youtubeUrlFocused = false;
        return true;
    }

    const Rect content{kContentLeft, kTitleBarHeight + 8.0f, static_cast<float>(state.windowWidth) - 32.0f,
                       static_cast<float>(state.windowHeight) - kPlayerHeight - 16.0f};
    const Rect searchBox = searchBoxRect(content);
    if (state.route == Route::Search && searchBox.contains(input.x, input.y)) {
        state.searchFocused = true;
        return true;
    }
    if (state.route == Route::Search) {
        const int visible = visibleSearchResultCount(content, state);
        for (int i = 0; i < visible; ++i) {
            if (!searchResultQueueRect(searchResultRowRect(content, i)).contains(input.x, input.y)) continue;
            queueSearchResult(state, static_cast<size_t>(i));
            return true;
        }
    }
    if (state.route == Route::Library && librarySortButtonRect(content).contains(input.x, input.y)) {
        state.librarySortByName = !state.librarySortByName;
        return true;
    }
    if (state.route == Route::Settings) {
        if (settingsOutputDeviceButtonRect(content).contains(input.x, input.y)) {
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
        const Rect volume = settingsVolumeSliderRect(content);
        if (volume.contains(input.x, input.y)) {
            state.volumePercent = std::clamp(static_cast<int>(std::lround(
                                                   ((input.x - volume.left) / volume.width()) * 100.0f)),
                                               0, 100);
            state.requestAudioSettingsChange = true;
            return true;
        }
        if (settingsExclusiveButtonRect(content).contains(input.x, input.y)) {
            state.exclusiveAudio = !state.exclusiveAudio;
            state.requestAudioSettingsChange = true;
            return true;
        }
        if (settingsBitrateButtonRect(content).contains(input.x, input.y)) {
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
        if (settingsSponsorButtonRect(content).contains(input.x, input.y)) {
            state.sponsorBlockEnabled = !state.sponsorBlockEnabled;
            state.requestDownloadSettingsChange = true;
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
        const size_t first = state.downloads.size() - static_cast<size_t>(visible);
        for (int i = 0; i < visible; ++i) {
            const DownloadRowState& item = state.downloads[first + static_cast<size_t>(i)];
            if (!downloadActionRect(downloadRowRect(content, i)).contains(input.x, input.y)) continue;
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
        if (nowPlayingToggleRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestTogglePlayback = true;
            return true;
        }
        if (nowPlayingStopRect(content).contains(input.x, input.y) && state.playbackActive) {
            state.requestStopPlayback = true;
            return true;
        }
        const Rect seek = nowPlayingSeekRect(content);
        if (seek.contains(input.x, input.y) && state.playbackDurationMs > 0) {
            const float ratio = std::clamp((input.x - seek.left) / seek.width(), 0.0f, 1.0f);
            state.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
            return true;
        }
    }
    const float playerTop = static_cast<float>(state.windowHeight) - kPlayerHeight;
    const float centerX = (kSidebarWidth + static_cast<float>(state.windowWidth)) * 0.5f;
    if (Rect{centerX - 22.0f, playerTop + 26.0f, centerX + 22.0f, playerTop + 60.0f}.contains(input.x, input.y) &&
        state.playbackActive) {
        state.requestTogglePlayback = true;
        return true;
    }
    const Rect playerSeek{centerX - 170.0f, playerTop + 62.0f, centerX + 170.0f, playerTop + 79.0f};
    if (playerSeek.contains(input.x, input.y) && state.playbackDurationMs > 0) {
        const float ratio = std::clamp((input.x - playerSeek.left) / playerSeek.width(), 0.0f, 1.0f);
        state.requestSeekMs = static_cast<int64_t>(ratio * static_cast<float>(state.playbackDurationMs));
        return true;
    }
    if (state.searchFocused) {
        state.searchFocused = false;
        return true;
    }
    return false;
}

void paint(ot::gfx::Renderer& r, const ShellState& state) {
    const float w = static_cast<float>(r.width()) / r.dpiScale();
    const float h = static_cast<float>(r.height()) / r.dpiScale();

    r.fillRect({0, 0, w, h}, state.theme.bgBase);
    paintSidebar(r, state);

    const Rect content{kSidebarWidth + 32, kTitleBarHeight + 8, w - 32, h - kPlayerHeight - 16};
    switch (state.route) {
        case Route::Home: paintHome(r, state, content); break;
        case Route::Search: paintSearch(r, state, content); break;
        case Route::Library: paintLibrary(r, state, content); break;
        case Route::Downloads: paintDownloads(r, state, content); break;
        case Route::Settings:
            paintSettings(r, state, content);
            break;
        case Route::NowPlaying: paintNowPlaying(r, state, content); break;
    }

    paintPlayerBar(r, state);
    paintTitleBar(r, state);
}

} // namespace ot::ui
