// Application shell: umbrella header re-exporting ShellTypes, ShellState, ShellInput,
// and shell entry points so existing includes stay unchanged.
#pragma once

#include "gfx/Renderer.h"
#include "ui/ShellTypes.h"
#include "ui/ShellState.h"
#include "ui/ShellInput.h"

namespace ot::gfx {
class Window;
}

namespace ot::ui {

class Window;

Route routeFromName(std::string_view name, bool* recognized = nullptr);
ScrollSurface pageScrollSurface(const ShellState& state, Route route);
std::string_view routeName(Route route);
std::vector<std::size_t> libraryHistoryOrder(const ShellState& state);
std::vector<std::size_t> visibleSearchIndices(const ShellState& state);
std::vector<std::size_t> visibleLikedTrackIndices(const ShellState& state);
bool isTrackSnoozed(const ShellState& state, std::string_view trackId);
bool isSupportCardVisible(const ShellState& state);
std::optional<int> parseProxyPort(std::wstring_view text);
std::wstring formatSavedTimeLabel(int64_t savedMs);
bool scrollSettingsToCard(ShellState& state, std::string_view card);
void mountShellWindow(Window& window, ShellState& state,
                      const ShellState* (*transitionSource)(void*) = nullptr, void* transitionUser = nullptr);
void syncShellWindow(Window& window, ShellState& state);
Window* shellUiWindow(ShellState& state);
bool shellOverlayOpen(const ShellState& state, ShellOverlayId overlay);
void openShellOverlay(ShellState& state, ShellOverlayId overlay);
void closeShellOverlay(ShellState& state, ShellOverlayId overlay);
void toggleShellOverlay(ShellState& state, ShellOverlayId overlay);
bool handleInput(ShellState& state, const ShellInput& input);
void setShellWindow(ot::gfx::Window* window);
ot::gfx::Window* shellWindow();
void releaseShellResources();
ot::gfx::Rect albumCoverRectForWindow(const ShellState& state);
std::string dropTargetAtWindowPoint(const ShellState& state, float x, float y);
void triggerHeartPop(bool liked, bool inPlayerBar);
void beginShellPageTransition(bool hasOutgoing, Route fromRoute, Route toRoute, bool isBack,
                              bool isForwardHistory, const ShellState& state,
                              std::optional<ot::gfx::Rect> outgoingSlot = std::nullopt);
void advanceScrollAnimationsForFrame(ShellState& state);
void setRetainedToastHost(Window* host);
void pushToast(ShellState& state, ToastKind kind, std::wstring message, int64_t nowMs, int64_t durationMs = 3'500);
bool scrollAnimationActive(const ShellState& state);
bool advanceScrollAnimations(ShellState& state, float deltaSeconds);

void paint(ot::gfx::Renderer& renderer, ShellState& state, const ShellState* transitionFrom = nullptr);
void paintMiniPlayer(ot::gfx::Renderer& renderer, const ShellState& state);
void paintVideoWindow(ot::gfx::Renderer& renderer, const ShellState& state);
MiniPlayerSize miniPlayerSize(std::string_view mode);
MiniPlayerAction miniPlayerActionAt(float x, float y, std::string_view mode = "strip",
                                      float width = 288.0f, float height = 288.0f);
bool adjustMiniPlayerVolume(ShellState& state, int wheelDelta);

// Wave 2A: Reusable context-menu builders (single source of truth for UI + wave2a_test).
struct MenuItem;
std::vector<MenuItem> buildCatalogMenuItems(ShellState& state);
std::vector<MenuItem> buildSidebarPlusMenuItems(ShellState& state);
std::vector<MenuItem> buildSidebarPlaylistMenuItems(ShellState& state, std::size_t index);
std::vector<MenuItem> buildQueueItemMenuItems(ShellState& state, int index);
std::vector<MenuItem> buildCardContextMenuItems(ShellState& state, const CardMenuTarget& target);
std::vector<MenuItem> buildQualityMenuItems(ShellState& state);
void openCardContextMenu(ShellState& state, float x, float y, const CardMenuTarget& target);
void openHomeCustomizeMenu(ShellState& state);
ot::gfx::Rect playerBarCodecRect(const ShellState& state);

} // namespace ot::ui
