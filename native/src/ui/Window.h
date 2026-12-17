#pragma once
// Top-level window host for the retained widget tree: focus scope, modality, overlays, focus ring, tooltips,
// and the shared overlay surface hooks. Keeps the Stage 1-2 hooks used by the hidden-window tests.
#include "gfx/Renderer.h"
#include "ui/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Widget.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeinfo>
#include <vector>

namespace ot::ui {

inline constexpr size_t kMaxDirtyAreas = 8;

// The areas a partial frame repaints. `r` is added to `areas`, joined with one it overlaps or touches when their
// bounding box is not much more than the two, so the list stays a few rectangles; past kMaxDirtyAreas they become
// their bounding box. Pure (uiport_test).
void addDirtyArea(std::vector<gfx::Rect>& areas, const gfx::Rect& r);

class OverlayLayer {
public:
    virtual ~OverlayLayer() = default;
    virtual void prepareBackdrop(Canvas&, Window&) {}
    virtual bool exiting() const { return false; }
    virtual bool coversWindow() const { return false; }
    virtual bool paintable() const { return true; }
    virtual Widget* initialFocus(Widget* first) { return first; }
};

struct FocusRingCommand {
    FocusShape shape = FocusShape::None;
    gfx::Rect widgetRect{};
    gfx::Rect strokeRect{};
    gfx::Rect clipRect{};
    gfx::Point center{};
    gfx::Color color{};
    float strokeWidth = 2.0f;
    float gap = 2.0f;
    float cornerRadius = 0.0f;
    float circleRadius = 0.0f;
};

class Window {
public:
    Window() = default;
    virtual ~Window();

    // --- tree / lifecycle -------------------------------------------------------------------------
    void setRoot(std::unique_ptr<Widget> root);
    Widget* root() const { return _root.get(); }

    // Overlays are painted above the root, topmost last. A modal overlay blocks input to everything below.
    Widget* pushOverlay(std::unique_ptr<Widget> overlay, bool modal);
    void removeOverlay(Widget* overlay);
    bool hasModal() const;
    bool hasPaintableOverlays() const;
    int overlayCount() const { return static_cast<int>(_overlays.size()); }
    template <class T>
    T* findOverlay() const {
        for (auto it = _overlays.rbegin(); it != _overlays.rend(); ++it)
            if (auto* t = dynamic_cast<T*>(it->widget.get())) return t;
        return nullptr;
    }

    // --- widget hooks (called by Widget) ----------------------------------------------------------
    void forget(Widget* w);
    void widgetHidden(Widget* w);
    void deferDelete(std::unique_ptr<Widget> w);
    void scheduleLayout();
    void invalidateFrom(const Widget* source, const Widget* top);
    void invalidateAfter(double ms);
    void refreshHover();

    // --- content changes (acrylic backdrops) -------------------------------------------------------
    uint64_t contentGeneration() const { return _contentGen; }
    uint64_t lastChangeIn(uint64_t since, const gfx::Rect& area) const;

    // --- focus / activation / Win32 integration ----------------------------------------------------
    Widget* focusedWidget() const { return _focus; }
    bool focusVisible() const { return _focusVisible; }
    void setFocus(Widget* w);
    bool moveFocus(bool forward);
    void focusByKeyboard(Widget* w);
    bool isActive() const { return _active; }
    void setActive(bool active) { _active = active; }
    HWND hwnd() const { return _hwnd; }
    void setHwnd(HWND hwnd) { _hwnd = hwnd; }
    std::weak_ptr<void> lifetimeToken() const { return _lifetimeToken; }
    void setDpiScale(float scale) { _dpiScale = scale > 0 ? scale : 1.f; }
    void placeImeWindows();

    // --- test input dispatch ----------------------------------------------------------------------
    bool keyDown(UINT vk, bool ctrl = false, bool shift = false, bool alt = false, bool repeat = false);
    bool charInput(wchar_t ch);
    bool dispatchNativeKeyboardMessage(UINT message, WPARAM wParam, LPARAM lParam, bool ctrl, bool shift, bool alt,
                                       const std::function<bool(const KeyEvent&)>& preDispatch = {});
    void simulatePointer(gfx::Point pos);
    void simulateHover(gfx::Point pos);
    bool mouseDown(gfx::Point pos, MouseButton button = MouseButton::Left, int clicks = 1,
                   bool ctrl = false, bool shift = false, bool alt = false);
    void mouseUp(gfx::Point pos, MouseButton button = MouseButton::Left);
    void mouseMove(gfx::Point pos);
    bool hasPointerCapture() const { return _capture != nullptr; }
    Widget* capturedWidget() const { return _capture; }
    void cancelPointerCapture();
    bool wheel(gfx::Point pos, float dy, float dx = 0, bool shift = false);

    // --- tooltips & key/host hooks -----------------------------------------------------------------
    void showTooltipFor(Widget* w);
    static void setTooltipHintResolver(std::function<std::wstring(std::string_view id)> resolver);
    std::function<bool(const KeyEvent&)> onKey;
    std::function<void()> onInvalidate;
    std::function<void(double ms)> onInvalidateAfter;
    bool focusRingShown() const { return focusRingCommand().has_value(); }
    std::optional<FocusRingCommand> focusRingCommand() const;
    bool tooltipVisible() const { return _tip.shown && _tip.alpha > 0.001f; }
    const std::wstring& tooltipText() const { return _tip.text; }
    const gfx::Rect& tooltipBox() const { return _tip.box; }

    // --- test / Stage 3 integration ---------------------------------------------------------------
    void setClientRect(const gfx::Rect& r);
    const gfx::Rect& clientRect() const { return _client; }
    void flushDeferred();
    void runLayout();
    void paint(gfx::Renderer& renderer);
    gfx::Point windowPos() const { return {}; }
    Widget* hitTest(gfx::Point pos);
    bool layoutDirty() const { return _layoutDirty; }
    int invalidateCount() const { return _invalidateCount; }
    int invalidateAfterCalls() const { return _invalidateAfterCalls; }
    int deferredCount() const { return static_cast<int>(_graveyard.size()); }

private:
    static bool containsWidget(const Widget* root, const Widget* w);
    void noteChange(const gfx::Rect& r);
    Widget* focusScope() const;
    bool inScope(const Widget* w) const;
    void applyPendingOverlayFocus();
    void applyFocusRestore();
    void restartRing();
    bool dispatchKey(const KeyEvent& e);
    bool scrollByKey(const KeyEvent& e);
    void updateHover(Widget* hit);
    gfx::Rect clientArea() const { return _client; }
    void paintLayers(Canvas& c);
    void paintFocusRing(Canvas& c);
    void paintTooltip(Canvas& c);

    struct OverlayEntry {
        std::unique_ptr<Widget> widget;
        bool modal = false;
        OverlayLayer* layer = nullptr;
    };
    struct Change {
        uint64_t gen;
        gfx::Rect r;
    };
    struct SavedFocus {
        Widget* overlay;
        Widget* previous;
    };
    struct LostFocus {
        Widget* parent = nullptr;
        const std::type_info* type = nullptr;
        gfx::Rect rect{};
        double until = 0;
    };
    struct ShownTip {
        bool shown = false;
        std::wstring text;
        gfx::Rect anchor{}, box{};
        float alpha = 0, outFrom = 0;
        double outStart = -1, lastVisible = -1e9;
    };

    std::unique_ptr<Widget> _root;
    std::shared_ptr<void> _lifetimeToken = std::make_shared<int>(0);
    std::vector<OverlayEntry> _overlays;
    std::vector<std::unique_ptr<Widget>> _exiting;
    std::vector<std::unique_ptr<Widget>> _graveyard;
    Widget* _focus = nullptr;
    Widget* _hover = nullptr;
    std::optional<Point> _pointerPos;
    Widget* _capture = nullptr;
    MouseButton _captureButton = MouseButton::Left;
    Widget* _navStart = nullptr;
    bool _focusVisible = false;
    bool _layoutDirty = false;
    bool _active = true;
    HWND _hwnd = nullptr;
    float _dpiScale = 1.f;
    gfx::Rect _client{0, 0, 1280, 720};
    int _invalidateCount = 0;
    int _invalidateAfterCalls = 0;
    std::vector<Change> _changes;
    uint64_t _contentGen = 0, _droppedGen = 0;
    std::vector<SavedFocus> _savedFocus;
    Widget* _pendingOverlayFocus = nullptr;
    LostFocus _lost;
    Anim _ringAlpha;
    // Tooltip state
    Widget* _tipWidget = nullptr;
    double _tipHoverStart = 0;
    ShownTip _tip;
    std::unique_ptr<Acrylic> _tipMaterial;
};

} // namespace ot::ui
