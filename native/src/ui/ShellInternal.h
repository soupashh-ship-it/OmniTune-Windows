#pragma once
// Internal declarations shared within ot_ui (Shell.cpp, ShellOverlays.cpp, ShellRetained.cpp).
#include "gfx/Renderer.h"
#include "ui/Shell.h"
#include "ui/PageMotion.h"
#include "ui/Widget.h"

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::ui {
class Window;
}

namespace ot::ui::detail {

using ot::gfx::Color;
using ot::gfx::Rect;
using ot::gfx::TextAlign;
using ot::gfx::TextFont;

inline constexpr float kTitleBarHeight = 40.0f;
inline constexpr float kPlayerHeight = 88.0f;

enum class FieldId : std::size_t {
    SearchQuery,
    LibraryFilter,
    ListenBrainzUsername,
    LocalFilesFilter,
    DownloadsUrl,
    PlaylistImportUrl,
    PlaylistName,
    PlaylistDescription,
    AutoEqSearch,
    ProxyHost,
    ProxyPort,
    ProxyUser,
    ProxyPassword,
    PodcastQuery,
    RadioSearch,
    LyricsText,
    SmartListName,
    SmartListValue,
    StationMixName,
    StationMixArtist,
    StationMixTags,
    StationMixEraFrom,
    StationMixEraTo,
    JamInvite,
    BlendInvite,
    Count
};

struct ControlSlotDesc {
    Rect rect{};                     // window DIP coords (or unscrolled window DIP coords if inRouteScroll)
    FocusShape focusShape = FocusShape::Rect;
    bool focusable = true;
    bool inRouteScroll = false;
    bool inQueueScroll = false;
    bool inSidebarScroll = false;
    bool draggable = false;
    bool isTextField = false;
    FieldId fieldId = FieldId::Count;
    std::wstring tooltip;
    std::string focusKey;
    // Key / navigation tag for arrow-grid handlers
    std::string groupTag;            // "search-result", "eq-band", "library-grid", "local-group", "local-track", "radio-station", "download-action", "autoeq-result", "lyrics-line"
    std::size_t groupIndex = 0;

    std::function<void(const ShellInput&, const Rect& windowBounds)> onClick;
    std::function<void(const ShellInput&, const Rect& windowBounds)> onDragStart;
    std::function<void(const ShellInput&, const Rect& windowBounds)> onDragMove;
    std::function<void(const ShellInput&, const Rect& windowBounds)> onDragEnd;
    std::function<void()> onCancel;
    std::function<bool(const KeyEvent&, Window& window, Widget* self)> onKey;
};

struct ScrollLayoutInfo {
    Rect viewport{};
    float contentHeight = 0.0f;
    float maxOffset = 0.0f;
    float wheelStep = 144.0f;
    bool scrollable() const { return viewport.height() > 1.0f && maxOffset > 0.5f; }
};

const std::array<std::pair<std::string_view, std::wstring_view>, 8>& radioCountries();

Rect shellContentRect(const ShellState& state);
Rect shellPageHostRect(const ShellState& state);
std::size_t scrollIndexFor(ScrollSurface surface);
ScrollSurface scrollSurfaceForRouteImpl(const ShellState& state, Route route);
ScrollLayoutInfo scrollLayoutInfo(const ShellState& state, ScrollSurface surface);

// Shared paint primitives implemented in Shell.cpp
void paintElevatedPanel(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 14.0f);
void paintControlSurface(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, float radius = 8.0f,
                         bool active = false, bool primary = false, bool disabled = false);
void paintButtonLabel(ot::gfx::Renderer& r, std::wstring_view text, const Rect& bounds, float fontSize,
                      Color color, bool bold = false, TextFont font = TextFont::Interface);
void paintCoverArt(ot::gfx::Renderer& r, const ShellState& s, const Rect& bounds, std::wstring_view coverSource,
                   float radius, std::wstring_view glyph = L"\u266A", float opacity = 1.0f);
void paintRichLyricLine(ot::gfx::Renderer& r, const Rect& bounds, const ot::lyrics::RichLyrics& doc,
                        std::size_t index, int64_t adjustedPosMs, bool showRomanize, bool smooth,
                        const ot::gfx::Theme& theme, float fontSize, bool active);
std::wstring lyricsSourceUpperBadge(std::string_view source);
std::wstring formatPlaybackTime(int64_t ms);
std::wstring formatLyricsOffsetShort(int ms);
void ensureRemoteQrMatrix(ShellState& state);
void armCollectionCoverFlight(ShellState& state, Route targetRoute, Rect coverOrigin,
                              std::wstring coverSource, float originRadius = 6.0f, bool reverse = false);

// Modal geometry helpers implemented in Shell.cpp
Rect radioCountryRect(const ShellState& state, const Rect& content);
Rect radioCountryOptionRect(const ShellState& state, const Rect& content, std::size_t index);
Rect radioCustomPanelRect(const Rect& content);
Rect radioCustomNameRect(const Rect& panel);
Rect radioCustomUrlRect(const Rect& panel);
Rect radioCustomSaveRect(const Rect& panel);
Rect radioCustomCancelRect(const Rect& panel);

Rect lyricsPickerPanelRect(int windowWidth, int windowHeight);
Rect lyricsPickerRowRect(const Rect& panel, int index);
Rect lyricsPickerAutoRect(const Rect& panel);
Rect lyricsPickerNoneRect(const Rect& panel);
Rect lyricsPickerCloseRect(const Rect& panel);

Rect remoteQrPanelRect(int windowWidth, int windowHeight);
Rect remoteQrRotateRect(const Rect& panel);
Rect remoteQrCloseRect(const Rect& panel);

Rect videoPickerPanelRect(int windowWidth, int windowHeight);
Rect videoPickerRowRect(const Rect& panel, int index);
Rect videoPickerOriginalRect(const Rect& panel);
Rect videoPickerDisableRect(const Rect& panel);
Rect videoPickerCloseRect(const Rect& panel);

Rect castPickerPanelRect(int windowWidth, int windowHeight);
Rect castPickerScanRect(const Rect& panel);
Rect castPickerCloseRect(const Rect& panel);
Rect castPickerDeviceRowRect(const Rect& panel, int idx);
Rect castPickerPlayPauseRect(const Rect& panel);
Rect castPickerVolDownRect(const Rect& panel);
Rect castPickerVolUpRect(const Rect& panel);
Rect castPickerDisconnectRect(const Rect& panel);

Rect lyricsFullscreenCloseRect(int w);
Rect lyricsFullscreenPickerRect(int w);
Rect lyricsFullscreenRomanizeRect(int w);
Rect lyricsFullscreenSyncRect(int w);
Rect lyricsFullscreenPlusRect(int w);
Rect lyricsFullscreenResetRect(int w);
Rect lyricsFullscreenMinusRect(int w);
Rect lyricsFullscreenToggleRect(int h);
Rect lyricsFullscreenSeekRect(int w, int h);
Rect lyricsFullscreenLineRect(int w, int h, std::size_t slot, std::size_t visibleCount);

// Retained widget builders + paint hook implemented in Shell.cpp
void paintShellChromeAndRoute(ot::gfx::Renderer& r, const ShellState& state, const ShellState* transitionFrom);
void collectSidebarControls(ShellState& state, std::vector<ControlSlotDesc>& out);
void collectTitleBarControls(ShellState& state, std::vector<ControlSlotDesc>& out);
PageLayer retainedPageLayer(const ShellState& state);
void paintRetainedCoverFlight(ot::gfx::Renderer& renderer, const ShellState& state);
void collectRouteControls(ShellState& state, std::vector<ControlSlotDesc>& out);
void collectPlayerBarControls(ShellState& state, std::vector<ControlSlotDesc>& out);
void collectQueueDrawerControls(ShellState& state, std::vector<ControlSlotDesc>& out);
bool handleShellFallbackPointerMove(ShellState& state, const ShellInput& input);
void handleShellFallbackPointerLeave(ShellState& state);
bool handleShellFallbackRouteKey(ShellState& state, const ShellInput& input);
bool handleShellFallbackCharacter(ShellState& state, wchar_t ch);
void clearProxyInputFocusState(ShellState& state, bool blurAll);
bool isCustomProxyModeState(std::string_view mode);

// Field-specific callbacks invoked by retained TextBoxes
void applyTextFieldChange(ShellState& state, FieldId id);
bool submitTextField(ShellState& state, FieldId id, bool shiftPressed);

} // namespace ot::ui::detail
