#pragma once
// Overlay UI: menus (with lazy submenus, type-ahead, filter), toasts and modal dialogs on the shared overlay surface.
#include "gfx/Text.h"
#include "ui/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Controls.h"
#include "ui/Widget.h"
#include "ui/Window.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ot::ui {

class TextBox;

struct MenuItem {
    std::wstring label;
    std::string icon;
    std::wstring shortcut;
    std::function<void()> action;
    bool destructive = false;
    bool separator = false;
    bool enabled = true;
    bool checked = false;
    std::wstring tooltip;
    std::function<std::vector<MenuItem>()> submenu;
    bool filterable = false;
    bool pinned = false;
    bool keepOpen = false;

    static MenuItem sep() {
        MenuItem m;
        m.separator = true;
        return m;
    }
};

class Menu : public Widget, public OverlayLayer {
public:
    static constexpr int kFilterAt = 10;
    static Menu* open(Window* window, gfx::Point anchor, std::vector<MenuItem> items, bool filterable = false);

    Menu(std::vector<MenuItem> items, gfx::Point anchor, bool filterable = false);
    ~Menu() override;
    void layout() override;
    void prepareBackdrop(Canvas& c, Window& w) override;
    void paint(Canvas& c) override;
    Widget* hitTest(gfx::Point p) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void onMouseMove(const MouseEvent& e) override;
    void onMouseLeave() override;
    bool onKeyDown(const KeyEvent& e) override;
    bool onWheel(float dy, float dx, const MouseEvent& e) override;
    bool exiting() const override;

    void close();
    void replaceItems(std::vector<MenuItem> items);
    std::function<void()> onClosed;

    int depth() const;
    int highlighted(int level) const;
    gfx::Rect panelRect(int level) const;
    gfx::Rect itemRect(int level, int item) const;
    float scrollOffset(int level) const;
    TextBox* filterBox(int level) const;
    int listedItems(int level) const;

private:
    struct Panel;
    std::unique_ptr<Panel> makePanel(std::vector<MenuItem> items, Panel* parent, int parentItem, bool filterable);
    void buildRows(Panel& p);
    void filterChanged(Panel& p);
    void reveal(Panel& p, int i);
    Panel* active() const;
    Panel* panelAt(gfx::Point p) const;
    int itemAt(const Panel& p, gfx::Point pos) const;
    gfx::Rect itemRectOf(const Panel& p, int i) const;
    bool usable(const Panel& p, int i) const;
    void setHot(Panel& p, int i);
    void moveHot(int dir);
    bool typeAhead(const KeyEvent& e);
    void openSubmenu(Panel& p, int item, bool fromKeyboard);
    void closeSubmenusAbove(Panel* p);
    void activate(Panel& p, int row);
    void runTimers();

    std::vector<std::unique_ptr<Panel>> panels_;
    gfx::Point anchor_;
    Acrylic material_;
    Anim exit_;
    bool closing_ = false;
    struct Pending {
        Panel* panel = nullptr;
        int item = -1;
        double at = 0;
    } pendingOpen_, pendingClose_;
    std::wstring typed_;
    double typedAt_ = 0;
};

enum class ToastSeverity { Info, Success, Warning, Error };

class Toasts : public Widget, public OverlayLayer {
public:
    static void show(Window* window, std::wstring message, ToastSeverity kind = ToastSeverity::Info,
                     std::wstring actionLabel = {}, std::function<void()> action = {});
    Toasts() {
        hitTestVisible = false;
        focusable = false;
    }
    ~Toasts() override;
    void paint(Canvas& c) override;
    Widget* hitTest(gfx::Point p) override;
    bool onMouseDown(const MouseEvent& e) override;
    void onMouseUp(const MouseEvent& e) override;
    void prepareBackdrop(Canvas& c, Window& w) override;
    bool paintable() const override { return !toasts_.empty(); }

    float bottomInset = 88 + 16;

    static Toasts* hostOf(Window* w);
    int count() const { return static_cast<int>(toasts_.size()); }
    gfx::Rect toastRect(int i) const {
        return i >= 0 && i < static_cast<int>(toasts_.size()) ? toasts_[i].rect : gfx::Rect{};
    }

private:
    struct Toast {
        gfx::Text text;
        gfx::Text action;
        std::function<void()> onAction;
        ToastSeverity kind = ToastSeverity::Info;
        double shownAt = 0;
        bool dismissed = false;
        double dismissedAt = 0;
        Anim lift;
        float h = 56;
        gfx::Rect rect{};
        float alpha = 1;
    };
    void update();
    std::vector<Toast> toasts_;
    Acrylic material_;
    double updatedAt_ = -1;
};

class Dialog : public Widget, public OverlayLayer {
public:
    static Dialog* open(Window* window, std::wstring title, std::wstring body = {}, float width = 480);
    static void confirm(Window* window, std::wstring title, std::wstring body, std::wstring okLabel,
                        std::function<void()> onOk, bool destructive = false);

    Dialog(std::wstring title, std::wstring body, float width);
    Widget* body() { return body_; }
    Button* addButton(std::wstring label, ButtonKind kind, std::function<void()> onClick, bool closes = true,
                      bool destructive = false);
    Button* addLeadingButton(std::wstring label, ButtonKind kind, std::function<void()> onClick, bool closes = true);
    void close();
    std::function<void()> onClosed;

    void layout() override;
    void prepareBackdrop(Canvas& c, Window& w) override;
    void paint(Canvas& c) override;
    bool onMouseDown(const MouseEvent& e) override;
    bool onKeyDown(const KeyEvent& e) override;
    bool onWheel(float, float, const MouseEvent&) override { return true; }
    bool exiting() const override { return closing_ && exit_.running(); }
    Widget* initialFocus(Widget* first) override;

private:
    Button* defaultButton() const;
    gfx::Rect panel_{};
    float width_;
    Label* title_ = nullptr;
    Label* text_ = nullptr;
    Widget* body_ = nullptr;
    std::vector<Button*> buttons_;
    std::vector<Button*> leading_;
    Anim open_, exit_;
    Acrylic material_;
    bool closing_ = false;
};

} // namespace ot::ui
