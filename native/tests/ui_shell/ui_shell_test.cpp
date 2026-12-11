// Shell input dispatch: route clicks, Ctrl+K search, typing, backspace and Escape focus handling.
#include "ui/Shell.h"
#include "TestHarness.h"

#include <string_view>

namespace {

void testSidebarNavigation() {
    ot::ui::ShellState state;
    const bool handled = ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 126.0f, 0, ot::ui::ShellKey::Other});
    EXPECT(handled);
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);
    state.searchFocused = false;
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 190.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.searchFocused);

    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 80.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);
    EXPECT(!state.searchFocused);
}

void testSearchKeyboardFlow() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);

    for (wchar_t ch : std::wstring_view(L"Jazz"))
        EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(state.query == L"Jazz");
    EXPECT(ot::ui::handleInput(
        state, {ot::ui::ShellInputKind::Character, 0, 0, L'\b', ot::ui::ShellKey::Other}));
    EXPECT(state.query == L"Jaz");

    EXPECT(ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.searchFocused);
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(!ot::ui::handleInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
}

} // namespace

int main() {
    testSidebarNavigation();
    testSearchKeyboardFlow();
    return ottest::report("ui_shell_test");
}
